# Architecture overview

Averunie is a native C++23 desktop application built on Qt 6 Widgets. It is
organized as a layered, modular tree: each directory owns one concern, and the
UI layer never implements document processing itself. The governing design
specification is [PLAN.md](../../PLAN.md).

## Layered architecture

From the top of the dependency graph to the bottom:

```text
app/          Entry point and application bootstrap
ui/           Qt Widgets presentation: shell, pages, workspace, theme
services/     Application-level coordination (DocumentService)
formats/      Format adapters that produce the canonical document model
document/     Format detection
processing/   OCR, accessibility, export engines
pdf/          PDF operations, compression, validation
batch/        Batch queue, scheduler, recovery, reporting
workers/      Out-of-process worker: protocol, process, execution
storage/      SQLite database and filesystem locations
core/         Domain model, settings service, errors, logging
```

The intended direction of dependencies is downward: `ui` depends on `services`,
`processing`, `pdf`, and `batch`; `services` depends on `formats` and `storage`;
`formats` depends on `document` and `core`; `core` depends on `storage`. Engines
are widget-free and independently testable.

The realized tree is smaller than the specification. Directories such as
`reader/`, `document/model/`, `document/geometry/`, and `document/normalization/`
described in PLAN.md do not exist yet; the document model currently lives in
`core/domain/`.

## Application bootstrap

- `app/main/main.cpp` creates the `QApplication`, sets the organization and
  application names, parses `--portable`, `--data-dir`, and an optional document
  path, and delegates to `averunie::Application`.
- `app/bootstrap/Application.{h,cpp}` initializes paths and logging, opens the
  database (renaming a corrupt one aside instead of refusing to start), creates
  `SettingsService`, `FormatRegistry`, `DocumentService`, `ThemeManager`, and
  `MainWindow`, and shuts them down in reverse order.
- `app/bootstrap/ApplicationOptions.h` carries the portable flag, the explicit
  data directory, and the document to open on startup.

## Presentation layer (`ui/`)

`ui/shell/MainWindow.{h,cpp}` is the shell. It owns:

- A `QListWidget` navigation rail and a `QStackedWidget` of pages.
- Menus and a toolbar for open, print, close, theme, and log-folder actions.
- Document lifecycle: opening files and folders, drag and drop, password prompts,
  dispatching the loaded `Document` to the workspace, reader, accessibility, and
  OCR pages, and persisting window geometry.

The pages are:

| Class | File | Responsibility |
|---|---|---|
| `HomePage` | `ui/home/HomePage.cpp` | Open actions, recent documents, collections list |
| `DocumentWorkspace` | `ui/workspace/DocumentWorkspace.cpp` | PDF viewer with thumbnails, search, zoom, page navigation, print; text and image preview; inspector tabs for details and text |
| `ReaderPage` | `ui/reader/ReaderPage.cpp` | Reflowable HTML reading view with typography and theme controls |
| `AccessibilityPage` | `ui/accessibility/AccessibilityPage.cpp` | Runs the accessibility engine and shows filterable findings with evidence, explanation, and remediation text |
| `OcrPage` | `ui/ocr/OcrPage.cpp` | Page image preview, editable recognized text, engine/language/mode/preprocessing controls, worker-thread execution, text export |
| `PdfToolsPage` | `ui/pdf/PdfToolsPage.cpp` | Page operations and compression tabs with a worker thread and a report view |
| `BatchPage` | `ui/batch/BatchPage.cpp` | Queue table, concurrency control, start/pause/cancel/retry/remove |
| `SettingsPage` | `ui/settings/SettingsPage.cpp` | Preferences for theme, reader, OCR, compression, batch concurrency, cache budget, and external tool paths |

`ui/theme/ThemeManager` owns the Noto Sans interface font, the light and dark
palettes, and the stylesheet. Stylesheets and fonts are embedded through
`resources/resources.qrc` and `ui/CMakeLists.txt`.

## Application services (`services/`)

`DocumentService` coordinates opening documents. It validates the path, delegates
loading to the `FormatRegistry`, stores the current `Document`, records the file
in the recent-documents table, and emits `documentOpened`, `documentClosed`, and
`recentDocumentsChanged`. It is deliberately widget-free so the GUI, CLI, and
worker can share the same loading behavior.

