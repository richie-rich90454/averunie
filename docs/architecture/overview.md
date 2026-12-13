# Architecture overview

Averunie is a native C++23 desktop application built on Qt 6 Widgets. It is
organized as a layered, modular tree: each directory owns one concern, and the
UI layer never implements document processing itself. The governing design
specification is [PLAN.md](../../PLAN.md).

## Layered architecture

From the top of the dependency graph to the bottom:

```text
app/          Entry point and application bootstrap
ui/           Qt Widgets presentation: shell, workspaces, components, theme
services/     Application-level coordination (DocumentService, worker service)
formats/      Format adapters that produce the canonical document model
document/     Format detection
processing/   Accessibility, contrast, remediation, OCR, export engines
pdf/          PDF operations, compression, inspection, metadata, encryption, redaction, annotation writing, printing, validation, viewer helpers
batch/        Batch queue, scheduler, recovery, reporting, operation catalog
reader/       Reader search and speech
workers/      Out-of-process worker: protocol, process, execution
storage/      SQLite database and filesystem locations
core/         Domain model, settings, bookmarks, collections, search, sessions, crash handling
cli/          Headless command-line interface
tests/        Unit, regression, integration, GUI, evaluation, fuzz, and performance tests
```

Dependencies point downward. `ui` depends on `services`, `reader`,
`processing`, `pdf`, and `batch`; `services` depends on `formats`, `storage`,
and the worker libraries; `formats` depends on `document` and `core`; `core`
depends on `storage`. Engines are widget-free and independently testable.

The top-level `CMakeLists.txt` adds the modules in this order: `core`,
`document`, `formats`, `services`, `processing`, `pdf`, `batch`, `reader`,
`storage`, `ui`, `app`, then `cli`, `workers`, and `tests` when their options are
enabled.

## CMake targets

| Target | Type | Source tree | Links |
|---|---|---|---|
| `averunie_sqlite` | static library | `third_party/sqlite` | SQLite amalgamation with FTS5 and JSON1 |
| `averunie_build_options` | interface | `cmake/CompilerOptions.cmake` | Shared warnings and definitions |
| `averunie_storage` | static library | `storage/` | `averunie_sqlite`, Qt Core |
| `averunie_core` | static library | `core/` | `averunie_storage`, Qt Core |
| `averunie_document` | static library | `document/` | Qt Core |
| `averunie_formats` | static library | `formats/` | `averunie_core`, `averunie_document`, Qt Core/Gui, optionally Qt Pdf, Qt Svg, qpdf, Minizip |
| `averunie_processing` | static library | `processing/` | `averunie_core`, Qt Core/Gui, optionally Tesseract, ONNX Runtime, Qt Pdf |
| `averunie_pdf` | static library | `pdf/` | `averunie_core`, Qt Core/Gui, optionally qpdf, Qt Pdf |
| `averunie_batch` | static library | `batch/` | `averunie_processing`, `averunie_formats`, `averunie_pdf`, Qt Core/Gui |
| `averunie_reader` | static library | `reader/` | `averunie_core`, Qt Core, Windows SAPI |
| `averunie_services` | static library | `services/` | `averunie_core`, `averunie_formats`, worker process/protocol, Qt Core |
| `averunie_ui` | static library | `ui/` | `averunie_services`, `averunie_reader`, `averunie_processing`, `averunie_pdf`, `averunie_batch`, Qt Widgets, optionally Qt Pdf/PdfWidgets and PrintSupport |
| `averunie` | executable | `app/` | `averunie_ui`, Qt Widgets (GUI executable `Averunie`) |
| `averunie_cli` | executable | `cli/` | `averunie_formats`, `averunie_processing`, `averunie_pdf`, `averunie_batch` (output name `averunie-cli`) |
| `averunie_worker_protocol` | static library | `workers/protocol` | `averunie_core`, Qt Core |
| `averunie_worker_execution` | static library | `workers/execution` | protocol, `averunie_processing`, `averunie_formats`, `averunie_pdf` |
| `averunie_worker_process` | static library | `workers/process` | protocol, Qt Core |
| `AverunieWorker` | executable | `workers/main.cpp` | execution, process, protocol |

Dependency-facing interface targets are created only when the dependency is
found: `averunie_qpdf`, `averunie_tesseract`, `averunie_leptonica`,
`averunie_onnxruntime`, and `averunie_minizip`. The vendored trees also define
`zlibstatic`/`ZLIB::ZLIB`, `MINIZIP::minizip`, and the GoogleTest targets used by
the test tree.

