# OCR accuracy evaluation

`OcrAccuracyTest.cpp` measures the OCR pipeline against text whose correct
transcription and word positions are known in advance. It complements the unit
tests: those check that OCR plumbing runs, this checks how well it reads.

## Method

1. Four reference samples are drawn into a `QImage` with `QPainter` using the
   system font: a paragraph, numbers and punctuation, mixed case, and a
   table-like column layout.
2. Each sample is rendered at 12, 18 and 24 pt, at 96 and 150 DPI. The font is
   given an explicit pixel size (`pt * dpi / 72`) so the result does not depend
   on the paint device, while the image still carries the DPI metadata a scan
   would have.
3. Every word's intended bounding box is recorded while drawing and normalized
   to the page, matching the convention of `OcrWord::boundingBox`.
4. `OcrEngine::recognize` runs with the shipped defaults, except deskew: the
   renders are already axis-aligned, and skipping it keeps the geometry stable
   for box comparison.
5. Three metrics are computed:
   - **CER** (character error rate): Levenshtein distance over characters of
     the whitespace-normalized text, divided by the reference length.
   - **WER** (word error rate): the same edit distance over whitespace tokens.
   - **IoU**: mean intersection-over-union of the bounding boxes of words that
     a word-level traceback aligns and whose text matches (case-insensitive).
6. Each measurement is printed as `[ocr-eval] ... CER= WER= IoU=` so a change is
   visible in the log even when the test still passes. Conservative per-size
   thresholds are asserted afterwards.

The test skips itself when no OCR engine is compiled in, when
`eng.traineddata` is not found under `TESSDATA_PREFIX`, or when the Qt offscreen
platform is active (its dummy font database renders text as boxes, which would
make the measurement meaningless).

## Running

```powershell
cmake --preset windows-debug -B build/ocr-eval-agent -DAVERUNIE_BUILD_TESTS=ON
cmake --build build/ocr-eval-agent
$env:TESSDATA_PREFIX = '.deps/tessdata'
ctest --test-dir build/ocr-eval-agent -R averunie_ocr_accuracy_test -V
```

`TESSDATA_PREFIX` is forwarded from the environment by the CTest entry; when it
is unset the project-local `.deps/tessdata` is used.

## Limitations

These are synthetic renders of clean digital text, not scans. They do not model
noise, skew, compression artifacts, uneven lighting, paper texture, handwriting
or degraded print, and they exercise only English. A real evaluation still
needs a legally redistributable corpus of scanned documents (see PLAN.md
section 30.3), and this test is not a substitute for it.
