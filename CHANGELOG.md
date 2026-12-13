# Changelog

All notable changes to Averunie are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/). The first release is `1.0.0`.

## [1.0.0] - 2026-12-13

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
- Registered adapters for PDF (Qt PDF), text-based formats (including RTF),
  images (including SVG when Qt Svg is available), DOCX, XLSX, PPTX,
  OpenDocument, and EPUB, with shared ZIP and hardened XML readers.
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
  from a region and the output is re-analyzed before success is reported.
  Exposed in PDF tools > Security and covered by tests; the CLI has no
  redaction command.
- AES-256 (R6) PDF encryption and decryption in PDF tools > Security, with user
  and owner passwords and user-password permissions, verified by reopening the
  output. PDF metadata inspection, editing, XMP update, and removal in PDF
  tools > Metadata.
- Print pipeline for PDF pages and text with page ranges, bounded page cache,
  and cancellation, used by both the document workspace and the reader.
- Page labels read from the PDF are shown beside the page number, and the
  tagged-PDF structure report is shown in the Document workspace's Structure
  tab.
- PDF forms inspection with simple text and checkbox value writing, signature
  inspection with detached-CMS verification and certificate-trust reporting,
  and annotation inspection and attachment extraction.
- Reflowable reader with typography controls, four themes, bounded literal,
  whole-word, and regular-expression search, bookmarks and notes, saved reading
  position, and text-to-speech through Windows SAPI.
- Accessibility engine with nine document-model rules (including reading order
  when the Structure tab supplies hints), WCAG 2.2 contrast analysis, image
  contrast estimation, and a findings workspace with filtering and page
  navigation.
- Remediation engine with reviewable before/after proposals, in-memory preview,
  selective application, and an undo log.
- Tagged-PDF structure reader and report with ten structure checks, shown in
  the Document workspace's Structure inspector tab.
- OCR workspace with page preview, preprocessing, Tesseract recognition on a
  worker thread, per-word correction with review flags and a change log,
  language pack discovery, text export, and searchable PDF export. Multi-page
  searchable PDFs are also produced by the CLI (`ocr --searchable-pdf`), the
  Batch searchable-PDF operation, and the worker `ocr-searchable-pdf` handler.
- Secondary ONNX Runtime OCR provider (Release builds) that loads a versioned
  recognition-only model pack; the shipped package includes an Apache-2.0
  PP-OCRv5 pack under `models/onnx/default`.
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
  `accessibility-check`, `pdf-compress`, `ocr-text`, and `ocr-searchable-pdf`.
- Windows Job Object isolation for the worker process, bounding memory (2 GiB
  by default), process count, and lifetime, with `ResourceLimit` reported when
  the job's peak memory reaches the configured cap.
- `ShortcutCatalog` as the single source of the documented keyboard shortcuts,
  used by the main window for navigation, zoom, fit, search, OCR, batch, cancel,
  and settings actions.
- LibreOffice conversion action in the Document workspace for Office input,
  using a LibreOffice executable the user installs and configures in Settings.
  Structural extraction still works without it.
- Command-line interface with `inspect`, `text`, `export`,
  `accessibility check`, `pdf compress|split|extract|merge|rotate`, `ocr`, and
  `batch`, JSON output, and defined exit codes.
- Full-text search service over opened documents with a global search dock.
- Local crash diagnostics: a redacted text report and a Windows minidump,
  retained up to ten sets, never sent off the machine.
- Windows manifest, version resource, and application icon, plus packaging
  scripts for Windows, Linux, and macOS.
- Test tree with GoogleTest unit suites (GoogleTest is vendored under
  `third_party/googletest`), corpus and malformed-document regression tests,
  engine integration tests, OCR accuracy evaluation (CER, WER, box IoU), Qt Test
  GUI smoke tests, optional fuzzing, and optional benchmarks.
- Verified Windows portable package produced by the packaging script only after
  its smoke check passes (`dist/Averunie-x64-portable.zip`).

### Changed

- Office, OpenDocument, and EPUB adapters are part of the default format
  registry instead of being source-only.
- The Batch workspace is driven by the operation catalog and installs the
  scheduler processor when a run starts.
- Text recognition can export a searchable PDF in addition to plain text, and
  multi-page searchable PDFs are produced by the CLI, the batch operation, and
  the worker.
- Printing goes through the print pipeline, honors page ranges for PDF input,
  and is cancellable; the reader can print too. Printing to a file uses
  `QPdfWriter` and never touches the printer subsystem.
- The reader adds focus mode, a table of contents, a reading ruler, and
  full-screen mode.
- Accessibility inspection now includes contrast analysis and in-memory
  remediation, not findings alone.

### Known limitations

- Office layout rendering without LibreOffice, and fully static linking (Qt is
  available only as shared binaries here), are not implemented.
- Signature verification reports cryptographic validity and certificate trust
  separately, but revocation (CRL/OCSP), RFC 3161 timestamp validation, and
  trust-on-first-use are not performed.
- ONNX OCR is Release-only. Debug builds report the provider unavailable
  because the vcpkg static ONNX package asserts in Debug.
- TIFF requires a Qt TIFF image plugin, which the verified Windows Qt build
  lacks.
- The viewer's rotation works on a temporary copy; a permanent rotation is done
  in PDF tools, which writes a new file.
- XFA form processing is not implemented.
- Automated accessibility checks are advisory. They do not certify PDF/UA,
  WCAG, or Section 508 conformance.
- The tagged-PDF structure report is shown in the Document workspace, not the
  Accessibility workspace.
- Ghostscript and LibreOffice are never bundled; they are optional external
  programs that the user installs.
- Windows is the only platform developed directly on this machine. Linux and
  macOS build and pass their test suites in hosted CI, but their packaged
  artifacts have not been exercised here.