## Canonical document model (`core/domain/DocumentModel.h`)

`Document` is the format-independent representation produced by adapters and
consumed by engines. It is a value type, not a handle to the original file: the
original file remains the source of truth on disk.

```text
Document
  id, sourcePath, displayName, format, mimeType
  metadata       Metadata (title, author, subject, keywords, creator,
                 producer, language, created, modified, pageCount)
  pages          QVector<Page>
  outline        std::vector<OutlineItem>
  formFields     QVector<FormField>
  annotations    QVector<Annotation>
  provenance     Provenance
  producerAdapter
```

Each `Page` has an id, index, size in points, rotation, a list of `Block`
objects, extracted plain text, and a text confidence. Each `Block` has a type
(`Paragraph`, `Heading`, `List`, `Table`, `Image`, `Link`, `Footnote`, `Caption`,
`Formula`, `FormField`, `Annotation`, `Separator`), text, spans, type-specific
payloads (`TableData`, `ImageData`, `LinkData`, list items), bounds, reading
order, provenance, confidence, and a source reference.

Two fields make the model honest about its origins:

- `Provenance` distinguishes `Original`, `Extracted`, `Normalized`, `Ocr`,
  `Inferred`, `UserModified`, and `Exported`.
- `Confidence` stores a numeric value plus a level (`Certain`, `Probable`,
  `Uncertain`, `HumanReviewed`).

`Bounds` keeps normalized page coordinates (top-left origin, independent of page
size and rotation) next to source coordinates. `ImageData` stores a
`sourceReference` rather than raw bytes.

## Format adapters (`formats/`)

`DocumentAdapter` is the interface every format implements: `id()`,
`displayName()`, `supports(DocumentFormat)`, `capabilities()`, and
`load(path, LoadOptions)`. `AdapterCapabilities` advertises structure, text,
images, write-back, accessibility inspection, and rendering, with free-form
notes. Adapters never modify their input.

`FormatRegistry` owns the adapters and dispatches by detected format.
`createDefaultFormatRegistry()` currently registers `PdfAdapter`,
`TextAdapter`, and `ImageAdapter`. The Office and EPUB adapters exist as source
files under `formats/office/` and `formats/epub/` but are not registered or
compiled by `formats/CMakeLists.txt` in this checkout.

`document/detection/FormatDetector` maps extension and magic bytes to a
`DocumentFormat` enum and provides the file dialog filter.

## Processing engines (`processing/`)

- `processing/ocr/OcrEngine` owns interchangeable `OcrProvider` backends.
  Tesseract is compiled in when found; the ONNX provider is compiled in when the
  runtime is found but reports itself unavailable until a model pack is
  configured. `ImagePreprocessor` performs grayscale conversion, global and
  adaptive thresholding, median denoise, contrast stretching, skew estimation,
  deskewing, and resolution normalization with pure `QImage` operations.
- `processing/accessibility/AccessibilityEngine` evaluates eight deterministic
  rules over the canonical model. See
  [docs/accessibility/rules.md](../accessibility/rules.md).
- `processing/export/DocumentExporter` writes plain text, Markdown, accessible
  HTML, CSV, JSON, or an accessibility report and returns an `ExportResult` that
  records what was preserved, what was unsupported, and the validation outcome.

## PDF subsystem (`pdf/`)

- `pdf/operations/PdfOperations` performs merge, split, extract, reorder, rotate,
  delete, duplicate, insert blank, reverse, and crop through qpdf. Each operation
  writes a separate output and validates that it does not overwrite its input.
- `pdf/operations/PdfOperationTypes.h` defines the request structs, their
  validation, and `PageRange` parsing.
- `pdf/compression/PdfCompressor` compresses with qpdf or a user-installed
  Ghostscript. `CompressionSettings` chooses the backend: qpdf never downsamples
  images; image options require Ghostscript.
- `pdf/validation/PdfValidator` checks that output exists, opens (when Qt PDF is
  available), and has the expected page count and page sizes.

