# Workspaces

Each workspace is a page in the main window, implemented by a class in `ui/`.
This page describes what each one actually does.

Several documents can be open at once in a tab bar. The documents that were
open when the application closed are restored on the next launch, with their
reading positions; files that no longer exist are skipped.

## Home (`HomePage`)

The starting point. It offers **Open document**, **Open folder**, **Batch
processing**, and **PDF tools**, lists recent documents, and manages saved
collections.

- Recent documents are stored in the database. The context menu opens an entry,
  removes it from the list, or clears the whole list.
- Collections can be created, renamed, and deleted, and documents can be added,
  opened, or removed through context menus. Selecting a collection filters the
  document list; **Back** returns to recent documents.
- Collections store document paths only, never document contents.

## Document (`DocumentWorkspace`)

The document canvas shows the opened document. Each open document has a tab; only
the active tab keeps its pages loaded.

**PDF** (with Qt PDF):

- Continuous, single-page, or two-page spread layout, selected from the layout
  box.
- Thumbnail strip rendered one page at a time in the background.
- Page spin box, previous/next page, zoom in/out, fit width, fit page. When qpdf
  is available, the PDF's own page labels are read in the background and shown
  beside the physical page number.
- In-document search with a match counter and next/previous match.
- Printing through the print pipeline, honoring the page range chosen in the
  print dialog, with a cancellable progress dialog. PDF input prints page by
  page; other documents print their text view as flowing text.
- Inspector tabs on the right:
  - **Details** - file, format, page count, and metadata.
  - **Text** - extracted page text.
  - **Outline** - the document outline; entries without a resolved page are
    shown but cannot be followed.
  - **Structure** - the tagged-PDF structure report with its ten checks, a
    summary, and an explanation (requires qpdf).
  - **Forms** - AcroForm fields (requires qpdf). Simple text and checkbox values
    can be written to a new output file when qpdf is available; other field
    types are read-only.
  - **Signatures** - signature fields and signed-document warnings (requires
    qpdf). **Verify signatures** checks the detached CMS signature over the
    signed bytes and reports cryptographic validity and certificate trust as
    separate columns (requires OpenSSL for verification). Revocation and
    timestamp validation are not performed, and a valid signature does not
    prove who signed the document.
  - **Annotations** - the annotations already in the file, with go-to-page
    (requires qpdf).
  - **Attachments** - embedded files, with explicit extraction to a chosen
    folder (requires qpdf). Extracted files are never opened or run.
  - **Bookmarks** - your own bookmarks for this document.
- **Annotation authoring** (requires qpdf): with text selected, add a
  highlight, underline, or strikeout; with a rectangle drawn, add a text note or
  free text. Annotations are written as real PDF annotations to a new output
  file, never to the source. A signed document is refused unless you explicitly
  allow the signature to be invalidated.
- **Convert to PDF** (Office input): when a LibreOffice executable is configured
  in Settings, converts the document layout to a PDF you choose and offers to
  open it in a new tab. Without LibreOffice the action explains what to install;
  the structural preview still works.

**Images** (PNG, JPEG, TIFF, BMP, and SVG when Qt Svg is present): the image is
shown, with text in the inspector.

**Text-based formats**: the extracted text is shown.

## Reader (`ReaderPage`)

A reflowable reading view built from the document model, with adjustable font
family, font size, line height, reading margin, and theme (Light, Dark, High
contrast, or Muted gray). A position indicator shows the page and scroll
percentage. The reader is for comfortable reading; it is not the original page
layout (use the Document workspace for that).

- **Table of contents** navigates the document outline.
- **Search** supports case sensitivity, whole words, and regular expressions,
  with previous/next navigation and highlighted matches. Regular-expression
  input is size-bounded so an untrusted pattern cannot freeze the interface.
- **Focus mode** (`Ctrl+Shift+F`) hides the toolbar and sidebar for
  distraction-free reading; a reading ruler and full-screen mode are also
  available.
- **Bookmarks** are stored per document and can be renamed or removed. The
  current reading position is saved and restored across sessions.
