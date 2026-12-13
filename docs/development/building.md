# Building Averunie

Averunie builds with CMake and Ninja. Each platform uses one native toolchain:
MSVC on Windows, GCC on Linux, and Apple Clang on macOS. Windows is the
primary platform and the only one the project is currently developed and tested
on directly.

## Prerequisites

| Requirement | Version | Notes |
|---|---|---|
| CMake | 3.28 or newer | Required by `CMakePresets.json` |
| Ninja | Any recent version | The preset generator |
| C++ compiler | MSVC (Visual Studio 2022 or newer), GCC, or Apple Clang | C++23 support is required |
| Qt 6 | 6.12 minimum | 6.12.1 LTS is the targeted baseline |
| Git | Any | Optional; only for obtaining the source |

Qt modules used: Core, Gui, Widgets (required), and Pdf, PdfWidgets, PrintSupport,
Svg, Test (optional, detected at configure time).

On Windows, run the commands from an **x64 Native Tools Command Prompt for VS
2022** (or after calling `vcvars64.bat`) so that `cl` and `ninja` are on `PATH`.
`tools/build/vs-environment.ps1` and `tools/build/build-windows.ps1` wrap the same
steps for PowerShell users.

## Dependency locations

The build never downloads dependencies during a normal configure step and never
assumes developer-specific absolute paths. It searches, in order:

- Qt: `Qt6_DIR`, then the `QT_ROOT` environment variable, then a project-local
  tree matching one of
  - `.deps/Qt/<version>/msvc2022_64/lib/cmake/Qt6` (Windows)
  - `.deps/Qt/<version>/gcc_64/lib/cmake/Qt6` (Linux)
  - `.deps/Qt/<version>/macos/lib/cmake/Qt6` (macOS)
- Additional prefixes, appended to `CMAKE_PREFIX_PATH` when they exist:
  - `.deps/prefix`
  - `.deps/vcpkg/installed/x64-windows-static-md`
  - `.deps/vcpkg/installed/x64-windows`

`tools/deps/ensure-vcpkg-dependencies.ps1` installs optional native packages
into `.deps/vcpkg` (retrying around flaky mirror downloads); nothing is
installed globally.

So the recommended layout is:

```text
averunie/
  .deps/
    Qt/
      6.12.1/
        msvc2022_64/
    vcpkg/
      installed/
        x64-windows-static-md/
    prefix/
  third_party/
    sqlite/
    zlib/
    minizip-ng/
```

Optional native dependencies are discovered from those prefixes or from the
system with `find_package`, `find_path`, and `find_library`:

| Dependency | Found by | Effect when missing |
|---|---|---|
| qpdf | `qpdf` CMake package, or `qpdf/QPDF.hh` and the `qpdf` library | PDF page operations, structural compression, and PDF inspection are disabled |
| Tesseract + Leptonica | `Tesseract`/`Leptonica` CMake packages, or `tesseract/baseapi.h`, `tesseract`, `leptonica` | OCR is disabled |
| ONNX Runtime | `onnxruntime_cxx_api.h`, `onnxruntime` | Neural OCR provider is not compiled in; Tesseract remains available |
| Ghostscript | Runtime executable path only | Maximum compression is unavailable |

The verified Windows build finds qpdf and Tesseract (with Leptonica) under
`.deps/vcpkg/installed/x64-windows-static-md`, so PDF structural tools and OCR
are enabled. ONNX Runtime is installed there too. The `windows-release` preset
sets `AVERUNIE_ENABLE_ONNX=ON` and the tree includes a model pack at
`models/onnx/default`, so the neural OCR provider is available in Release.
Debug builds do not link the vcpkg static ONNX package because of a
schema-registry assertion; the provider then reports itself unavailable.

Vendored dependencies are built from source in this tree, so no system copies
are needed:

- SQLite: the public-domain amalgamation under `third_party/sqlite`, built as
  `averunie_sqlite` with FTS5 and JSON1 enabled.
- zlib: `third_party/zlib`, built statically and pinned for Minizip-ng.
- Minizip-ng: `third_party/minizip-ng`, built against the vendored zlib. It
  provides the ZIP backend for Office, OpenDocument, and EPUB packages.
- GoogleTest: `third_party/googletest`, built only for the test tree. The tests
  fall back to `FetchContent` only if the vendored tree is absent.
  Downloaded archives, when a dependency has to be fetched, are kept under
  `third_party/downloads`.

## Configure and build

Presets are defined in `CMakePresets.json`:

| Configure preset | Use |
|---|---|
| `windows-release` | Windows x64 release, tests off |
| `windows-debug` | Windows x64 debug, tests off |
| `windows-tests` | Windows x64 debug with tests on |
| `windows-sanitized` | Windows x64 AddressSanitizer build with tests on |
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

Defined in the top-level `CMakeLists.txt` and the test tree:

