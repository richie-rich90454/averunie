# Averunie

[![Windows](https://github.com/richie-rich90454/averunie/actions/workflows/windows.yml/badge.svg)](https://github.com/richie-rich90454/averunie/actions/workflows/windows.yml)
[![Linux](https://github.com/richie-rich90454/averunie/actions/workflows/linux.yml/badge.svg)](https://github.com/richie-rich90454/averunie/actions/workflows/linux.yml)
[![macOS](https://github.com/richie-rich90454/averunie/actions/workflows/macos.yml/badge.svg)](https://github.com/richie-rich90454/averunie/actions/workflows/macos.yml)
[![Latest release](https://img.shields.io/github/v/release/richie-rich90454/averunie)](https://github.com/richie-rich90454/averunie/releases)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-blue.svg)](LICENSE)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C.svg)](#)
[![Qt 6 Widgets](https://img.shields.io/badge/Qt-6.12%20Widgets-41CD52.svg)](#)
[![Platforms](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-lightgrey.svg)](#)
[![Offline](https://img.shields.io/badge/network-none-success.svg)](#local-first-and-offline)

**A local-first document accessibility and transformation environment.**

Averunie brings the scattered document toolbox into one native desktop app: read
almost any document, inspect and repair accessibility, OCR scanned pages into
searchable PDFs, compress and split PDFs, redact and encrypt them, extract Office
and EPUB structure, and process whole folders in a batch - with no account, no
uploads, and no internet connection.

![The Averunie document workspace](docs/images/averunie-workspace.png)

## Why Averunie

- **Private by construction** - documents never leave the computer; there is no
  network code, telemetry, or update check in the application.
- **Accessibility is a first-class feature** - structure checks, WCAG contrast
  analysis, and reviewable remediation, not an afterthought.
- **Honest processing** - every operation reports what it preserved, changed, or
  lost, validates its output, and never overwrites the original.
- **One engine, three surfaces** - the same code powers the GUI, the CLI, and an
  isolated worker process.
- **Small and fast** - lazy PDF rendering, bounded caches, and an idle private
  memory footprint within the 80 MB target (measured; see
  `docs/development/performance.md`).

This README describes what the source tree does today, not the full product
vision. The design specification lives in [PLAN.md](PLAN.md).

## Local-first and offline

Averunie is designed to run entirely on the local computer:

- Documents are opened from the filesystem and are never uploaded.
- There is no account, subscription, cloud service, or remote model inference.
- There is no telemetry, no remote crash reporting, and no mandatory update
  check. Crash diagnostics are written only to a local directory.
- No network code is part of the application.
- Portable mode (`--portable`) keeps application data beside the executable;
  otherwise standard per-user application locations are used, and `--data-dir`
  overrides both.
- Original documents are never modified in place. Operations write to a
  separate output and refuse to overwrite their input.

## Capabilities

The "Built in" column describes what the application does when its dependencies
are present. The "Requires" column names the optional engine, library, or
external tool.

| Area | Built in | Requires |
|---|---|---|
| Document formats | Structure and text extraction for PDF, images, text-based formats (including RTF), and structural extraction for Office Open XML, OpenDocument, and EPUB | Qt PDF for PDF reading and rendering; Qt Svg for SVG images; a ZIP backend for Office/EPUB (the vendored Minizip-ng provides one) |
| Document tabs | Several documents open at once in a tab bar; inactive tabs keep only their path and reading position and reload on demand; the open set is restored on the next launch | Nothing |
| PDF workspace | Multi-page viewer, thumbnail strip, in-document page-label display, in-document search, zoom, page navigation, continuous / single-page / two-page spread layouts, and printing with page ranges | Qt PDF; Qt PrintSupport for printing and page-range input |
| PDF inspection | Inspector tabs for details and text, outline, structure report, forms, signatures, annotations, attachments, and bookmarks; page labels are read asynchronously and shown beside the page number; the Signatures tab can cryptographically verify a signature and reports certificate trust separately | qpdf for structure, forms, signatures, annotations, attachments, and page labels; OpenSSL for signature verification |
| PDF annotation authoring | Highlight, underline, strikeout, text note, and free text from a text selection or a drawn rectangle, written as real PDF annotations (dictionary plus appearance stream) to a copy; signed documents are refused unless invalidation is explicitly allowed | qpdf; Qt PDF to validate the output |
| PDF redaction | True content removal from page content streams, images, vector paths, annotations, form widgets, outline entries, and optionally metadata, with independent re-analysis and sentinel verification before success is reported. Available in PDF tools > Security; the CLI has no redaction command | qpdf; Qt PDF for the extra text check |
| PDF tools | Merge, split, extract, reorder, rotate, delete, duplicate, insert blank, reverse, crop, and compression with a preview of the resulting page sequence | qpdf; Ghostscript for image-optimizing presets |
| PDF metadata | Inspect the information dictionary and XMP, edit individual fields, rewrite XMP, or remove metadata into a new PDF, with a warning that removal alone does not sanitize a document | qpdf |
| PDF encryption | AES-256 (R6) encryption with user and owner passwords and user-password permissions; decryption into an unencrypted copy only when the supplied password permits it; the output is reopened to verify password, permissions, page count, and text | qpdf |
| Accessibility | Nine document-model rules (including reading order when the Structure tab supplies hints) with a filterable findings workspace, WCAG 2.2 contrast analysis, and reviewable remediation proposals applied to an in-memory copy | Nothing (contrast and remediation are built in) |
| PDF structure report | Ten tagged-structure checks with bounded tree reading, shown in the Document workspace's Structure inspector tab | qpdf |
| OCR | Page preview, preprocessing, recognition on a worker thread, per-word correction with review flags, text export, and searchable PDF export (single page in the workspace; multi-page through the CLI `--searchable-pdf` flag, the Batch searchable-PDF operation, and the worker `ocr-searchable-pdf` operation) | Tesseract and language data; ONNX Runtime and a model pack for the secondary engine (Release builds) |
| Office / EPUB | DOCX, XLSX, PPTX, ODT, ODS, ODP, and EPUB structural extraction (headings, paragraphs, tables, images as references, metadata); the Document workspace can convert an Office document to PDF | ZIP backend; a user-installed LibreOffice for layout-accurate conversion |
| Reader | Reflowable reading view with typography controls, four themes, focus mode, search (literal, whole word, regular expression), table of contents, bookmarks and reader notes, text-to-speech, and printing | Windows SAPI for speech; other platforms report speech unavailable; Qt PrintSupport for printing |
| Full-text search | SQLite FTS5 index of opened documents, a global search dock, and per-document search in the PDF viewer and reader | Nothing |
| Collections | Create, rename, delete, and browse saved collections of documents | Nothing |
| Batch | Queue of the eight catalog operations with concurrency, pause/resume/cancel, retry, recovery journal, and Markdown/JSON reports | qpdf, OCR, Qt PDF, or Ghostscript depending on the chosen operation |
| Export | Plain text, Markdown, accessible HTML, CSV, JSON, accessibility report, PDF, EPUB, and DOCX from the canonical model | Nothing |
| CLI | `inspect`, `text`, `export`, `accessibility check`, `pdf compress/split/extract/merge/rotate`, `ocr` (text or `--searchable-pdf`), and `batch` | qpdf, OCR, or Ghostscript for the matching subcommands |
| Processing worker | `AverunieWorker` with a framed JSON protocol and the operations `echo`, `capabilities`, `text-export`, `accessibility-check`, `pdf-compress`, `ocr-text`, and `ocr-searchable-pdf`; on Windows the child runs in a Job Object that bounds memory, process count, and lifetime | Nothing (Job Object isolation is Windows-only) |
| Crash diagnostics | Local text report plus a Windows minidump, with document paths and password-like values redacted, ten artifact sets retained, and nothing ever sent off the machine | Nothing (minidump is Windows-only) |

Capabilities that depend on optional native libraries are reported as
unavailable at runtime rather than pretended to work. The interface does not
offer a control for a feature it cannot perform.

### Known limits

These are the real boundaries of the current build. They are stated in the
interface or the documentation, never hidden:

- Signature verification checks the detached CMS signature and the signer
  certificate against the operating system trust store. Revocation
  (CRL/OCSP), RFC 3161 timestamp validation, and trust-on-first-use are not
  performed.
- ONNX OCR is only linked in Release builds: the Windows Release preset enables
  it and ships an Apache-2.0 PP-OCRv5 pack under `models/onnx/default`. The
  vcpkg static ONNX package asserts in Debug, so Debug reports the provider as
  unavailable.
- Office layout rendering needs a LibreOffice the user installs and configures.
  Without it, Office and OpenDocument files are extracted structurally only.
- The viewer's rotation rotates a temporary copy for viewing; a permanent
  rotation is done in PDF tools, which writes a new file. Annotation authoring
  is disabled while the view is rotated.
- TIFF opens only when the Qt build includes a TIFF image plugin (the verified
  Windows Qt build does not).
- Worker isolation is a Windows Job Object that bounds memory, process count,
  and lifetime. It does not drop privileges or restrict the filesystem, and
  other platforms have no job isolation.
- Fully static linking is not available: Qt is deployed as shared binaries
  here, which is also what the GPL/LGPL terms prefer.
- XFA form processing and PDF/UA conformance certification are not
  implemented. Automated accessibility checks are advisory only.
- Windows is the only platform developed directly on this machine. Linux and
  macOS build and pass their test suites in hosted CI, but their packaged
  artifacts have not been exercised here.

## Supported document formats

Format detection combines the file extension with magic-byte sniffing.

| Format | Opens | What is extracted |
|---|---|---|
| PDF | Yes, with Qt PDF | Metadata, text, page rendering, outline |
| PNG, JPEG, TIFF, BMP | Yes (TIFF needs a Qt TIFF image plugin) | Page images (multi-page TIFF becomes multiple pages) |
| TXT, LOG, Markdown, HTML, CSV, TSV, XML, JSON, YAML | Yes | Text and structure; CSV/TSV keep table cells |
| DOCX, XLSX, PPTX, ODT, ODS, ODP, EPUB | Yes, with a ZIP backend | Structure, text, image references, metadata |
| SVG | Yes, with Qt Svg | Image page |
| RTF | Yes | Plain paragraphs extracted from the RTF text; formatting is not reproduced |

The full matrix, including per-format limits, is in
[docs/formats/support-matrix.md](docs/formats/support-matrix.md).

## Build prerequisites

- Windows 10 or 11, x64 (primary platform)
- MSVC (Visual Studio 2022 or newer; the verified build uses MSVC 14.50 from
  Visual Studio 18)
- CMake 3.28 or newer
- Ninja
- Qt 6: 6.12 or newer (the build configures with `find_package(Qt6 6.12
  REQUIRED)`); Qt 6.12.1 LTS is the targeted baseline
- Optional native dependencies: qpdf, Tesseract and Leptonica, ONNX Runtime
- Optional at runtime: Ghostscript (maximum PDF compression), LibreOffice
  (Office layout conversion)

Linux and macOS use the same presets with GCC and Apple Clang; their setup is
documented in [docs/development/building.md](docs/development/building.md).

SQLite, zlib, and Minizip-ng are vendored under `third_party/`, so no system
copies are needed. GoogleTest is vendored under `third_party/googletest` for the
test build. In the verified Windows build, qpdf and Tesseract are found under
`.deps/vcpkg/installed/x64-windows-static-md` and are enabled. ONNX Runtime is
also installed there, enabled in the `windows-release` preset, and paired with
the bundled model pack; Debug builds do not link it because of a vcpkg
schema-registry assertion.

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

The Windows portable distribution is assembled with
`pwsh tools/package/package-windows.ps1`. The script stages
`dist/Averunie-x64-portable`, runs a smoke check, and only then writes
`dist/Averunie-x64-portable.zip`. Re-run it for the current sources rather than
trusting an older archive.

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
averunie-cli ocr <input> <output> --language eng [--searchable-pdf] [--json]
averunie-cli batch --config batch.json [--json]
```

Exit codes: `0` success, `1` usage error, `2` processing failure, `3`
unsupported or engine unavailable, `130` interrupted.

## Testing

The project uses GoogleTest (vendored under `third_party/googletest`) and
defines CTest presets:

```powershell
cmake --preset windows-tests
cmake --build --preset windows-tests
ctest --preset windows-tests
```

The test tree covers the unit suites in `tests/unit`, a corpus and
malformed-document regression suite in `tests/regression` (fixtures in
`tests/corpus`), Qt GUI smoke tests in `tests/gui` (when Qt Test is available),
integration tests in `tests/integration`, OCR accuracy evaluation in
`tests/evaluation` (CER, WER, and box IoU on rendered samples), optional fuzzing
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
pdf/          Page operations, compression, inspection, metadata, encryption, redaction, annotation writing, printing, validation, viewer helpers
batch/        Queue, scheduler, recovery, reporting, operation catalog
reader/       Reader search and speech
workers/      Worker protocol, process management, request execution
storage/      SQLite database and filesystem locations
core/         Domain model, settings, bookmarks, collections, search, sessions, crash handling
cli/          Headless command-line interface
tests/        Unit, regression, integration, GUI, evaluation, fuzz, and performance tests
```

## Contributing and security

Contributions are welcome. Start with [CONTRIBUTING.md](CONTRIBUTING.md),
[the code map](docs/development/contributing-deep.md), and the
[coding standards](docs/development/coding-standards.md). Keep the application
offline, add tests for new behavior, and do not add a dependency without a
license review.

Report security problems privately as described in [SECURITY.md](SECURITY.md),
not in a public issue.

## License

Averunie is licensed under the GNU General Public License, version 3 or later
(GPL-3.0-or-later). See [LICENSE](LICENSE). Third-party components keep their own
licenses; the dependency policy is summarized in
[docs/development/building.md](docs/development/building.md).

## Documentation

- [Documentation index](docs/README.md)
- [Architecture overview](docs/architecture/overview.md)
- [Architecture decisions](docs/architecture/decisions.md)
- [Building and testing](docs/development/building.md)
- [Coding standards](docs/development/coding-standards.md)
- [Contributing in depth](docs/development/contributing-deep.md)
- [Format support matrix](docs/formats/support-matrix.md)
- [Accessibility rules](docs/accessibility/rules.md)
- [User guide](docs/user-guide/README.md)
- [Installation](docs/user-guide/installation.md)
- [Workspaces](docs/user-guide/workspaces.md)
- [FAQ](docs/user-guide/faq.md)
- [Release checklist](docs/development/release-checklist.md)
- [Changelog](CHANGELOG.md)
