# Building Averunie

Averunie builds with CMake and Ninja. Each platform uses one native toolchain:
MSVC 2022 on Windows, GCC on Linux, and Apple Clang on macOS. Windows is the
primary platform and the only one the project is currently developed and tested
on directly.

## Prerequisites

| Requirement | Version | Notes |
|---|---|---|
| CMake | 3.28 or newer | Required by `CMakePresets.json` |
| Ninja | Any recent version | The preset generator |
| C++ compiler | MSVC 2022 (v143), GCC, or Apple Clang | C++23 support is required |
| Qt 6 | 6.5 minimum | 6.12.1 LTS is the targeted baseline |
| Git | Any | Optional; only for obtaining the source |

Qt modules used: Core, Gui, Widgets (required), and Pdf, PdfWidgets, PrintSupport,
Svg, Test (optional, detected at configure time).

On Windows, run the commands from an **x64 Native Tools Command Prompt for VS
2022** (or after calling `vcvars64.bat`) so that `cl` and `ninja` are on `PATH`.

## Dependency locations

The build never downloads dependencies during a normal configure step and never
assumes developer-specific absolute paths. It searches, in order:

- Qt: `Qt6_DIR`, then the `QT_ROOT` environment variable, then a project-local
  tree matching one of
  - `.deps/Qt/<version>/msvc2022_64/lib/cmake/Qt6` (Windows)
  - `.deps/Qt/<version>/gcc_64/lib/cmake/Qt6` (Linux)
  - `.deps/Qt/<version>/macos/lib/cmake/Qt6` (macOS)
- Additional prefix: `.deps/prefix` is appended to `CMAKE_PREFIX_PATH` when it
  exists.

So the recommended layout is:

```text
averunie/
  .deps/
    Qt/
      6.12.1/
        msvc2022_64/
    prefix/
```

Optional native dependencies are discovered with `find_path`/`find_library` from
the configured prefix or the system:

| Dependency | Found by | Effect when missing |
|---|---|---|
| qpdf | `qpdf/QPDF.hh`, `qpdf` library | PDF page operations and structural compression are disabled |
| Tesseract + Leptonica | `tesseract/baseapi.h`, `tesseract`, `leptonica` | OCR is disabled |
| ONNX Runtime | `onnxruntime_cxx_api.h`, `onnxruntime` | Neural OCR provider is absent (the provider is unavailable without a model pack anyway) |
| Minizip-ng | `minizip-ng/mz.h`, `minizip-ng` or `minizip` | ZIP package extraction falls back to Qt |
| Ghostscript | Runtime executable path only | Maximum compression is unavailable |

SQLite is vendored as the public-domain amalgamation under `third_party/sqlite`
and is compiled into the build, so no system SQLite is needed. The downloaded
archives are kept under `third_party/downloads`.

## Configure and build

Presets are defined in `CMakePresets.json`:

| Configure preset | Use |
|---|---|
| `windows-release` | Windows x64 release, tests off |
| `windows-debug` | Windows x64 debug, tests off |
| `windows-tests` | Windows x64 debug with tests on |
| `linux-release`, `linux-debug` | Linux with GCC |
| `macos-release`, `macos-debug` | macOS with Apple Clang |

Typical Windows build:

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
```

Debug build:

```powershell
cmake --preset windows-debug
cmake --build --preset windows-debug
```

Build outputs go to `build/<preset>/`. The GUI executable is `Averunie`, the CLI
is `averunie-cli`, and the worker is `AverunieWorker`.

### Build options

Defined in the top-level `CMakeLists.txt`:

- `AVERUNIE_BUILD_TESTS` (default on)
- `AVERUNIE_BUILD_CLI` (default on)
- `AVERUNIE_BUILD_WORKER` (default on)

The Windows presets turn tests off except `windows-tests`.

## Current state of the CMake tree

The top-level `CMakeLists.txt` adds `core`, `document`, `formats`, `services`,
`processing`, `storage`, `ui`, `app`, and, conditionally, `cli`, `workers`, and
`tests`. In this checkout, `CMakeLists.txt` files exist only for `app`, `cli`,
`core`, `document`, `formats`, `services`, `storage`, and `ui`. Until the
remaining module CMake files land, a full configure stops at the first missing
subdirectory. The presets above are the intended workflow and describe how the
project is meant to build once the tree is complete.

`ui/CMakeLists.txt` links `averunie_processing`, `averunie_pdf`, and
`averunie_batch`; those targets must be provided by their module CMake files.

## Running tests

The project uses GoogleTest. Test sources are in `tests/unit`:
`AccessibilityEngineTest`, `BatchQueueTest`, `ExportTest`, `OcrPreprocessorTest`,
`OfficeAdapterTest`, `PdfToolsTest`, and `WorkerProtocolTest`.

```powershell
cmake --preset windows-tests
cmake --build --preset windows-tests
ctest --preset windows-tests
```

Test presets also exist for `linux-debug` and `macos-debug`. `ctest` runs only
targets registered by CMake; there is no `tests/CMakeLists.txt` in this checkout
yet, so the test sources must be wired into the build before `ctest` can run
them.

## Platform notes

### Windows (primary)

- Use MSVC 2022, x64, and the v143 toolset.
- Do not mix MinGW-built libraries with MSVC-built ones.
- Qt must be the official MSVC 2022 build.
- The compiler options include `/W4`, `/permissive-`, `/utf-8`, `/EHsc`, and
  `/MP`.
- Release builds use `/O2 /Gy /Gw`.

### Linux

- Use GCC with the distribution Qt 6 packages or a Qt installed under
  `.deps/Qt/<version>/gcc_64`.
- Configure with `cmake --preset linux-debug` (tests on) or `linux-release`.
- The warning set is `-Wall -Wextra -Wpedantic -Wshadow -Wconversion`.
- No Linux-specific packaging scripts are present yet.

### macOS

- Use the Xcode toolchain (Apple Clang) and a matching Qt macOS build under
  `.deps/Qt/<version>/macos`.
- Configure with `cmake --preset macos-debug` or `macos-release`.
- The application target is built as a macOS bundle (`MACOSX_BUNDLE`).

## Troubleshooting

- **Qt not found:** set `Qt6_DIR` to the `lib/cmake/Qt6` directory, or install Qt
  under `.deps/Qt/<version>/<platform>`.
- **Qt PDF missing:** the build continues with a warning, but the PDF viewer is
  disabled and the PDF adapter reports that PDF support is unavailable.
- **qpdf or Tesseract missing:** the build continues, and the corresponding
  features report themselves as unavailable at runtime.
- **SQLite amalgamation missing:** configure fails with an explicit error; the
  vendored amalgamation must exist under `third_party/sqlite`.
