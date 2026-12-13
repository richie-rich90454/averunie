# Format support matrix

This matrix describes what the current source tree actually implements. It
separates *structural extraction* (reading a document's content and metadata
into the canonical model) from *rendering* (reproducing the original page
appearance). Being able to open a format does not mean Averunie can render or
edit it, and no adapter currently advertises write-back.

Legend: **Yes** = implemented; **No** = not implemented.

## Registered adapters

`createDefaultFormatRegistry()` registers `PdfAdapter`, `TextAdapter`,
`ImageAdapter`, `DocxAdapter`, `XlsxAdapter`, `PptxAdapter`, `OdfAdapter`, and
`EpubAdapter`. The Office and EPUB adapters need a ZIP backend; the vendored
Minizip-ng provides one in this tree, with Qt's private `QZipReader` as a
fallback only when its header is installed. SVG support in `ImageAdapter`
requires Qt Svg.

| Format | Extensions | Adapter | Structural extraction | Text extraction | Image references | Rendering |
|---|---|---|---|---|---|---|
| PDF | `.pdf` | `PdfAdapter` | Yes, with Qt PDF | Yes, with Qt PDF | No | Yes, with Qt PDF |
| PNG | `.png` | `ImageAdapter` | Image page | No | Yes | Yes |
| JPEG | `.jpg`, `.jpeg`, `.jpe` | `ImageAdapter` | Image page | No | Yes | Yes |
| TIFF | `.tif`, `.tiff` | `ImageAdapter` | Image pages | No | Yes | Yes |
| BMP | `.bmp` | `ImageAdapter` | Image page | No | Yes | Yes |
| SVG | `.svg` | `ImageAdapter` (Qt Svg) | Image page | No | Yes | Yes, with Qt Svg |
| Plain text | `.txt`, `.log` | `TextAdapter` | Paragraphs | Yes | No | Text preview |
| Markdown | `.md`, `.markdown` | `TextAdapter` | Headings and paragraphs | Yes | No | Text preview / reflow |
| HTML | `.html`, `.htm`, `.xhtml` | `TextAdapter` | Headings and paragraphs | Yes | No | Text preview / reflow |
| CSV | `.csv` | `TextAdapter` | Table cells | Yes | No | Text preview / reflow |
| TSV | `.tsv` | `TextAdapter` | Table cells | Yes | No | Text preview / reflow |
| XML | `.xml` | `TextAdapter` | Text blocks | Yes | No | Text preview |
| JSON | `.json` | `TextAdapter` | Text blocks | Yes | No | Text preview |
| YAML | `.yaml`, `.yml` | `TextAdapter` | Text blocks | Yes | No | Text preview |
| RTF | `.rtf` | `TextAdapter` | Paragraphs | Yes | No | Text preview |
| DOCX | `.docx` | `DocxAdapter` | Yes | Yes | Yes | No |
| XLSX | `.xlsx` | `XlsxAdapter` | Yes | Yes | No | No |
| PPTX | `.pptx` | `PptxAdapter` | Yes | Yes | Yes | No |
| ODT, ODS, ODP | `.odt`, `.ods`, `.odp` | `OdfAdapter` | Yes | Yes | Yes | No |
| EPUB | `.epub` | `EpubAdapter` | Yes | Yes | Yes | No |

The Office, OpenDocument, and EPUB adapters advertise
`canInspectAccessibility`. Among the registered adapters, only the PDF and image
adapters advertise `canRender`. No adapter advertises `canWriteBack`.

## Per-format details

### PDF

- Read through Qt PDF. Requires a Qt build with the Pdf module; without it the
  adapter reports that PDF support is unavailable.
- Extracts metadata, page text and content, the outline, and renders pages.
- Password-protected files prompt for a password (the CLI and worker accept one
  through `LoadOptions`).
- Structural inspection beyond Qt PDF (forms, signatures, annotations,
  attachments, page labels, structure tree, metadata XMP, compression, page
  operations, metadata editing, AES-256 encryption/decryption, and true
  redaction) requires qpdf.
