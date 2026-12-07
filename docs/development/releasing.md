# Releasing Averunie

This is the release checklist. It assumes the build and packaging prerequisites
from `building.md` and `tools/package/README.md`. No release has been tagged
yet; the version in `CMakeLists.txt` is `0.1.0`.

> The GitHub Actions workflows in `.github/workflows/` are authored but have
> not been executed in this repository state, because the CMake tree is still
> incomplete. Do not use a green workflow as evidence until it has actually run.

## 1. Versioning

Averunie uses [Semantic Versioning](https://semver.org/): `MAJOR.MINOR.PATCH`.

- `MAJOR` for incompatible changes to document output, project files, or the
  worker protocol.
- `MINOR` for backward-compatible features.
- `PATCH` for backward-compatible fixes.

The version lives in one place, the `project(Averunie VERSION ...)` line in the
top-level `CMakeLists.txt`. It is compiled into the GUI, the CLI, and the worker
as `AVERUNIE_VERSION`. Update it, then configure again so `CMakeCache.txt`
reports the new value to the packaging scripts.

Release tags are `vMAJOR.MINOR.PATCH` (for example `v0.1.0`). The workflows
package only on tags that start with `v`.

## 2. Changelog

Update `CHANGELOG.md` before tagging, following
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/):

1. Move the relevant entries from `Unreleased` into a new
   `## [X.Y.Z] - YYYY-MM-DD` section.
2. Use the `Added`, `Changed`, `Deprecated`, `Removed`, `Fixed`, `Security`, and
   `Known limitations` headings as needed.
3. Keep `Known limitations` honest. Do not claim format support, accessibility
   certification, or features that are not implemented (PLAN.md Part XXV).
4. Leave an empty `Unreleased` section at the top.

## 3. Test gate

The release candidate must build and pass the full test suite on every platform
you ship. Use the test presets, which enable `AVERUNIE_BUILD_TESTS`:

```powershell
cmake --preset windows-tests
cmake --build --preset windows-tests
ctest --preset windows-tests
```

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug

cmake --preset macos-debug
cmake --build --preset macos-debug
ctest --preset macos-debug
```

Do not tag while any test fails. If a test is flaky, fix or quarantine it in a
separate change first, with a note in the changelog.

## 4. License audit

- Confirm the application license is still GPL-3.0-or-later (`LICENSE`).
- Review `licenses/` and any dependency changes for compatible licenses.
- Do not bundle dependencies with unclear licensing (PLAN.md Part XXV, rule 8).
- Regenerate the third-party notices and the software bill of materials if the
  project provides them, and check that the package's `licenses/` directory
  contains the application license and the third-party notices.
- Ghostscript and LibreOffice are never bundled, so their licenses do not enter
  the distribution.

## 5. Packaging

Build the release preset for each platform, then run the matching script:

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
pwsh tools/package/package-windows.ps1
```

```bash
cmake --preset linux-release
cmake --build --preset linux-release
bash tools/package/package-linux.sh

cmake --preset macos-release
cmake --build --preset macos-release
bash tools/package/package-macos.sh
```

Each script stages `dist/` and creates the archive only after its smoke check
passes. Archives:

- `dist/Averunie-x64-portable.zip` (Windows)
- `dist/Averunie-<arch>-portable-linux.tar.gz` (Linux)
- `dist/Averunie-<arch>-portable-macos.zip` (macOS)

## 6. Smoke test

The scripts already run `Averunie --version`, but also test by hand on a clean
machine without the build environment:

1. Extract the archive.
2. Start the application and open a small document.
3. Run the CLI: `averunie-cli --help` and `averunie-cli --version`.
4. Confirm that `data/`, `cache/`, `logs/`, and `portable.flag` are used in the
   package directory and that nothing is written outside it.
5. Confirm that optional engines are reported as unavailable rather than
   crashing when Ghostscript, LibreOffice, or OCR models are absent.

On Windows the Microsoft Visual C++ Redistributable must be installed. On
macOS an unsigned build needs the Gatekeeper workaround described in the
package `README.txt`.

## 7. Checksums

Generate a SHA-256 checksum for every archive and publish it next to the
release:

```powershell
Get-FileHash -Algorithm SHA256 dist\Averunie-x64-portable.zip |
    ForEach-Object { "{0}  {1}" -f $_.Hash.ToLower(), (Split-Path $_.Path -Leaf) } |
    Out-File -Encoding ascii dist\SHA256SUMS.txt
```

```bash
cd dist
sha256sum ./*.tar.gz ./*.zip > SHA256SUMS.txt    # Linux
shasum -a 256 ./*.zip > SHA256SUMS.txt           # macOS
```

Verify before publishing:

```bash
sha256sum -c SHA256SUMS.txt      # Linux
shasum -a 256 -c SHA256SUMS.txt  # macOS
```

## 8. Tag and publish

1. Commit the version bump and changelog.
2. Tag: `git tag -a vX.Y.Z -m "Averunie X.Y.Z"`.
3. Push the tag: `git push origin vX.Y.Z`.
4. Attach the archives and `SHA256SUMS.txt` to the release.

On a tag, the workflows build the release preset, package, and upload the
archive as a workflow artifact. They do not create a GitHub Release; attaching
the artifacts is a manual step.
