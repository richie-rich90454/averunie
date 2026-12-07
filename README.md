# Averunie

Averunie is a native desktop application for reading, inspecting, remediating,
and transforming documents without sending them anywhere. It is written in
C++23 with Qt 6 Widgets, builds with CMake and Ninja, and targets Windows first;
Linux and macOS builds are described by the same build system.

The first release is feature-complete. This README describes what the source
tree does today, not the full product vision. The design specification lives in
[PLAN.md](PLAN.md).

## Local-first and offline

Averunie is designed to run entirely on the local computer:

- Documents are opened from the filesystem and are never uploaded.
- There is no account, subscription, cloud service, or remote model inference.
- There is no telemetry, no remote crash reporting, and no mandatory update
  check. Crash diagnostics are written only to a local directory.
- No network module is part of the build.
- Portable mode (`--portable`) keeps application data beside the executable;
  otherwise standard per-user application locations are used, and `--data-dir`
  overrides both.
- Original documents are never modified in place. Operations write to a
  separate output and refuse to overwrite their input.

## Capabilities

Everything in the "Built in" column works in a normal build. The "Requires"
column names the optional engine or library that must be present.

| Area | Built in | Requires |
|---|---|---|
| Document formats | Structure and text extraction for PDF, images, and text-based formats; structural extraction for Office Open XML, OpenDocument, and EPUB | Qt PDF for PDF reading and rendering; Qt Svg for SVG images; a ZIP backend for Office/EPUB (the vendored Minizip-ng provides one) |
| Document tabs | Several documents open at once in a tab bar; inactive tabs keep only their path and reading position and reload on demand; the open set is restored on the next launch | Nothing |
| PDF workspace | Multi-page viewer, thumbnail strip, in-document page-label display, in-document search, zoom, page navigation, continuous / single-page / two-page spread layouts, and printing with page ranges | Qt PDF; Qt PrintSupport for printing and page-range input |
| PDF inspection | Inspector tabs for details and text, outline, structure report, forms, signatures, annotations, attachments, and bookmarks; page labels are read asynchronously and shown beside the page number | qpdf for structure, forms, signatures, annotations, attachments, and page labels |
| PDF annotation authoring | Highlight, underline, strikeout, text note, and free text from a text selection or a drawn rectangle, written as real PDF annotations (dictionary plus appearance stream) to a copy; signed documents are refused unless invalidation is explicitly allowed | qpdf; Qt PDF to validate the output |
| PDF redaction | True content removal from page content streams, images, vector paths, annotations, form widgets, outline entries, and optionally metadata, with independent re-analysis and sentinel verification before success is reported. The engine is a library covered by tests; it is not yet exposed in the GUI or CLI | qpdf; Qt PDF for the extra text check |
| PDF tools | Merge, split, extract, reorder, rotate, delete, duplicate, insert blank, reverse, crop, and compression with a preview of the resulting page sequence | qpdf; Ghostscript for image-optimizing presets |
| Accessibility | Eight document-model rules with a filterable findings workspace, WCAG 2.2 contrast analysis, and reviewable remediation proposals applied to an in-memory copy | Nothing (contrast and remediation are built in) |
| PDF structure report | Ten tagged-structure checks with bounded tree reading, shown in the Document workspace's Structure inspector tab | qpdf |
| OCR | Page preview, preprocessing, recognition on a worker thread, per-word correction with review flags, text export, and single-page searchable PDF export | Tesseract and language data |
| Office / EPUB | DOCX, XLSX, PPTX, ODT, ODS, ODP, and EPUB structural extraction (headings, paragraphs, tables, images as references, metadata) | ZIP backend |
| Reader | Reflowable reading view with typography controls, four themes, focus mode, search (literal, whole word, regular expression), table of contents, bookmarks and reader notes, text-to-speech, and printing | Windows SAPI for speech; other platforms report speech unavailable; Qt PrintSupport for printing |
| Full-text search | SQLite FTS5 index of opened documents, a global search dock, and per-document search in the PDF viewer and reader | Nothing |
| Collections | Create, rename, delete, and browse saved collections of documents | Nothing |
| Batch | Queue of the eight catalog operations with concurrency, pause/resume/cancel, retry, recovery journal, and Markdown/JSON reports | qpdf, OCR, Qt PDF, or Ghostscript depending on the chosen operation |
| Export | Plain text, Markdown, accessible HTML, CSV, JSON, accessibility report, PDF, EPUB, and DOCX from the canonical model | Nothing |
| CLI | `inspect`, `text`, `export`, `accessibility check`, `pdf compress/split/extract/merge/rotate`, `ocr`, and `batch` | qpdf, OCR, or Ghostscript for the matching subcommands |
| Processing worker | `AverunieWorker` with a framed JSON protocol and the operations `echo`, `capabilities`, `text-export`, `accessibility-check`, and `pdf-compress` | Nothing |
| Crash diagnostics | Local text report plus a Windows minidump, with document paths and password-like values redacted, ten artifact sets retained, and nothing ever sent off the machine | Nothing (minidump is Windows-only) |

Capabilities that depend on optional native libraries are reported as
unavailable at runtime rather than pretended to work. The interface does not
offer a control for a feature it cannot perform.

