# Format support matrix

This matrix describes what the current source tree actually implements. It
separates *structural extraction* (reading the document's content and metadata
into the canonical model) from *full-fidelity rendering* (reproducing the
original page appearance). Being able to open a format does not mean Averunie can
render or edit it, and no adapter currently advertises write-back.

Legend: **Yes** = implemented; **No** = not implemented; **Source only** = an
adapter exists in the tree but is not compiled into the default build or
registered in the default `FormatRegistry`.

## Default-build adapters

`createDefaultFormatRegistry()` registers exactly three adapters:
`PdfAdapter`, `TextAdapter`, and `ImageAdapter`.

| Format | Extensions | Adapter in default build | Structural extraction | Text extraction | Rendering | Notes |
|---|---|---|---|---|---|---|
| PDF | `.pdf` | Yes (`PdfAdapter`) | Yes, with Qt PDF | Yes, with Qt PDF | Yes, with Qt PDF | Needs Qt PDF. Password-protected files prompt for a password. Qt PDF supplies the page rendering; layout fidelity is whatever Qt PDF provides. |
| PNG | `.png` | Yes (`ImageAdapter`) | Image page | No | Yes | One page per image. OCR can run on it when an OCR engine is configured. |
| JPEG | `.jpg`, `.jpeg`, `.jpe` | Yes (`ImageAdapter`) | Image page | No | Yes | Same as PNG. |
| TIFF | `.tif`, `.tiff` | Yes (`ImageAdapter`) | Image pages | No | Yes | Multi-page TIFF becomes multiple pages. |
| BMP | `.bmp` | Yes (`ImageAdapter`) | Image page | No | Yes | Same as PNG. |
| Plain text | `.txt`, `.log` | Yes (`TextAdapter`) | Paragraphs | Yes | Text preview | Read as UTF-8, with a Latin-1 fallback when decoding fails. |
| Markdown | `.md`, `.markdown` | Yes (`TextAdapter`) | Headings and paragraphs | Yes | Text preview / reflow | Parsed into blocks; not rendered as styled Markdown. |
| HTML | `.html`, `.htm`, `.xhtml` | Yes (`TextAdapter`) | Headings and paragraphs | Yes | Text preview / reflow | Read through a rich-text parser. Embedded scripts are never executed. |
| CSV | `.csv` | Yes (`TextAdapter`) | Table cells | Yes | Text preview / reflow | First row is treated as a header row. |
| TSV | `.tsv` | Yes (`TextAdapter`) | Table cells | Yes | Text preview / reflow | Same as CSV, tab-delimited. |
| XML | `.xml` | Yes (`TextAdapter`) | Text blocks | Yes | Text preview | Read as text; no schema-aware structure. External entities are not resolved. |
| JSON | `.json` | Yes (`TextAdapter`) | Text blocks | Yes | Text preview | Read as text; no JSON tree model. |
| YAML | `.yaml`, `.yml` | Yes (`TextAdapter`) | Text blocks | Yes | Text preview | Read as text; no YAML document model. |

## Source-only adapters (not in the default build)

These adapters have capability declarations and parsing code under
`formats/office/` and `formats/epub/`, but `formats/CMakeLists.txt` does not
compile them and `createDefaultFormatRegistry()` does not register them. In the
default build these files are reported as having no adapter.

| Format | Extensions | Adapter | Declared capabilities | Rendering | Notes |
|---|---|---|---|---|---|
| DOCX | `.docx` | `DocxAdapter` (source only) | Structure, text, image references, accessibility inspection | No | Paragraphs, heading styles, lists, tables, hyperlinks, image references, core metadata. Page layout is not reconstructed. |
| XLSX | `.xlsx` | `XlsxAdapter` (source only) | Structure, text, image references, accessibility inspection | No | Sheets, shared strings, cell values, formulas as text, merged ranges as spans, hyperlinks. |
| PPTX | `.pptx` | `PptxAdapter` (source only) | Structure, text, image references, accessibility inspection | No | Slides in order, titles, text boxes, image references, speaker notes. |
| ODT | `.odt` | `OdfAdapter` (source only) | Structure, text, image references, accessibility inspection | No | OpenDocument text. |
| ODS | `.ods` | `OdfAdapter` (source only) | Structure, text, image references, accessibility inspection | No | OpenDocument spreadsheet. |
| ODP | `.odp` | `OdfAdapter` (source only) | Structure, text, image references, accessibility inspection | No | OpenDocument presentation. |
| EPUB | `.epub` | `EpubAdapter` (source only) | Structure, text, image references, accessibility inspection | No | Container, OPF package, spine order, XHTML content. Each spine item becomes a page. Scripts and styles are never executed. |

If these adapters are later registered, they still perform structural extraction
only. Accurate conversion of complex Office layouts would require an external
renderer such as a user-installed LibreOffice; Averunie does not bundle one.

## Detected but unsupported

| Format | Extensions | Detection | Adapter | Status |
|---|---|---|---|---|
| SVG | `.svg` | By extension and content | None | Cannot be opened yet. Qt Svg is detected at configure time for other uses. |
| RTF | `.rtf` | By `{\rtf` header | None | Cannot be opened yet. |

## Format detection details

`document/detection/FormatDetector` combines the file extension with magic-byte
sniffing on the first 1024 bytes:

- `%PDF-`, PNG, JPEG, TIFF, and BMP signatures select those formats.
- A ZIP signature (`PK\x03\x04`) identifies a package, but the exact Office,
  OpenDocument, or EPUB family is chosen from the extension. Without a known
  extension it is reported as EPUB, and the adapter validates the package when it
  is opened.
- `{\rtf` selects RTF.
- Otherwise the extension decides, and an unknown extension yields
  `DocumentFormat::Unknown`.

Extension-based detection means a mislabeled file may be routed to the wrong
adapter; the adapter's own package validation is responsible for rejecting it.

## What is not supported

- No format currently supports write-back or in-place editing through an adapter.
  PDF page operations and compression write new PDF files; they do not edit the
  source.
- No Office or EPUB format is available in the default build.
- No format provides full-fidelity rendering except PDF through Qt PDF and image
  previews.
- Searchable PDF output, PDF metadata editing, encryption, form editing,
  annotation authoring, and redaction are not implemented.
