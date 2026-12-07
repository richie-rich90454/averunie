# Averunie user guide

Averunie is a desktop application for reading, inspecting, remediating, and
transforming documents locally. This guide covers the application as it exists
today. Some capabilities depend on optional libraries or external tools, and the
interface tells you when something is unavailable.

The detailed walkthrough of each screen is in [workspaces.md](workspaces.md).

## Opening documents

There are several ways to open a document:

- **Open document** on the home page, in the File menu, or in the toolbar
  (`Ctrl+O`).
- **Open folder** (`Ctrl+Shift+O`) scans a folder recursively for supported
  documents, lets you choose which ones to open, and queues the rest for batch
  processing.
- **Drag and drop** files or folders onto the window.
- **Recent documents** on the home page, or a saved collection.
- Pass a document path on the command line: `Averunie document.pdf`.

Several documents can be open at once, each in its own tab. Opening a document
loads it into the active tab, feeds the reader, accessibility, and
text-recognition workspaces, and indexes it for full-text search. Only the
active tab keeps its pages loaded; the others remember their reading position
and reload when you switch back. The set of open documents and their positions
is restored on the next launch.

If a PDF is password-protected, Averunie asks for the password (up to three
attempts). Passwords are not written to logs or settings.

The formats you can open depend on how the application was built. See
[../formats/support-matrix.md](../formats/support-matrix.md).

## The window

The window has a navigation rail on the left and a page area on the right:

- **Home**
- **Document**
- **Reader**
- **Accessibility**
- **Text recognition**
- **PDF tools**
- **Batch**
- **Settings**

A status bar shows the current state, an **Offline** indicator, and a
**Portable** indicator when portable mode is active. The **Search** dock
(`Ctrl+Shift+F`) searches every indexed document and opens a result at its page.

## Privacy

Everything runs on your computer. Averunie does not upload documents, require an
account, or contact a network service. Original files are never modified in
place: processing writes separate output files.

## Data locations

By default, application data (database, logs, cache, models) is stored in the
standard per-user application location. Start with `--portable` to keep it beside
the executable, or `--data-dir <directory>` to choose a location explicitly.

Recent documents, settings, bookmarks, reading positions, collections, the open
document session, and the full-text search index are stored in local SQLite
databases. Documents themselves are never copied into them.

Crash reports and dumps are written to the local crash directory and are never
sent anywhere. The diagnostics section of Settings shows the data, cache, and
log folders and can copy that summary to the clipboard.

## If something is unavailable

Features that need a missing library or external tool are disabled and explain
why in plain text. Examples include PDF viewing without Qt PDF, OCR without
Tesseract and language data, and PDF page operations without qpdf. Averunie does
not show a working button for something it cannot do.
