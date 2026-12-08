# PLAN.md compliance audit

This document audits the checked-out source tree against the governing
specification in [`PLAN.md`](../../PLAN.md). It is a snapshot, not a
certificate: every verdict names the files, classes, tests, or measured numbers
that support it, and anything that could not be verified on this machine is
marked as such.

## Method and environment

- Repository: `C:\Users\rjian\Desktop\averunie`, Windows 11 x64, git checkout at
  `32d49ec` ("docs: describe the ONNX OCR model-pack contract").
  The only working-tree change is this document. This audit owns only this
  document; it did not modify source or `CMakeLists.txt`.
- Toolchain on this machine: MSVC 14.50 (Visual Studio 18 Community,
  `cl.exe`), Ninja, CMake 4.x, Qt 6.12.1 (`msvc2022_64`) from `.deps/Qt`.
  PLAN names MSVC 2022 / v143; the installed toolset is newer, but it is still
  one MSVC toolchain (no MinGW/MSVC mixing).
- Qt is **shared** here: the configure records `QT_FEATURE_shared=ON`, and only
  the shared `msvc2022_64` tree is installed under `.deps/Qt`. A fully static
  build would require a Qt (and therefore PDFium) source build, which is not
  present.
- Native engines in the recorded configure: qpdf 12.4.2, Tesseract 5.5.5 and
  Leptonica 1.87.0 (vcpkg `x64-windows-static-md`), Qt PDF, Minizip-ng 4.0.10,
  zlib 1.3.1, SQLite amalgamation, vendored GoogleTest.
- ONNX Runtime 1.32 is installed under `.deps/vcpkg` (headers plus 11
  component libraries, no single `onnxruntime.lib`), and the configure still
  reports `ONNXRUNTIME_LIBRARY-NOTFOUND` / `ONNXRUNTIME_INCLUDE_DIR-NOTFOUND`
  (`build/final/CMakeCache.txt`), so it is **not linked into the default
  build**. The ONNX OCR provider is nevertheless implemented against the
  documented model-pack contract (`processing/ocr/OnnxOcrProvider.h/.cpp`,
  `models/onnx/README.md`) and is covered by `averunie_onnx_provider_test`
  (**9/9 passing**) through injected inference sessions. No model pack is
  installed (`models/onnx/` holds only a README). See the deviations for the
  exact missing pieces.
- Full test run: the `build/final` tree registers **51 CTest tests**, and all
  **51 pass** in this audit (`ctest --test-dir build/final`, with Qt's `bin`
  on `PATH`; without it every test fails with `0xc0000135`, missing Qt DLLs).
  The measured wall time here was 55.87 s serial; the fresh tree was reported
  at about 38 s, and timing is not a correctness claim. The suite includes
  seven Qt Test GUI suites (MainWindow, ThemeManager, AccessibilitySmoke,
  HighContrastTheme, SpreadView, SecurityTools, PDF workspace) and the new
  `averunie_onnx_provider_test` (**9/9**). WorkerProcessLimits **3/3** and
  SecurityTools **7/7** were also run directly in an earlier audit.
- Compiler-warning cleanliness was not independently re-verified here: no
  rebuild was performed, so this audit only confirms that the fresh
  `build/final` tree links and passes every test.
- The portable package in `dist/Averunie-x64-portable` was rebuilt and
  smoke-tested: OCR and compression run, the GUI's private memory is about
  71 MB, and no TLS backends or network-information plugin are shipped
  (`package-windows.ps1` passes `--skip-plugin-types tls,networkinformation`).
  `Qt6Network.dll` remains because `Qt6Pdf.dll` imports it; Averunie opens no
  connection. `averunie-cli.exe --version` and `AverunieWorker.exe --version`
  ran in the previous audit.
- The Windows manifest ships **externally** as `Averunie.exe.manifest`: the
  MSVC resource compiler cannot embed it through CMake on this localized
  toolchain. Windows reads the external manifest only when the executable has
  no embedded one.
- Linux and macOS were **not** built or run on this machine. Their presets,
  workflows, and packaging scripts exist but the workflow files themselves say
  they have not been run.

## Status legend

| Status | Meaning |
|---|---|
| Implemented | Real code, reachable, and exercised by tests or measured. |
| Partially implemented | Some real capability exists, but a named part of the requirement is missing or limited. |
| Deferred-documented | Not built, and explicitly recorded as deferred in README/CHANGELOG/docs. |
| Not implemented | Required by PLAN.md and absent, with no real substitute. |

---

## 1. Product identity and operating model (PLAN 1-2)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Completely offline operation, no account/cloud/telemetry/crash upload | Implemented | No first-party `QNetwork*`/socket code over all `.cpp/.h`; no Qt Network in any target link line; crash handler writes local files only (`core/crash/CrashHandler.cpp`); README "Local-first". | The package ships `Qt6Network.dll` because `Qt6Pdf.dll` imports it, but no TLS backend or network-information plugin is deployed and Averunie opens no connection. This is a dependency of Qt PDF, not a feature of Averunie (environment-limited by Qt's own deployment graph). |
| Document integrity: never modify the source silently | Implemented | Every PDF operation writes a separate output and rejects input == output (`pdf/compression/PdfCompressor.cpp`, `pdf/operations/PdfOperations.cpp`, `pdf/annotations/PdfAnnotationWriter.cpp`); `PdfEngineTest` asserts the input stays byte-for-byte unchanged. | None found. |
| Deterministic operation; AI not required | Implemented | Engines are deterministic rule/heuristic code; every shipped function works without a model. | None found. |
| No placeholder functionality in released features | Partially implemented | The viewer's rotate controls are now a real hand-off: `DocumentWorkspace::openRotationTools()` switches to PDF tools with the Rotate operation selected, prefills the document and an output name, and explains that a new PDF is written. Controls that cannot act explain why instead of pretending. | `cancelOperation` is now registered (`MainWindow.cpp:545`, connected to `cancelRunningOperation`), but `ShortcutCatalog` still defines `save` and `saveAs` with no registered action, so the settings reference lists two unbound shortcuts. Unfinished. |

## 2. Technology stack (PLAN 3-7)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| C++23, Qt 6 Widgets, CMake, Ninja, MSVC x64 | Implemented | `CMakeLists.txt` (`CXX_STANDARD 23`, `cmake_minimum_required 3.28`), `CMakePresets.json`, `cmake/CompilerOptions.cmake`. | Toolset is MSVC 14.50/VS 18, not the v143 toolset named by PLAN; `docs/development/building.md` still says Qt 6.5 minimum while CMake requires 6.12. |
| Qt modules: Core, Gui, Widgets, PDF, PDF Widgets, PrintSupport, Svg, Test; exclude Quick/QML/WebEngine/Network/SQL | Implemented (source) | Only allowed modules appear in target link lines; no excluded module is referenced in first-party code. | Qt Network is still deployed in the portable package (see section 1); no QML/Quick/WebEngine/SQL is present. |
| Qt PDF rendering; qpdf manipulation; Tesseract OCR; ONNX secondary; Leptonica image processing; Minizip-ng; QXmlStreamReader; QPdfWriter; SQLite C API | Partially implemented | Qt PDF (`QPdfDocument/QPdfView/QPdfSearchModel/QPdfPageNavigator`), qpdf across `pdf/`, Tesseract in `processing/ocr/OcrEngine.cpp`, the ONNX provider in `processing/ocr/OnnxOcrProvider.cpp`, Minizip-ng in `formats/archive`, `SecureXmlReader` over `QXmlStreamReader`, `QPdfWriter` in `DocumentExporter`, SQLite C API in `storage/database`. | ONNX Runtime is installed under `.deps/vcpkg` but not found by the configure (no single `onnxruntime.lib`), so the provider is not linked into the default build; no model pack is installed either. Leptonica is included by `OcrEngine.cpp` but no `pix*` API is used, so image processing is QImage-only (`ImagePreprocessor`). |
| GoogleTest, Qt Test, Google Benchmark | Partially implemented | GoogleTest 1.15 vendored at `third_party/googletest`; seven Qt Test GUI suites. | Benchmarks are a hand-written harness (`tests/performance/BenchmarkSupport.h`, `StartupBenchmark.cpp`, `MemoryBenchmark.cpp`, `LargeDocumentBenchmark.cpp`), not Google Benchmark. |
| No Rust/Go/Java/C#/Python/JS runtime in the application | Implemented | All first-party code is C/C++; tests declare `LANGUAGES C CXX`. | GoogleTest still has a FetchContent fallback in `tests/CMakeLists.txt` if the vendored copy is missing; the vendored tree is present here. |
| One compiler toolchain per platform | Implemented | Single MSVC toolchain; vendored and vcpkg dependencies are MSVC-built. | None observed on Windows. |
| C++ requirements: RAII, `std::expected`, `std::span`, `std::string_view`, `std::filesystem`, `std::stop_token`, logic separated from widgets | Partially implemented | `Result<T>` is `std::expected` (`core/errors/Result.h`); `std::stop_token` appears in 14 files; engines and domain layer are widget-free. | `std::span` is used in 2 files, `std::string_view` in 4, `std::filesystem` in 1; the checklist is only sporadically followed. |

