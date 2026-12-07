# Regression document corpus

Small, legally redistributable documents used by
`tests/regression/CorpusDocumentsTest.cpp`. Every file here is either committed
as text/small binary or generated at test runtime; nothing large is committed.

## Committed files

| File | Origin | License |
| --- | --- | --- |
| `pdf/zlib-crc-doc.pdf` | Copy of `third_party/zlib/doc/crc-doc.1.0.pdf` from the vendored zlib distribution (zlib 1.3.1, Jean-loup Gailly and Mark Adler). | zlib license (see `third_party/zlib/LICENSE`) |
| `pdf/multipage-text.pdf` | Hand-authored three-page PDF using the standard Helvetica font, written for this corpus. | GPL-3.0-or-later (same as the project) |
| `text/sample.csv` | Hand-written table fixture. | GPL-3.0-or-later |
| `text/sample.json` | Hand-written JSON fixture. | GPL-3.0-or-later |
| `text/sample.xml` | Hand-written XML fixture. | GPL-3.0-or-later |
| `text/sample.md` | Hand-written Markdown fixture with a table. | GPL-3.0-or-later |

## Generated at test runtime

These fixtures are written into a temporary directory by the test and are never
committed, so the repository stays free of generated binaries:

| Fixture | Family | Writer |
| --- | --- | --- |
| `multipage-text.pdf` | PDF with text | committed (see above) |
| `scanned-image-only.pdf` | Scanned-style PDF page | `QPdfWriter` + `QPainter` drawing an image only, no text operators |
| `sample.docx` | OOXML Word | stored-only ZIP writer in the test |
| `sample.xlsx` | OOXML Excel | stored-only ZIP writer in the test |
| `sample.pptx` | OOXML PowerPoint | stored-only ZIP writer in the test |
| `sample.odt` | OpenDocument text | stored-only ZIP writer in the test |
| `sample.epub` | EPUB 3 book | stored-only ZIP writer in the test |
| `image.png` | PNG image | `QImage` |

TIFF is generated only when the Qt build ships a TIFF image plugin; the current
MSVC Qt build has none, so it is skipped. The test asserts the inventory covers
every family it expects and opens each file through `FormatRegistry`.

## Redistribution

All committed files may be redistributed. The zlib documentation PDF is covered
by the zlib license; all other corpus files are GPL-3.0-or-later, matching the
project license. Generated fixtures are likewise GPL-3.0-or-later.
