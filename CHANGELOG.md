# Changelog

All notable changes to Averunie are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/). No release has been tagged; the
version in `CMakeLists.txt` is `0.1.0`.

## Unreleased

### Added

- CMake build with presets for Windows, Linux, and macOS, C++23, and Ninja.
- Qt 6 Widgets application shell with a navigation rail, menu bar, toolbar,
  status bar, light and dark themes, and Noto Sans interface fonts.
- Home page with open actions, recent documents, and collections list.
- SQLite-backed application storage using the native C API (vendored
  amalgamation) with WAL mode, foreign keys, schema migration, integrity check,
  backup, recent documents, settings, jobs, bookmarks, reading positions, and
  collections.
- Portable and per-user data layouts resolved by `AppPaths`.
- Canonical document model with pages, blocks, text spans, tables, images,
  links, lists, metadata, outline, form fields, annotations, provenance, and
  confidence.
- Format detection by extension and magic bytes.
- Format adapters for PDF (through Qt PDF), text-based formats, and images, plus
  source adapters for Office Open XML, OpenDocument, and EPUB that are not yet
  part of the default registry.
- Document workspace with a PDF viewer (thumbnails, search, zoom, page
  navigation, and printing), and text and image previews for other formats.
- Reflowable reader with adjustable font, size, line height, margin, and four
  reading themes.
- Accessibility engine with the rules `document/title`, `document/language`,
  `headings/sequence`, `headings/empty`, `images/alt-text`, `tables/headers`,
  `links/labels`, and `pages/text`, shown in a filterable findings workspace.
- OCR workspace with page preview, editable text, engine and language selection,
  preprocessing toggles, a worker thread, and text export. Tesseract is the only
  working provider; the ONNX provider is unavailable without a model pack.
- PDF page operations (merge, split, extract, reorder, rotate, delete, duplicate,
  insert blank, reverse, crop) and compression with honest size reporting, backed
  by qpdf and, optionally, a user-installed Ghostscript.
- PDF output validation for existence, openability, page count, and page sizes.
- Batch queue with duplicate detection, JSON persistence, ordering, retry, and a
  thread-pool scheduler with pause, resume, cancel, and per-item cancellation.
- Batch recovery journal.
- Worker executable with a versioned framed JSON protocol, process management,
  and a request dispatcher.
- Document export to plain text, Markdown, accessible HTML, CSV, JSON, and
  accessibility reports.
- Command-line interface with `inspect` and `text` commands.
- GoogleTest unit test sources for accessibility, batch queue, export, OCR
  preprocessing, Office adapters, PDF tools, and the worker protocol.

### Known limitations

- Office, OpenDocument, and EPUB adapters are not wired into the default build or
  registry yet.
- The GUI does not install a batch processor, so batch processing cannot be
  started from the window.
- The worker registers only `echo` and `capabilities`.
- The CLI does not expose PDF, OCR, accessibility, or batch commands.
- OCR exports text only; searchable PDF output is not implemented.
- Accessibility findings do not include remediation actions.
- PDF metadata editing, encryption, forms, annotation authoring, and redaction
  are not implemented.