## 3. Qt architecture (PLAN 5)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Qt 6.12.1 LTS baseline; no automatic upgrades | Implemented | `find_package(Qt6 6.12 REQUIRED ...)`; installed tree is 6.12.1. | Exact patch is not pinned beyond the 6.12 minor; that matches PLAN's "later patch releases after regression testing" policy. |
| Widget architecture: QMainWindow, QSplitter, QStackedWidget, model/view, no widget-per-row | Implemented | `ui/shell/MainWindow` (QMainWindow, navigation rail, page stack, document `QTabBar`), `ui/workspace/DocumentWorkspace` (QSplitter, inspector tabs), table views for batch/findings. | None found. |
| Normal QPainter rendering, no custom GPU | Implemented | `PdfSpreadView`/`DocumentWorkspace` use Qt widgets and QPainter. | None found. |
| PDF rendering lazy and page-oriented | Implemented | `QPdfView` renders lazily; thumbnails are requested on a zero-delay timer; `PageCache` is wired as the thumbnail cache (`DocumentWorkspace.cpp:530,2344`) and as the print cache (`pdf/printing/PrintPipeline.cpp:170`). | Explicit cancellation of obsolete thumbnail renders is not demonstrated; the viewer's full-page cache is still QPdfView's internal one. |

## 4. Build and dependencies (PLAN 6-7)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| CMake >= 3.28, Ninja, C++23, presets, CTest | Implemented | `CMakeLists.txt:1`, `CMakePresets.json`, Ninja build tree, CTest registers 51 tests (all passing). | None. |
| Reproducible pinned dependency versions; no automatic fetch in a normal build | Partially implemented | `licenses/dependencies.json` pins qpdf 12.4.2, Tesseract 5.5.5, Leptonica 1.87.0, Qt 6.12.1, zlib 1.3.1, Minizip-ng 4.0.10; GoogleTest is vendored. | ONNX Runtime is `unpinned`; Qt is obtained from the online repository without a hash pin; the GoogleTest FetchContent fallback still exists in `tests/CMakeLists.txt`. |
| Repository includes dependency manifest, version records, build/packaging/testing/license-audit scripts | Implemented | `licenses/dependencies.json`, `tools/build/*.ps1`, `tools/package/*`, `tools/license-audit/*`, `tools/performance/*`, presets and CTest. | No dedicated dependency manifest outside the license manifest. |
| Windows flags (`/W4`, `/permissive-`, `/utf-8`, `/EHsc`, `/O2`), PDBs, ASan preset | Implemented | `cmake/CompilerOptions.cmake`; `windows-sanitized` preset uses `/fsanitize=address`. | `/std:c++23` comes from `CMAKE_CXX_STANDARD 23` rather than a literal flag. |
| No developer-specific absolute paths | Implemented | Dependency discovery is relative or `CMAKE_PREFIX_PATH`/`QT_ROOT` based. | None found. |
| qpdf responsibilities (inspect, optimize, merge, split, encrypt/decrypt, linearize, object streams) | Implemented | `PdfOperations`, `PdfCompressor`, `PdfMetadataEditor`, `PdfAttachmentInspector`, `DocumentOutline`, `PdfEncryption` (`pdf/security`), structure readers; `PdfEncryptionTest` passes (8 tests). | No bypass of DRM is attempted, as required. |
| qpdf worker-process boundary for expensive/unstable work | Partially implemented | `workers/process/WorkerProcess`, `services/ProcessingWorkerService`, `workers/execution/WorkerServer`; batch compression goes through `compressPdfWithWorkerFallback` (`MainWindow.cpp:438`); the worker registers `pdf-compress`, `ocr-text`, `ocr-searchable-pdf`, `text-export`, `accessibility-check`, and `knownOperations()` now lists all of them (`ProcessingWorkerService.cpp:58`). | Batch OCR/searchable-PDF still runs in-process via `BatchOperationProcessor` (`BatchPage.cpp:553`, `MainWindow.cpp:449`), not in the worker. Unfinished. |
| Tesseract OCR: text, words, boxes, confidence, segmentation | Implemented | `TesseractProvider` in `processing/ocr/OcrEngine.cpp` returns lines, words, normalized boxes, confidence, language. | None. |
| ONNX Runtime secondary OCR with versioned model packs | Partially implemented | `OnnxOcrProvider` implements the documented pack contract (`OnnxModelPack` load/validate, letterbox+normalize preprocessing, CTC-greedy and argmax decoding with real time-alignment word boxes), with an injectable `OnnxInferenceSession`; `OnnxProviderTest` passes **9/9** through a fake session; `models/onnx/README.md` defines the layout. | Environment-limited: the default build does not link ONNX Runtime (its static libraries would add hundreds of megabytes), and no reviewed model pack exists, so real inference is not exercised. Unfinished packaging work: provide a licensed pack and build with the runtime enabled. |
| Hybrid selection: automatic + manual, fast/balanced/accuracy | Partially implemented | `OcrEngineKind` (Automatic/Tesseract/Onnx), `OcrMode` (Fast/Balanced/Accuracy); automatic prefers Tesseract; the ONNX provider reports unavailable without a session. | No model pack ships, so only Tesseract is usable in practice; quality/layout/script-based selection is not real, and the modes only change Tesseract segmentation. Unfinished (needs the model pack above). |
| Image processing with QImage + Leptonica (rotate, deskew, grayscale, threshold, denoise, contrast, crop, resize) | Partially implemented | `processing/ocr/ImagePreprocessor` has grayscale, global/adaptive threshold, median denoise, contrast stretch, skew estimate, deskew (rotation), resolution normalization. | No automatic orientation detection, no cropping, no background cleanup; Leptonica is not used directly. |
| Archive/XML: Minizip-ng, Qt XML, no external entities, no script execution | Implemented | `formats/archive/ZipArchive` (path-traversal and size limits), `SecureXmlReader` (size/depth/entity limits); HTML is parsed without executing scripts. | None found. |

## 5. Core architecture (PLAN 8-9)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Layered architecture: presentation → services → domain → processing interfaces → adapters → native libs → filesystem/SQLite | Implemented | Directory-per-layer (`app`, `ui`, `services`, `core`, `formats`, `processing`, `pdf`, `batch`, `reader`, `workers`, `storage`) and `docs/architecture/overview.md`; UI does not implement processing. | None found. |
| Canonical document model with metadata, pages, paragraphs, headings, lists, tables, images, links, footnotes, captions, math, form fields, annotations, reading order, spans, geometry | Partially implemented | `core/domain/DocumentModel.h`: `BlockType` covers all listed kinds; `Block` has spans, bounds, reading order, provenance, confidence, source reference. | Formula and Caption are model types only; no adapter extracts math or detects captions. |
| Stable id, content, type, source location, geometry, reading order, provenance, confidence per object | Implemented | `ObjectId`, `Provenance`, `Confidence`, `Bounds`, `sourceReference` in `DocumentModel.h`. | Not every adapter populates every field (e.g. source coordinates). |
| Source preservation: original/extracted/normalized/user-modified/exported | Implemented | `Provenance` enum, value-type `Document`; originals stay on disk; remediation edits an in-memory copy with an undo log. | None found. |
| Consistent geometry: normalized coordinates, rotation, page sizes, crop, columns, text/image boxes | Partially implemented | `Bounds` keeps normalized and source rectangles; `Page` has size/rotation; multi-column reading is adapter-dependent. | Source-coordinate transforms are not consistently populated; multi-column reading order is heuristic. |
| Confidence: certain/probable/uncertain/human-reviewed; never present machine output as fact | Implemented | `Confidence`/`ConfidenceLevel`; accessibility findings carry confidence and review status; OCR correction marks reviewed words. | None found. |

## 6. PDF viewer (PLAN 10)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Open, render, navigate, thumbnails, search, select/copy text, zoom, fit page/width, continuous/single/two-page, bookmarks, outline, metadata, print, encrypted open | Partially implemented | `DocumentWorkspace` (QPdfView, search model, thumbnail strip, page spin, fit/zoom, layouts, print via `PrintPipeline`), `PdfSpreadView`, outline/bookmark panels, password prompt; `SpreadViewTest` covers spread navigation, shared search, keyboard navigation. | **In-place page rotation in the viewer is not supported**; the Rotate button hands the document to PDF tools instead (see below). Reading-mode controls are otherwise limited. |
| Page rotation | Partially implemented | `DocumentWorkspace::openRotationTools()` opens PDF tools with Rotate selected, adds the current document, suggests `<name>-rotated.pdf`, and appends a note that the original is not modified. | Rotation is not applied in the viewer. That is a deliberate hand-off, not a placeholder: `QPdfView` in Qt 6.12 exposes no page rotation, and rotating only the viewport would desynchronize text selection and search highlighting. |
| Viewer performance: visible pages first, bounded page cache, separate thumbnail cache, cancel obsolete jobs, large-page safety | Partially implemented | QPdfView lazy rendering; one-at-a-time thumbnails; `PageCache` is a tested byte-bounded LRU (128 MB default), used for thumbnails and printing. | The full-page viewer cache is QPdfView's; explicit cancellation of obsolete render jobs is not visible. |
| Navigation: page number, thumbnail, outline, search result, prev/next, keyboard, highlight | Implemented | Page spin, thumbnail list, outline panel, search model, next/previous actions, `ShortcutCatalog` bindings, search highlighting; `SpreadViewTest::keyboardNavigationWorks`. | None found. |