Without qpdf, these operations fail with `ExternalToolUnavailable` instead of
pretending to succeed.

## Batch subsystem (`batch/`)

- `BatchQueue` is an ordered queue of `BatchItem` values with duplicate
  detection, status and progress updates, retry, and JSON save/load.
- `BatchScheduler` runs items on a `QThreadPool` with a configurable concurrency
  limit, pause/resume/cancel, per-item cancellation through `std::stop_source`,
  and an optional retry policy. A processor callback does the actual work and
  reports partial outputs for cleanup.
- `BatchRecovery` writes an atomic journal and, on restart, removes the declared
  partial outputs of interrupted items and returns them for retry.
- `BatchReport` summarizes results.

The GUI owns a queue and scheduler, but `MainWindow` never calls
`setProcessor`, so the Start button stays disabled until a processor is
installed by future wiring.

## Worker model (`workers/`)

Processing is designed to run out of process so a crash or memory spike cannot
take down the GUI.

```text
Averunie GUI
   |  QProcess
AverunieWorker
   +-- PDF processing
   +-- OCR
   +-- Image processing
   +-- Office parsing
   +-- Batch operations
```

- `workers/protocol/MessageProtocol.{h,cpp}` defines protocol version 1: an
  8-byte big-endian payload length followed by a UTF-8 JSON object, with a
  default 64 MiB frame limit. `Request` carries job id, operation, input and
  output paths, parameters, and protocol version. `Response` carries job id,
  status (`Ok`, `Progress`, `Error`), progress, result, and error details.
  `FrameReader` incrementally parses a byte stream. Large binary content is never
  embedded in JSON.
- `workers/process/WorkerProcess` owns one child process, launches it from an
  explicit program and argument list (never a shell), queues requests, enforces
  startup and job timeouts, and shuts the child down gracefully or forcefully.
- `workers/execution/WorkerServer` dispatches requests to registered handlers and
  writes responses; diagnostics go to a separate stream.
- `workers/main.cpp` registers only `echo` and `capabilities`, which reports
  which optional features were compiled in.

## Storage (`storage/`)

`storage/database/Database` wraps the native SQLite C API. The public-domain
amalgamation is vendored under `third_party/sqlite`. The connection uses WAL
mode, foreign keys, and `synchronous=NORMAL`, with a schema version tracked in
`PRAGMA user_version` (currently version 1). Tables cover recent documents,
settings, jobs, bookmarks, collections, collection membership, and reading
positions. The database stores small structured records only; original documents
stay on the filesystem and are referenced by path. It supports backup and
integrity checking, and `Application` renames a corrupt database aside rather
than failing to start.

`storage/filesystem/AppPaths` resolves the application, data, cache, log, model,
temporary, database, and license directories. Portable mode places them beside
the executable; an explicit data directory always wins.

## Threading

- The GUI runs on the Qt main thread.
- OCR runs on a `QThread` (`OcrWorkerThread` inside `ui/ocr/OcrPage.cpp`).
- PDF tools run on a `std::thread` owned by `PdfToolsPage`.
- Batch items run on a `QThreadPool` managed by `BatchScheduler`.
- Heavy processing can run in the separate `AverunieWorker` process.
- Cancellation is cooperative: `std::atomic<bool>` in PDF operations and
  compression, `std::stop_token` in batch scheduling, and an atomic flag in OCR.
  qpdf's final write cannot be interrupted; a running Ghostscript process is
  terminated.

## Memory strategy

The architecture is designed for bounded memory rather than loading whole
documents:

- Pages are rendered lazily by `QPdfView`; thumbnails are rendered one at a time
  through a zero-delay timer rather than all at once.
- `Document` is a value type, and image blocks keep a source reference instead of
  raw bytes, so the model does not duplicate page images.
- OCR normalizes oversized images to a maximum dimension before recognition.
- The cache-budget setting exists in `SettingsService`
  (`performance/cacheBudgetMb`).

The LRU page, thumbnail, OCR, and structure caches described in PLAN.md are
design targets; the current code relies on Qt PDF's own page handling and
incremental thumbnail rendering rather than a separate Averunie cache layer.
