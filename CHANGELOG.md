# Changelog

All notable changes to Averunie are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/). No release has been tagged; the
version in `CMakeLists.txt` is `0.1.0`.

## Unreleased

### Added

- CMake build (C++23, Ninja) with Windows, Linux, and macOS presets, plus a
  Windows AddressSanitizer preset.
- Layered static-library targets for `core`, `document`, `formats`,
  `processing`, `pdf`, `batch`, `reader`, `services`, `storage`, and `ui`, with
  the CLI, worker libraries, and the three executables.
- Qt 6 Widgets shell with a navigation rail, menus, toolbar, status bar,
  Offline and Portable indicators, light, dark, and high-contrast themes, and
  embedded Noto Sans interface fonts.
- Home workspace with open actions, recent documents, collection management,
  and batch and PDF tools entry points.
- SQLite-backed storage through the native C API (WAL, foreign keys, schema
  migration, integrity check, backup) for recent documents, settings, jobs,
  bookmarks, reading positions, collections, and the full-text search index.
- Portable and per-user data layouts resolved by `AppPaths`.
- Canonical document model with pages, blocks, text spans, tables, images,
  links, lists, metadata, outline, form fields, annotations, provenance, and
  confidence.
- Format detection by extension and magic bytes.
- Registered adapters for PDF (Qt PDF), text-based formats, images (including
  SVG when Qt Svg is available), DOCX, XLSX, PPTX, OpenDocument, and EPUB, with
  shared ZIP and hardened XML readers.
- Document workspace with a PDF viewer (continuous, single-page, and two-page
  spread layouts, thumbnails, search, zoom, page navigation, printing) and
  inspector tabs for details, text, outline, structure, forms, signatures,
  annotations, attachments, and bookmarks.
- Multi-document tab bar with per-document reading positions and session
  restore of the open documents on the next launch.
- PDF annotation authoring (highlight, underline, strikeout, text note, free
  text) from a text selection or drawn rectangle, written as real PDF
  annotations to a new output with a signed-document guard.
- Verified true-redaction engine: content, images, covered vector paint,
  annotations, form widgets, outline entries, and optional metadata are removed
  from a region and the output is re-analyzed before success is reported
  (library, covered by tests, not yet in the UI or CLI).
- Print pipeline for PDF pages and text with page ranges, bounded page cache,
  and cancellation, used by both the document workspace and the reader.
- Page labels read from the PDF are shown beside the page number, and the
  tagged-PDF structure report is shown in the Document workspace's Structure
  tab.
- PDF forms inspection with simple text and checkbox value writing, structural
  signature inspection, and annotation inspection and attachment extraction.
- Reflowable reader with typography controls, four themes, bounded literal,
  whole-word, and regular-expression search, bookmarks and notes, saved reading
  position, and text-to-speech through Windows SAPI.
- Accessibility engine with eight document-model rules, WCAG 2.2 contrast
  analysis, image contrast estimation, and a findings workspace with filtering
  and page navigation.
- Remediation engine with reviewable before/after proposals, in-memory preview,
  selective application, and an undo log.
- Tagged-PDF structure reader and report with ten structure checks, shown in
  the Document workspace's Structure inspector tab.
- OCR workspace with page preview, preprocessing, Tesseract recognition on a
  worker thread, per-word correction with review flags and a change log,
  language pack discovery, text export, and single-page searchable PDF export.
- Export of the canonical model to plain text, Markdown, accessible HTML, CSV,
  JSON, accessibility report, PDF, EPUB, and DOCX, with preservation and
  validation reporting.
- PDF page operations (merge, split, extract, reorder, rotate, delete,
  duplicate, insert blank, reverse, crop), compression through qpdf or
  Ghostscript, a preview of the resulting page sequence, and output validation.
- Batch subsystem with queue, thread-pool scheduler, eight-operation catalog,
  processor, recovery journal, and Markdown/JSON reports, driven from the Batch
  workspace and saveable as JSON.
- Worker executable with a versioned framed JSON protocol, process management,
  and handlers for `echo`, `capabilities`, `text-export`,
  `accessibility-check`, and `pdf-compress`.
- Command-line interface with `inspect`, `text`, `export`,
  `accessibility check`, `pdf compress|split|extract|merge|rotate`, `ocr`, and
  `batch`, JSON output, and defined exit codes.
- Full-text search service over opened documents with a global search dock.
- Local crash diagnostics: a redacted text report and a Windows minidump,
  retained up to ten sets, never sent off the machine.
- Windows manifest, version resource, and application icon, plus packaging
  scripts for Windows, Linux, and macOS.
- Test tree with GoogleTest unit suites, malformed-document regression tests,
  engine integration tests, Qt Test GUI smoke tests, optional fuzzing, and
  optional benchmarks.

### Changed

- Office, OpenDocument, and EPUB adapters are part of the default format
  registry instead of being source-only.
- The Batch workspace is driven by the operation catalog and installs the
  scheduler processor when a run starts.
- Text recognition can export a searchable PDF in addition to plain text, and
  multi-page searchable PDFs are produced by the batch operation.
- Printing goes through the print pipeline, honors page ranges for PDF input,
  and is cancellable; the reader can print too.
- The reader adds focus mode, a table of contents, a reading ruler, and
  full-screen mode.
- Accessibility inspection now includes contrast analysis and in-memory
  remediation, not findings alone.

### Known limitations

- Signature trust verification, ONNX model packs, Office layout rendering
  without LibreOffice, XFA form processing, PDF encryption editing, and PDF
  metadata editing in the UI are not implemented.
- The verified redaction engine is not exposed in the GUI or CLI yet.
- Automated accessibility checks are advisory. They do not certify PDF/UA,
  WCAG, or Section 508 conformance.
- The tagged-PDF structure report is shown in the Document workspace, not the
  Accessibility workspace.
- The CLI `ocr` command writes text output only; searchable PDF output is not
  available from the CLI.
- The ONNX OCR provider reports itself unavailable until a model pack is
  installed.
- Ghostscript and LibreOffice are never bundled; they are optional external
  programs.
- Windows is the only platform developed and tested directly.