## 7. PDF operations (PLAN 11)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Page operations: merge, split, extract, reorder, rotate, delete, duplicate, insert blank, reverse, ranges, individual pages, crop | Implemented | `PdfOperationTypes` (10 page operations) and `PdfOperations`; all are in `PdfToolsPage` with `PagePreviewDialog` previews; `PdfEngineTest` (15 tests) exercises them against real qpdf. | None found beyond preview fidelity. |
| Change page labels where supported | Implemented | `PdfOperations::setPageLabels()` writes a `/PageLabels` number tree to a new file, then reopens the output with qpdf, checks the page count, and reads the labels back through `PageLabelReader` (range count and each range compared) before reporting success. `PdfToolsPage` exposes it as a page operation; `PageLabels` also reads and formats labels for the viewer and `AttachmentsTest` covers the reader. | No visual label preview beyond the resulting page list; non-contiguous custom styles are limited to what `PageLabelRange` models. |
| Metadata inspection/editing (title, author, subject, keywords, creator, producer, dates, language) and separate removal | Partially implemented | `PdfMetadataInspector`, `PdfMetadataEditor` (Info dictionary + XMP), `PdfToolsPage` Metadata tab, `PdfMetadataTest` (19 tests). | Document language is not a `PdfInfoField` (enum has 8 fields, no Language). Removal exists through the editor and compression options. |
| Password protection: open encrypted, encrypt output, user/owner passwords, remove encryption, never log passwords | Implemented | `pdf/security/PdfEncryption.{h,cpp}`, encryption/decryption controls in `PdfToolsPage`, `PdfEncryptionTest` (8 tests, passed). | Permission choices are exposed; credentials are never stored or logged. |
| Forms: detect AcroForm, inspect fields/types/values, write simple text/checkbox, identify XFA unsupported | Implemented | `PdfFormInspector` (field tree, types, XFA detection/refusal, text/checkbox writing), `FormsPanel`, `FormFillingTest` (6 tests). | Complex fields/XFA are refused rather than edited, as PLAN requires. |
| Annotations: display/preserve; warn when affected; authoring (highlight, underline, strikeout, notes, text, shapes, stamps) | Implemented (beyond plan) | `PdfAnnotationInspector`, `AnnotationsPanel`, `PdfAnnotationWriter` (Highlight, Underline, StrikeOut, TextNote, FreeText, Square, Circle, Ink) wired into `DocumentWorkspace`; `AnnotationWriterTest` (6 tests). | No Stamp annotation. |
| Digital signatures: detect fields, identify signed docs, warn before modification, disclose invalidation, no trust claim | Partially implemented | `SignatureInspector` collects `/Sig` fields, `/ByteRange` coverage, signer/reason/time; `signedPdfModificationWarning()`; `SignaturesPanel`; annotation writing refuses signed input unless invalidation is explicitly allowed. | No certificate-chain or cryptographic verification (documented). Compression and page operations do not surface a signature warning themselves. |
| True redaction: remove content/searchable text/overlapping objects/images, preserve unrelated content, verify unrecoverable; otherwise mark unavailable | Implemented (with documented limits) | `pdf/redaction/PdfRedactor` does content/text/image/vector/annotation/form/outline removal, optional metadata removal, and multi-pass verification with qpdf and Qt PDF; controls exist in `PdfToolsPage` (Security tab); `RedactionTest` (5 tests). | Some content classes (patterns, XFA, JS, embedded files, text-as-outlines) are documented out of scope; it is not a certified redaction standard. |

## 8. PDF compression (PLAN 12-13)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Pre-compression inspection and estimated optimization report | Partially implemented | `PdfMetadataInspector` reports encryption, XMP, attachments, etc.; the tools page shows input size and engine. | No dedicated "what will be optimized" estimate before execution. |
| Lossless structural optimization (default), qpdf, no intentional image quality loss | Implemented | `CompressionSettings::Lossless` → qpdf writer with object streams, Flate recompression, level 9. | None. |
| Balanced image optimization, JPEG quality 85 | Partially implemented | Preset exists with quality 85 and suggested DPIs; `summary()` says qpdf does not apply them. | qpdf does not touch embedded images (explicit comment in `PdfCompressor.cpp:364`); Balanced is effectively structural-only unless Ghostscript is used. |
| Small-file optimization (JPEG 70-80, thresholds) | Partially implemented | `SmallFile` preset (quality 75, DPIs) exists. | Same limitation: the qpdf backend ignores image settings. |
| Maximum compression via user-installed Ghostscript with profiles | Implemented | `Maximum` → Ghostscript backend; `ghostscriptArguments()` builds downsample/JPEG/metadata/linearize options; the executable is user-selected and never bundled. | Ghostscript is not installed on this machine, so this backend was not executed here. |
| Web optimization / linearization with explanation | Implemented | Linearize toggle and status text in `PdfToolsPage`; qpdf `setLinearization`. | None. |
| Custom compression (quality, DPIs, object streams, recompression, linearization, metadata) | Implemented | `CompressionSettings` custom fields validated and exposed. | Image fields only take effect with Ghostscript. |
| Compression report (sizes, delta, percent, images, settings, lossy, validation, larger-output honesty) | Implemented | `CompressionReport::{sizeSummary,percentSummary,imageSummary,toPlainText}`; never claims a reduction when the output is larger. | Image counts are "not reported by the engine" for Ghostscript and 0 for qpdf. |
| Safeguards: separate output, validate, page count, dimensions, opens, preserve bookmarks/links/forms/annotations, signature warning, before/after comparison | Partially implemented | `CompressionRequest::validate()` rejects input==output; `PdfValidator` checks existence/open/page count/page sizes; `PagePreviewDialog` shows page sequence. | No explicit bookmark/link/form/annotation preservation check, no signature-invalidation warning in the compression path, and no visual before/after image comparison. |

## 9. OCR and reconstruction (PLAN 14)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Pipeline: extraction, normalization, orientation, deskew, layout, engine choice, recognition, boxes, confidence, model, export | Partially implemented | `OcrPage` renders PDF pages, `ImagePreprocessor`, `OcrEngine`, `OnnxOcrProvider`, `OcrCorrection`, `SearchablePdfWriter`, worker OCR handlers (`ocr-text`, `ocr-searchable-pdf`). | No orientation detection, no layout-analysis stage, no document-model reconstruction from OCR; the ONNX provider has no model pack in the default build. Unfinished.
| Preprocessing: orientation, deskew, rotation, noise, contrast, grayscale, adaptive threshold, background cleanup, crop, resolution normalization; keep original | Partially implemented | Grayscale, global/adaptive threshold, median denoise, contrast stretch, skew estimate, deskew/rotation, resolution normalization; the original image is kept. | No orientation detection, cropping, or background cleanup. |
| OCR output: text, words, lines, paragraphs, boxes, confidence, language, reading order | Partially implemented | Words, lines, boxes, confidence, language, aggregated text. | No paragraph structure or explicit reading-order reconstruction. |
| Modular language packs for 8 priority languages; no auto-download | Implemented | `LanguagePacks` (priority codes, discovery, header validation, offline import), `LanguagePackPanel`; only `eng.traineddata` is committed. | Others are user-installed, as required. |
| Searchable PDFs with invisible text layer preserving appearance; inspect/correct before export | Implemented | `SearchablePdfWriter` (image + render-mode-3 text, validation, warnings); OCR page exports one page, batch exports multi-page; correction UI precedes export. | GUI export is single-page; multi-page is batch/worker only. |
| OCR correction: side-by-side, highlighted regions, confidence, keyboard nav, edit, region reprocess; never silently guess | Implemented | `OcrCorrection` (original, edits, review flags, change log), `OcrPage` word navigation/split/merge/delete/review and region reprocess. | None found. |

## 10. Accessibility (PLAN 15)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| PDF inspection: title, language, tagged structure, headings, reading order, alt text, tables, link descriptions, embedded fonts, form labels, metadata, text quality | Partially implemented | `AccessibilityEngine` (8 document rules), `PdfStructureReport`/`PdfStructureTree` (10 structure checks), `ContrastAnalyzer`; the structure tree and findings are shown in `DocumentWorkspace`'s Structure tab; `docs/accessibility/rules.md` documents each rule. | Embedded-font and metadata checks are not structure rules; reading order is stored but not analyzed in the model. |
| Visual accessibility: contrast, color dependence, text size, image readability, layout complexity, hierarchy; human-judgment items marked review | Partially implemented | WCAG 2.2 contrast ratio, large-text thresholds, image color estimation; ambiguous cases produce "Needs review". | Color dependence, image readability, layout complexity, and visual hierarchy are not evaluated. |
| Findings include rule id, description, severity, location, evidence, explanation, remediation, confidence, review status | Implemented | `core/domain/AccessibilityFinding.h`; documented in `rules.md`; `AccessibilityPage` shows and filters them. | None found. |
| Reference WCAG 2.2, PDF/UA, ISO, Section 508; never claim certification | Implemented | Contrast follows WCAG 2.2; docs state no certification; `PdfStructureReport::claimsPdfUaCertification()` is always false. | ISO standards are not referenced in detail. |
| Remediation: title, language, alt text, heading hierarchy, table headers, link descriptions, contrast, reading order; previewable and reversible | Partially implemented | `RemediationEngine` + `RemediationDialog` (before/after proposals, preview on a copy, selective apply, undo), and `PdfRemediationWriter` writes verified remediations back to PDF (`PdfRemediationWriterTest`, 4 tests). | Contrast adjustment and reading-order reconstruction are not offered. |

