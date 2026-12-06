# Averunie

Averunie is a native desktop application for reading, inspecting, repairing, and
transforming documents without sending them anywhere. It is written in C++23 with
Qt 6 Widgets, builds with CMake and Ninja, and targets Windows first, with Linux
and macOS builds described by the same build system.

The long-term goal is to bring document accessibility inspection, reading, OCR,
PDF processing, conversion, and batch work into one offline application. The
project is under active construction: this README describes what the source tree
does today, not the full product vision. The vision and design specification live
in [PLAN.md](PLAN.md).

## Local-first and offline

Averunie is designed to run entirely on the local computer:

- Documents are opened from the filesystem and are never uploaded.
- There is no account, subscription, cloud service, or remote model inference.
- There is no telemetry, crash reporting, or mandatory update check.
- No network module is part of the build.
- Portable mode (`--portable`) keeps application data beside the executable;
  otherwise standard per-user application locations are used, and `--data-dir`
  overrides both.
- Original documents are never modified in place. Operations write to a separate
  output and refuse to overwrite their input.

## Supported document formats

Format detection combines the file extension with magic-byte sniffing. What an
opened file can actually do depends on the adapter compiled into the build.

| Format | Opens today | What is extracted |
|---|---|---|
| PDF | Yes, when built with Qt PDF | Structure, metadata, text, page rendering |
| PNG, JPEG, TIFF, BMP | Yes | Page images (multi-page TIFF becomes multiple pages) |
| TXT, LOG, Markdown, HTML, CSV, TSV, XML, JSON, YAML | Yes | Text and structure; CSV/TSV keep table cells |
| DOCX, XLSX, PPTX, ODT, ODS, ODP, EPUB | Not in the default build | Adapter source exists but is not registered or compiled into the application |
| SVG, RTF | Detected only | No adapter is available yet |

The full matrix, including what is planned versus implemented, is in
[docs/formats/support-matrix.md](docs/formats/support-matrix.md).

## Feature status

| Area | Status |
|---|---|
| Qt Widgets shell, navigation rail, home page | Implemented |
| Recent documents | Implemented (stored in SQLite) |
| Collections | Storage and list exist; there is no UI to create collections yet |
| Document workspace | PDF viewer with thumbnails, search, zoom, page navigation, printing (needs Qt PDF, and printing needs Qt PrintSupport); plain text and image preview for other formats |
| Reflowable reader | Implemented: font, size, line height, margin, and four reading themes. No bookmarks, table of contents, or search in the reader yet |
| Accessibility inspection | 8 explicit rules implemented; findings only, no remediation |
| OCR workspace | Implemented for single pages, but only when Tesseract is available. The ONNX provider reports itself unavailable because no model pack is installed. Text can be exported as `.txt`; searchable PDF output is not implemented |
| PDF tools | Page operations and compression implemented, but only when qpdf is available. Maximum compression requires a user-installed Ghostscript. There is no operation preview |
| Batch workspace | Queue, scheduler, retry, and recovery libraries are implemented. The GUI does not install a processor, so batch jobs cannot be started from the window yet |
| Processing worker | Framed JSON protocol, process management, and a dispatcher exist. Only `echo` and `capabilities` operations are registered |
| CLI | `inspect` and `text` commands only |
| Tests | GoogleTest sources live under `tests/unit`; CMake test wiring is not present in this checkout |

Capabilities that depend on optional native libraries are reported as unavailable
at runtime rather than pretended to work. The application does not show a control
for a feature it cannot perform.

## Build prerequisites

- Windows 10 or 11, x64 (primary platform)
- MSVC 2022 (v143 toolset)
- CMake 3.28 or newer
- Ninja
- Qt 6: 6.5 is the minimum the build accepts; Qt 6.12.1 LTS is the targeted baseline
- Optional native dependencies: qpdf, Tesseract and Leptonica, ONNX Runtime,
  Minizip-ng
- Optional at runtime: Ghostscript, for maximum PDF compression

## Build

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
```

Qt is discovered from `Qt6_DIR`, from the `QT_ROOT` environment variable, or from a
project-local `.deps/Qt/<version>/msvc2022_64` tree; `.deps/prefix` is also added to
the search path. Full instructions, presets, and platform notes are in
[docs/development/building.md](docs/development/building.md).

## Command-line usage

The CLI is a separate executable, `averunie-cli`:

```text
averunie-cli inspect <document> [--json]
averunie-cli text <document> [output]
```

- `inspect` prints format, page count, metadata, and text statistics, either as
  human-readable text or as JSON.
- `text` prints the extracted plain text, or writes it to `output`.

Exit codes: `0` success, `1` usage error, `2` document error, `3` unsupported
format.

The desktop application accepts:

```text
Averunie [--portable] [--data-dir <directory>] [document]
```

## Testing

The project uses GoogleTest for unit tests and defines CTest presets:

```powershell
cmake --preset windows-tests
cmake --build --preset windows-tests
ctest --preset windows-tests
```

Test sources are in `tests/unit`. See [docs/development/building.md](docs/development/building.md)
for the current state of the test tree.

## License

Averunie is licensed under the GNU General Public License, version 3 or later
(GPL-3.0-or-later). See [LICENSE](LICENSE). Third-party components keep their own
licenses; the dependency policy is summarized in
[docs/development/building.md](docs/development/building.md).

## Documentation

- [Architecture overview](docs/architecture/overview.md)
- [Building and testing](docs/development/building.md)
- [Coding standards](docs/development/coding-standards.md)
- [Format support matrix](docs/formats/support-matrix.md)
- [Accessibility rules](docs/accessibility/rules.md)
- [User guide](docs/user-guide/README.md)
- [Workspaces](docs/user-guide/workspaces.md)
- [Changelog](CHANGELOG.md)
