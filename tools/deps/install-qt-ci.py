#!/usr/bin/env python3
"""Install a Qt binary release from download.qt.io without aqtinstall.

aqtinstall (used by install-qt-action) cannot resolve Qt's current repository
layout, so this script reads the official Updates.xml manifests directly and
extracts the same .7z archives the online installer would download.

Examples:
    python tools/deps/install-qt-ci.py --version 6.12.1 --platform windows \
        --output-dir C:/Qt/6.12.1 --modules qtpdf
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import time
import tempfile
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET

DEFAULT_REPO = "https://download.qt.io/online/qtsdkrepository"

PLATFORMS = {
    "windows": {"os": "windows_x86", "arch": "win64_msvc2022_64"},
    "linux": {"os": "linux_x64", "arch": "linux_gcc_64"},
    "macos": {"os": "mac_x64", "arch": "clang_64"},
}


def version_digits(version):
    return "".join(part for part in version.split(".") if part.isdigit())


def fetch(url, retries=3, timeout=60):
    last_error = None
    for attempt in range(1, retries + 1):
        try:
            with urllib.request.urlopen(url, timeout=timeout) as response:
                return response.read()
        except urllib.error.HTTPError as error:
            if error.code == 404:
                raise
            last_error = error
        except (urllib.error.URLError, OSError) as error:
            last_error = error
        if attempt < retries:
            print(f"  retrying {url} ({attempt}/{retries}): {last_error}")
            time.sleep(min(5 * attempt, 15))
    raise SystemExit(f"Failed to fetch {url}: {last_error}")


def fetch_optional(url):
    try:
        return fetch(url, retries=3, timeout=120)
    except urllib.error.HTTPError as error:
        if error.code == 404:
            return None
        raise


def parse_updates(xml_bytes):
    root = ET.fromstring(xml_bytes)
    packages = {}
    for update in root.findall("PackageUpdate"):
        name = update.findtext("Name")
        if not name:
            continue
        archives = [
            archive.strip()
            for archive in (update.findtext("DownloadableArchives") or "").split(",")
            if archive.strip()
        ]
        targets = {}
        operations = update.find("Operations")
        if operations is not None:
            for operation in operations.findall("Operation"):
                arguments = [argument.text or "" for argument in operation.findall("Argument")]
                if len(arguments) >= 2:
                    targets[arguments[-1]] = arguments[0]
        packages[name] = {
            "version": update.findtext("Version") or "",
            "archives": archives,
            "targets": targets,
        }
    return packages


def pick_package(packages, preferred, suffix):
    if preferred in packages and packages[preferred]["archives"]:
        return preferred, packages[preferred]
    candidates = [
        (name, package)
        for name, package in packages.items()
        if package["archives"] and "debug_info" not in name and name.endswith(suffix)
    ]
    if not candidates:
        available = ", ".join(sorted(packages)) or "none"
        raise SystemExit(
            f"No package with archives ending in '{suffix}' in Updates.xml. "
            f"Available packages: {available}"
        )
    candidates.sort(key=lambda item: len(item[1]["archives"]), reverse=True)
    return candidates[0]


def desktop_repo_dirs(digits, arch):
    candidates = [f"qt6_{digits}_{arch}"]
    if arch.startswith("win64_"):
        candidates.append(f"qt6_{digits}_{arch[len('win64_'):]}")
    if arch.endswith("_gcc_64"):
        candidates.append(f"qt6_{digits}_gcc_64")
    if arch == "clang_64":
        candidates.append(f"qt6_{digits}_clang_64")
    candidates.append(f"qt6_{digits}")
    seen = []
    for candidate in candidates:
        if candidate not in seen:
            seen.append(candidate)
    return seen


def find_updates(repo_base, os_name, digits, arch):
    for directory in desktop_repo_dirs(digits, arch):
        url = f"{repo_base}/{os_name}/desktop/qt6_{digits}/{directory}/Updates.xml"
        data = fetch_optional(url)
        if data is not None:
            return url, data
    raise SystemExit(
        f"No Updates.xml found for Qt {digits} under {repo_base}/{os_name}/desktop/qt6_{digits}"
    )


def operation_subdir(argument):
    if not argument or not argument.startswith("@TargetDir@"):
        return ""
    parts = [part for part in argument.split("/") if part and part != "@TargetDir@"]
    return "/".join(parts[2:])


def ensure_py7zr():
    try:
        import py7zr

        return py7zr
    except ImportError:
        # Install into a throwaway directory and add it to this process: a
        # pip --user install is not importable until the interpreter restarts.
        target = os.path.join(tempfile.gettempdir(), "averunie-py7zr")
        print(f"py7zr is missing; installing it into {target}")
        try:
            subprocess.check_call(
                [sys.executable, "-m", "pip", "install", "--target", target, "py7zr"]
            )
        except subprocess.CalledProcessError as error:
            raise SystemExit(
                "Could not install py7zr automatically. Install it manually, for example "
                "in a virtual environment: python -m venv .venv && .venv/bin/pip install py7zr"
            ) from error
        sys.path.insert(0, target)
        import py7zr

        return py7zr


def download_archive(url, destination):
    if os.path.exists(destination) and os.path.getsize(destination) > 0:
        return "cached"
    os.makedirs(os.path.dirname(destination), exist_ok=True)
    partial = destination + ".part"
    data = fetch(url, retries=3, timeout=300)
    if not data:
        raise SystemExit(f"Downloaded archive is empty: {url}")
    with open(partial, "wb") as handle:
        handle.write(data)
    os.replace(partial, destination)
    return "downloaded"


def extract_archive(py7zr, archive, target):
    os.makedirs(target, exist_ok=True)
    with py7zr.SevenZipFile(archive, mode="r") as seven_zip:
        seven_zip.extractall(path=target)


def install_package(py7zr, repo_url, package_name, package, output_dir, cache_dir):
    base = repo_url[: repo_url.rindex("/Updates.xml")]
    package_url = f"{base}/{package_name}"
    summary = []
    for archive in package["archives"]:
        url = f"{package_url}/{package['version']}{archive}"
        cached = os.path.join(cache_dir, package_name, f"{package['version']}{archive}")
        state = download_archive(url, cached)
        target = output_dir
        subdir = operation_subdir(package["targets"].get(archive, ""))
        if subdir:
            target = os.path.join(output_dir, *subdir.split("/"))
        extract_archive(py7zr, cached, target)
        summary.append((archive, state, os.path.getsize(cached), target))
    return summary


def qtpdf_arch_candidates(platform):
    if platform == "windows":
        return ["msvc2022_64", "win64_msvc2022_64"]
    if platform == "linux":
        return ["x86_64"]
    return ["clang_64", "x86_64"]


def find_qtpdf_updates(repo_base, os_name, digits, platform, requested_version):
    index_url = f"{repo_base}/{os_name}/extensions/qtpdf/{digits}/"
    index = fetch_optional(index_url)
    if index is None:
        raise SystemExit(f"No Qt PDF extension repository at {index_url}")
    versions = sorted({int(match) for match in re.findall(r'href="(\d+)/"', index.decode("utf-8", "replace"))}, reverse=True)
    if requested_version:
        versions = [int(requested_version)]
    if not versions:
        raise SystemExit(f"No Qt PDF versions listed at {index_url}")
    for version in versions:
        for arch in qtpdf_arch_candidates(platform):
            url = f"{index_url}{version}/{arch}/Updates.xml"
            data = fetch_optional(url)
            if data is not None:
                return url, data, version
    raise SystemExit(f"No Qt PDF Updates.xml for Qt {digits} under {index_url}")


def main():
    parser = argparse.ArgumentParser(description="Install Qt from download.qt.io without aqtinstall")
    parser.add_argument("--version", required=True, help="Qt version, for example 6.12.1")
    parser.add_argument("--platform", required=True, choices=sorted(PLATFORMS))
    parser.add_argument("--output-dir", required=True, help="Qt prefix directory to install into")
    parser.add_argument("--modules", nargs="+", default=[], help="Extra modules, currently qtpdf")
    parser.add_argument("--cache-dir", help="Archive cache (default: <output-dir>/.qt-cache)")
    parser.add_argument("--repo-base", default=DEFAULT_REPO, help="Qt SDK repository base URL")
    parser.add_argument("--qtpdf-version", help="Qt PDF extension version (default: newest listed)")
    args = parser.parse_args()

    modules = {module.strip() for value in args.modules for module in value.split(",") if module.strip()}
    unknown = modules - {"qtpdf"}
    if unknown:
        raise SystemExit(f"Unsupported modules: {', '.join(sorted(unknown))} (supported: qtpdf)")

    platform = PLATFORMS[args.platform]
    digits = version_digits(args.version)
    output_dir = os.path.abspath(args.output_dir)
    cache_dir = os.path.abspath(args.cache_dir or os.path.join(output_dir, ".qt-cache"))
    os.makedirs(output_dir, exist_ok=True)

    print(f"Qt {args.version} ({args.platform}, {platform['arch']}) -> {output_dir}")

    updates_url, updates = find_updates(args.repo_base, platform["os"], digits, platform["arch"])
    print(f"Manifest: {updates_url}")
    packages = parse_updates(updates)
    package_name, package = pick_package(
        packages, f"qt.qt6.{digits}.{platform['arch']}", f".{platform['arch']}"
    )
    print(f"Package:  {package_name} ({len(package['archives'])} archives)")

    py7zr = ensure_py7zr()
    summary = install_package(py7zr, updates_url, package_name, package, output_dir, cache_dir)

    if "qtpdf" in modules:
        pdf_url, pdf_updates, pdf_version = find_qtpdf_updates(
            args.repo_base, platform["os"], digits, args.platform, args.qtpdf_version
        )
        print(f"Qt PDF manifest: {pdf_url} (extension {pdf_version})")
        pdf_packages = parse_updates(pdf_updates)
        pdf_name, pdf_package = pick_package(pdf_packages, "", "_64")
        summary += install_package(py7zr, pdf_url, pdf_name, pdf_package, output_dir, cache_dir)

    print("Archives:")
    for archive, state, size, target in summary:
        print(f"  {state:10} {size:>12,}  {archive} -> {os.path.relpath(target, output_dir)}")

    expected = [os.path.join(output_dir, "lib", "cmake", "Qt6", "Qt6Config.cmake")]
    if "qtpdf" in modules:
        expected.append(os.path.join(output_dir, "lib", "cmake", "Qt6Pdf", "Qt6PdfConfig.cmake"))
    missing = [path for path in expected if not os.path.exists(path)]
    if missing:
        for path in missing:
            print(f"Missing expected file: {path}", file=sys.stderr)
        raise SystemExit("Qt installation is incomplete")

    print(f"Qt {args.version} installed at {output_dir}")


if __name__ == "__main__":
    main()