## Application bootstrap

- `app/main/main.cpp` creates the `QApplication`, sets the organization and
  application names, parses `--portable`, `--data-dir`, and an optional document
  path, and delegates to `averunie::Application`.
- `app/bootstrap/Application.{h,cpp}` initializes paths and logging, installs
  and later removes the local `CrashHandler`, opens the database (renaming a
  corrupt one aside instead of refusing to start), creates `SettingsService`,
  `BookmarkService`, `FormatRegistry`, `DocumentService`, `ThemeManager`, and
  `MainWindow`, and shuts them down in reverse order.
- `app/bootstrap/ApplicationOptions.h` carries the portable flag, the explicit
  data directory, and the document to open on startup.

## Presentation layer (`ui/`)

`ui/shell/MainWindow.{h,cpp}` is the shell. It owns:

- A `QListWidget` navigation rail and a `QStackedWidget` of pages.
- A `QTabBar` of open documents. Only the active tab keeps loaded pages; the
  others hold their path and reading position and reload on demand.
- Menus and a toolbar for open, print, close, theme, search, and log-folder
  actions, with shortcuts centralized in `ShortcutCatalog`.
- The search dock (`SearchResultsPanel`) backed by `SearchService`.
- Document lifecycle: opening files and folders, drag and drop, password
  prompts, dispatching the loaded `Document` to the workspace, reader,
  accessibility, and OCR pages, indexing the document for search in a
  background thread, and persisting window geometry.
- Session persistence through `SessionService`: the ordered open documents,
  the active document, and each reading position are saved on shutdown and
  restored on the next launch; missing files are dropped.

The workspaces are:

| Class | File | Responsibility |
|---|---|---|
| `HomePage` | `ui/home/HomePage.cpp` | Open actions, recent documents, collection management, batch and PDF tools shortcuts |
| `DocumentWorkspace` | `ui/workspace/DocumentWorkspace.cpp` | PDF viewer with thumbnails, search, zoom, page navigation, layouts, page labels, print pipeline, annotation authoring, and LibreOffice conversion for Office input; text and image preview; inspector tabs for details, text, outline, structure, forms, signatures, annotations, attachments, and bookmarks |
| `ReaderPage` | `ui/reader/ReaderPage.cpp` | Reflowable reading view with typography, themes, focus mode, search, table of contents, bookmarks/notes, speech, and printing |
| `AccessibilityPage` | `ui/accessibility/AccessibilityPage.cpp` | Runs the accessibility and contrast engines, shows filterable findings, launches remediation |
| `OcrPage` | `ui/ocr/OcrPage.cpp` | Page image preview, editable recognized text, engine/language/mode/preprocessing controls, worker-thread execution, text and searchable-PDF export |
| `PdfToolsPage` | `ui/pdf/PdfToolsPage.cpp` | Page operations, compression, metadata editing, and security (AES-256 encryption/decryption and true redaction) tabs with previews, worker thread, and report view |
| `BatchPage` | `ui/batch/BatchPage.cpp` | Queue table, catalog operation selector, concurrency control, start/pause/cancel/retry/remove, report and queue save/load |
| `SettingsPage` | `ui/settings/SettingsPage.cpp` | Preferences for theme, reader, OCR, compression, batch concurrency, cache budget, external tools, and diagnostics |

`ui/theme/ThemeManager` owns the Noto Sans interface font, the light, dark, and
high-contrast palettes, and the stylesheet. Stylesheets and fonts are embedded
through `qt_add_resources` in `ui/CMakeLists.txt`.

`DocumentWorkspace` embeds the inspector components `BookmarkPanel`,
`OutlinePanel`, `FormsPanel`, `SignaturesPanel`, `AnnotationsPanel`,
`AttachmentsPanel`, and the `PdfSpreadView` two-page layout. `PagePreviewDialog`
shows the resulting page sequence before a PDF operation runs.

## Application services (`services/`)

- `DocumentService` coordinates opening documents. It delegates loading to the
  `FormatRegistry`, stores the current `Document`, records the file in the
  recent-documents table, and emits `documentOpened`, `documentClosed`, and
  `recentDocumentsChanged`. It is widget-free so the GUI, CLI, and worker share
  the same loading behavior.
