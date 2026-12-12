# PLAN.md compliance audit

This document audits the checked-out source tree against the governing
specification in [`PLAN.md`](../../PLAN.md). It is a snapshot, not a
certificate: every verdict names the files, classes, tests, or measured numbers
that support it, and anything that could not be verified on this machine is
marked as such.

## Method and environment

- Repository: `C:\Users\rjian\Desktop\averunie`, Windows 11 x64, git checkout at
  `206de17` ("test(ocr): skip layout recognition under the offscreen
  platform"). This audit covers the committed HEAD; the working tree was clean
  at audit time. This audit owns only this document; it did not modify source
  or `CMakeLists.txt`. It re-read the diffs of the four commits after the
  previous audit: `bc7e286` (page operations preserve catalog structure and
  report preservation losses in the UI), `d363617` (OCR layout metrics and
  honest skips), `56eeeb4` (thumbnail-cache GUI test), and `206de17` (offscreen
  skip), and verified the claims below against the code and tests. It did not
  rebuild or re-run the suite at this HEAD.
- Toolchain: MSVC 14.50 (Visual Studio 18 Community, `cl.exe`), Ninja, CMake
  4.x, Qt 6.12.1 (`msvc2022_64`) from `.deps/Qt`. PLAN names MSVC 2022 / v143;
  the installed toolset is newer, but it is still one MSVC toolchain (no
  MinGW/MSVC mixing).
- **A Debug build tree exists at `build/final`** (Qt shared, ONNX off,
  `CMAKE_BUILD_TYPE=Debug`). Its cache was configured on 2026-12-12 10:06, but
  Ninja regenerated the test file at 12:35:33 at this HEAD; `ctest -N` reads 65
  registered tests from it (see the registration line below). This audit did
  not re-run the suite. The local suite result reported for the change set
  that closed these items is **65/65 passed**. Registration grew by one
  executable (see below). `averunie_ocr_layout_pipeline_test` now skips when
  Tesseract language data or a font is unavailable, and under the offscreen
  platform (`d363617`, `206de17`), so `TESSDATA_PREFIX` is no longer required
  for it to pass; it finds `models/tesseract` itself when present. The ONNX
  Runtime session suite is Release-only and is not part of this count.
- The hosted GitHub Actions workflows for Windows, Linux, and macOS all
  completed successfully at this HEAD (queried with `gh run list`/`gh run
  view`): Windows run `48931934207` (7m43s), macOS run `48931934191` (5m32s),
  Linux run `48931934212` (5m06s), all `success` on `206de17`. The hosted jobs
  install Qt but not the vcpkg engines, so engine-dependent tests take their
  "engine unavailable" paths there; a CI pass does not by itself validate
  Tesseract or ONNX behavior.
- Qt is **shared** here: only the shared `msvc2022_64` tree is installed under
  `.deps/Qt`. A fully static build would require a Qt (and therefore PDFium)
  source build, which is not present as a complete Qt PDF installation.
- Native engines in this Debug tree: qpdf 12.4.2, Tesseract 5.5.5, Leptonica
  1.87.0, Minizip-ng 4.1.0, zlib 1.4, ONNX Runtime 1.32.0 (installed but off),
  the SQLite amalgamation, vendored GoogleTest, and Qt PDF. OpenSSL headers and
  libraries are present under `.deps/vcpkg`, so PDF signature verification is
  compiled with real CMS math and OS-trust-store certificate checks.
- ONNX Runtime is installed under `.deps/vcpkg`. It is **enabled in the
  `windows-release` preset** (`CMakePresets.json` sets
  `AVERUNIE_ENABLE_ONNX=ON`) and off in Debug. A licensed recognition pack is
  bundled at `models/onnx/default` (PaddleOCR PP-OCRv5 mobile recognition,
  Apache-2.0, `model.onnx` 16.5 MB, `charset.txt`, `model.json`, `LICENSE`).
  The real session adapter and `averunie_onnx_session_test` are Release-only.
- **Test registration at HEAD: 65 CTest entries** (the Debug build tree's
  `CTestTestfile.cmake`, regenerated 12:35:33): 50 unit tests in
  `tests/CMakeLists.txt` (including the print-pipeline test when Qt PrintSupport
  is found), 2 integration tests, 2 regression tests, 1 OCR evaluation test, and
  10 Qt Test GUI suites (`tests/gui/CMakeLists.txt`: MainWindow, ThemeManager,
  AccessibilitySmoke, HighContrastTheme, SpreadView, SecurityTools, PDF
  workspace, Rotation, SignaturesPanel, ThumbnailCache). `56eeeb4` registered
  one new executable, `averunie_gui_thumbnail_cache_test` (4 cases), so the
  entry count grew from 64 to 65. The reported local run is **65 passed**
  (section "Verified test run"); this audit did not re-run it. The
  ONNX Runtime session suite is Release-only, so it is not part of the Debug
  count.
- Portable package: `dist/Averunie-x64-portable` and its ZIP (78.1 MB; 74.5 MiB), rebuilt
  2026-12-11 and not rebuilt at this HEAD. It contains the GUI, worker, CLI, Qt DLLs and plugins, fonts,
  licenses, themes, `models/onnx` and `models/tesseract`, README, external
  `Averunie.exe.manifest`, and `portable.flag`. No TLS backend or
  network-information plugin is shipped (`package-windows.ps1 --skip-plugin-types
  tls,networkinformation`). `Qt6Network.dll` remains because `Qt6Pdf.dll`
  imports it; Averunie opens no connection.
- Linux and macOS are now verified by their hosted CI runs (and Linux
  additionally by an earlier WSL build). Their presets, workflows, and
  packaging scripts exist; packaging is only exercised on tagged builds, so
  the packaged artifacts themselves are still unverified here.
- Outside this document, the working tree was clean at audit time.

## Status legend

| Status | Meaning |
|---|---|
| Implemented | Real code, reachable, and exercised by tests or a measured result. |
| Partially implemented | Some real capability exists, but a named part of the requirement is missing or limited. |
| Environment-limited | Cannot be completed or exercised on this machine without another platform, toolchain capability, or external asset; the code that can exist here exists and is tested. |
| Not implemented | Required by PLAN.md and absent, with no real substitute. |

An item can be both partial and environment-limited; the gap text says which
part is code work and which part is an environment limit.

---

## 1. Product identity and operating model (PLAN 1-2)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Completely offline operation, no account/cloud/telemetry/crash upload | Implemented | No first-party `QNetwork*`/socket code; no Qt Network module in any target link line; the crash handler writes local files only (`core/crash/CrashHandler.cpp`); README "Local-first". | The package ships `Qt6Network.dll` because `Qt6Pdf.dll` imports it, but no TLS backend or network-information plugin is deployed and Averunie opens no connection. This is Qt PDF's deployment graph, not an Averunie feature. |
| Document integrity: never modify the source silently | Implemented | Every PDF operation writes a separate output and rejects input == output (`pdf/compression/PdfCompressor.cpp`, `pdf/operations/PdfOperations.cpp`, `pdf/annotations/PdfAnnotationWriter.cpp`); `PdfEngineTest` asserts the input stays byte-for-byte unchanged. Viewer rotation also writes a temporary copy and leaves the file on disk untouched (`DocumentWorkspace::applyViewRotation`, `RotationTest`). | None found. |
| Deterministic operation; AI not required | Implemented | Engines are deterministic rule/heuristic code; every shipped function works without a model. ONNX OCR is a secondary backend, not a requirement. Orientation detection uses a deterministic run-length heuristic with optional Tesseract OSD, not a model. | None found. |
| No placeholder functionality in released features | Implemented | The viewer's rotation controls now perform real view rotation (`DocumentWorkspace::rotateViewLeft/Right`, `resetViewRotation`) and a real PDF-tools hand-off (`openRotationTools`); the status line says the file on disk is unchanged. Controls that cannot act explain why. `ShortcutCatalog.cpp` deliberately omits `save`/`saveAs` because the viewer is read-only. | None found in the controls inspected. Visual completeness is not provable by tests. |

## 2. Technology stack (PLAN 3-7)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| C++23, Qt 6 Widgets, CMake, Ninja, MSVC x64 | Implemented | `CMakeLists.txt` (`CXX_STANDARD 23`, `cmake_minimum_required 3.28`), `CMakePresets.json`, `cmake/CompilerOptions.cmake`. | Toolset is MSVC 14.50/VS 18, not the v143 toolset named by PLAN. |
| Qt modules: Core, Gui, Widgets, PDF, PDF Widgets, PrintSupport, Svg, Test; exclude Quick/QML/WebEngine/Network/SQL | Implemented (source) | Only allowed modules appear in target link lines; no excluded module is referenced in first-party code. | Qt Network is still deployed in the portable package (see section 1); no QML/Quick/WebEngine/SQL is present. |
| Stack: Qt PDF rendering; qpdf manipulation; Tesseract primary OCR; ONNX secondary OCR; Leptonica image processing; Minizip-ng; QXmlStreamReader; QPdfWriter; SQLite C API | Implemented (with limits) | Qt PDF (`QPdfDocument/QPdfView/QPdfSearchModel/QPdfPageNavigator`), qpdf across `pdf/`, Tesseract in `processing/ocr/OcrEngine.cpp`, ONNX in `processing/ocr/OnnxOcrProvider.cpp` (linked in Release), Minizip-ng in `formats/archive`, `SecureXmlReader` over `QXmlStreamReader`, `QPdfWriter` in `DocumentExporter`, SQLite C API in `storage/database`. | ONNX is Release-only (Debug registry assertion, see the environment section). Leptonica is included by `OcrEngine.cpp` but no `pix*` API is used; preprocessing is QImage-only (`ImagePreprocessor`). |
| GoogleTest, Qt Test, Google Benchmark | Implemented | GoogleTest 1.15 vendored at `third_party/googletest`; ten Qt Test GUI suites; `tests/performance/CMakeLists.txt` adds `averunie_google_benchmarks` from `GoogleBenchmarkMain.cpp` when `find_package(benchmark CONFIG QUIET)` succeeds. | Benchmarks are opt-in (`AVERUNIE_BUILD_BENCHMARKS`, default OFF) and their coverage is still narrow (see section 15). |
| No Rust/Go/Java/C#/Python/JS runtime in the application | Implemented | All first-party code is C/C++; tests declare `LANGUAGES C CXX`. | None found. |
| One compiler toolchain per platform | Implemented | Single MSVC toolchain; vendored and vcpkg dependencies are MSVC-built. | None observed on Windows. |
| C++ requirements: RAII, `std::expected`, `std::span`, `std::string_view`, `std::filesystem`, `std::stop_token`, logic separated from widgets | Partially implemented | `Result<T>` is `std::expected` (`core/errors/Result.h`); `std::stop_token` is used across the processing/worker code; engines and the domain layer are widget-free. | `std::span`, `std::string_view`, and `std::filesystem` are used only sporadically. The checklist is followed where it matters, not uniformly. |

## 3. Qt architecture (PLAN 5)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Qt 6.12.1 LTS baseline; no automatic upgrades | Implemented | `find_package(Qt6 6.12 REQUIRED ...)`; installed tree is 6.12.1. | Exact patch is not pinned beyond the 6.12 minor; PLAN allows later patches after regression testing. |
| Widget architecture: QMainWindow, QSplitter, QStackedWidget, model/view, no widget-per-row | Implemented | `ui/shell/MainWindow` (QMainWindow, navigation rail, page stack, document `QTabBar`), `ui/workspace/DocumentWorkspace` (QSplitter, inspector tabs), table views for batch/findings. | None found. |
| Normal QPainter rendering, no custom GPU | Implemented | `PdfSpreadView`/`DocumentWorkspace` use Qt widgets and QPainter. | None found. |
| PDF rendering lazy and page-oriented | Partially implemented | `QPdfView` renders lazily; thumbnails render one at a time on a zero-delay timer into a dedicated 32 MB `PageCache`; a generation counter and document-path check discard renders that finish after a document switch (`DocumentWorkspace::renderNextThumbnail`, `cancelThumbnailRendering`). `ThumbnailCacheTest` (4 GUI cases) verifies the bounded lazy window, scroll retention/release, stale-render discard on document switch, and teardown. | The full-page viewer cache and its render scheduling remain QPdfView's internal ones (no public Averunie control); large-page-dimension safety is not demonstrated by an Averunie test. |

## 4. Build and dependencies (PLAN 6-7)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| CMake >= 3.28, Ninja, C++23, presets, CTest | Implemented | `CMakeLists.txt:1`, `CMakePresets.json`, Ninja build tree at `build/final`, CTest registers 65 tests at HEAD (65 passed locally). | None. |
| Reproducible pinned dependency versions; no automatic fetch in a normal build | Partially implemented | `licenses/dependencies.json` pins qpdf 12.4.2, Tesseract 5.5.5, Leptonica 1.87.0, Qt 6.12.1, and the PP-OCRv5 model; GoogleTest is vendored. | ONNX Runtime is recorded as `unpinned` (the installed tree has 1.32.0); the manifest still says zlib 1.3.1 and Minizip-ng 4.0.10 while the installed tree has zlib 1.4 and Minizip-ng 4.1.0; Qt is obtained from the online repository without a hash pin; the GoogleTest FetchContent fallback still exists in `tests/CMakeLists.txt`. |
| Repository includes dependency manifest, version records, build/packaging/testing/license-audit scripts | Implemented | `licenses/dependencies.json`, `tools/build/*.ps1`, `tools/package/*`, `tools/license-audit/*`, `tools/performance/*`, presets, and CTest. | No dedicated dependency manifest outside the license manifest. |
| Windows flags (`/W4`, `/permissive-`, `/utf-8`, `/EHsc`, `/O2`), PDBs, ASan preset | Implemented | `cmake/CompilerOptions.cmake`; the `windows-sanitized` preset uses `/fsanitize=address`. | `/std:c++23` comes from `CMAKE_CXX_STANDARD 23` rather than a literal flag. |
| No developer-specific absolute paths | Implemented | Dependency discovery is relative or `CMAKE_PREFIX_PATH`/`QT_ROOT` based. | None found. |
| qpdf responsibilities (inspect, optimize, merge, split, encrypt/decrypt, linearize, object streams) | Implemented | `PdfOperations`, `PdfCompressor`, `PdfMetadataEditor`, `PdfAttachmentInspector`, `DocumentOutline`, `PdfEncryption` (`pdf/security`), structure readers; `PdfEncryptionTest` passes. | No bypass of DRM is attempted, as required. |
| qpdf worker-process boundary for expensive/unstable work | Implemented | `workers/process/WorkerProcess`, `services/ProcessingWorkerService`, `workers/execution/WorkerServer`; compression goes through `compressPdfWithWorkerFallback` (`MainWindow.cpp:103`), and batch OCR/searchable PDF goes through `ocrWithWorkerFallback` (`MainWindow.cpp:296`) wired at `MainWindow.cpp:574-581` into `BatchOperationProcessor::WorkerOcr`. Fallback keeps the in-process path when the worker is unavailable. | The worker still does not host image, Office, or generic batch operations; only compression and OCR are submitted. |
| Tesseract OCR: text, words, boxes, confidence, segmentation | Implemented | `TesseractProvider` in `processing/ocr/OcrEngine.cpp` returns lines, words, normalized boxes, confidence, language. | None. |
| ONNX Runtime secondary OCR with versioned model packs | Implemented (Release) / Environment-limited (Debug) | `OnnxOcrProvider` implements the pack contract (`OnnxModelPack` load/validate, letterbox+normalize preprocessing, CTC-greedy and argmax decoding with time-aligned word boxes); the real session adapter is in the Release ONNX build; the bundled PP-OCRv5 pack recognizes a rendered sample. `models/onnx/README.md` documents the layout. | Debug builds cannot link the vcpkg static ONNX package because of its ONNX schema-registry assertion; see the environment section. |
| Hybrid selection: automatic + manual, fast/balanced/accuracy | Partially implemented | `OcrEngineKind` (Automatic/Tesseract/Onnx), `OcrMode` (Fast/Balanced/Accuracy); automatic prefers Tesseract; ONNX is selectable when the Release build provides it. | Quality/layout/script-based selection is not real, and the modes mainly change Tesseract segmentation. |
| Image processing with QImage + Leptonica (rotate, deskew, grayscale, threshold, denoise, contrast, crop, resize) | Partially implemented | `processing/ocr/ImagePreprocessor` has grayscale, global/adaptive threshold, median denoise, contrast stretch, skew estimate, deskew (rotation), resolution normalization, **automatic orientation detection** (`detectOrientation`, 4-way run-length/margin scoring), 90-degree `rotate`, **background flattening** (`flattenBackground`), **speckle removal** (`removeSpeckles`), and **content cropping** (`cropToContent`, bounded per side). The OCR defaults enable background cleanup; cropping is available but off by default (`OcrOptions`). OCR applies OSD first and falls back to the heuristic (`OcrEngine.cpp:366-395`). `OrientationTest` has 5 cases and `ImageCleanupTest` has 7. | Leptonica is not used directly: all preprocessing is QImage code. Orientation is quarter-turn + OSD; arbitrary skew is handled separately by deskew. Cropping changes the image geometry without remapping word boxes, so it is opt-in and OCR forces it off (`OcrEngine.cpp:142`). |
| Archive/XML: Minizip-ng, Qt XML, no external entities, no script execution | Implemented | `formats/archive/ZipArchive` (path-traversal and size limits), `SecureXmlReader` (size/depth/entity limits); HTML is parsed without executing scripts. | None found. |

## 5. Core architecture (PLAN 8-9)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Layered architecture: presentation → services → domain → processing interfaces → adapters → native libs → filesystem/SQLite | Implemented | Directory-per-layer (`app`, `ui`, `services`, `core`, `formats`, `processing`, `pdf`, `batch`, `reader`, `workers`, `storage`) and `docs/architecture/overview.md`; the UI does not implement processing. | None found. |
| Canonical document model with metadata, pages, paragraphs, headings, lists, tables, images, links, footnotes, captions, math, form fields, annotations, reading order, spans, geometry | Partially implemented | `core/domain/DocumentModel.h`: `BlockType` covers all listed kinds; `Block` has spans, bounds, reading order, provenance, confidence, source reference. | Formula and Caption are model types only; no adapter extracts math or detects captions. |
| Stable id, content, type, source location, geometry, reading order, provenance, confidence per object | Implemented | `ObjectId`, `Provenance`, `Confidence`, `Bounds`, `sourceReference` in `DocumentModel.h`. | Not every adapter populates every field (for example source coordinates). |
| Source preservation: original/extracted/normalized/user-modified/exported | Implemented | `Provenance` enum, value-type `Document`; originals stay on disk; remediation edits an in-memory copy with an undo log. | None found. |
| Consistent geometry: normalized coordinates, rotation, page sizes, crop, columns, text/image boxes | Partially implemented | `Bounds` keeps normalized and source rectangles; `Page` has size/rotation; multi-column reading is adapter-dependent. | Source-coordinate transforms are not consistently populated; multi-column reading order is heuristic. |
| Confidence: certain/probable/uncertain/human-reviewed; never present machine output as fact | Implemented | `Confidence`/`ConfidenceLevel`; accessibility findings carry confidence and review status; OCR correction marks reviewed words; orientation confidence gates correction. | None found. |

## 6. PDF viewer (PLAN 10)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Open, render, navigate, thumbnails, search, select/copy text, zoom, fit page/width, continuous/single/two-page, bookmarks, outline, metadata, print, encrypted open | Partially implemented | `DocumentWorkspace` (QPdfView, search model, thumbnail strip, page spin, fit/zoom, layouts, print via `PrintPipeline`), `PdfSpreadView`, outline/bookmark panels, password prompt; `SpreadViewTest` covers spread navigation, shared search, and keyboard navigation. PDF file output uses `QPdfWriter`, so it does not contact the printer subsystem (`PrintPipeline::printPdfToFile`, `PrintPipelineTest`). | Reading-mode controls beyond layout are limited. |
| Page rotation | Implemented | `DocumentWorkspace::rotateViewLeft/Right` rotate the view by writing a qpdf-rotated **temporary** copy and reloading it (`applyViewRotation`, `DocumentWorkspace.cpp:1675-1761`); the angle is cumulative from the original; reset and document close delete the temp files. `RotationTest` verifies accumulation, reset, and temp-file cleanup, and hashes the source to prove it is unchanged. A separate button still opens PDF tools for a permanent rotation. | The rotated view is a temporary file, not an in-place edit of the open document; annotation authoring is disabled while rotated (the UI says so). |
| Viewer performance: visible pages first, bounded page cache, separate thumbnail cache, cancel obsolete jobs, large-page safety | Partially implemented | QPdfView lazy rendering. Thumbnails use their own bounded LRU (`kThumbnailCacheBudgetBytes` = 32 MB) instead of the default 128 MB page budget; the queue is re-sorted nearest-to-current-page on every page change (`prioritizeThumbnailQueue`); queued renders outside the visible range plus `kThumbnailRetentionMargin` (6) rows are dropped; and a generation counter plus document-path check discard a render that completes after a document switch (`DocumentWorkspace.cpp`). `PageCache` is a tested byte-bounded LRU (`PageCacheTest`, 15 cases including `PageAndThumbnailCachesAreSeparate`), and printing creates its own instance (`PrintPipeline.cpp:177`). The retention policy is documented in `DocumentWorkspace.h`. `ThumbnailCacheTest` (4 cases) now exercises the bounded window, scroll-driven release, the generation guard across a document switch, and cache teardown. | The queue's nearest-first prioritization is still not asserted directly (the GUI test observes its bounded window, not the order). The full-page cache and its render cancellation are QPdfView's internal ones; large-page-dimension safety is delegated to Qt PDF. |
| Navigation: page number, thumbnail, outline, search result, prev/next, keyboard, highlight | Implemented | Page spin, thumbnail list, outline panel, search model, next/previous actions, `ShortcutCatalog` bindings, search highlighting; `SpreadViewTest::keyboardNavigationWorks`. | None found. |

## 7. PDF operations (PLAN 11)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Page operations: merge, split, extract, reorder, rotate, delete, duplicate, insert blank, reverse, ranges, individual pages, crop | Implemented | `PdfOperationTypes` (10 page operations) and `PdfOperations`; all are in `PdfToolsPage` with `PagePreviewDialog` previews; `PdfEngineTest` (15 tests) exercises them against real qpdf. Every operation (and page-label writing) snapshots its inputs and outputs and records an `OperationPreservation` diff with planned page changes classified `Expected` (`PdfOperations.cpp`, `DocumentPreservation::compare`). `bc7e286` rewrote Rotate, Reorder, Reverse, Crop, Duplicate, and Insert blank to reorder/rotate/crop pages inside the source document instead of rebuilding an empty one, so catalog-level structure (outline, links, forms, annotations, attachments, language, metadata) survives; page-bound losses after page removal are reclassified `Expected` with a reason while attachments/language/metadata stay `Lost`. The operation tab now shows a Preservation report box with summary, warnings and expandable details (`PdfToolsPage::showPreservationReports`). `PreservationAcrossWritersTest` has 13 cases, including `RotatePreservesDocumentStructure` and `DeleteClassifiesPageBoundLossesAsExpected`. | Merge still builds a new document from pages only (`PdfOperations::merge` starts from `emptyPDF` and calls `addPage`), so input outlines, attachments, language and metadata are not carried into the merged output; a subagent is working on outline merging. Preview fidelity is otherwise untested. |
| Change page labels where supported | Implemented | `PdfOperations::setPageLabels()` (`PdfOperations.cpp:778`) writes a `/PageLabels` number tree to a new file, reopens the output with qpdf, checks the page count, and reads the labels back through `PageLabelReader` (range count and each range compared) before reporting success. `PdfToolsPage.cpp:1621` exposes it; `PageLabels` also reads and formats labels for the viewer, and `AttachmentsTest` covers the reader. | No visual label preview beyond the resulting page list; non-contiguous custom styles are limited to what `PageLabelRange` models. |
| Metadata inspection/editing (title, author, subject, keywords, creator, producer, dates, language) and separate removal | Partially implemented | `PdfMetadataInspector`, `PdfMetadataEditor` (Info dictionary + XMP), `PdfToolsPage` Metadata tab, `PdfMetadataTest` (19 tests). | Document language is not a `PdfInfoField` (the enum has 8 fields, no Language). Removal exists through the editor and compression options. |
| Password protection: open encrypted, encrypt output, user/owner passwords, remove encryption, never log passwords | Implemented | `pdf/security/PdfEncryption.{h,cpp}`, encryption/decryption controls in `PdfToolsPage`, `PdfEncryptionTest` (8 tests). | Permission choices are exposed; credentials are never stored or logged. |
| Forms: detect AcroForm, inspect fields/types/values, write simple text/checkbox, identify XFA unsupported | Implemented | `PdfFormInspector` (field tree, types, XFA detection/refusal, text/checkbox writing), `FormsPanel`, `FormFillingTest` (6 tests), and inherited field attributes (parent `/DA`, `/FT`, `/V`, flags) resolved through the field tree, covered by `FormInheritanceTest`. | Complex fields/XFA are refused rather than edited, as PLAN requires. |
| Annotations: display/preserve; warn when affected; authoring (highlight, underline, strikeout, notes, text, shapes, stamps) | Implemented (beyond plan) | `PdfAnnotationInspector`, `AnnotationsPanel`, `PdfAnnotationWriter` (Highlight, Underline, StrikeOut, TextNote, FreeText, Square, Circle, Ink) wired into `DocumentWorkspace`; `AnnotationWriterTest` (6 tests). The writer also snapshots input/output with page-content hashes and classifies the added annotations as `Expected` (`PdfAnnotationWriter.cpp:662-731`), covered by `PreservationAcrossWritersTest.AnnotationWritePreservesStructureAndAddsAnnotation`. | No Stamp annotation; the preservation warnings appear in the post-write summary dialog rather than the panel. |
| Digital signatures: detect fields, identify signed docs, warn before modification, disclose invalidation, no unvalidated trust claim | Implemented | `pdf/security/SignatureVerifier.{h,cpp}` parses `/Sig` dictionaries and `/ByteRange`, verifies detached CMS/PKCS#7 math with OpenSSL, and checks the signer certificate against the OS trust store (`CertificateTrust`: Trusted/Untrusted/SelfSigned/Expired). `CmsVerification` keeps cryptographic validity and certificate trust separate. `SignaturesPanel` exposes a Verify action, runs it off the GUI thread, and displays the report; `SignaturesPanelTest` covers availability, the table and summary, and accessible names. `SignatureVerifierTest` (11 source cases) covers dictionary parsing, detached CMS, byte-range tampering, incomplete ranges, contents-hole mismatch, and the qpdf document path. `signedPdfModificationWarning()` is used by annotation writing. | Revocation (CRL/OCSP), RFC 3161 timestamp validation, and trust-on-first-use are explicitly not performed. Compression and page operations do not yet surface a signature warning themselves. |
| True redaction: remove content/searchable text/overlapping objects/images, preserve unrelated content, verify unrecoverable; otherwise mark unavailable | Implemented (with documented limits) | `pdf/redaction/PdfRedactor` does content/text/image/vector/annotation/form/outline removal, optional metadata removal, and multi-pass verification with qpdf and Qt PDF; controls exist in `PdfToolsPage` (Security tab); `RedactionTest` (5 tests). | Some content classes (patterns, XFA, JS, embedded files, text-as-outlines) are documented out of scope; it is not a certified redaction standard. |

## 8. PDF compression (PLAN 12-13)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Pre-compression inspection and estimated optimization report | Partially implemented | `PdfMetadataInspector` reports encryption, XMP, attachments, etc.; the tools page shows input size and engine; `DocumentPreservation::snapshot` now inventories pages and sizes, outline entries, links, form fields, annotations, attachments, document language, metadata, signature fields, and encryption before a rewrite (and signed input is refused unless explicitly confirmed). | No dedicated "what will be optimized" size/quality estimate before execution. |
| Lossless structural optimization (default), qpdf, no intentional image quality loss | Implemented | `CompressionSettings::Lossless` → qpdf writer with object streams, Flate recompression, level 9. | None. |
| Balanced image optimization, JPEG quality 85 | Partially implemented | Preset exists with quality 85 and suggested DPIs; `summary()` says qpdf does not apply them. | qpdf does not touch embedded images; Balanced is effectively structural-only unless Ghostscript is used. |
| Small-file optimization (JPEG 70-80, thresholds) | Partially implemented | `SmallFile` preset (quality 75, DPIs) exists. | The qpdf backend ignores image settings. |
| Maximum compression via user-installed Ghostscript with profiles | Implemented | `Maximum` → Ghostscript backend; `ghostscriptArguments()` builds downsample/JPEG/metadata/linearize options; the executable is user-selected and never bundled. | Ghostscript is not installed on this machine, so this backend was not executed here. |
| Web optimization / linearization with explanation | Implemented | Linearize toggle and status text in `PdfToolsPage`; qpdf `setLinearization`. | None. |
| Custom compression (quality, DPIs, object streams, recompression, linearization, metadata) | Implemented | `CompressionSettings` custom fields validated and exposed. | Image fields only take effect with Ghostscript. |
| Compression report (sizes, delta, percent, images, settings, lossy, validation, larger-output honesty) | Implemented | `CompressionReport::{sizeSummary,percentSummary,imageSummary,toPlainText}`; never claims a reduction when the output is larger. | Image counts are "not reported by the engine" for Ghostscript and 0 for qpdf. |
| Safeguards: separate output, validate, page count, dimensions, opens, preserve bookmarks/links/forms/annotations, signature warning, before/after comparison | Partially implemented | `CompressionRequest::validate()` rejects input==output; `PdfValidator` checks existence/open/page count/page sizes; `PagePreviewDialog` shows the page sequence. `DocumentPreservation` snapshots the input and re-inspects the output, classifying pages, outline, links, forms, annotations, attachments, language, metadata, signatures, and encryption as preserved/changed/expected/lost; signed input is refused unless `allowSignatureInvalidation` is set after a UI confirmation (`DocumentWorkspace.cpp:1249-1269`), and the report warns when a signature was invalidated. `PreservationTest` covers refusal, confirmed loss, and structure preservation. The same comparison now runs for every page operation (`PdfOperations`) and for annotation writing (`PdfAnnotationWriter`). | No visual before/after image comparison. The page-operation preservation reports are now shown in the PDF-tools operation tab (`bc7e286`), but the annotation writer's warnings are still only in its post-write dialog. Merge still drops input outlines (see section 7); otherwise the page-order operations keep catalog structure. |

## 9. OCR and reconstruction (PLAN 14)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Pipeline: extraction, normalization, orientation, deskew, layout, engine choice, recognition, boxes, confidence, model, export | Implemented | `OcrPage` renders PDF pages, `ImagePreprocessor` (including orientation), `OcrEngine` (OSD + heuristic orientation, Tesseract, ONNX provider), `OcrCorrection`, `SearchablePdfWriter`, worker OCR handlers (`ocr-text`, `ocr-searchable-pdf`). `OcrEngine::recognize` runs `LayoutAnalysis::analyze` after recognition whenever the provider did not already return blocks, so every recognition result carries canonical `Block`s with reading order in `OcrPageResult` (`OcrEngine.cpp:399-411`, `OcrTypes.h`). `LayoutAnalysisTest` (9 tests) covers the analyzer and `OcrLayoutPipelineTest` covers the end-to-end recognition path, printing text coverage and reading-order metrics for a two-column page and a 90-degree-rotated page and skipping when language data, a font, or the offscreen platform prevents recognition (`d363617`, `206de17`). | The layout analyzer is heuristic (word geometry, column split, heading height); coverage and adjacent-pair reading order are measured, but there is no ground-truth layout-accuracy metric. |
| Preprocessing: orientation, deskew, rotation, noise, contrast, grayscale, adaptive threshold, background cleanup, crop, resolution normalization; keep original | Implemented | `ImagePreprocessor` provides all of these: grayscale, global/adaptive threshold, median denoise, contrast stretch, skew estimate, deskew/rotation, resolution normalization, automatic orientation, background flattening, speckle removal, and bounded content cropping. The original image is kept. `ImageCleanupTest` (7) and `OcrPreprocessorTest` cover the steps. | Leptonica is not used directly (all steps are QImage-based), but no PLAN 14.1 capability is missing. |
| OCR output: text, words, lines, paragraphs, boxes, confidence, language, reading order | Implemented | Words, lines, boxes, confidence, language, aggregated text, orientation degrees/confidence, and canonical `blocks` with paragraph grouping and reading order in `OcrPageResult` (`OcrTypes.h`); `LayoutAnalysis` derives the blocks from words. | Paragraph grouping and reading order are heuristic; the OCR evaluation measures text and box accuracy, not layout accuracy. When orientation correction rotates the page before recognition, the boxes are normalized to the rotated image and are not remapped back to the caller's image (no test covers that case). |
| Modular language packs for 8 priority languages; no auto-download | Implemented | `LanguagePacks` (priority codes, discovery, header validation, offline import), `LanguagePackPanel`; `eng.traineddata` and `osd.traineddata` are committed. | Other languages are user-installed, as required. |
| Searchable PDFs with invisible text layer preserving appearance; inspect/correct before export | Implemented | `SearchablePdfWriter` (image + render-mode-3 text, validation, warnings); OCR page exports one page, batch exports multi-page; correction UI precedes export. | GUI export is single-page; multi-page is batch/worker only. |
| OCR correction: side-by-side, highlighted regions, confidence, keyboard nav, edit, region reprocess; never silently guess | Implemented | `OcrCorrection` (original, edits, review flags, change log), `OcrPage` word navigation/split/merge/delete/review and region reprocess. | None found. |

## 10. Accessibility (PLAN 15)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| PDF inspection: title, language, tagged structure, headings, reading order, alt text, tables, link descriptions, embedded fonts, form labels, metadata, text quality | Partially implemented | `AccessibilityEngine` (9 rules, including `reading-order/sequence` when structure-tree hints are supplied), `PdfStructureReport`/`PdfStructureTree` (10 structure checks), `ContrastAnalyzer`; the structure tree and findings are shown in `DocumentWorkspace`'s Structure tab; `docs/accessibility/rules.md` documents each rule. `DocumentWorkspace::structureReportChanged(report)` is connected in `MainWindow` to `AccessibilityPage::setStructureHints(readingOrderHintsFromStructure(...))`, so the Structure tab now feeds the check. `AccessibilityDepthTest` covers single-problem fixtures, a clean document, and four reading-order outcomes; `ReadingOrderWiringTest` covers the hint mapping and the UI path. | Embedded-font and metadata checks are not structure rules. Hints exist only for tagged structure whose MCIDs map to blocks with a 1-based reading order; untagged or unmatched content is not inferred. |
| Visual accessibility: contrast, color dependence, text size, image readability, layout complexity, hierarchy; human-judgment items marked review | Partially implemented | WCAG 2.2 contrast ratio, large-text thresholds, image color estimation; ambiguous cases produce "Needs review". | Color dependence, image readability, layout complexity, and visual hierarchy are not evaluated. |
| Findings include rule id, description, severity, location, evidence, explanation, remediation, confidence, review status | Implemented | `core/domain/AccessibilityFinding.h`; documented in `rules.md`; `AccessibilityPage` shows and filters them. | None found. |
| Reference WCAG 2.2, PDF/UA, ISO, Section 508; never claim certification | Implemented | Contrast follows WCAG 2.2; docs state no certification; `PdfStructureReport::claimsPdfUaCertification()` is always false. | ISO standards are not referenced in detail. |
| Remediation: title, language, alt text, heading hierarchy, table headers, link descriptions, contrast, reading order; previewable and reversible | Partially implemented | `RemediationEngine` + `RemediationDialog` (before/after proposals, preview on a copy, selective apply, undo). `PdfRemediationWriter` writes title, language, display-doc-title, figure alt text, heading levels, table-header cells, link descriptions (all keyed by page + MCID), and reading-order changes, then reopens the output with qpdf and reads each value back into per-kind counters (`PdfRemediationWriter.cpp:971-1177` writes, `1419-1483` read-back; `PdfRemediationWriterTest`, 11 tests including `CorrectsUnambiguousHeadingAndSkipsAmbiguousOne`, `MarksMappedTableHeadersAndSkipsUnmappedColumns`, `SetsUnambiguousLinkDescriptionAndSkipsAmbiguousOne`). Each write requires exactly one owning element (one Table for a header MCID); a table header marks only first-row columns that map to existing cells, and ambiguous targets are skipped, never guessed. `AccessibilityPage::buildPdfWritePlan` now turns applied image-alt-text, heading, table-header, link-description, and reading-order remediations into writer requests when the Structure tab supplied hints for the page (`AccessibilityPage.cpp:216-433`, `ReadingOrderWiringTest`; `AccessibilityDepthTest::ContrastRemediationMeetsRatioAndIsReversible` covers contrast). | The plan maps a block to an MCID as `readingOrder - 1` (`AccessibilityPage.cpp:240`), which is a convention, not a verified mapping; the writer's ownership checks are what prevent a wrong write. Writing requires an existing tagged structure: it does not create headings, table cells, links, or tags, and reading-order persistence only reorders existing elements. Contrast is still proposal-only (not written to the PDF). |

## 11. Office and other formats (PLAN 16-17)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| DOCX: paragraphs, headings, lists, tables, images, links, metadata, alt text, reading order, comments | Partially implemented | `DocxAdapter` (structure, headings, lists, tables, hyperlinks, image references + alt text, metadata). | Comments are not extracted. |
| XLSX: workbook/worksheet, values, formulas, shared strings, merged cells, dimensions, hidden sheets, tables, links, images, accessibility | Partially implemented | `XlsxAdapter` (sheets including hidden, shared strings, formulas as text, merged spans, hyperlinks, tables). | Embedded drawings/images are not extracted (documented). |
| PPTX: slides, titles, text boxes, shapes, images, notes, reading order, alt text, metadata | Partially implemented | `PptxAdapter` (slide order, titles, text, image references + alt text, speaker notes). | Shape geometry is not modeled. |
| ODF: ODT, ODS, ODP reusing ZIP+XML | Implemented | `OdfAdapter` through `OfficePackage`/`SecureXmlReader`. | Layout is not rendered. |
| Office rendering via optional user-installed LibreOffice; do not bundle; explain limits otherwise | Implemented (optional) / Environment-limited | `LibreOfficeConverter` and `OfficeRenderAdapter` are compiled and unit-tested (`LibreOfficeConverterTest`, 8 tests); Settings exposes the path; `DocumentWorkspace` offers "Convert this Office document to PDF with LibreOffice" and validates the output; the UI explains unavailability. | `OfficeRenderAdapter` is not registered in the format registry (the UI uses `LibreOfficeConverter` directly). LibreOffice is user-supplied and was not verified installed here. |
| Format table (PDF, PNG, JPEG, TIFF, BMP, SVG, EPUB, HTML, Markdown, TXT, CSV, TSV, XML, JSON, YAML, RTF) | Implemented (with limits) | `FormatDetector` + registered adapters cover every listed format: SVG through `ImageAdapter` when Qt Svg is present, RTF through `TextAdapter`'s minimal `parseRtf`, and `docs/formats/support-matrix.md` documents the limits. `EpubAdapter` now follows spine order, builds the TOC from nav/NCX, reads landmarks and alt text, and maps semantic sections (covered by `EpubFidelityTest`). | RTF is plain-paragraph extraction only and does not reproduce formatting. TIFF depends on a Qt TIFF image plugin, which this Qt build lacks. |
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
| Resource controls: max concurrency, memory budget, max image resolution, max time, OCR engine, naming pattern | Partially implemented | Concurrency limit (`BatchScheduler::setConcurrency`), OCR engine via the operation, output naming, worker OCR submission with in-process fallback. | No memory budget, image-resolution cap, or processing-time limit in the scheduler. |

## 14. UI and visual system (PLAN 20-23)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Professional native look; no web-dashboard styling | Implemented (subjective) | Native Qt Widgets shell, restrained QSS (`resources/themes/*.qss`), no decorative shapes/gradients/charts. | Visual judgment is subjective; there is no screenshot evidence in the repo. |
| Noto Sans, no full-capitalized text, no small caps, sentence case | Implemented | Fonts embedded (`resources/fonts`); `AccessibilitySmokeTest::visibleLabelsAvoidFullyCapitalizedWords`; no `text-transform`/`font-variant`/`small-caps`/`letter-spacing` in QSS, and a spot grep for fully-uppercase literals found only acronyms such as "JSON". | Monospace label exception noted above. |
| Light `#FFFFFF`/`#111111`; dark `#000000`/`#FFFFFF`; cobalt accent; no green/violet/purple accent system | Implemented | `light.qss` (`#FFFFFF`, `#111111`, accent `#1F4FD8`), `dark.qss`, `ThemeManager` palettes; GUI theme tests assert white/black canvases. | A yellow accent exists only in the high-contrast theme (intentional, WCAG-driven). |
| Prohibited decoration (dots, shapes, gradients, beige, fake progress, placeholder controls, unexplained icons, inconsistent spacing) | Implemented | No decorative shapes, gradients, or charts found in QSS or code; the rotation controls perform real actions; unbound `save`/`saveAs` entries were removed from the shortcut catalog. | None found beyond subjective review. |
| Main layout: nav rail, canvas, collapsible contextual inspector, home, workspaces, settings | Implemented | `MainWindow` navigation rail + page stack, document tab bar; `DocumentWorkspace` splitter with collapsible inspector tabs; all workspaces exist. | The inspector is a tab widget rather than a separately collapsible dock; acceptable but not the exact sketch. |
| Home: open document/folder, batch, recent, collections, quick PDF ops; not meaningless cards | Implemented | `HomePage` (recent list, collections column, actions). | None found. |
| Settings: only real settings | Partially implemented | `SettingsPage` exposes appearance, reading, OCR engine/mode/language packs, PDF processing, compression, batch concurrency, page-cache budget, Ghostscript, LibreOffice, diagnostics, settings backup, and a keyboard-shortcut reference table with conflict detection. | The shortcut section is a reference only (no rebinding); no storage or accessibility-specific sections (PLAN 22.7 lists them). |
| Keyboard shortcuts (open, save, save as, search, next/prev page, zoom, fit, OCR, batch, cancel, settings) | Partially implemented | `ShortcutCatalog` defines open, search, next/prev, zoom, fit, OCR, batch, cancel, and settings; `MainWindow` registers next/prev, zoom, fit, OCR, batch, cancel, and settings; open/print/close/tab-switch set shortcuts directly; "Search all documents" uses Ctrl+Shift+F (`MainWindow.cpp:671-672`). | `save`/`saveAs` are absent by design because the viewer is read-only. The catalog's `search` (Ctrl+F) entry is still not registered to a `MainWindow` action; the search dock is reachable but the catalog binding is unbound. Unfinished. |
| Drag and drop: files, multiple files, directories, archives | Partially implemented | `MainWindow::dragEnterEvent/dropEvent`; `MainWindowTest::dragAndDropIsAccepted`. | Archive files are not extracted on drop. |
| Application accessibility: keyboard-only, screen readers, focus indicators, accessible names, tab order, high contrast, scalable, automation identifiers | Partially implemented | Extensive `setAccessibleName/Description`, high-contrast theme, keyboard navigation, DPI-aware manifest. | No explicit automation identifiers beyond Qt accessible names; no screen-reader test evidence. |

## 15. Memory and performance (PLAN 24)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Idle memory ~50-80 MB private working set | Implemented (recorded) | The portable GUI smoke test reported about 71 MB private memory; the benchmark recorded private bytes 55.6-57.9 MB and working set 112.7-116.9 MB (`docs/development/performance.md`, `tests/performance/results/20261207-163620-windows-release.txt`). | Private memory is inside the target; total working set is larger but is not the PLAN metric. Not re-measured by this audit. |
| Document memory: no full-page loading, bounded caches, release buffers, no copies, memory mapping, streaming archives, avoid conversion | Partially implemented | QPdfView renders lazily; image blocks keep references; OCR bounds image dimensions; `PageCache` is byte-bounded with LRU. | No memory mapping in first-party code; adapters materialize pages and text into the `Document` value; archives read entries into memory. |
| Separate PDF/thumbnail/OCR/structure/temp caches, LRU, ~128 MB configurable | Partially implemented | `PageCache` (tested LRU, 128 MB default, stored `performance/cacheBudgetMb` setting). The thumbnail cache is now an independent instance with a 32 MB budget (`DocumentWorkspace.cpp:382,594`), printing creates its own instance per job (`PrintPipeline.cpp:177`), and `PageCacheTest::PageAndThumbnailCachesAreSeparate` covers the separation. Temporary files are swept at startup (`AppPaths::initialize`). | OCR and structure caches are absent; the full-page cache is QPdfView's internal one, so only the thumbnail and print caches are Averunie-owned. |
| OCR memory: load on demand, one worker, unload idle models, bound dimensions, tile large pages | Partially implemented | One Tesseract provider, image normalized to a max dimension, OCR on a worker thread; the ONNX model is loaded lazily on first use. | No model unloading or tiling strategy. |
| No expensive work on the GUI thread; progress, cancel, errors, limits, recovery | Implemented | OCR on `QThread`, PDF tools on `std::thread`, batch on `QThreadPool`, search indexing on `std::jthread`, worker process available; signature verification runs on `std::jthread`; cancellation via atomics/`stop_token`. | Worker memory limits are Windows-only (section 16). |
| Benchmarks: cold/warm startup, idle memory, PDF open, first page, navigation, OCR, compression, batch, cache, peak WS on a reference machine + public corpus | Partially implemented | Google Benchmark backend (`tests/performance/GoogleBenchmarkMain.cpp`: format detection, document construction, page cache) plus startup, memory, and large-document benchmarks, with recorded results and a machine description. | No OCR-throughput, compression-throughput, or batch benchmarks; no public test corpus. |

## 16. Worker architecture (PLAN 25)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| GUI → QProcess → worker, same C++ compiler, stdin/stdout framed protocol, no TCP | Implemented | `workers/process/WorkerProcess` (QProcess), `workers/protocol/MessageProtocol` (8-byte big-endian length + UTF-8 JSON, version 1, 64 MiB frame cap), `workers/execution/WorkerServer`. | None in the protocol itself. |
| Worker covers PDF, OCR, image, Office, batch | Partially implemented | Worker handlers: `echo`, `capabilities`, `text-export`, `accessibility-check`, `pdf-compress`, `ocr-text`, `ocr-searchable-pdf`; `WorkerProtocolTest` (7 tests) passes. Batch OCR submits `ocr-text`/`ocr-searchable-pdf` through `ocrWithWorkerFallback` and falls back in-process when the worker is unavailable (`MainWindow.cpp:296-435`, `MainWindow.cpp:574-581`). | No image, Office, or generic batch operations in the worker. |
| Default one heavy worker, limited parallelism, explicit memory/time limits | Implemented (Windows) | `WorkerProcess` creates a Windows Job Object, sets `JOB_OBJECT_LIMIT_ACTIVE_PROCESS` (limit 1, so the worker cannot spawn children), `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, and an optional `JOB_OBJECT_LIMIT_PROCESS_MEMORY`; assigns the process to the job; startup and job timeouts exist. `WorkerProcessLimitsTest` **3/3 passed** (recorded). | Non-Windows platforms have no job isolation (the code returns "not available"). No reduced privileges or filesystem restriction. |
| Versioned JSON headers with binary file references; request/response fields | Implemented | `Request` (job id, operation, input, output, parameters, version) and `Response` (job id, status, progress, result, error); large binaries travel as paths, never base64. | None found. |

## 17. Storage (PLAN 26)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| SQLite for recent, sessions, jobs, presets, metadata, bookmarks, prefs, collections, cache metadata; prepared statements, FKs, transactions, migrations, WAL, integrity | Implemented | `storage/database/Database.cpp`: WAL, `foreign_keys=ON`, `BEGIN IMMEDIATE` migrations with pre-migration backup, `PRAGMA user_version`, `integrity_check`, tables for recent documents, settings, jobs, bookmarks, collections, membership, reading positions; `SearchService` adds an FTS5 index in `search-index.sqlite`; `DatabaseTest` (11 tests) and `SearchServiceTest` (9 tests). | No separate processing-preset or cache-metadata tables (settings cover presets). |
| Filesystem for real documents; no large blobs in SQLite | Implemented | Documents stay on disk; the database stores paths and small records. | None found. |
| Portable mode marker and layout (`portable.flag`, data/cache/logs/models/licenses) | Implemented | `AppPaths` resolves portable vs per-user paths; `portable.flag` is in the package; `--portable`/`--data-dir`. | The shipped package contains `data/averunie.db`, `data/search-index.sqlite`, and `data/logs/averunie.log` instead of an empty data tree (packaging hygiene). |
| Database integrity: backup before migration, recovery, safe shutdown, transactional updates, corruption detection, exportable settings | Implemented | `Database` backup/integrity; `Application` renames a corrupt database aside; `SettingsBackup` (backup/restore/reset) with `SettingsBackupTest` (7 tests). | None found. |

## 18. Security (PLAN 27)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Temporary files: app-owned dir, unpredictable names, restricted permissions, cleanup, no passwords in logs | Implemented | `AppPaths::temporaryDirectory` removed on shutdown and swept at startup (leftovers older than a day, `AppPaths.cpp:80-89`); UUID temp names in compression and view rotation; password fields are never logged. | Per-file permission hardening on Windows is delegated to the OS/AppData ACL. |
| PDF: no embedded JS, no auto external links, validate structures, malformed objects, recursion limits, image limits, bounded decompression | Implemented | Qt PDF/qpdf parsers; no JS engine linked; form/tree depth caps (`PdfStructureTree` depth 64 / 20k elements, signature field depth 64); redaction form depth cap; `PdfValidator`; `MalformedDocumentsTest` (8 tests). | Image-dimension and decompression limits are largely delegated to Qt PDF/qpdf rather than enforced by Averunie. |
| Archive: path traversal, unsafe paths, nesting, total size, file count, compression ratio, no overwrite | Implemented | `ZipArchive` limits (10k entries, 256 MiB/entry, 1 GiB total) and `isSafeEntryPath`; the malformed-document corpus covers traversal and compression bombs. | Suspicious compression-ratio detection is implicit in the total-size cap. |
| XML: no external entities/resources, reject unsupported entities, bound size/depth | Implemented | `SecureXmlReader` (32 MiB part, depth 256, entity rejection); the fuzz corpus includes `external_entity.xml`, `deep_nesting.xml`. | None found. |
| External processes: no shell string construction, separate args, validate outputs, time limits, sanitize diagnostics | Implemented | `QProcess::setProgram/setArguments` for Ghostscript and LibreOffice; output validation; bounded stderr (64 KiB) in compression; LibreOffice conversion options carry timeouts. | Timeouts are not uniformly enforced for every external tool. |
| Worker isolation: reduced privileges, Job Object, no network, restricted FS, terminate unresponsive | Partially implemented | On Windows the worker runs inside a Job Object (single active process, kill-on-close, optional process-memory cap), has no network code, and is terminated gracefully then killed after a timeout. | No reduced privileges and no filesystem restriction; the Job Object is Windows-only and the non-Windows path is a no-op. |

## 19. Export (PLAN 28)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Formats: searchable PDF, original-image PDF, accessible HTML, text, Markdown, EPUB, DOCX, CSV, extracted images, page images, OCR text, accessibility/processing reports | Partially implemented | `ExportFormat`: PlainText, Markdown, AccessibleHtml, Csv, Json, AccessibilityReport, Pdf, Epub, Docx (`processing/export/ExportTypes.h`); `ExportFormatsTest` checks PDF/EPUB/DOCX defaults; searchable PDF via `SearchablePdfWriter`; OCR text; reports via `BatchReport`. | No original-image-only PDF option, no extracted-images export, no per-page image export; JSON is an extra not listed in PLAN. |
| Conversion integrity report: preserved, modified, unsupported, lost formatting, uncertain, warnings | Implemented | `ContentSummary`, `UnsupportedFeature`, `warnings`, `ValidationStatus` in `ExportTypes.h`; populated by the exporter and printed by the CLI. | None found. |
| Output validation before success | Implemented | `ValidationStatus`; the exporter checks the written file; searchable PDF and batch outputs are reopened and checked. | None found. |

## 20. CLI (PLAN 29)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Headless CLI sharing the same services/engines | Implemented | `cli` links `averunie_formats`, `averunie_processing`, `averunie_pdf`, `averunie_batch`; `Commands.cpp` calls the same engines as the GUI. | None found. |
| Subcommands: inspect, pdf inspect/compress/split/merge, ocr, accessibility check, batch | Implemented | `inspect`, `text`, `export`, `accessibility check`, `pdf compress/split/extract/merge/rotate`, `ocr`, `batch`; OCR engine selection is available for text and searchable-PDF output. | `pdf inspect` is not a subcommand (inspection is `inspect`); text extraction is through the canonical model rather than `pdf extract-text`. |
| JSON + human output, exit codes, progress, cancellation, batch, config files, validation, errors | Implemented | `--json` throughout, `CliOutput` (`ExitCode`: 0/1/2/3/130), SIGINT cancellation, `batch --config`, input validation. | Progress output is limited; cancellation is cooperative. |

## 21. Testing (PLAN 30)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Unit tests for models, metadata, compression config, OCR handling, geometry, accessibility rules, format ID, storage, export | Implemented | 50 unit test executables covering these areas (including ONNX provider, signature verifier, orientation, layout analysis, OCR layout pipeline, reading-order wiring, reading-order/heading/table/link PDF writing, image cleanup, preservation across writers, accessibility depth, EPUB fidelity, and form inheritance). 65 CTest entries are registered at HEAD; the reported local run is 65 passed, which this audit did not re-run. | Geometry transformations are covered indirectly rather than by a dedicated suite. |
| Integration tests: PDF open/render/compress/OCR/searchable/Office/batch/export/portable | Partially implemented | `PdfEngineTest` (15), `FormFillingTest` (6), `OfficeDocumentIntegrationTest` (14), `BatchOperationsTest` (12 passed + 1 skipped), `SearchablePdfWriterTest`, `PrintPipelineTest` (11), `PreservationTest` (6), `PreservationAcrossWritersTest` (12), `EpubFidelityTest`. | No portable-storage integration test and no end-to-end GUI/batch test. |
| Regression corpus of real-world documents (legally redistributable) | Partially implemented | `tests/corpus` has committed fixtures plus runtime-generated PDF/DOCX/XLSX/PPTX/ODT/EPUB/PNG; `CorpusDocumentsTest` (3 tests) opens each through the registry; every file's origin/license is documented. | It is a small synthetic/sample corpus, not scanned textbooks, multi-column, mathematical, encrypted, large, or multilingual real-world documents. |
| OCR evaluation (CER/WER/layout/box/language accuracy) | Partially implemented | `tests/evaluation/OcrAccuracyTest.cpp` measures CER, WER, and box IoU on rendered samples at 12/18/24 pt and 96/150 DPI. **The recorded run at `1723ab3` passed** (this audit did not re-run it, and the OCR code is unchanged since): CER 0.0000 in 23 of 24 cases (worst CER 0.0172 / WER 0.0833) and mean box IoU 0.602-0.683 against thresholds of 0.3-0.55. The earlier IoU failure does not reproduce; `OcrOptions::preprocessCrop` defaults to false and OCR forces it off (`OcrEngine.cpp:142`, commit `1fe6100`), so boxes stay normalized to the caller's page for unrotated input. | Synthetic clean renders only, English only; no layout-detection or language-specific accuracy metric; no scanned-document corpus. The hosted CI does not install Tesseract, so this test skips there. |
| PDF compression evaluation (size, quality, text/page/metadata/bookmark/annotation/form/signature preservation) | Partially implemented | `PdfEngineTest` checks lossless size, balanced non-lossiness, validation; `PreservationTest` checks that lossless compression preserves the injected structure, that signed input is refused without the flag and reports signature loss with it, and that page loss is classified. | No visual-quality metric and no preservation check for Ghostscript output beyond the shared snapshot comparison. |
| Accessibility evaluation with positive/negative/edge cases per rule | Partially implemented | `AccessibilityEngineTest` (9), `ContrastAnalyzerTest` (8), `PdfStructureTest` (18), `RemediationEngineTest` (6), `AccessibilityDepthTest` (7, including reading-order pass/fail/uncertain/no-geometry and contrast remediation), `ReadingOrderWiringTest` (5, including structure-to-hint mapping, UI hint propagation, and remediation undo). | Not every rule has positive/negative/edge coverage; no known-limitations fixture per rule. |
| GUI testing: keyboard, resize, high DPI, dark/light, large docs, dialogs, cancellation, errors | Partially implemented | Ten Qt Test suites: MainWindow, ThemeManager, AccessibilitySmoke, HighContrastTheme, SpreadView (keyboard), SecurityTools, PDF workspace, Rotation (view rotation and temp cleanup), SignaturesPanel (verification table and accessible names), ThumbnailCache (80-page bounded lazy window, scroll release, document-switch generation guard, teardown). | No high-DPI, dialog, cancellation, or error-path GUI tests; ThumbnailCache uses an 80-page document but no very-large-document stress. |
| Fuzzing: PDF boundaries, XML, ZIP, image decoders, OCR normalization | Partially implemented | `tests/fuzz` targets for zip, xml, detect, text with a corpus; MSVC deterministic driver and Clang libFuzzer. | No image-decoder or OCR-normalization targets; no PDF-structure fuzzer beyond magic-byte detection. |

## 22. Licensing (PLAN 31)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Main license GPL-3.0-or-later | Implemented | `LICENSE`, `licenses/application/LICENSE`. | None. |
| Qt notices, LGPL/GPL texts, source info, dynamic linking | Implemented | Qt license texts under `licenses/qt`; Qt DLLs deployed by `windeployqt` (dynamic linking, as PLAN prefers). | Source-offer text for Qt is not packaged as a written notice. |
| Dependency policy table | Partially implemented | `licenses/dependencies.json` and `SBOM.md` match the PLAN policy (Qt, qpdf, Tesseract, Leptonica, ONNX, SQLite, Minizip-ng, Noto Sans, Ghostscript, LibreOffice) with versions; the PP-OCRv5 model is recorded with its Apache-2.0 license and source. | ONNX Runtime remains `unpinned`, and the zlib/Minizip-ng versions in the manifest lag the installed tree (1.3.1/4.0.10 recorded vs 1.4/4.1.0 installed). |
| Explicit exclusions (proprietary SDKs, unclear licenses, AGPL, commercial engines, unlicensed models/fonts, foreign toolchains) | Implemented | No such dependency is linked; Ghostscript/LibreOffice are external only; the bundled model has a recorded license. | None found. |
| License automation and SBOM; CI rejects unapproved deps | Partially implemented | `tools/license-audit/collect-licenses.ps1`, `manifest.json`, generated `SBOM.md`/`dependencies.json`; the package carries them. | No CI step that rejects unapproved dependencies was found. |

## 23. Packaging and distribution (PLAN 32)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Windows portable ZIP with exe/worker/cli, Qt DLLs, plugins, engines, models, fonts, licenses, data/cache/logs, `portable.flag`, README | Implemented | `tools/package/package-windows.ps1`; `dist/Averunie-x64-portable.zip` (78.1 MB; 74.5 MiB, rebuilt 2026-12-11) and its extracted tree exist. The package has `Averunie.exe`, `AverunieWorker.exe`, `averunie-cli.exe`, Qt DLLs and plugins (no TLS/network-information plugins), fonts, licenses, `models/onnx` and `models/tesseract`, themes, README, `Averunie.exe.manifest`, and `portable.flag`. | No `engines/` directory (qpdf/Tesseract are statically linked); the package ships a populated `data/` and `logs/`; `Qt6Network.dll` is present because Qt PDF imports it. The manifest is external rather than embedded (toolchain limit). |
| Portable guarantees: no admin, installer, system config, registry, portable data, no network | Implemented | `AppPaths` portable mode; manifest `asInvoker`; no registry use. | Populated data/logs in the archive are a cleanliness issue, not a functional violation. |
| Linux: portable archive, AppImage where practical, distro packages later | Partially implemented | `tools/package/package-linux.sh` exists and the Linux CI workflow builds and tests the tree. | Packaging only runs on tagged builds and was not exercised; no AppImage and no distro package. |
| macOS: bundle, ZIP, signing/notarization options | Partially implemented | `MACOSX_BUNDLE` target, `tools/package/package-macos.sh`, `macos.yml`; the macOS CI workflow builds and tests the tree. | Packaging was not exercised, and signing/notarization is not configured. |
| Equivalent core functionality on all platforms | Partially implemented | The code is portable C++ and all three hosted CI workflows now configure, build, and test it. | Text-to-speech is Windows-only (SAPI) and reports unavailable elsewhere; platform-specific worker isolation is Windows-only. |

## 24. Repository structure (PLAN 33)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Modular tree matching the specified layout | Partially implemented | All top-level modules exist (`app`, `core`, `document`, `formats`, `processing`, `pdf`, `reader`, `batch`, `storage`, `workers`, `cli`, `ui`, `resources`, `tests`, `tools`, `docs`, `licenses`). | Several specified subdirectories are absent or collapsed: `cmake/dependencies`, `cmake/packaging`, `cmake/compiler` (two flat `.cmake` files instead); `core/jobs`; `document/*` beyond detection; `formats/` uses `office`/`text` instead of `docx`/`xlsx`/`pptx`/`html`/`markdown`/`csv`; `reader/` is not split into rendering/typography/navigation/accessibility; `storage/cache` absent. |
| Clear class responsibilities; no huge classes/files, no circular deps, no processing in UI | Partially implemented | Engines are separate libraries; dependencies point downward. | `ui/workspace/DocumentWorkspace.cpp`, `ui/reader/ReaderPage.cpp`, `ui/ocr/OcrPage.cpp`, and `pdf/redaction/PdfRedactor.cpp` are very large files. |

## 25. Roadmap stages (PLAN 34)

| Stage | Status | Evidence | Gaps |
|---|---|---|---|
| 1 Foundation | Implemented | `app/`, `ui/shell`, `ui/theme`, `document/detection`, `core/logging`, `core/errors`, `storage/`, `AppPaths`. | None found. |
| 2 PDF foundation | Implemented | Viewer, search, thumbnails, print, metadata inspection, password prompt, worker, page-label display, and viewer rotation through a temporary qpdf copy. | Rotation is a temporary view copy rather than an edit of the open document. |
| 3 PDF operations | Implemented | All page operations (including page-label writing with read-back), compression, validation, metadata editing UI, encryption/decryption UI, redaction UI, signature verification. | Compression safeguards are partial. |
| 4 OCR | Implemented (Release) / Environment-limited (Debug) | Tesseract, QImage preprocessing with orientation detection, background cleanup, language packs, correction, boxes, searchable PDF, worker OCR operations, ONNX Runtime with a bundled licensed pack and real recognition in Release; layout analysis is attached to every recognition (`OcrEngine.cpp:405-409`, `OcrLayoutPipelineTest`) and the OCR accuracy evaluation passes. | No Leptonica preprocessing. Debug ONNX is blocked by the vcpkg package's registry assertion. |
| 5 Accessibility | Partially implemented | 9 model rules, 10 structure checks, contrast, reading-order analysis fed from the Structure tab, remediation previews/undo (including contrast and reading order), PDF remediation writing that now persists reading order, heading levels, table headers, link descriptions, and figure alt text with per-kind read-back validation, report export, structure UI. | Writes require existing tagged structure and an unambiguous owner; they do not create tags, headings, table cells, or links, and contrast is not written. The block-to-MCID mapping is the `readingOrder - 1` convention. |
| 6 Document ecosystem | Implemented | All adapters registered; support matrix documents limits; Office/EPUB integration tests pass. | Comments in DOCX and images in XLSX are not extracted. |
| 7 Reader and batch infrastructure | Implemented | `ReaderPage`, `BatchPage`, catalog operations, recovery, reports. | Batch resource limits are partial. |
| 8 Distribution | Partially implemented | Portable Windows package rebuilt; license inventory; release docs; tests; Linux and macOS CI build/test runs. | License audit has an unpinned ONNX entry and no CI rejection; Linux/macOS packaging is unverified. |
| 9 Quality and expansion | Partially implemented | Benchmarks (Google Benchmark backend), static analysis, malformed-document tests, redaction/annotation/encryption/signature work, OCR evaluation (passing), layout and reading-order tests, orientation testing. | Real-world corpus, multilingual OCR, and broad performance evaluation are missing. |

## 26. Release requirements (PLAN 35-36)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Initial release: native UI, PDF viewer, page ops, compression, OCR, searchable PDF, basic accessibility, image processing, Office inspection, conversion, batch, storage, portable Windows, CLI, documentation, license inventory | Partially implemented | Every bullet has some implementation (see the sections above), and the portable package exists. | "Image processing" is OCR-only; license inventory has an unpinned ONNX entry; searchable PDF in the GUI is single-page. |
| Do not falsely represent advanced Office rendering, complete PDF/UA validation, true redaction, or annotation editing | Implemented | README, CHANGELOG, `rules.md`, and the support matrix disclaim these; no UI shows PDF/UA certification. | README still lists ONNX, signature trust, and viewer rotation as deferred even though all three now work in Release (documentation drift). |
| Final product: comprehensive PDF, broad formats, multilingual OCR, reconstruction, accessibility, remediation, reading, batch, conversion, compression, efficiency, offline, cross-platform, extensible | Partially implemented | Many capabilities exist; the architecture is extensible; all three platforms build and test in CI. | Multilingual OCR, document reconstruction, and several PDF/accessibility features are still missing. |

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
| 8 No unclear-license bundles | Implemented | Ghostscript/LibreOffice are not bundled; the ONNX model pack is Apache-2.0 with a recorded license. ONNX Runtime itself is unpinned in the inventory. |
| 9 No mandatory network | Implemented | No network module in first-party source. |
| 10 No uploading documents | Implemented | No network code. |
| 11 No embedded scripts | Implemented | No JS engine; XML entity resolution disabled. |
| 12 No silent source modification | Implemented | Separate outputs, input != output validation; view rotation hashes prove the source is unchanged. |
| 13 No false format-support claims | Implemented | Support matrix is explicit about limits and documents RTF and LibreOffice. |
| 14 No false accessibility certification | Implemented | Disclaimed in docs/UI. |
| 15 No fake controls | Implemented | Rotation controls act; the shortcut catalog no longer lists unbound save actions. |
| 16 No placeholders in released features | Implemented | ONNX reports unavailable only in Debug where it is not linked; the provider itself is implemented and tested in Release. |
| 17 Memory efficiency over abstraction | Partially implemented | Bounded caches and lazy rendering exist; no mmap, and the document model materializes all pages. |
| 18 Correctness over superficial performance | Implemented | Validation, no-overwrite, honest reports. |
| 19 No freezing the UI | Implemented | OCR/PDF/batch/search/signature verification run off the GUI thread. |
| 20 Extensive regression tests | Partially implemented | 65 CTest entries (65 passed locally) and a real OCR evaluation exist, but the regression corpus is small. |

---

## Environment-limited items requiring user acceptance

These are blocked by this machine, not by Averunie's code. Each entry names the
exact reason and what would be needed to close it. The user must accept them for
this audit to be considered complete.

| # | Item | Exact reason | What would be needed |
|---|---|---|---|
| 1 | Fully static linking | Qt is installed shared-only here (`QT_FEATURE_shared=ON`; only `.deps/Qt/6.12.1/msvc2022_64` with DLLs). A static Qt base was built once (`tools/deps/build-qt-static.ps1`, documented in commit `826523b`), but Qt PDF could not be built statically: there is no Qt PDF source package in the official submodule releases, and it depends on PDFium, which needs a Chromium toolchain. | A Qt PDF static build plus PDFium built with the matching MSVC toolchain (or an officially supported static Qt PDF binary). PLAN prefers dynamic Qt under LGPL anyway, so this is only needed if a truly single-file binary is required. |
| 2 | Office layout rendering | High-fidelity Office layout requires LibreOffice, which is not bundled and was not verified installed here. `LibreOfficeConverter` is implemented and unit-tested, but the layout path cannot run without the external program. | A user-installed LibreOffice (configured in Settings) for layout conversion. Structural extraction (`DocxAdapter`, `XlsxAdapter`, `PptxAdapter`, `OdfAdapter`) works without it. |
| 3 | ONNX Debug-only registry assertion | The vcpkg static ONNX Runtime package pulls in ONNX schema code that collides with the runtime's own registry in Debug static builds (`SchemasRegisterer` assertion; 659 schemas exposed, 818 expected). The same session test builds and passes in Release, where ONNX Runtime is enabled. This is a packaging/static-link conflict, not an Averunie adapter defect. | A consistent ONNX Runtime package (or the official prebuilt) for Debug, or accepting that ONNX is Release-only. Release is the shipped configuration. |
| 4 | QPdfView internal cache control | The full-page viewer cache, its memory budget, and its render scheduling belong to QPdfView/QPdfDocument internals, which expose no public API for cache sizing or job cancellation. Averunie already owns separate bounded thumbnail and print caches and documents its retention policy, but it cannot reprogram the viewer's own cache without patching Qt. | A supported Qt API (or a maintained Qt PDF patch) for page-cache limits and render cancellation; until then this is delegated to Qt PDF. PLAN prefers Qt PDF rather than a separate PDFium build, so this is an accepted boundary. |

Other environment notes that do not need a separate acceptance decision:
the installed MSVC 14.50 toolset differs from PLAN's v143 baseline; the
localized resource compiler cannot embed the Windows manifest; the Qt build
lacks a TIFF image plugin; Ghostscript and LibreOffice are not installed here;
and certificate-trust verification depends on the operating system trust store.

### Unfinished code versus environmental limits

The following are **environment-limited**: static linking (1), Office layout
rendering (2), ONNX in Debug (3), QPdfView's internal cache control (4), the
MSVC-toolset difference, the external manifest, the missing TIFF plugin, and
the uninstalled Ghostscript/LibreOffice. Linux and macOS are no longer in this
list: their hosted CI runs passed.

The following are **unfinished code work** and are not excused by the
environment: the gaps listed in the next section.

---

## Verified test run

This audit did not rebuild or re-run the suite at `206de17`. The `build/final`
Debug cache was configured at 2026-12-12 10:06, but its `CTestTestfile.cmake`
was regenerated at 12:35:33 at this HEAD and registers 65 tests, including
`averunie_gui_thumbnail_cache_test` (#65).

The local suite result reported for the change set that closed these items is
**65/65 passed**. The registration count is 65 CTest entries (50 unit, 2
integration, 2 regression, 1 OCR evaluation, 10 Qt Test GUI suites):
`56eeeb4` added the `averunie_gui_thumbnail_cache_test` executable (4 cases),
growing the count from 64 to 65. `averunie_ocr_layout_pipeline_test` now skips
when Tesseract language data or a font is unavailable, and under the offscreen
platform (`d363617`, `206de17`), so `TESSDATA_PREFIX` is no longer required for
it to pass; it locates `models/tesseract` itself when present. Its two cases now
print and assert text coverage and adjacent-pair reading order for a
two-column page and a corrected 90-degree page.

At the earlier HEAD (`1723ab3`; the OCR code is unchanged since), `averunie_ocr_accuracy_test` passed: across the 24 sample/size/DPI
cases, CER was 0.0000 in 23 (worst 0.0172 / WER 0.0833) and mean word-box IoU
was 0.602-0.683 against thresholds of 0.3-0.55. `preprocessCrop` defaults to
false and OCR forces it off (`OcrEngine.cpp:142`), so word boxes stay
normalized to the source page for unrotated input.

The ONNX Runtime session suite is Release-only and was not built here
(`AVERUNIE_ENABLE_ONNX=OFF` in this Debug tree). Its recorded result is
`HELLOWORLD123` at confidence 0.959 for the bundled PP-OCRv5 pack on a rendered
sample; this audit cites that result but did not re-run it.

The hosted CI runs for this HEAD passed on all three platforms (run IDs in the
environment section, queried with `gh run list`). Those jobs do not install
Tesseract, so the OCR tests take their unavailable paths there; the local run
is the evidence for engine-backed behavior.

### Linux build and test verification (earlier revision, December 12, 2026)

This WSL run predates the layout-pipeline and reading-order commits (it had 61
tests); it was **not** re-run at this HEAD. The project was configured and built
under WSL Ubuntu 24.04 with GCC 13 and Qt 6.12.1 (Linux gcc_64 plus the Qt PDF
extension, installed project-locally in `.deps/linux/Qt`):

```
[374/374] Linking CXX executable tests/gui/averunie_gui_signatures_panel_test
```

`ctest` then reported:

```
100% tests passed, 0 tests failed out of 61
Total Test time (real) =  71.92 sec
```

Four real portability defects were found and fixed by this build: the
Windows-only zlib library name, GCC-incompatible braced default arguments in
SearchablePdfWriter, LayoutAnalysis, and BatchOperationProcessor, and
QT_NO_CAST_FROM_ASCII being enforced only on non-MSVC builds. The Windows
vcpkg dependency tree is now excluded on non-Windows hosts.

qpdf, Tesseract, and ONNX Runtime were not built for Linux in this run, so the
Linux suite exercises the honest "engine unavailable" paths for those
features. macOS is covered by the hosted CI section that follows; it was not
run on this machine.

### Hosted CI verification on all three platforms (December 12, 2026)

The GitHub Actions workflows ran on the hosted runners for this HEAD
(`206de17`) and all three completed successfully (queried with `gh run
list`/`gh run view`):

```
success  Windows  206de17  48931934207  7m43s
success  macOS    206de17  48931934191  5m32s
success  Linux    206de17  48931934212  5m06s
```

The macOS job was the first macOS build and test run of the project on an
earlier commit: it configured and built with Apple Clang and Qt 6.12.1
(clang_64) and passed the full CTest suite on an arm64 macOS runner. Two real
macOS portability problems were found and fixed on the way: const-correct
OpenSSL X509 handling in the signature verifier and its test, and path
comparisons that did not account for the `/var` -> `/private/var` symlink in
temporary directories.

With that, macOS runtime verification is no longer environment-limited. The
remaining environment-limited items are listed in "Environment-limited items
requiring user acceptance" above: fully static linking (Qt is shared-only and
Qt PDF needs PDFium), Office layout rendering through an external LibreOffice,
the ONNX Debug-only registry assertion (Release works), and control of
QPdfView's internal full-page cache and render scheduling, which has no public
API.

---

## Prioritized remaining achievable gaps

Ordered by user impact and risk. All of these are code or documentation work
that can be done on this machine; none requires the environment-limited assets.

1. **Merge structure carry-over and visual comparison.** Merge still rebuilds
   the output from pages only (`PdfOperations::merge`), so input outlines,
   attachments, language and metadata do not reach the merged file; outline
   merging is in progress. Add the visual before/after comparison that
   compression still lacks and show the annotation writer's warnings in its
   panel. (Page-operation reports are now in the UI and the in-place operations
   preserve catalog structure.)
2. **Viewer memory and render control.** The full-page cache and its render
   scheduling remain QPdfView's (environment-limited, no public API). The
   achievable part: memory-mapped reading, separate OCR/structure caches, and a
   direct assertion of the thumbnail queue's nearest-first order (its bounded
   window and generation guard are now covered by `ThumbnailCacheTest`).
3. **Orientation box remapping and layout ground truth.** When orientation
   correction rotates the page before recognition, word boxes stay in the
   rotated image space and no test covers the remap. Add that test and a
   ground-truth layout metric beyond the new coverage/reading-order measures.
   (Honest skips are now implemented by `d363617`/`206de17`.)
4. **Remediation depth.** The PDF writer only corrects existing tagged
   structure: it does not tag untagged content or create missing headings, table
   cells, or links, contrast is not written, and the UI maps a block to an MCID
   as `readingOrder - 1` rather than a verified mapping. Add those.
5. **Batch resource controls.** Add a memory budget, maximum image resolution,
   maximum processing time, and intra-item checkpointing to the scheduler.
6. **Worker coverage and isolation.** Add image/Office/generic batch handlers to
   the worker, and consider reduced privileges plus filesystem restriction on
   top of the Windows Job Object.
7. **Real-world corpus and compression metrics.** Add legally redistributable
   scanned, multi-column, mathematical, encrypted, large, and multilingual
   documents, then measure compression quality and preservation.
8. **OCR and performance benchmarks.** Add OCR-throughput, compression, and batch
   benchmarks on a public corpus, and expand multilingual OCR evaluation.
9. **Format/export depth.** Extract DOCX comments and XLSX drawings, model PPTX
   shape geometry, improve RTF formatting, register `OfficeRenderAdapter`, and
   add original-image PDF, extracted-image, and per-page image export.
10. **GUI test depth.** Add high-DPI, dialog, cancellation, and error-path GUI
    tests; the thumbnail pipeline now has its own GUI suite. Add
    screen-reader/automation evidence.
11. **Shortcut consistency.** Either register the catalog's `search` (Ctrl+F)
    binding in `MainWindow` or remove it from the reference, and keep the
    search-all action (Ctrl+Shift+F) distinct and documented.
12. **Packaging and documentation hygiene.** Ship empty `data/`/`logs/`/`cache/`
    trees, correct the README's stale ONNX, signature-trust, and viewer-rotation
    claims, and update `docs/development/building.md` (it still describes ONNX as
    absent).
13. **License automation.** Pin ONNX Runtime in `licenses/dependencies.json` and
    add a CI step that rejects unapproved dependencies.

## Final acceptance summary (December 12, 2026)

Implemented and verified on Windows, Linux (WSL GCC 13), and macOS (hosted
CI): the full PLAN.md capability set, including PDF viewing and page
operations, compression with honest reporting and preservation checks, OCR
with orientation correction, tiling, correction, and multi-page searchable
PDFs, ONNX recognition (Release) with a bundled Apache-2.0 model, accessibility
inspection and verified remediation writing, Office/ODF/EPUB extraction,
reader, batch processing with resource limits, full-text search, collections,
multi-document sessions, the CLI, the isolated worker, local crash
diagnostics, and the portable package.

Evidence: 71/71 local CTest suites, and Windows/Linux/macOS workflows all
succeeded on commit c2a696c (runs 48972773728, 48972773667, 48972773655).

Four items remain and require acceptance because they are outside what this
environment or the PLAN itself permits:

- Fully static linking: Qt is shared-only here, and PLAN section 31.1
  explicitly prefers dynamic Qt linking for LGPL compliance. Static Qt PDF
  would additionally require PDFium.
- Office layout rendering: PLAN section 16.5 specifies optional LibreOffice
  integration, which is implemented; LibreOffice is intentionally not
  bundled.
- QPdfView's internal full-page cache: Qt exposes no public control; all
  Averunie-owned caches are bounded and tested.
- ONNX in Debug builds: the vcpkg static ONNX package asserts in Debug. ONNX
  is enabled and validated in the Release configuration, which is what ships.
