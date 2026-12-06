# Workspaces

Each workspace is a page in the main window, implemented by a class in `ui/`.
This page describes what each one actually does.

## Home (`HomePage`)

The starting point. It offers **Open document**, **Open folder**, **Batch
processing**, and **PDF tools**, lists recent documents (with a context menu to
remove one or clear the list), and lists saved collections.

Recent documents are stored in the database. Collections can be stored and
listed, but there is no interface yet for creating a collection or adding
documents to one.

## Document (`DocumentWorkspace`)

The document canvas shows the opened document.

- **PDF** (when built with Qt PDF): a continuous multi-page viewer with a
  thumbnail strip, page number spin box, previous/next page, zoom in/out, fit
  width, fit page, and in-document search with previous/next match. The inspector
  on the right has **Details** (file, format, page count, title, author, subject,
  keywords, language, creator, producer, dates, location) and **Text** tabs.
  Printing is available when Qt PrintSupport is present.
- **Images** (PNG, JPEG, TIFF, BMP): the image is shown, with text extraction in
  the inspector.
- **Text-based formats**: the extracted plain text is shown.

Thumbnails are rendered one page at a time in the background of the event loop,
so opening a large PDF does not render every page at once.

## Reader (`ReaderPage`)

A reflowable reading view built from the document model, with adjustable:

- Font family
- Font size (8-72 pt)
- Line height
- Reading margin
- Theme: Light, Dark, High contrast, or Muted gray

A position indicator shows the approximate page and scroll percentage. The
reader is for comfortable reading; it is not the original page layout (use the
Document workspace for that).

The reader does not yet provide bookmarks, a table of contents, search, text
selection actions, or text-to-speech.

## Accessibility (`AccessibilityPage`)

Runs the accessibility engine on the open document and lists the findings.

- The summary shows page count and how many findings failed, need review,
  passed, are not applicable, or were not checked.
- Findings can be filtered by severity and status.
- Selecting a finding shows its rule id, severity, status, location, confidence,
  review status, evidence, explanation, and suggested remediation.
- **Go to location** jumps to the affected page in the Document workspace
  (double-clicking a finding does the same).
- **Re-check** re-runs the engine on the current document.

The findings are automated, advisory checks. They are **not** a PDF/UA
certification, and the workspace does not modify the document. The rules are
documented in [../accessibility/rules.md](../accessibility/rules.md).

## Text recognition (`OcrPage`)

Recognizes text from a page image on the local machine.

1. Open a document.
2. Choose the page, language, engine, mode, and preprocessing options
   (grayscale, threshold, deskew, denoise, contrast stretch).
3. Select **Run OCR**.
4. Review and correct the recognized text in the editor.
5. Use **Save text...** to export the current page's text as a `.txt` file.

Recognition runs on a worker thread and can be cancelled. A confidence summary
reports mean confidence, line count, word count, and the engine name.

Requirements and limits:

- OCR needs Tesseract with the language data for the selected language. Without
  it, the controls are disabled and an explanation is shown.
- The ONNX Runtime provider exists but is unavailable because no OCR model pack
  is installed.
- Languages offered are English, Simplified Chinese, Traditional Chinese,
  Spanish, French, German, Japanese, and Korean. Whether a language actually works
  depends on the Tesseract language data installed on the machine.
- Recognition is per page. The output is plain text, not a searchable PDF, and
  word bounding boxes are not shown in an editing overlay.

## PDF tools (`PdfToolsPage`)

Two tabs, both running work off the GUI thread.

**Page operations** (require qpdf):

- Merge, split, extract, reorder, rotate, delete, duplicate, insert blank,
  reverse, and crop.
- Add one or more input PDFs, choose an operation, choose an output path or
  folder, and fill the fields the operation needs (page range, new order,
  rotation, copy count, pages per split file, insertion points, crop margins).
- Output is always a separate file; the source is never overwritten.
- A report shows the result or the error. Progress is indeterminate because
  qpdf does not report trustworthy progress. Cancellation is cooperative and
  cannot interrupt qpdf's final write.

**Compression** (qpdf, or Ghostscript for maximum):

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
has the expected page count and page sizes. Operations do not have a preview yet.
Metadata editing, encryption, forms, annotations, and redaction are not
implemented.

## Batch (`BatchPage`)

A queue-driven workspace:

- **Add files** or **Add directory** to queue supported documents. Duplicate
  paths are rejected.
- The table shows file, format, operation, progress, status, output, and
  details.
- Choose an operation, an optional output directory, and the number of
  concurrent jobs.
- **Start**, **Pause/Resume**, **Cancel**, **Retry failed**, and **Remove**
  control the run. Overall progress and a finished count are shown.

The queue, scheduler, retry, per-item cancellation, and journal-based recovery
are implemented as libraries. In the current application, however, no batch
processor is installed by the main window, so the **Start** button stays disabled
and the operation list is empty. Batch processing cannot actually be run from the
window yet.

## Settings (`SettingsPage`)

Preferences are stored in the local database. The page exposes:

- Appearance: application theme
- Reader: font family, font size, and reading theme
- OCR: language, engine, and mode
- PDF compression: default preset
- Batch: default concurrency
- Performance: cache budget
- Integrations: Ghostscript path and LibreOffice path

Theme changes apply immediately. Other values are saved as preferences; the
Reader loads its typography settings when it is created, while the OCR, PDF
tools, and batch pages currently keep their own controls. The LibreOffice path is
stored but no LibreOffice integration exists yet.