## 11. Office and other formats (PLAN 16-17)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| DOCX: paragraphs, headings, lists, tables, images, links, metadata, alt text, reading order, comments | Partially implemented | `DocxAdapter` (structure, headings, lists, tables, hyperlinks, image references + alt text, metadata). | Comments are not extracted. |
| XLSX: workbook/worksheet, values, formulas, shared strings, merged cells, dimensions, hidden sheets, tables, links, images, accessibility | Partially implemented | `XlsxAdapter` (sheets incl. hidden, shared strings, formulas as text, merged spans, hyperlinks, tables). | Embedded drawings/images are not extracted (documented). |
| PPTX: slides, titles, text boxes, shapes, images, notes, reading order, alt text, metadata | Partially implemented | `PptxAdapter` (slide order, titles, text, image references + alt text, speaker notes). | Shape geometry is not modeled. |
| ODF: ODT, ODS, ODP reusing ZIP+XML | Implemented | `OdfAdapter` through `OfficePackage`/`SecureXmlReader`. | Layout is not rendered. |
| Office rendering via optional user-installed LibreOffice; do not bundle; explain limits otherwise | Implemented (optional) | `LibreOfficeConverter` and `OfficeRenderAdapter` are compiled and unit-tested (`LibreOfficeConverterTest`, 8 tests); Settings exposes the path; `DocumentWorkspace` offers "Convert this Office document to PDF with LibreOffice" and validates the output; the UI explains unavailability. | `OfficeRenderAdapter` is not registered in the format registry (the UI uses `LibreOfficeConverter` directly). No LibreOffice is bundled; none was verified installed here. |
| Format table (PDF, PNG, JPEG, TIFF, BMP, SVG, EPUB, HTML, Markdown, TXT, CSV, TSV, XML, JSON, YAML, RTF) | Implemented (with limits) | `FormatDetector` + registered adapters cover every listed format: SVG through `ImageAdapter` when Qt Svg is present; RTF through `TextAdapter`'s minimal RTF parser (`parseRtf`), and `docs/formats/support-matrix.md` now lists RTF. | RTF is plain-paragraph extraction only and does not reproduce formatting. TIFF depends on a Qt TIFF image plugin, which this Qt build lacks. |
| Every adapter advertises real capabilities; no false editability | Implemented | `AdapterCapabilities` with notes; no adapter advertises write-back. | None found. |

## 12. Reader environment (PLAN 18)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Reading modes: original layout, reflowable, single/multi-column, focused, full-screen, distraction-free | Partially implemented | Original layout in `DocumentWorkspace`; reflow in `ReaderPage`; focus mode, full-screen, reading ruler. | Single-column is the only reflow mode; no multi-column reflow. |
| Typography: font size, line height, margins, paragraph spacing, text width, alignment | Partially implemented | `ReaderPage` has font, size, line height, margin, text width, paragraph spacing. | No alignment control. |
| Interface uses Noto Sans; document keeps original typography in original-layout mode | Partially implemented | `ThemeManager` loads four Noto Sans faces and sets the application font. | A `QLabel#monospace` style uses Cascadia Mono/Consolas, a real exception to "Noto Sans throughout". |
| Visual accessibility: light/dark/high-contrast, adjustable backgrounds/foregrounds, focus line, reading ruler, reduced clutter, keyboard navigation | Partially implemented | Light/dark/high-contrast themes tested; reading ruler, focus mode, keyboard navigation. | No user-adjustable reading background/foreground colors; the "focus line" is focus mode rather than a movable focus line. |
| Bookmarks, annotations, search, TOC, position restoration, selection, copy, printing, local TTS | Implemented | `BookmarkService`, reader notes, `ReaderSearch` (literal/whole-word/regex), TOC combo, reading-position persistence, copy, print, `SpeechController` (Windows SAPI with voice, rate, and sentence navigation). | TTS is Windows-only and reports unavailable elsewhere. |

## 13. Batch (PLAN 19)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Add files/directories, recursive scan, filtering, duplicate detection, reorder, pause/resume/cancel, retry, remove failed, save config | Implemented | `BatchQueue` (`addFile(s)`, `addDirectory`, `contains`, `move`, `retryFailed`, JSON save/load), `BatchScheduler` (pause/resume/cancel/retry), `BatchPage` (save/load). | None found. |
| Per-job input, operation, output, config, progress, status, error, validation | Implemented | `BatchItem` fields; `BatchOperationProcessor` writes to a temp file, validates, and renames. | None found. |
| Recovery: interrupted detection, safe restart, checkpointing, partial cleanup, reports | Implemented | `BatchRecovery` journal (interrupted-run detection); `BatchReport` Markdown/JSON; partial outputs are removed on failure; `BatchQueueTest`/`BatchOperationsTest`. | Checkpointing within a single item is not implemented. |
| Resource controls: max concurrency, memory budget, max image resolution, max time, OCR engine, naming pattern | Partially implemented | Concurrency limit (`BatchScheduler::setConcurrency`), OCR engine via the operation, output naming. | No memory budget, image-resolution cap, or processing-time limit in the scheduler. |

## 14. UI and visual system (PLAN 20-23)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Professional native look; no web-dashboard styling | Implemented (subjective) | Native Qt Widgets shell, restrained QSS (`resources/themes/*.qss`), no decorative shapes/gradients/charts. | Visual judgment is subjective; there is no screenshot evidence in the repo. |
| Noto Sans, no full-capitalized text, no small caps, sentence case | Implemented | Fonts embedded (`resources/fonts`); `AccessibilitySmokeTest::visibleLabelsAvoidFullyCapitalizedWords`; grep of QSS for `text-transform`/`font-variant`/`small-caps`/`letter-spacing` found none, and a spot grep for fully-uppercase string literals found only acronyms such as "JSON". | Monospace label exception noted above. |
| Light `#FFFFFF`/`#111111`; dark `#000000`/`#FFFFFF`; cobalt accent; no green/violet/purple accent system | Implemented | `light.qss` (`#FFFFFF`, `#111111`, accent `#1F4FD8`), `dark.qss`, `ThemeManager` palettes; GUI theme tests assert white/black canvases. | A yellow accent exists only in the high-contrast theme (intentional, WCAG-driven). |
| Prohibited decoration (dots, shapes, gradients, beige, fake progress, placeholder controls, unexplained icons, inconsistent spacing) | Partially implemented | No decorative shapes, gradients, or charts found in QSS or code; the rotation control is functional and the cancel shortcut is registered. | The shortcut reference still lists `save` and `saveAs`, which are not registered to any action. Unfinished. |
| Main layout: nav rail, canvas, collapsible contextual inspector, home, workspaces, settings | Implemented | `MainWindow` navigation rail + page stack, document tab bar; `DocumentWorkspace` splitter with collapsible inspector tabs; all workspaces exist. | The inspector is a tab widget rather than a separately collapsible dock; acceptable but not the exact sketch. |
| Home: open document/folder, batch, recent, collections, quick PDF ops; not meaningless cards | Implemented | `HomePage` (recent list, collections column, actions). | None found. |
| Settings: only real settings | Partially implemented | `SettingsPage` exposes appearance, reading, OCR engine/mode/language packs, PDF processing, compression, batch concurrency, page-cache budget, Ghostscript, LibreOffice, diagnostics, settings backup, and a keyboard-shortcut reference table with conflict detection. | The shortcut section is a reference only (no rebinding); no storage or accessibility-specific sections (PLAN 22.7 lists them). |
| Keyboard shortcuts (open, save, save as, search, next/prev page, zoom, fit, OCR, batch, cancel, settings) | Partially implemented | `ShortcutCatalog` defines all of them; `MainWindow` registers next/prev, zoom, fit, OCR, batch, cancel (`cancelOperation` → `cancelRunningOperation`), settings; open/print/close/search-all/tab-switch set shortcuts directly. | `save` and `saveAs` are still defined but not registered to any action; the catalog's `search` (Ctrl+F) is not the `Ctrl+Shift+F` search-all action in the menu. Unfinished. |
| Drag and drop: files, multiple files, directories, archives | Partially implemented | `MainWindow::dragEnterEvent/dropEvent`; `MainWindowTest::dragAndDropIsAccepted`. | Archive files are not extracted on drop. |
| Application accessibility: keyboard-only, screen readers, focus indicators, accessible names, tab order, high contrast, scalable, automation identifiers | Partially implemented | Extensive `setAccessibleName/Description`, high-contrast theme, keyboard navigation, DPI-aware manifest. | No explicit automation identifiers beyond Qt accessible names; no screen-reader test evidence. |