- `ProcessingWorkerService` owns the `AverunieWorker` child process, forwards
  protocol responses as Qt signals, and shuts the process down on destruction so
  no worker is orphaned.

`core/services` also holds `SessionService` (open-document session as one atomic
JSON setting), `BookmarkService`, `CollectionService`, `SearchService`,
`SettingsService`, and `SettingsBackup`. `core/crash/CrashHandler` installs the
platform crash hooks and writes a redacted local text report plus a Windows
minidump, retaining at most ten artifact sets and never sending anything off the
machine.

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

`core/errors/Result.h` defines `Result<T>` and `Status` as `std::expected` with a
structured `Error` and an `ErrorCode` (`General`, `PasswordRequired`,
`UnsupportedFormat`, `FileNotFound`, `PermissionDenied`, `InvalidDocument`,
`ResourceLimit`, `ExternalToolUnavailable`).

## Format adapters (`formats/`)

`DocumentAdapter` is the interface every format implements: `id()`,
`displayName()`, `supports(DocumentFormat)`, `capabilities()`, and
`load(path, LoadOptions)`. `AdapterCapabilities` advertises structure, text,
images, write-back, accessibility inspection, and rendering, with free-form
notes. Adapters never modify their input.

`FormatRegistry` owns the adapters and dispatches by detected format.
`createDefaultFormatRegistry()` registers `PdfAdapter`, `TextAdapter`,
`ImageAdapter`, `DocxAdapter`, `XlsxAdapter`, `PptxAdapter`, `OdfAdapter`, and
`EpubAdapter`. `ImageAdapter` also accepts SVG when Qt Svg is part of the build.

Office and EPUB parsing share `OfficePackage`, a ZIP-backed part reader with
relationship resolution, and `SecureXmlReader`, which enforces size, depth, and
entity limits. `ZipArchive` uses Minizip-ng when available and otherwise falls
back to Qt's private `QZipReader` only when its header is installed; it enforces
entry-count and expansion limits and rejects unsafe entry paths.
`OfficeRenderAdapter` and `LibreOfficeConverter` are not registered adapters;
the Document workspace exposes a LibreOffice conversion action for Office input
when the user has configured an executable. RTF is handled by `TextAdapter`,
which extracts plain paragraphs and does not reproduce RTF formatting.

`document/detection/FormatDetector` maps extension and magic bytes to a
`DocumentFormat` enum and provides the file dialog filter.

## Processing engines (`processing/`)

- `processing/accessibility/AccessibilityEngine` evaluates nine deterministic
  rules over the canonical model: `document/title`, `document/language`,
  `headings/sequence`, `headings/empty`, `images/alt-text`, `tables/headers`,
  `links/labels`, `pages/text`, and `reading-order/sequence` when structure-tree
  hints are supplied.
- `processing/accessibility/ContrastAnalyzer` implements WCAG 2.2 relative
  luminance, compositing, contrast ratio, large-text thresholds, image color
  estimation, and the `contrast.text` document rule.
- `processing/accessibility/RemediationEngine` builds reviewable proposals,
  previews them on a copy, applies selected ones, and returns an undo log.
- `processing/ocr/OcrEngine` owns interchangeable `OcrProvider` backends.
  Tesseract is compiled in when found. The ONNX provider is compiled in when
  the runtime is found; in the Release configuration it loads the model pack
  under `models/onnx/default`, and without a pack it reports itself
  unavailable. `ImagePreprocessor` performs grayscale conversion, global and
  adaptive thresholding, median denoise, contrast stretching, skew estimation,
  deskewing, orientation detection, background cleanup, and resolution
  normalization. `OcrCorrection` keeps the original recognition, word edits,
  review flags, and a change log. `LanguagePacks` discovers and imports offline
  Tesseract traineddata files. `SearchablePdfWriter` writes a page image with an
  invisible text layer.
- `processing/export/DocumentExporter` writes plain text, Markdown, accessible
  HTML, CSV, JSON, accessibility report, PDF, EPUB, or DOCX and returns an
  `ExportResult` that records what was preserved, what was unsupported, and the
  validation outcome.

See [docs/accessibility/rules.md](../accessibility/rules.md) for the rule
details.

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
- `pdf/viewer/PageCache` is a thread-safe, byte-bounded LRU cache, and
  `PageRenderRequest` derives stable cache keys. The document workspace uses it
  for its thumbnail cache (32 MiB), and the print pipeline uses it for rendered
  pages. Main page rendering is left to `QPdfView`'s own lazy rendering.