- **Reader notes** are plain notes saved as bookmarks. They are not annotations
  written into the document.
- **Speak / Pause / Resume / Stop** reads the text sentence by sentence. On
  Windows this uses the local SAPI voice; on other platforms the control reports
  that speech is unavailable. No voice is ever downloaded.
- **Print** sends the reading view through the print pipeline when Qt
  PrintSupport is available.

## Accessibility (`AccessibilityPage`)

Runs the accessibility engine on the open document and lists the findings.

- The summary shows the document and counts of failed, needs-review, passed,
  not-applicable, and not-checked findings.
- Findings can be filtered by severity and status.
- Selecting a finding shows its rule id, severity, status, location, confidence,
  review status, evidence, explanation, and suggested remediation.
- **Go to location** jumps to the affected page in the Document workspace.
- **Re-check** re-runs the engine on the current document.
- **Remediate** builds reviewable proposals, shows the before/after values, and
  applies the ones you select to an in-memory copy with an undo log. The opened
  file is not modified.
- A **Contrast** section measures colored text with WCAG 2.2 ratios, lists the
  contrast findings, and shows the measured colors, ratio, required ratio, and
  verdict for the selected one.

The findings are automated, advisory checks. They are **not** a PDF/UA
certification. The rules are documented in
[../accessibility/rules.md](../accessibility/rules.md).

## Text recognition (`OcrPage`)

Recognizes text from a page image on the local machine.

1. Open a document.
2. Choose the page, language, engine, mode, and preprocessing options
   (grayscale, threshold, deskew, denoise, contrast stretch).
3. Select **Run OCR**.
4. Review and correct the recognized text.
5. Export the current page as text, or as a searchable PDF.

Correction tools work per word: edit, split, merge, delete, and mark reviewed.
You can jump between low-confidence words and re-run recognition on a selected
region; reviewed words inside the region are preserved. Every change is logged,
and the original recognition is never replaced.

Recognition runs on a worker thread and can be cancelled. A confidence summary
reports mean confidence, line count, word count, and the engine name.

Requirements and limits:

- OCR needs Tesseract with language data for the selected language. Without it,
  the controls are disabled and an explanation is shown.
- The ONNX OCR provider is compiled only when ONNX Runtime is found. The
  Windows Release preset enables it and the package ships a PP-OCRv5 model pack,
  so it is selectable there; Debug builds cannot link this ONNX package and
  report the provider as unavailable. Without a model pack it is unavailable
  too.
- Languages offered are English, Simplified Chinese, Traditional Chinese,
  Spanish, French, German, Japanese, and Korean. Whether one works depends on the
  Tesseract language data installed on the machine. Language packs are never
  downloaded.
- **Export searchable PDF** writes the current page image with an invisible
  recognized text layer and reports any unmapped words or missing Unicode font.
  Multi-page searchable PDFs are produced by the Batch workspace's **Searchable
  PDF** operation, by the CLI's `ocr --searchable-pdf`, and by the worker's
  `ocr-searchable-pdf` operation.

## PDF tools (`PdfToolsPage`)

Four tabs, all running work off the GUI thread.

**Page operations** (require qpdf):

- Merge, split, extract, reorder, rotate, delete, duplicate, insert blank,
  reverse, and crop.
- Add one or more input PDFs, choose an operation, choose an output path or
  folder, and fill the fields the operation needs (page range, new order,
  rotation, copy count, pages per split file, insertion points, crop margins).
- Before running, a **preview** dialog shows the resulting page sequence with
  rendered thumbnails (or a structure summary for compression), so the outcome
  is visible before anything is written.
- Output is always a separate file; the source is never overwritten.
- A report shows the result or the error. Progress is indeterminate because
  qpdf does not report trustworthy progress. Cancellation is cooperative and
  cannot interrupt qpdf's final write.

**Compression** (qpdf, or Ghostscript for image-optimizing presets):

- Choose an input and a different output.
- Presets: Lossless, Balanced, Small file, Maximum, or Custom.
- Custom exposes JPEG quality, color/gray/mono DPI, image optimization, object
  streams, stream recompression, linearization, metadata handling, and Flate
  level.