## 15. Memory and performance (PLAN 24)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Idle memory ~50-80 MB private working set | Partially implemented | The rebuilt portable package's GUI smoke test reported about 71 MB private memory. The earlier benchmark recorded private bytes 55.6-57.9 MB and working set 112.7-116.9 MB (`docs/development/performance.md`, `tests/performance/results/20261207-163620-windows-release.txt`). | Private memory is inside the target; the recorded working set exceeded the 80 MB reading. Both numbers are honest and neither was re-measured by this audit. |
| Document memory: no full-page loading, bounded caches, release buffers, no copies, memory mapping, streaming archives, avoid conversion | Partially implemented | QPdfView renders lazily; image blocks keep references; OCR bounds image dimensions; `PageCache` is byte-bounded with LRU. | No memory mapping in first-party code (`MapViewOfFile`/`mmap` absent); adapters materialize pages and text into the `Document` value; archives read entries into memory. |
| Separate PDF/thumbnail/OCR/structure/temp caches, LRU, ~128 MB configurable | Partially implemented | `PageCache` (tested LRU, 128 MB default, stored `performance/cacheBudgetMb` setting) backs thumbnails and printing; separate instances are possible. | Only one cache class exists; OCR and structure caches are absent. |
| OCR memory: load on demand, one worker, unload idle models, bound dimensions, tile large pages | Partially implemented | One Tesseract provider, image normalized to a max dimension, OCR on a worker thread. | No model unloading or tiling strategy; only one engine exists. |
| No expensive work on the GUI thread; progress, cancel, errors, limits, recovery | Implemented | OCR on `QThread`, PDF tools on `std::thread`, batch on `QThreadPool`, search indexing on `std::jthread`, worker process available; cancellation via atomics/`stop_token`. | Worker memory limits are now applied on Windows (section 16), but only the worker is covered. |
| Benchmarks: cold/warm startup, idle memory, PDF open, first page, navigation, OCR, compression, batch, cache, peak WS on a reference machine + public corpus | Partially implemented | `tests/performance` benchmarks for startup, memory, and large document; recorded results with a machine description. | No OCR throughput, compression throughput, or batch benchmarks; no public test corpus; custom harness instead of Google Benchmark. |