- `pdf/metadata/` reads and writes the PDF information dictionary and XMP through
  qpdf. `pdf/navigation/DocumentOutline` reads the outline through Qt PDF.
- `pdf/forms/PdfFormInspector` inspects AcroForms and writes simple text and
  checkbox values. `pdf/security/SignatureInspector`,
  `pdf/annotations/PdfAnnotationInspector`,
  `pdf/attachments/PdfAttachmentInspector`, and
  `pdf/attachments/PageLabels` inspect what a PDF contains. The document
  workspace reads page labels in the background and shows them beside the page
  number.
- `pdf/security/SignatureVerifier` parses `/Sig` dictionaries and `/ByteRange`,
  verifies the detached CMS/PKCS#7 signature over exactly the signed bytes, and
  checks the signer certificate against the operating system trust store. It
  reports cryptographic validity and certificate trust separately and does not
  perform revocation checks or timestamp validation. The Signatures tab runs it
  off the GUI thread.
- `pdf/annotations/PdfAnnotationWriter` authors real annotations (highlight,
  underline, strikeout, text note, free text, square, circle, ink) with
  dictionary entries and appearance streams. The workspace exposes the markup
  and note tools; signed documents are refused unless invalidation is allowed.
- `pdf/redaction/PdfRedactor` removes text, images, fully covered vector paint,
  annotations, form widgets, outline entries, and optionally metadata from a
  region, then reopens and re-analyzes the output and fails (deleting the
  output) if anything removed is still present. The PDF tools workspace exposes
  it in the Security tab; it is covered by tests. The CLI has no redaction
  command.
- `pdf/security/PdfEncryption` writes AES-256 (R6) encryption with user and owner
  passwords and user-password permissions, and can write an unencrypted copy
  when the supplied password permits it. It reopens the output to verify the
  password, permissions, page count, and text. The Security tab exposes it.
- `pdf/metadata/PdfMetadataEditor` reads and writes the information dictionary
  and XMP through qpdf, and removes them with an explicit caveat that removal is
  not sanitization. The Metadata tab exposes inspection, editing, and removal.
- `pdf/printing/PrintPipeline` renders PDF pages one at a time through a bounded
  cache, or lays out text with `QTextDocument`, honoring page ranges and
  supporting cancellation. Printing to a device uses the caller's `QPrinter`;
  printing to a file uses `QPdfWriter` and never touches the printer subsystem.
  Both the document workspace and the reader print through it.
- `pdf/accessibility/PdfStructureTree` reads a bounded tagged-PDF structure tree
  through qpdf, and `PdfStructureReport` evaluates it against ten structure
  checks. The Document workspace's Structure tab shows the report.

Without qpdf, structural operations fail with `ExternalToolUnavailable` instead
of pretending to succeed.

## Batch subsystem (`batch/`)

- `BatchQueue` is an ordered queue of `BatchItem` values with duplicate
  detection, status and progress updates, retry, and JSON save/load.
- `BatchScheduler` runs items on a `QThreadPool` with a configurable concurrency
  limit, pause/resume/cancel, per-item cancellation through `std::stop_source`,
  and an optional retry policy. A processor callback does the actual work and
  reports partial outputs for cleanup.
- `BatchOperationCatalog` declares the eight operations available in the build:
  `extract-text`, `export-html`, `export-markdown`, `export-json`,
  `accessibility-report`, `compress-pdf`, `ocr-to-text`, and `searchable-pdf`.
  Availability is decided by asking the compiled-in engines.
- `BatchOperationProcessor` builds the scheduler processor for a catalog
  operation, writes to a temporary file, validates it, and renames it onto a
  collision-free output name.
- `BatchRecovery` writes an atomic journal and, on restart, removes the declared
  partial outputs of interrupted items and returns them for retry.
- `BatchReport` summarizes results as Markdown or JSON.

The GUI `BatchPage` installs the catalog processor when a run starts, so batch
jobs can be started from the window. The CLI `batch` command runs a JSON job
configuration with its own operation set (`text`, `export`, `accessibility`,
`compress`, `split`, `extract`, `rotate`, `ocr`).

## Reader (`reader/`)

