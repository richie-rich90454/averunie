# Release checklist

The ordered list a release goes through. [releasing.md](releasing.md) explains
each step; this page is the checklist to copy into the release issue or pull
request. Do not tag until every box is checked or explicitly waived with a
reason.

## 1. Version bump

- [ ] Decide the version from the changes: `MAJOR` for incompatible document
      output, project-file, or worker-protocol changes, `MINOR` for features,
      `PATCH` for fixes.
- [ ] Update `project(Averunie VERSION ...)` in the top-level `CMakeLists.txt`.
- [ ] Reconfigure so `CMakeCache.txt` reports the new version to the packaging
      scripts.
- [ ] Confirm the GUI, CLI, and worker all print the new version
      (`Averunie --version`, `averunie-cli --version`).

## 2. Changelog

- [ ] Move the relevant entries from `Unreleased` into
      `## [X.Y.Z] - YYYY-MM-DD` in `CHANGELOG.md`.
- [ ] Use `Added`, `Changed`, `Deprecated`, `Removed`, `Fixed`, `Security`, and
      `Known limitations` as needed.
- [ ] Check `Known limitations` against the code. Remove anything that now
      works and add anything that is still missing.
- [ ] Leave an empty `Unreleased` section at the top.

## 3. Full test pass on three platforms

- [ ] Windows: `cmake --preset windows-tests`, build, `ctest --preset windows-tests`.
- [ ] Linux: `cmake --preset linux-debug`, build, `ctest --preset linux-debug`.
- [ ] macOS: `cmake --preset macos-debug`, build, `ctest --preset macos-debug`.
- [ ] All suites pass. Record the count (for example `71/71`) and any skips with
      their reason (missing engine, language data, or platform).
- [ ] Do not tag while a test fails. Fix or quarantine a flaky test in a
      separate change first.

## 4. License audit

- [ ] `LICENSE` is still GPL-3.0-or-later.
- [ ] `licenses/` matches the dependencies actually shipped, with versions.
- [ ] The bundled ONNX model pack's license is recorded separately from the
      ONNX Runtime license.
- [ ] Ghostscript and LibreOffice are not bundled.
- [ ] Regenerate the SBOM and third-party notices if a dependency changed.

## 5. Package

- [ ] `cmake --preset windows-release`, build, then
      `pwsh tools/package/package-windows.ps1`. The script refuses Debug builds
      and creates the archive only after its smoke check.
- [ ] Linux: `cmake --preset linux-release`, build, then
      `bash tools/package/package-linux.sh`.
- [ ] macOS: `cmake --preset macos-release`, build, then
      `bash tools/package/package-macos.sh`.
- [ ] Confirm the archives:
      `dist/Averunie-x64-portable.zip`,
      `dist/Averunie-<arch>-portable-linux.tar.gz`,
      `dist/Averunie-<arch>-portable-macos.zip`.

## 6. Installer and extra packages

- [ ] Windows installer (needs Inno Setup 6):
      `pwsh tools/package/windows-installer.ps1` produces
      `dist/Averunie-<version>-win64-setup.exe` from the portable directory.
- [ ] Linux `.deb`: `bash tools/package/linux-deb.sh` produces
      `dist/averunie_<version>_<arch>.deb`.
- [ ] macOS `.dmg`: `bash tools/package/macos-dmg.sh` produces
      `dist/Averunie-<version>-macos.dmg`.
- [ ] Install each one on a clean machine and start the application. The
      Windows installer is per-user by default and needs no administrator
      rights.

## 7. Release notes

- [ ] Write short notes for users, not a copy of the changelog: what is new,
      what changed, what is still limited, and any upgrade note.
- [ ] State the supported platforms and the real status of each: Windows is
      developed directly; Linux and macOS are verified by CI.
- [ ] List the required Microsoft Visual C++ Redistributable on Windows.
- [ ] Mention any data-format or database schema change, and tell users to back
      up their data directory before upgrading.

## 8. Asset verification

- [ ] Smoke test each archive on a clean machine without the build
      environment: extract, start, open a document, run `averunie-cli --help`
      and `averunie-cli --version`.
- [ ] Confirm `data/`, `cache/`, `logs/`, and `portable.flag` stay inside the
      package in portable mode and that nothing is written elsewhere.
- [ ] Confirm the package contains no Debug Qt libraries (`*d.dll`), no
      build-machine compiler runtime DLLs, and no TLS or network-information
      plugins.
- [ ] Confirm optional engines report themselves unavailable rather than
      crashing when Ghostscript, LibreOffice, or OCR models are absent.
- [ ] Generate and verify checksums:
      `Get-FileHash` on Windows, `sha256sum`/`shasum -a 256` on Linux/macOS,
      then check them with the matching `-c` command.
- [ ] Archive size and contents match the recorded values; note deliberate
      differences.

## 9. Tag and publish

- [ ] Commit the version bump and changelog.
- [ ] `git tag -a vX.Y.Z -m "Averunie X.Y.Z"`.
- [ ] `git push origin vX.Y.Z`.
- [ ] Attach the archives, the installer and extra packages, and
      `SHA256SUMS.txt` to the release. The workflows upload artifacts; they do
      not create the GitHub Release.

## 10. Rollback plan

- [ ] Before publishing: keep the previous release's artifacts and checksums.
- [ ] If the build is broken before the tag: fix it and re-run the checklist.
      Delete nothing; the tag was not created yet.
- [ ] If the tag is pushed but the release is not published: mark the tag as a
      bad candidate in the release notes, and publish the fix as the next patch
      version. Do not move or reuse a published tag.
- [ ] If a release is published with a defect: mark the GitHub release as a
      pre-release or remove the broken asset, keep the tag for history, and
      ship a fixed `PATCH` release with an explicit note.
- [ ] Warn users that downgrading after a database migration is unsafe. Back up
      the data directory (`averunie.db`, `search-index.sqlite`) before
      upgrading; an older binary may open a newer schema without understanding
      it.
- [ ] If packaging broke only one platform, withdraw that asset and keep the
      others, with a note in the release.