## 16. Worker architecture (PLAN 25)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| GUI → QProcess → worker, same C++ compiler, stdin/stdout framed protocol, no TCP | Implemented | `workers/process/WorkerProcess` (QProcess), `workers/protocol/MessageProtocol` (8-byte big-endian length + UTF-8 JSON, version 1, 64 MiB frame cap), `workers/execution/WorkerServer`. | None in the protocol itself. |
| Worker covers PDF, OCR, image, Office, batch | Partially implemented | Worker handlers: `echo`, `capabilities`, `text-export`, `accessibility-check`, `pdf-compress`, `ocr-text`, `ocr-searchable-pdf`; `WorkerProtocolTest` (7 tests) passes. | No image, Office, or batch operations in the worker; the GUI submits only compression to it, and batch OCR still runs in-process. |
| Default one heavy worker, limited parallelism, explicit memory/time limits | Implemented (Windows) | `WorkerProcess` creates a Windows Job Object, sets `JOB_OBJECT_LIMIT_ACTIVE_PROCESS` (limit 1, so the worker cannot spawn children), `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, and an optional `JOB_OBJECT_LIMIT_PROCESS_MEMORY`; assigns the process to the job; startup and job timeouts exist. `WorkerProcessLimitsTest` **3/3 passed** (job with default limit, configurable memory limit, shutdown without orphan). | Non-Windows platforms have no job isolation (the code returns "not available"). No reduced privileges or filesystem restriction. |
| Versioned JSON headers with binary file references; request/response fields | Implemented | `Request` (job id, operation, input, output, parameters, version) and `Response` (job id, status, progress, result, error); large binaries travel as paths, never base64. | None found. |

## 17. Storage (PLAN 26)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| SQLite for recent, sessions, jobs, presets, metadata, bookmarks, prefs, collections, cache metadata; prepared statements, FKs, transactions, migrations, WAL, integrity | Implemented | `storage/database/Database.cpp`: WAL, `foreign_keys=ON`, `BEGIN IMMEDIATE` migrations with pre-migration backup, `PRAGMA user_version`, `integrity_check`, tables for recent documents, settings, jobs, bookmarks, collections, membership, reading positions; `SearchService` adds an FTS5 index in `search-index.sqlite`; `DatabaseTest` (11 tests) and `SearchServiceTest` (9 tests). | No separate processing-preset or cache-metadata tables (settings cover presets). |
| Filesystem for real documents; no large blobs in SQLite | Implemented | Documents stay on disk; the database stores paths and small records. | None found. |
| Portable mode marker and layout (`portable.flag`, data/cache/logs/models/licenses) | Implemented | `AppPaths` resolves portable vs per-user paths; `portable.flag` is in the package; `--portable`/`--data-dir`. | The shipped package already contains `data/averunie.db`, `data/search-index.sqlite`, and `data/logs/averunie.log` instead of an empty data tree (packaging hygiene). |
| Database integrity: backup before migration, recovery, safe shutdown, transactional updates, corruption detection, exportable settings | Implemented | `Database` backup/integrity; `Application` renames a corrupt database aside; `SettingsBackup` (backup/restore/reset) with `SettingsBackupTest` (7 tests). | None found. |

## 18. Security (PLAN 27)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| PDF: no embedded JS, no auto external links, validate structures, malformed objects, recursion limits, image limits, bounded decompression | Implemented | Qt PDF/qpdf parsers; no JS engine linked; form/tree depth caps (`PdfStructureTree` depth 64 / 20k elements, signature field depth 64); redaction form depth cap; `PdfValidator`; `MalformedDocumentsTest` (8 tests). | Image-dimension and decompression limits are largely delegated to Qt PDF/qpdf rather than enforced by Averunie. |
| Archive: path traversal, unsafe paths, nesting, total size, file count, compression ratio, no overwrite | Implemented | `ZipArchive` limits (10k entries, 256 MiB/entry, 1 GiB total) and `isSafeEntryPath`; malformed-document corpus covers traversal and compression bombs. | Suspicious compression-ratio detection is implicit in the total-size cap. |
| XML: no external entities/resources, reject unsupported entities, bound size/depth | Implemented | `SecureXmlReader` (32 MiB part, depth 256, entity rejection); fuzz corpus includes `external_entity.xml`, `deep_nesting.xml`. | None found. |
| Temporary files: app-owned dir, unpredictable names, restricted permissions, cleanup, no passwords in logs | Implemented | `AppPaths::temporaryDirectory` removed on shutdown; UUID temp names in compression; password fields are never logged. | Per-file permission hardening on Windows is delegated to the OS/AppData ACL. |
| External processes: no shell string construction, separate args, validate outputs, time limits, sanitize diagnostics | Implemented | `QProcess::setProgram/setArguments` for Ghostscript and LibreOffice; output validation; bounded stderr (64 KiB) in compression; LibreOffice conversion options carry timeouts. | Timeouts are not uniformly enforced for every external tool. |
| Worker isolation: reduced privileges, Job Object, no network, restricted FS, terminate unresponsive | Partially implemented | On Windows the worker now runs inside a Job Object (single active process, kill-on-close, optional process-memory cap), has no network code, and is terminated gracefully then killed after a timeout. | No reduced privileges and no filesystem restriction; the Job Object is Windows-only and the non-Windows path is a no-op. |

## 19. Export (PLAN 28)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Formats: searchable PDF, original-image PDF, accessible HTML, text, Markdown, EPUB, DOCX, CSV, extracted images, page images, OCR text, accessibility/processing reports | Partially implemented | `ExportFormat`: PlainText, Markdown, AccessibleHtml, Csv, Json, AccessibilityReport, Pdf, Epub, Docx (`DocumentExporter`); searchable PDF via `SearchablePdfWriter`; OCR text; reports via `BatchReport`. | No original-image-only PDF option, no extracted-images export, no per-page image export; JSON is an extra not listed in PLAN. |
| Conversion integrity report: preserved, modified, unsupported, lost formatting, uncertain, warnings | Implemented | `ContentSummary`, `UnsupportedFeature`, `warnings`, `ValidationStatus` in `ExportTypes.h`; populated by the exporter and printed by the CLI. | None found. |
| Output validation before success | Implemented | `ValidationStatus`; the exporter checks the written file; searchable PDF and batch outputs are reopened and checked. | None found. |

## 20. CLI (PLAN 29)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Headless CLI sharing the same services/engines | Implemented | `cli` links `averunie_formats`, `averunie_processing`, `averunie_pdf`, `averunie_batch`; `Commands.cpp` calls the same engines as the GUI. | None found. |
| Subcommands: inspect, pdf inspect/compress/split/merge, ocr, accessibility check, batch | Implemented | `inspect`, `text`, `export`, `accessibility check`, `pdf compress/split/extract/merge/rotate`, `ocr`, `batch`. | `pdf inspect` is not a subcommand (inspection is `inspect`); text extraction is through the canonical model rather than `pdf extract-text`. |
| JSON + human output, exit codes, progress, cancellation, batch, config files, validation, errors | Implemented | `--json` throughout, `CliOutput` (`ExitCode`: 0/1/2/3/130), SIGINT cancellation, `batch --config`, input validation. | Progress output is limited; cancellation is cooperative. |

## 21. Testing (PLAN 30)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Unit tests for models, metadata, compression config, OCR handling, geometry, accessibility rules, format ID, storage, export | Implemented | 38 unit test files / suites covering these areas (including the new ONNX provider suite); all 51 CTest entries passed in this audit. | Geometry transformations are covered indirectly rather than by a dedicated suite. Unfinished. |
| Integration tests: PDF open/render/compress/OCR/searchable/Office/batch/export/portable | Partially implemented | `PdfEngineTest` (15), `FormFillingTest` (6), `OfficeDocumentIntegrationTest` (14), `BatchOperationsTest` (10, 1 skipped), `SearchablePdfWriterTest`, `PrintPipelineTest` (7). | No portable-storage integration test and no end-to-end GUI/batch test. |
| Regression corpus of real-world documents (all legally redistributable) | Partially implemented | `tests/corpus` has 6 committed fixtures plus runtime-generated PDF/DOCX/XLSX/PPTX/ODT/EPUB/PNG; `CorpusDocumentsTest` (3 tests) opens each through the registry; every file's origin/license is documented. | It is a small synthetic/sample corpus, not scanned textbooks, multi-column, mathematical, encrypted, large, or multilingual real-world documents. |
| OCR evaluation (CER/WER/layout/box/language accuracy) | Partially implemented | `tests/evaluation/OcrAccuracyTest.cpp` measures CER, WER, and box IoU on four rendered samples at 12/18/24 pt and 96/150 DPI. Measured here: CER 0.0000 in 23 of 24 cases, worst CER 0.0172 / WER 0.0833 (table columns, 24 pt); IoU 0.602-0.683. | Synthetic clean renders only, English only; no layout-detection or language-specific accuracy metric; no scanned-document corpus. |
| PDF compression evaluation (size, quality, text/page/metadata/bookmark/annotation/form/signature preservation) | Partially implemented | `PdfEngineTest` checks lossless size, balanced non-lossiness, validation. | No visual-quality or preservation metrics. |
| Accessibility evaluation with positive/negative/edge cases per rule | Partially implemented | `AccessibilityEngineTest` (9), `ContrastAnalyzerTest` (8), `PdfStructureTest` (18), `RemediationEngineTest` (6). | Not every rule has positive/negative/edge coverage; no known-limitations fixture per rule. |
| GUI testing: keyboard, resize, high DPI, dark/light, large docs, dialogs, cancellation, errors | Partially implemented | Seven Qt Test suites, all passing: MainWindow, ThemeManager, AccessibilitySmoke, HighContrastTheme, SpreadView (keyboard), SecurityTools (security tab controls, qpdf availability, encrypt/decrypt round trip, redaction confirmation, permission mapping; 7/7), PDF workspace. | No high-DPI, large-document, dialog, cancellation, or error GUI tests. Unfinished. |
| Fuzzing: PDF boundaries, XML, ZIP, image decoders, OCR normalization | Partially implemented | `tests/fuzz` targets for zip, xml, detect, text with a corpus; MSVC deterministic driver and Clang libFuzzer. | No image-decoder or OCR-normalization targets; no PDF-structure fuzzer beyond magic-byte detection. |

## 22. Licensing (PLAN 31)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Main license GPL-3.0-or-later | Implemented | `LICENSE`, `licenses/application/LICENSE`. | None. |
| Qt notices, LGPL/GPL texts, source info, dynamic linking | Implemented | Qt license texts under `licenses/qt`; Qt DLLs deployed by `windeployqt` (dynamic linking, as PLAN prefers). | Source-offer text for Qt is not packaged as a written notice; no static-only request was found. |
| Dependency policy table | Implemented | `licenses/dependencies.json` and `SBOM.md` match the PLAN policy (Qt, qpdf, Tesseract, Leptonica, ONNX, SQLite, Minizip-ng, Noto Sans, Ghostscript, LibreOffice) with versions recorded for qpdf/Tesseract/Leptonica. | ONNX Runtime remains `unpinned`; no ONNX model-pack audit because no pack exists. |
| Explicit exclusions (proprietary SDKs, unclear licenses, AGPL, commercial engines, unlicensed models/fonts, foreign toolchains) | Implemented | No such dependency is linked; Ghostscript/LibreOffice are external only. | ONNX model licensing cannot be assessed until a pack exists. |
| License automation and SBOM; CI rejects unapproved deps | Partially implemented | `tools/license-audit/collect-licenses.ps1`, `manifest.json`, generated `SBOM.md`/`dependencies.json`; the package carries them. | No CI step that rejects unapproved dependencies was found. |

## 23. Packaging and distribution (PLAN 32)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Windows portable ZIP with exe/worker/cli, Qt DLLs, plugins, engines, models, fonts, licenses, data/cache/logs, `portable.flag`, README | Implemented | `tools/package/package-windows.ps1`; `dist/Averunie-x64-portable.zip` and its extracted tree exist. The package has `Averunie.exe`, `AverunieWorker.exe`, `averunie-cli.exe`, Qt DLLs and plugins (no TLS/network-information plugins), fonts, licenses, models, themes, README, `Averunie.exe.manifest`, and `portable.flag`; the rebuilt package was smoke-tested (OCR, compression, GUI). | No `engines/` directory (qpdf/Tesseract are statically linked); the package ships a populated `data/` and `logs/`; `Qt6Network.dll` is present because Qt PDF imports it. The manifest is external rather than embedded (environment-limited toolchain). |
| Portable guarantees: no admin, installer, system config, registry, portable data, no network | Implemented | `AppPaths` portable mode; manifest `asInvoker`; no registry use. | Populated data/logs in the archive are a cleanliness issue, not a functional violation. |
| Linux: portable archive, AppImage where practical, distro packages later | Partially implemented | `tools/package/package-linux.sh` and `linux.yml` exist. | Not verified on this machine; no AppImage. |
| macOS: bundle, ZIP, signing/notarization options | Partially implemented | `MACOSX_BUNDLE` target, `tools/package/package-macos.sh`, `macos.yml`. | Not verified on this machine; signing/notarization is not configured. |
| Equivalent core functionality on all platforms | Partially implemented | The code is portable C++; speech is Windows-only. | Linux/macOS were not built or tested; TTS reports unavailable outside Windows. |

## 24. Repository structure (PLAN 33)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Modular tree matching the specified layout | Partially implemented | All top-level modules exist (`app`, `core`, `document`, `formats`, `processing`, `pdf`, `reader`, `batch`, `storage`, `workers`, `cli`, `ui`, `resources`, `tests`, `tools`, `docs`, `licenses`). | Several specified subdirectories are absent or collapsed: `cmake/dependencies`, `cmake/packaging`, `cmake/compiler` (two flat `.cmake` files instead); `core/jobs`; `document/*` beyond detection; `formats/` uses `office`/`text` instead of `docx`/`xlsx`/`pptx`/`html`/`markdown`/`csv`; `reader/` is not split into rendering/typography/navigation/accessibility; `storage/cache` absent; `workers/execution` exists. |
| Clear class responsibilities; no huge classes/files, no circular deps, no processing in UI | Partially implemented | Engines are separate libraries; dependencies point downward. | `ui/workspace/DocumentWorkspace.cpp`, `ui/reader/ReaderPage.cpp`, `ui/ocr/OcrPage.cpp`, and `pdf/redaction/PdfRedactor.cpp` are very large files. |

## 25. Roadmap stages (PLAN 34)

| Stage | Status | Evidence | Gaps |
|---|---|---|---|
| 1 Foundation | Implemented | `app/`, `ui/shell`, `ui/theme`, `document/detection`, `core/logging`, `core/errors`, `storage/`, `AppPaths`. | None found. |
| 2 PDF foundation | Partially implemented | Viewer, search, thumbnails, print, metadata inspection, password prompt, worker, page-label display. | In-place viewer rotation remains missing; the viewer hands rotation to PDF tools. |
| 3 PDF operations | Implemented | All page operations (including page-label writing with read-back), compression, validation, metadata editing UI, encryption/decryption UI, redaction UI. | Compression safeguards are partial. |
| 4 OCR | Partially implemented | Tesseract, the tested ONNX provider (injected sessions), QImage preprocessing, language packs, correction, boxes, searchable PDF, worker OCR operations. | No ONNX model pack or linked runtime in the default build; no Leptonica preprocessing; no orientation detection. Unfinished (the pack is environment-limited). |
| 5 Accessibility | Partially implemented | 8 model rules, 10 structure checks, contrast, remediation previews/undo, PDF remediation writing, report export, structure UI. | Reading-order analysis, contrast remediation, and some remediation actions are missing. |
| 6 Document ecosystem | Implemented | All adapters registered; support matrix documents limits; Office/EPUB integration tests pass. | Comments in DOCX and images in XLSX are not extracted. |
| 7 Reader and batch infrastructure | Implemented | `ReaderPage`, `BatchPage`, catalog operations, recovery, reports. | Batch resource limits are partial. |
| 8 Distribution | Partially implemented | Portable Windows package rebuilt and smoke-tested; license inventory; release docs; tests. | License audit has an unpinned ONNX entry and no CI rejection (unfinished); Linux/macOS are unverified (environment-limited). |
| 9 Quality and expansion | Partially implemented | Benchmarks, static analysis, malformed-document tests, redaction/annotation/encryption work, OCR evaluation. | Real-world corpus, multilingual OCR, and broad performance evaluation are missing. |

## 26. Release requirements (PLAN 35-36)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Initial release: native UI, PDF viewer, page ops, compression, OCR, searchable PDF, basic accessibility, image processing, Office inspection, conversion, batch, storage, portable Windows, CLI, documentation, license inventory | Partially implemented | Every bullet has some implementation (see the sections above), and the portable package exists. | "Image processing" is OCR-only; license inventory has an unpinned ONNX entry; searchable PDF in the GUI is single-page. |
| Do not falsely represent advanced Office rendering, complete PDF/UA validation, true redaction, or annotation editing | Implemented | README, CHANGELOG, `rules.md`, and the support matrix disclaim these; no UI shows PDF/UA certification. | README/CHANGELOG and the support matrix now describe annotation authoring, redaction, RTF, and LibreOffice integration; remaining drift is narrower (in-place rotation is still listed as a limitation). |
| Final product: comprehensive PDF, broad formats, multilingual OCR, reconstruction, accessibility, remediation, reading, batch, conversion, compression, efficiency, offline, cross-platform, extensible | Partially implemented | Many capabilities exist; architecture is extensible. | Multilingual OCR, reconstruction, cross-platform verification, and several PDF/accessibility features are still missing. |

## 27. Non-negotiable engineering rules (PLAN 37)

| Rule | Status | Evidence |
|---|---|---|
| 1 C++23 only | Implemented | `CMAKE_CXX_STANDARD 23`; all first-party code is C++. |
| 2 Qt 6 Widgets only for UI | Implemented | All UI is Qt Widgets; no QML/Quick. |
| 3 CMake and Ninja | Implemented | `CMakePresets.json`, Ninja build tree. |
| 4 No Rust/Go/Java/C#/Slint/Electron/Tauri/web frontend | Implemented | None present. |
| 5 No mixed compiler toolchains | Implemented | MSVC-only on Windows. |
| 6 No unnecessary dependencies | Partially implemented | Third-party set is small; ONNX is optional; SQLite/zlib/Minizip-ng/GoogleTest are vendored. |
| 7 No unnecessary global toolchains | Implemented (this build) | Build uses MSVC and project-local `.deps`. |
| 8 No unclear-license bundles | Partially implemented | Ghostscript/LibreOffice are not bundled; ONNX Runtime is unpinned and unlinked. |
| 9 No mandatory network | Implemented | No network module in first-party source. |
| 10 No uploading documents | Implemented | No network code. |
| 11 No embedded scripts | Implemented | No JS engine; XML entity resolution disabled. |
| 12 No silent source modification | Implemented | Separate outputs, input != output validation. |
| 13 No false format-support claims | Implemented | Support matrix is explicit about limits and now documents RTF and LibreOffice. |
| 14 No false accessibility certification | Implemented | Disclaimed in docs/UI. |
| 15 No fake controls | Partially implemented | The rotate control performs a real hand-off and the cancel shortcut is registered; `save`/`saveAs` are still listed but unregistered. Unfinished. |
| 16 No placeholders in released features | Partially implemented | ONNX reports unavailable rather than faking (the provider itself is implemented and tested); the shortcut reference advertises two unwired actions. Unfinished. |
| 17 Memory efficiency over abstraction | Partially implemented | Bounded caches and lazy rendering exist; no mmap, and the document model materializes all pages. |
| 18 Correctness over superficial performance | Implemented | Validation, no-overwrite, honest reports. |
| 19 No freezing the UI | Implemented | OCR/PDF/batch/search run off the GUI thread. |
| 20 Extensive regression tests | Partially implemented | 51 CTest entries (all passing) and a real OCR evaluation exist, but the regression corpus is small. |

---

## Explicit deviations

1. **ONNX OCR is implemented but has no model pack and is not linked by
   default.** [environment-limited for the model pack; unfinished for the
   packaging] `processing/ocr/OnnxOcrProvider.cpp` implements the documented
   contract: `OnnxModelPack` load/validate, letterbox+normalize preprocessing,
   CTC-greedy and argmax decoding with real time-alignment word boxes, and an
   injectable `OnnxInferenceSession`; `OnnxProviderTest` passes 9/9 through a
   fake session. The runtime 1.32 headers and component libraries are in
   `.deps/vcpkg`, but the configure records
   `ONNXRUNTIME_LIBRARY-NOTFOUND` / `ONNXRUNTIME_INCLUDE_DIR-NOTFOUND` (no
   single `onnxruntime.lib`), so it does not link, and `models/onnx/` holds only
   a README. Exactly what is needed: a licensed recognition model pack
   (`model.onnx`, `charset.txt`, optional `model.json`) reviewed and recorded in
   `licenses/`, plus building with the runtime enabled (the static libraries add
   hundreds of megabytes). Note that `models/onnx/README.md` mentions
   `-DAVERUNIE_ENABLE_ONNX=ON`, but no such CMake option exists; detection is
   automatic in `cmake/AverunieDependencies.cmake`.
2. **Qt is shared-only here.** [environment-limited] `QT_FEATURE_shared=ON`
   and only the shared Qt tree is installed, so fully static linking is not
   achievable without a Qt (and PDFium) source build. PLAN prefers dynamic Qt
   (LGPL) anyway. The package now ships only `Qt6Network.dll` (imported by
   `Qt6Pdf.dll`) with no TLS or network-information plugins; first-party source
   links no Qt Network module and opens no connection.
3. **No PDF signature trust verification.** [environment-limited] The code
   reports field structure, signer, reason, time, and `/ByteRange` coverage
   only. Certificate chains and cryptographic validity need a trust store and
   signed test data, which are not present; PLAN explicitly allows stopping at
   detection.
4. **Office layout rendering is only through optional LibreOffice.**
   [environment-limited for LibreOffice; unfinished for registration]
   `LibreOfficeConverter` is reachable from `DocumentWorkspace` and Settings
   and is unit-tested, but LibreOffice is user-supplied and was not verified
   installed here. `OfficeRenderAdapter` is still not registered in the format
   registry.
5. **Format limits.** [mixed] RTF is readable as plain paragraphs through
   `TextAdapter::parseRtf` and is documented in the support matrix, but it has
   no formatting/layout support (unfinished). SVG needs Qt Svg. TIFF needs a Qt
   TIFF plugin, which this Qt build lacks (environment-limited). DOCX comments
   and XLSX drawings are not extracted (unfinished).
6. **Linux and macOS are not verified on this machine.**
   [environment-limited] Presets, workflows, and packaging scripts exist, but
   the workflow files themselves state they have not been run; no build or test
   was executed here. Windows Job Object isolation is likewise Windows-only.
7. **Google Benchmark was replaced by a custom harness.**
   `tests/performance/BenchmarkSupport.h` plus three console benchmarks
   implement the measurements; Google Benchmark is not a dependency.
8. **Worker isolation is partial.** [unfinished on Windows; environment-limited
   elsewhere] Windows Job Object limits (one active process, kill-on-close,
   optional process-memory cap) are implemented and tested 3/3, but there is no
   reduced privilege and no filesystem restriction; non-Windows platforms have
   no job isolation. The worker registers the OCR operations and
   `knownOperations()` lists them, but batch OCR still runs in-process.
9. **Toolchain differs from the PLAN baseline.** [environment-limited] The
   machine builds with MSVC 14.50 (VS 18), not the MSVC 2022 v143 toolset PLAN
   names. It is still a single MSVC toolchain.
10. **No memory mapping.** `MapViewOfFile`/`mmap` is absent from first-party
    code; SQLite's own mmap support is the only mention.
11. **Leptonica is linked but not used directly.** `OcrEngine.cpp` includes
    `allheaders.h`, but no `pix*` API is called; preprocessing is QImage-only.
12. **Viewer rotation is a hand-off, not in-place.** [environment-limited by
    Qt's API] `openRotationTools()` selects PDF tools' Rotate operation and
    prefills input/output because `QPdfView` exposes no rotation and rotating
    only the viewport would break selection and search highlighting.
13. **Two unregistered shortcuts.** [unfinished] `save` and `saveAs` are in
    `ShortcutCatalog` and the settings reference, but `MainWindow` registers no
    actions for them. `cancelOperation` is now registered.
14. **Packaging hygiene.** [unfinished for data/logs] The portable archive
    ships populated `data/averunie.db`, `data/search-index.sqlite`, and a
    `logs/` directory rather than empty data/log trees.
15. **Runtime timing varies.** [informational] All 51 CTest suites pass; the
    wall time here was 55.87 s serial, versus about 38 s reported for the fresh
    tree and 23.30 s (`-j 8`) / 49.80 s in the earlier audit. Timing is not a
    correctness claim.
16. **The Windows manifest is external.** [environment-limited] The MSVC
    resource compiler cannot embed `app/resources/averunie.rc`'s manifest
    through CMake on this localized toolchain, so `package-windows.ps1` copies
    `app/resources/averunie.manifest` to `Averunie.exe.manifest`. Windows only
    reads it while the executable has no embedded manifest.

---

## Verified test run

The `build/final` tree (MSVC 14.50, Qt 6.12.1) registers **51 CTest tests**.
`ctest --test-dir build/final` passed **51/51** in this audit (55.87 s serial,
with Qt's `bin` on `PATH`). Highlights:

- Unit/integration suites include worker protocol (7), PDF engine (15),
  redaction (5), PDF encryption (8), PDF metadata (19), annotations (now
  passing), annotation writer (6), corpus documents (3), search service (9),
  session service (8), crash handler (5), page cache (15), remediation (6),
  PDF remediation writer (4), print pipeline (7), batch operations (10 run,
  9 passed + 1 skipped), Office integration (14), LibreOffice converter (8),
  PDF tools (14), forms/signatures (19), accessibility (9), attachments (13),
  batch queue (4), bookmark service (6), collection service (7), contrast
  analyzer (8), database (11), export formats (5), export (5), form filling
  (6), language packs (7), malformed documents (8), OCR correction (14), OCR
  preprocessor (4), Office adapter (11), PDF structure (18), reader search (7),
  searchable PDF (14), settings backup (7), settings service (7), speech
  controller (12), worker process limits (3), ONNX provider (9), and OCR
  accuracy (1).
- Seven GUI suites pass, including SecurityTools (7/7: security-tab controls
  discoverable, encryption controls follow qpdf availability, encrypt/decrypt
  round trip, redaction confirmation required, permission checkboxes map to the
  request) and the PDF workspace suite.
- ONNX provider 9/9: model-pack load/validation, rejection of missing/empty
  packs, letterbox+normalize preprocessing, CTC collapse/blank removal, argmax
  without invented boxes, charset-mismatch rejection, empty output, and
  unavailable/recognized paths through an injected session.
- WorkerProcessLimits 3/3 (Job Object with default memory limit, configurable
  memory limit, shutdown without orphan).
- OCR evaluation measured live: CER 0.0000 in 23 of 24 sample/size/DPI cases;
  worst case CER 0.0172, WER 0.0833 (table columns, 24 pt); box IoU 0.602-0.683.

These results confirm tested library behavior. They do not cover the unwired
or unverified items in the matrix above.

---

## Prioritized remaining gaps

Each gap is classified as **environment-limited** (the code cannot be completed
or exercised on this machine without an external asset, another platform, or a
Qt/toolchain capability) or **unfinished** (work that could be done here).

### Environment-limited

1. **ONNX model packs.** The provider is implemented and tested (9/9), but the
   default build does not link ONNX Runtime and no reviewed model pack exists.
   Needed: a licensed recognition pack (`model.onnx`, `charset.txt`, optional
   `model.json`) recorded in `licenses/`, plus a runtime-enabled build. The
   static runtime adds hundreds of megabytes.
2. **Linux and macOS runtime verification.** Presets, workflows, and packaging
   scripts exist but have never run; no build or test is possible on this
   Windows machine. Windows-only items (Job Object isolation, SAPI speech) also
   need platform equivalents.
3. **Fully static linking.** Qt is installed shared-only (`QT_FEATURE_shared=ON`),
   so a static build needs a Qt and PDFium source build. PLAN prefers dynamic
   Qt (LGPL) anyway.
4. **PDF signature trust data.** Real chain/cryptographic verification needs a
   certificate trust store and signed fixtures; PLAN only requires detection.
5. **Toolchain and platform gaps.** The MSVC 14.50 toolset differs from the
   v143 baseline; the manifest cannot be embedded by the localized resource
   compiler; TIFF lacks a Qt image plugin; Ghostscript and LibreOffice are not
   installed here.

### Unfinished

1. **Shortcut wiring.** Register (or remove from the reference) `save` and
   `saveAs`, and reconcile the catalog's `search` (Ctrl+F) with the menu's
   search-all action (Ctrl+Shift+F). `cancelOperation` is now wired.
2. **Worker story.** Route batch OCR through the worker and add the remaining
   handler families (image, Office, batch); consider reduced privileges and
   filesystem restriction on top of the Job Object.
3. **PDF gaps.** Document language in the metadata editor, signature-
   invalidation warnings in compression/page operations, bookmark/form/
   annotation preservation checks, and a visual before/after comparison.
4. **Accessibility.** Reading-order analysis, contrast remediation, and complete
   positive/negative/edge coverage per rule.
5. **OCR depth.** Orientation detection, cropping/background cleanup, layout
   analysis, paragraph/reading-order reconstruction, multilingual packs and
   evaluation.
6. **Real-world corpus and compression evaluation.** Add legally
   redistributable scanned, multi-column, mathematical, encrypted, large, and
   multilingual documents, and measure compression quality/preservation.
7. **Performance.** Record the custom harness as an approved deviation (or adopt
   Google Benchmark), and add OCR/compression/batch/cold-start benchmarks on a
   public corpus.
8. **Package hygiene.** Ship empty `data/`/`logs/`/`cache/` trees.
9. **Storage/memory.** Add the missing separate OCR/structure caches,
   memory-mapped reads for large documents, and storage/accessibility settings
   (shortcut rebinding is a reference only).
10. **Format/export depth.** DOCX comments, XLSX drawings, PPTX shape geometry,
    RTF formatting, register `OfficeRenderAdapter`, and add original-image PDF,
    extracted-image, and per-page image export.
11. **ONNX documentation drift.** `models/onnx/README.md` names
    `-DAVERUNIE_ENABLE_ONNX=ON`, which is not a real CMake option; either add
    the option or fix the text.
12. **License automation.** Pin ONNX Runtime in `licenses/dependencies.json`
    and add a CI step that rejects unapproved dependencies.

## ONNX session validation update (December 8, 2026)

The ONNX OCR provider contract is implemented in
`processing/ocr/OnnxOcrProvider.{h,cpp}` and covered by nine tests using
injected inference sessions (`averunie_onnx_provider_test`). The real ONNX
Runtime session adapter is compiled only with `-DAVERUNIE_ENABLE_ONNX=ON`.

An isolated ONNX build configured and linked successfully
(`build/onnx-test`, test executable 107 MB), but the synthetic-model test
fails inside ONNX Runtime with a duplicated ONNX schema registry:

```
Schema error: Trying to register schema with name Abs ... but it is already
registered from file .../onnx/defs/math/old.cc
SchemasRegisterer: Assertion `dbg_registered_schema_count ==
ONNX_DBG_GET_COUNT_IN_OPSETS()` failed: 659 schema were exposed ... 818 were
expected
```

This is a static-link conflict between the ONNX libraries exported by the
vcpkg ONNX Runtime package and the ONNX schema code already inside the runtime,
not a defect in Averunie's adapter. Classification:

- ONNX provider contract, preprocessing, CTC/argmax decoding: **done** (9/9).
- ONNX Runtime session adapter: **environment-limited** until a consistent
  ONNX Runtime package (or official prebuilt) is available.
- Licensed ONNX model pack: **environment-limited**; no pack is available and
  none may be shipped without a license review.

### ONNX Release validation

The Debug failure above is an ONNX debug-only registry consistency assertion
under static dead-stripping. The same synthetic-model test built and ran in
Release (`build/onnx-release`) and passed 3/3:

```
[       OK ] OnnxRuntimeSession.LoadsAndRunsASyntheticModel (86 ms)
[       OK ] OnnxRuntimeSession.DecodesRealModelOutputThroughTheProviderContract (8 ms)
[       OK ] OnnxRuntimeSession.RejectsAMissingModel (0 ms)
[  PASSED  ] 3 tests.
```

The release ONNX test executable is 23.9 MB, so ONNX Runtime is enabled in the
`windows-release` preset while remaining off in Debug. The provider still has
no licensed model pack; that remains the only ONNX gap.

### ONNX model pack (resolved)

A licensed model pack is now bundled at `models/onnx/default`:
PaddleOCR PP-OCRv5 mobile recognition (Apache-2.0), with the character
dictionary converted from the official `inference.yml`. The real ONNX Runtime
session recognizes a rendered "HELLO WORLD 123" image as `HELLOWORLD123`
with mean confidence 0.959 in the Release ONNX build. The remaining accuracy
note is that spaces between words are not emitted by the model for this
synthetic bold sample; the characters are correct. ONNX Runtime is enabled in
the Release preset only, because the vcpkg static package trips an ONNX
debug-only registry assertion in Debug builds.

### Static Qt build attempt (December 8, 2026)

A real static Qt build was attempted from official sources:

- Qt base 6.12.1 source was fetched from download.qt.io and configured with
  `-static -release -prefix .deps/qt-static` under MSVC 2022. Configuration and
  the full build/install succeeded (`tools/deps/build-qt-static.ps1`,
  exit 0), as did qtsvg from the Qt mirror.
- Qt PDF could not be built statically: there is no Qt PDF source package in
  the official submodule releases (404) and its GitHub mirror does not exist;
  Qt PDF is distributed separately and depends on PDFium, which requires a
  Chromium toolchain.
- Consequently the application cannot yet be linked fully statically. The
  shared Qt binaries remain the only complete Qt installation with Qt PDF.
  This is environment-limited, not an omission in Averunie code.