### Deliberately deferred

These are not implemented and are not claimed anywhere in the application:

- Signature trust verification (signatures are inspected structurally; the
  certificate chain and cryptographic validity are not checked).
- ONNX model packs (the ONNX OCR provider exists but reports itself
  unavailable without a model pack).
- Office layout rendering without LibreOffice (structural extraction only; the
  optional LibreOffice render adapter is a library that is not wired into the
  registry or UI).
- XFA form processing, PDF encryption editing, and PDF metadata editing in the UI
  (the metadata editor is a library).
- PDF/UA conformance certification. Automated checks are advisory only.
- Redaction in the GUI or CLI (the verified redaction engine is a library).
- Cross-platform verification (Windows is the only platform developed and tested
  directly; Linux and macOS builds are described but not verified here).

## Supported document formats

Format detection combines the file extension with magic-byte sniffing.

| Format | Opens | What is extracted |
|---|---|---|
| PDF | Yes, with Qt PDF | Metadata, text, page rendering, outline |
| PNG, JPEG, TIFF, BMP | Yes | Page images (multi-page TIFF becomes multiple pages) |
| TXT, LOG, Markdown, HTML, CSV, TSV, XML, JSON, YAML | Yes | Text and structure; CSV/TSV keep table cells |
| DOCX, XLSX, PPTX, ODT, ODS, ODP, EPUB | Yes, with a ZIP backend | Structure, text, image references, metadata |
| SVG | Yes, with Qt Svg | Image page |
| RTF | Detected only | No adapter is available |

The full matrix, including per-format limits, is in
[docs/formats/support-matrix.md](docs/formats/support-matrix.md).

## Build prerequisites

- Windows 10 or 11, x64 (primary platform)
- MSVC 2022 (v143 toolset)
- CMake 3.28 or newer
- Ninja
- Qt 6: 6.5 is the minimum the build accepts; Qt 6.12.1 LTS is the targeted
  baseline
- Optional native dependencies: qpdf, Tesseract and Leptonica, ONNX Runtime
- Optional at runtime: Ghostscript (maximum PDF compression), LibreOffice
  (office layout rendering, not wired in)

SQLite, zlib, and Minizip-ng are vendored under `third_party/`, so no system
copies are needed.

## Build

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
```

Qt is discovered from `Qt6_DIR`, from the `QT_ROOT` environment variable, or from
a project-local `.deps/Qt/<version>/msvc2022_64` tree; `.deps/prefix` and the
`.deps/vcpkg/installed` trees are also added to the search path. Full
instructions, presets, and platform notes are in
[docs/development/building.md](docs/development/building.md).

Build outputs go to `build/<preset>/`: `Averunie`, `averunie-cli`, and
`AverunieWorker`.

## Command-line usage

The GUI is `Averunie`:

```text
Averunie [--portable] [--data-dir <directory>] [document]
```

The headless CLI is `averunie-cli`:

```text
averunie-cli inspect <file> [--json]
averunie-cli text <file> [--output path] [--json]
averunie-cli export <file> --format txt|md|html|csv|json|pdf|epub|docx --output path [--json]
averunie-cli accessibility check <file> [--json]
averunie-cli pdf compress <input> <output> --preset lossless|balanced|small|maximum [--json]
averunie-cli pdf split <input> <output-folder> [--pages-per-file N] [--json]
averunie-cli pdf extract <input> <output> --pages 1-3,7 [--json]
averunie-cli pdf merge <input...> <output> [--json]
averunie-cli pdf rotate <input> <output> --pages 1-3 [--degrees 90] [--json]
averunie-cli ocr <input> <output> --language eng [--json]
averunie-cli batch --config batch.json [--json]
```

Exit codes: `0` success, `1` usage error, `2` processing failure, `3`
unsupported or engine unavailable, `130` interrupted.

## Testing

The project uses GoogleTest and defines CTest presets:

```powershell
cmake --preset windows-tests
cmake --build --preset windows-tests
ctest --preset windows-tests
```

The test tree covers the unit suites in `tests/unit`, a malformed-document
regression suite in `tests/regression`, Qt GUI smoke tests in `tests/gui` (when
Qt Test is available), integration tests in `tests/integration`, optional fuzzing
in `tests/fuzz`, and optional benchmarks in `tests/performance`. See
[docs/development/building.md](docs/development/building.md).

## Project layout

```text
app/          Entry point and application bootstrap
ui/           Qt Widgets shell, workspaces, components, theme
services/     DocumentService and ProcessingWorkerService
formats/      Format adapters (PDF, text, images, Office, EPUB)
document/     Format detection
processing/   Accessibility, contrast, remediation, OCR, export
pdf/          Page operations, compression, inspection, redaction, annotation writing, printing, validation, viewer helpers
batch/        Queue, scheduler, recovery, reporting, operation catalog
reader/       Reader search and speech
workers/      Worker protocol, process management, request execution
storage/      SQLite database and filesystem locations
core/         Domain model, settings, bookmarks, collections, search, sessions, crash handling
cli/          Headless command-line interface
tests/        Unit, regression, integration, GUI, fuzz, and performance tests
```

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