- The panel states which engine will run, whether the operation is lossy, and
  what each engine can actually do. qpdf performs lossless structural work and
  never downsamples images; image options require Ghostscript.
- Maximum compression needs a Ghostscript executable. Averunie searches for one
  and lets you browse for it. Ghostscript is not bundled.
- The report shows original size, new size, the delta, percentage change, image
  counts when known, the settings summary, and the validation result. If the
  output grew, it says so.

Validation checks that the output exists, opens (when Qt PDF is available), and
has the expected page count and page sizes.

**Metadata** (requires qpdf):

- Choose an input PDF and inspect its information dictionary and XMP packet.
- Edit title, author, subject, keywords, creator, producer, creation date, and
  modification date, then save to a new PDF. An existing XMP packet is updated
  from the edited fields.
- **Remove metadata** strips the information dictionary and XMP into a new PDF.
  This is not sanitization: embedded files, annotations, signatures, leftover
  objects, and incremental updates may still carry identifiers, and the dialog
  says so.
- An encrypted input can be opened with its password. The password is never
  logged or stored.

**Security** (requires qpdf):

- **Encryption:** choose an input and a different output, set a user password
  (needed to open the result) and an owner password (full access), and choose
  the permissions the user password grants: print, high-quality print, modify,
  extract, annotate, and assemble. AES-256 (R6) is used. The output is reopened
  to verify the password, permissions, page count, and text. Passwords are used
  only for the operation and are never logged or saved.
- **Decryption:** choose a protected input, its password, and an output. A user
  password is accepted only when the document's permissions allow modification;
  otherwise the request is refused rather than bypassing the restriction. The
  owner password always works.
- **Redaction:** choose an input, a page, and a normalized rectangle (x, y,
  width, height in 0-1 page coordinates with a top-left origin), add as many
  regions as needed, optionally remove metadata, and choose an output. Text,
  images, fully covered vector paint, annotations, form widgets, and outline
  entries in the regions are removed, then the output is reopened and
  re-analyzed. If anything removed is still present, the operation fails and
  the output is deleted. Redaction cannot be undone.

## Batch (`BatchPage`)

A queue-driven workspace using the batch operation catalog:

- **Add files** or **Add directory** queues supported documents. Duplicate paths
  are rejected.
- The table shows file, format, operation, progress, status, output, and
  details.
- Choose one of the catalog operations - extract text, accessible HTML,
  Markdown, JSON, accessibility report, compress PDF, OCR pages to text, or
  searchable PDF - an output directory, and the number of concurrent jobs.
- **Start**, **Pause/Resume**, **Cancel**, **Retry failed**, and **Remove**
  control the run. Overall progress and a finished count are shown.
- Operations whose engines are missing are explained in the operation details
  and cannot be started.
- The queue can be saved and loaded as JSON, and the finished run can be saved
  as a Markdown or JSON report.

The scheduler runs each item on a thread pool, supports per-item cancellation,
retries according to the configured policy, removes partial outputs of failed
items, and can recover an interrupted run from its journal.

## Settings (`SettingsPage`)

Preferences are stored in the local database and applied as they are changed:

- **Appearance:** application theme (Light, Dark, High contrast, Follow system).
- **Reading:** reader font family, font size, and reading theme.
- **Text recognition:** language, engine, and mode defaults.
- **PDF compression:** default preset.
- **Batch:** maximum concurrent jobs.
- **Performance:** page cache budget. The value is stored as a preference; the
  thumbnail and print caches currently use their own fixed budgets (32 MiB and
  64 MiB).
- **Integrations:** Ghostscript and LibreOffice executable paths.
- **Diagnostics:** version, data folder, portable mode, PDF rendering, PDF
  structure engine, Ghostscript, and text recognition availability, plus a
  button to copy the diagnostics.

Some values are stored preferences that individual workspaces read when they
are created or reloaded; the workspace controls remain authoritative for the
current session. The LibreOffice path is used by the Document workspace's
convert-to-PDF action.