`ReaderSearch` performs bounded literal, whole-word, and regular-expression
search over reader text. `SpeechService` wraps a platform `SpeechProvider`
(Windows SAPI; unavailable elsewhere), and `SpeechController` splits text into
sentence chunks and speaks them with pause, resume, next, and previous. No voice
is ever downloaded.

## Worker model (`workers/`)

Processing can run out of process so a crash or memory spike cannot take down
the GUI.

```text
Averunie GUI
   |  QProcess
AverunieWorker
   +-- text-export
   +-- accessibility-check
   +-- pdf-compress
   +-- ocr-text
   +-- ocr-searchable-pdf
```

- `workers/protocol/MessageProtocol.{h,cpp}` defines protocol version 1: an
  8-byte big-endian payload length followed by a UTF-8 JSON object, with a
  default 64 MiB frame limit. `Request` carries job id, operation, input and
  output paths, parameters, and protocol version. `Response` carries job id,
  status (`Ok`, `Progress`, `Error`), progress, result, and error details.
  `FrameReader` incrementally parses a byte stream. Large binary content is
  never embedded in JSON.
- `workers/process/WorkerProcess` owns one child process, launches it from an
  explicit program and argument list (never a shell), queues requests, enforces
  startup and job timeouts, and shuts the child down gracefully or forcefully.
- `workers/execution/WorkerServer` dispatches requests to registered handlers
  and writes responses; diagnostics go to a separate stream. It registers
  `text-export`, `accessibility-check`, `pdf-compress`, `ocr-text`, and
  `ocr-searchable-pdf` in addition to the handlers `AverunieWorker` registers
  itself (`echo`, `capabilities`).
- `workers/process/WorkerProcess` on Windows places the child in a Job Object
  with a memory cap (2 GiB by default), an active-process limit of one (so the
  worker cannot create children), and kill-on-job-close (so the worker dies
  with the GUI). It does not drop privileges, restrict network access, or
  sandbox the filesystem; that would need a restricted token, AppContainer, or
  a low-privilege account.

## Storage (`storage/`)

`storage/database/Database` wraps the native SQLite C API. The public-domain
amalgamation is vendored under `third_party/sqlite`. The connection uses WAL
mode, foreign keys, and `synchronous=NORMAL`, with a schema version tracked in
`PRAGMA user_version`. Tables cover recent documents, settings, jobs,
bookmarks, collections, collection membership, and reading positions. The
database stores small structured records only; original documents stay on the
filesystem and are referenced by path. It supports backup and integrity
checking, and `Application` renames a corrupt database aside rather than failing
to start.

`storage/filesystem/AppPaths` resolves the application, data, cache, log, model,
temporary, database, and license directories. Portable mode places them beside
the executable; an explicit data directory always wins.

## Threading

- The GUI runs on the Qt main thread.
- OCR runs on a worker thread owned by `OcrPage`, and searchable-PDF export on
  another.
- PDF tools run on a `std::thread` owned by `PdfToolsPage` (page operations,
  compression, metadata, encryption, and redaction); previews render thumbnails
  on a worker thread.
- Batch items run on a `QThreadPool` managed by `BatchScheduler`.
- Printing runs on a worker thread with a `std::stop_token`, checked between
  pages.
- Page-label reading runs on a `std::jthread` with a bounded wait and generation
  counter so a stale result is discarded.
- Search indexing runs on a background `std::jthread` in `MainWindow`.
- Heavy processing can run in the separate `AverunieWorker` process.
- Cancellation is cooperative: `std::atomic<bool>` in PDF operations and
  compression, `std::stop_token` in batch scheduling, and worker signals in OCR.
  qpdf's final write cannot be interrupted; a running Ghostscript process is
  terminated.

## Memory strategy

The architecture is designed for bounded memory rather than loading whole
documents:

- Pages are rendered lazily by `QPdfView`; thumbnails are rendered one at a time
  through a zero-delay timer rather than all at once.
- `Document` is a value type, and image blocks keep a source reference instead
  of raw bytes, so the model does not duplicate page images.
- OCR normalizes oversized images to a maximum dimension before recognition,
  and `SearchablePdfWriter` enforces page, pixel, and byte budgets.
- `PageCache` provides a byte-bounded LRU cache. The viewer uses it for
  thumbnails (32 MiB) and the print pipeline for rendered pages (64 MiB by
  default). The `performance/cacheBudgetMb` preference is stored but is not yet
  applied to either cache.