- Qt PDF supplies page rendering; layout fidelity is whatever Qt PDF provides.

### Images (PNG, JPEG, TIFF, BMP, SVG)

- Opened with `QImageReader`. Multi-page TIFF becomes multiple pages.
- TIFF depends on a Qt TIFF image plugin. The verified Windows Qt build does not
  include one, so TIFF reports no support there even though the adapter handles
  it when the plugin exists.
- SVG is handled by the same adapter only when Qt Svg is linked; otherwise the
  format is detected but reports no support.
- No text is extracted. OCR can recognize the page image when an OCR engine and
  language data are available.

### Text-based formats

- Plain text and log files are read as UTF-8 with a Latin-1 fallback.
- Markdown is parsed into heading and paragraph blocks; it is not rendered as
  styled Markdown.
- HTML is read through a rich-text parser. Embedded scripts are never executed.
- CSV and TSV keep table cells; the first row is treated as a header row.
- XML, JSON, and YAML are read as text blocks. There is no schema-aware
  structure, JSON tree model, or YAML document model. External entities are not
  resolved.
- RTF is read by a minimal parser that keeps readable text and paragraph breaks
  and skips font, color, style, picture, and document-information groups. It does
  not reproduce RTF formatting.

### Office Open XML and OpenDocument

- DOCX: paragraphs, heading styles, lists, tables, hyperlinks, images as package
  references, and core metadata. Page layout is not reconstructed; structure and
  reading order are.
- XLSX: sheets, shared strings, cell values, formulas kept as text next to the
  cached value, merged ranges as row/column spans, and hyperlinks. Embedded
  drawings and images are not extracted.
- PPTX: slides in presentation order, titles, text boxes, images as references,
  and speaker notes. Each slide becomes a page.
- ODT/ODS/ODP: read structurally through the shared ZIP and XML infrastructure;
  layout is not rendered.
- Images are reported as package references, never as raw bytes.
- No LibreOffice is required for structural extraction. High-fidelity layout
  rendering needs a user-installed LibreOffice: the Document workspace exposes a
  convert-to-PDF action for Office input, using the executable configured in
  Settings. `OfficeRenderAdapter`/`LibreOfficeConverter` are not registered
  adapters.

### EPUB

- Reads the container, OPF package, spine order, and XHTML content documents.
- Spine order defines reading order; each spine item becomes a page.
- Scripts and styles are never executed or included.

## Detection

`document/detection/FormatDetector` combines the file extension with
magic-byte sniffing on the first 1024 bytes:

- `%PDF-`, PNG, JPEG, TIFF, BMP, and `PK\x03\x04` signatures are recognized.
- A ZIP signature identifies a package, but the exact Office, OpenDocument, or
  EPUB family is chosen from the extension. Without a known extension it is
  reported as EPUB, and the adapter validates the package when it is opened.
- `{\rtf` selects RTF.
- Otherwise the extension decides, and an unknown extension yields
  `DocumentFormat::Unknown`.

Extension-based detection means a mislabeled file may be routed to the wrong
adapter; the adapter's own package validation is responsible for rejecting it.

## Package safety limits

Office and EPUB packages are opened through `ZipArchive` with defensive limits:
10,000 entries, 256 MiB per entry, and 1 GiB total uncompressed. Entry paths are
rejected if they are absolute, contain a drive letter, traverse with `..`, have
empty segments, or contain NUL bytes. `SecureXmlReader` additionally bounds XML
part size (32 MiB), nesting depth (256), and rejects entity references. External
entities are never resolved.

## What is not supported

- No format supports write-back or in-place editing through an adapter. PDF
  page operations, compression, annotation writing, encryption, metadata editing,
  and redaction write new PDF files; they never edit the source.
- No Office or EPUB format is rendered to page images without LibreOffice.
- PDF form authoring beyond simple text/checkbox values and XFA processing are
  not implemented.
- No adapter certifies accessibility or PDF/UA conformance.
