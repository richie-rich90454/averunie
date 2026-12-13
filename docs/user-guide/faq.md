# Frequently asked questions

## Does Averunie work offline?

Yes. The application has no network code: no account, cloud service, remote
model inference, telemetry, crash upload, or mandatory update check. Everything,
including OCR and document processing, runs on the local machine.

The Windows package still contains `Qt6Network.dll` because `Qt6Pdf.dll`
imports it, but no TLS backend or network-information plugin is deployed and
Averunie opens no connection. Ghostscript and LibreOffice, when you install
them, are local programs too.

## Which document formats can it open?

PDF; images (PNG, JPEG, TIFF, BMP, and SVG when Qt Svg is built); text-based
formats (plain text, log, Markdown, HTML, CSV, TSV, XML, JSON, YAML, RTF); and
DOCX, XLSX, PPTX, ODT, ODS, ODP, and EPUB through the package adapters.

"Can open" does not mean "can render or edit". Most formats are extracted
structurally into text and tables, not reproduced as their original layout, and
no adapter writes back to the source. The exact per-format capabilities and
limits are in [../formats/support-matrix.md](../formats/support-matrix.md).

## Why does OCR need language data?

The Tesseract engine recognizes text using a trained model for a specific
language and script (`<language>.traineddata`). The engine code alone cannot
recognize anything. Averunie does not download these files: place them in
`models/tesseract` (or set `TESSDATA_PREFIX`), or import them from the Text
recognition workspace. The English and orientation-data files are the ones
committed to the repository; other languages are user-supplied.

Without language data, the OCR controls are disabled and explain why. The ONNX
provider is different: it needs its own model pack under `models/onnx`.

## Why is Qt PDF required?

Qt PDF does the page rendering, text selection, search, bookmarks, and page
navigation for the PDF viewer. Without it, the build still succeeds, but the
viewer is disabled and the PDF adapter reports that PDF support is unavailable.

Structural PDF work (page operations, metadata, encryption, forms, signatures,
attachments, structure reports, compression) is a separate path that uses qpdf.
So a build without Qt PDF can still process PDFs structurally, but it cannot
show them. See [workspaces.md](workspaces.md) for which workspace uses which.

## What leaves the machine?

Nothing. Documents are opened from the filesystem and never uploaded. There is
no telemetry, no remote crash reporting, and no update check. Crash diagnostics
are written to a local directory only, with paths and password-like values
redacted, and are never sent anywhere. The ONNX OCR model runs locally, as do
Ghostscript and LibreOffice when you install them.

## Where is my data stored?

In portable mode, everything is beside the executable (`data/`, `cache/`,
`logs/`, `models/`). Otherwise it is in the standard per-user application data
location, or in the directory given with `--data-dir`. The database
(`averunie.db`) stores recent documents, settings, bookmarks, collections,
sessions, and reading positions; the full-text index is `search-index.sqlite`.
Your documents are never copied into them.

The exact paths per platform are in
[installation.md](installation.md#data-locations).

## How do I reset Averunie?

- **Preferences only:** open Settings and use the **Reset** button in the
  backup/restore section. It restores the built-in defaults. Use **Backup**
  first if you want to keep the current values; **Restore** imports a saved JSON
  file.
- **Everything:** close the application and delete its data directory (see
  above). This removes recent documents, bookmarks, collections, the saved
  session, settings, and the search index. Your documents are untouched.
- **Corrupt database:** on startup, Averunie renames a database it cannot open
  aside (for example `averunie.db.corrupt`) and starts with a fresh one instead
  of refusing to launch.

Back up the data directory before upgrading or resetting; an older build may
not understand a database written by a newer one.

## Does Averunie modify my documents?

No. Operations write a separate output file and refuse to overwrite their
input. Accessibility remediation edits an in-memory copy, and the viewer's page
rotation works on a temporary copy. Redaction, encryption, compression, and
annotation writing all produce new files.

## Is it really free?

Averunie is free software under GPL-3.0-or-later. You can use, study, change,
and redistribute it under that license. Third-party components keep their own
licenses.

## Why is a button missing or disabled?

Because the capability is not available in this build or on this machine. The
interface hides or disables controls it cannot honor and states the reason in
plain text. This is deliberate: a control that does nothing would be a bug.

## Can it certify that a document is accessible?

No. The automated checks are advisory heuristics. They can point at likely
problems and suggest fixes, but they do not certify PDF/UA, WCAG, or Section 508
conformance. Human review is required. The rules and their limits are in
[../accessibility/rules.md](../accessibility/rules.md).
