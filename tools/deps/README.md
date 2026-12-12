# Dependency helpers

- `install-qt-ci.py` installs a Qt binary release straight from
  `download.qt.io` (aqtinstall cannot resolve Qt's current repository layout).
  It reads the official `Updates.xml` manifests, extracts the `.7z` archives
  with `py7zr`, optionally adds the Qt PDF extension (`--modules qtpdf`), caches
  archives under `<output-dir>/.qt-cache` so reruns resume, and verifies the
  `Qt6Config.cmake` / `Qt6PdfConfig.cmake` files afterwards.
  Example: `python tools/deps/install-qt-ci.py --version 6.12.1 --platform windows --output-dir C:/Qt/6.12.1 --modules qtpdf`
- `build-qt-static.ps1` attempts a fully static Qt build (experiment, logs under `.deps`).
- `ensure-vcpkg-dependencies.ps1` installs the optional vcpkg engine dependencies.
