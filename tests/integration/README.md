# PDF and OCR engine integration tests

`PdfEngineTest.cpp` exercises the real backends instead of their types:

- **qpdf** (`PdfOperations`, `PdfCompressor`, `PdfMetadataEditor`): builds a
  multi-page fixture with `QPdfWriter`, runs extract, split, merge, rotate,
  delete, reorder, reverse, duplicate, insert-blank and crop, then checks page
  counts, page sizes and rotations read from the PDF itself, that the input is
  byte-for-byte unchanged, and that every output reopens with `QPdfDocument`.
- **compression**: lossless keeps or shrinks the file and passes validation,
  balanced is reported as not lossy, and an output path equal to the input is
  rejected.
- **metadata**: reads, edits title/author, and removes metadata into new files
  while the original stays unchanged.
- **Tesseract**: renders large black text on white with `QPainter` and checks
  that `OcrEngine::recognize` returns the word with confidences in `[0, 1]`.

## Build guards

The test file compiles in every configuration:

- `AVERUNIE_HAVE_QPDF` guards the PDF operation, compression and metadata
  tests. Without qpdf they are not compiled at all.
- `AVERUNIE_HAVE_QT_PDF` guards the `QPdfDocument` reopen checks. Without Qt
  PDF the same outputs are checked through qpdf instead.
- `AVERUNIE_HAVE_TESSERACT` guards the OCR test.

The CMake target links `averunie_pdf` and `averunie_processing`, so the guards
come from those libraries.

## Running

The executable needs an offscreen QPA plugin, which the test target sets for
ctest. For OCR, point `TESSDATA_PREFIX` at a directory containing
`eng.traineddata` (for example `.deps/tessdata`); without it the OCR test is
skipped with a message.
