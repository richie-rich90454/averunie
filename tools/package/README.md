# Portable packaging

Scripts that assemble the portable distributions described in PLAN.md Part XXI
(sections 32, 32.2 and 32.3). Each script refuses Debug builds, stages a
directory, runs a smoke check, and only then creates the archive.

| Script | Platform | Output |
|---|---|---|
| `package-windows.ps1` | Windows x64 (MSVC) | `dist/Averunie-x64-portable.zip` |
| `package-linux.sh` | Linux (GCC) | `dist/Averunie-<arch>-portable-linux.tar.gz` |
| `package-macos.sh` | macOS (Apple Clang) | `dist/Averunie-<arch>-portable-macos.zip` |

Build the matching release preset first (`windows-release`, `linux-release`,
`macos-release`). The scripts read the build type and version from
`CMakeCache.txt` and locate the executables under `build/<preset>/`.

## Portable layout

The Windows package puts everything next to the executable:

```text
Averunie-x64-portable/
    Averunie.exe
    AverunieWorker.exe
    averunie-cli.exe

    Qt6Core.dll
    Qt6Gui.dll
    Qt6Widgets.dll
    ...                  Qt runtime deployed by windeployqt

    platforms/
    imageformats/
    pdf/

    engines/             optional native engines, when built
    models/              optional OCR model packs, when present
    fonts/NotoSans/
    themes/

    licenses/
    data/
    cache/
    logs/
    portable.flag
    README.txt
```

The Linux package uses the same flat layout: the executables and the Qt shared
libraries sit in one directory, with `qt.conf`, the Qt plugin directories, and
an `Averunie.sh` launcher that adds the directory to `LD_LIBRARY_PATH`.
`linuxdeployqt` is deprecated, so the script copies the Qt libraries resolved by
`ldd` plus the plugins and writes `qt.conf` itself.

The macOS package keeps `Averunie.app` as a bundle, deploys the Qt frameworks
into it with `macdeployqt`, and copies the worker and CLI next to it with the
same data, cache, logs, licenses and `portable.flag` entries.

## Prerequisites

**Windows**

- Microsoft Visual C++ Redistributable for Visual Studio 2015-2022 (x64). The
  scripts never copy compiler runtime DLLs from the build machine; the
  redistributable is a documented prerequisite.
- Qt 6 with `windeployqt` on `PATH`, in `QT_ROOT`, under `.deps/Qt`, or passed
  with `-QtBin`.

**Linux**

- A desktop Linux system with glibc, X11 or Wayland, fontconfig and the usual
  graphics libraries. Only the Qt runtime is bundled.
- Qt 6 with `lib/` and `plugins/`, passed with `--qt-root`, in `QT_ROOT` or
  `QT_ROOT_DIR`, or installed under `.deps/Qt/<version>/gcc_64`.
- `ldd`, `tar` and `timeout`.

**macOS**

- Qt 6 with `macdeployqt`, passed with `--qt-root`, in `QT_ROOT` or
  `QT_ROOT_DIR`, or installed under `.deps/Qt/<version>/macos`.
- `ditto` (part of macOS).

## Optional external tools

Ghostscript and LibreOffice are **never bundled**. Ghostscript is optional
maximum PDF compression and LibreOffice is an optional conversion engine; both
are discovered at runtime when the user installs them. Their licenses and
installation remain the user's responsibility.

## Qt PDF

Qt PDF (`Qt6Pdf`, `Qt6PdfWidgets`) is optional at configure time. It is no
longer part of the open-source Qt online installer's base packages, so build it
from source or install it separately if you want the PDF viewer in a package.
Without it the build succeeds and the viewer is disabled.