- `AVERUNIE_BUILD_TESTS` (default on)
- `AVERUNIE_BUILD_CLI` (default on)
- `AVERUNIE_BUILD_WORKER` (default on)
- `AVERUNIE_BUILD_BENCHMARKS` (default off)
- `AVERUNIE_BUILD_FUZZERS` (default off, declared in `tests/fuzz`)

The Windows presets turn tests off except `windows-tests` and
`windows-sanitized`.

## Targets

The top-level `CMakeLists.txt` adds the modules in this order: `core`,
`document`, `formats`, `services`, `processing`, `pdf`, `batch`, `reader`,
`storage`, `ui`, `app`, then `cli`, `workers`, and `tests` when their options are
enabled. Every module has its own `CMakeLists.txt` in this checkout.

| Target | Type | Source tree |
|---|---|---|
| `averunie_sqlite` | static library | `third_party/sqlite` |
| `averunie_build_options` | interface | `cmake/CompilerOptions.cmake` |
| `averunie_storage` | static library | `storage/` |
| `averunie_core` | static library | `core/` |
| `averunie_document` | static library | `document/` |
| `averunie_formats` | static library | `formats/` |
| `averunie_processing` | static library | `processing/` |
| `averunie_pdf` | static library | `pdf/` |
| `averunie_batch` | static library | `batch/` |
| `averunie_reader` | static library | `reader/` |
| `averunie_services` | static library | `services/` |
| `averunie_ui` | static library | `ui/` |
| `averunie` | executable (`Averunie`) | `app/` |
| `averunie_cli` | executable (`averunie-cli`) | `cli/` |
| `averunie_worker_protocol` | static library | `workers/protocol` |
| `averunie_worker_execution` | static library | `workers/execution` |
| `averunie_worker_process` | static library | `workers/process` |
| `AverunieWorker` | executable | `workers/main.cpp` |

Optional dependency interface targets (`averunie_qpdf`, `averunie_tesseract`,
`averunie_leptonica`, `averunie_onnxruntime`, `averunie_minizip`) exist only
when the corresponding dependency is found. The vendored trees also provide
`zlibstatic`/`ZLIB::ZLIB`, `MINIZIP::minizip`, and the GoogleTest targets.

## Running tests

The project uses GoogleTest. `tests/CMakeLists.txt` registers the unit suites,
the regression suite, and, when their dependencies are present, the GUI tests,
fuzz targets, and benchmarks.

```powershell
cmake --preset windows-tests
cmake --build --preset windows-tests
ctest --preset windows-tests
```

Test presets also exist for `linux-debug` and `macos-debug`.

- `tests/unit`: GoogleTest suites for accessibility, contrast, remediation,
  export, OCR preprocessing and correction, Office adapters, PDF tools,
  metadata, forms and signatures, encryption, annotations and annotation
  writing, attachments, page cache, structure checks, redaction, PDF
  remediation writing, printing, batch queue and operations, collections,
  bookmarks, sessions, database, settings and settings backup, search, reader
  search, speech, language packs, LibreOffice conversion, searchable PDF
  writing, crash handling, worker protocol, and worker process limits.
- `tests/regression`: corpus documents opened through the registry (committed
  fixtures in `tests/corpus` plus Office/EPUB/PNG fixtures generated at runtime),
  and malformed-document cases.
- `tests/integration`: PDF engine and form-filling integration tests.
- `tests/gui`: Qt Test smoke tests for the main window, themes, high contrast,
  the spread view, the accessibility page, and the security tools (encryption,
  permissions, and confirmed redaction) (built only when Qt Test is found).
- `tests/evaluation`: OCR accuracy evaluation. It measures character error rate
  (CER), word error rate (WER), and bounding-box IoU on rendered reference text
  at several sizes and DPI values, and skips itself when no OCR engine or
  language data is available. See `tests/evaluation/README.md`.
- `tests/fuzz`: optional corpus-driven fuzzing. With Clang it builds libFuzzer
  targets; with MSVC it builds a deterministic corpus driver.
- `tests/performance`: optional benchmarks, enabled with
  `AVERUNIE_BUILD_BENCHMARKS` (see `performance.md`).

## Platform notes

### Windows (primary)

- Use MSVC x64. The verified build uses MSVC 14.50 from Visual Studio 18.
- Do not mix MinGW-built libraries with MSVC-built ones.
- Qt must be the official MSVC 2022 build.
- The compiler options include `/W4`, `/permissive-`, `/utf-8`, `/EHsc`, and
  `/MP`.
- Release builds use `/O2 /Gy /Gw`.
- The manifest, version resource, and icon live in `app/resources/`.

### Linux

- Use GCC with the distribution Qt 6 packages or a Qt installed under
  `.deps/Qt/<version>/gcc_64`.
- Configure with `cmake --preset linux-debug` (tests on) or `linux-release`.
- The warning set is `-Wall -Wextra -Wpedantic -Wshadow -Wconversion`.
- Packaging is `tools/package/package-linux.sh` (see `releasing.md`).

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
