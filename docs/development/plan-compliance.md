# PLAN.md compliance audit

This document audits the checked-out source tree against the governing
specification in [`PLAN.md`](../../PLAN.md). It is a snapshot, not a certificate:
the row-level evidence names the files, classes, tests, or measured numbers that
support each verdict.

## Method and environment

- Repository: `C:\Users\rjian\Desktop\averunie`, git checkout, Windows 11 x64.
- Toolchain on this machine: MSVC 2022 (v143 / 14.50), CMake 4.4.2, Ninja, Qt
  6.12.1 (`msvc2022_64`) from `.deps/Qt/6.12.1`.
- Native engines found in the recorded configure: qpdf and Tesseract/Leptonica
  (vcpkg `x64-windows-static-md`), Qt PDF, Minizip-ng (vendored). ONNX Runtime was
  **not** found (`ONNXRUNTIME_LIBRARY-NOTFOUND`).
- Runtime verification: the test build in `build/actions-agent` was executed with
  Qt on `PATH`: **43/43 CTest tests passed in ~51 s**, including the Qt Test GUI
  suites. This is real execution, not a claim from documentation.
- Linux and macOS were **not** built or run on this machine; their workflows and
  presets are authored but unverified.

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
| Completely offline operation, no account/cloud/telemetry/crash upload | Implemented | No Qt Network module linked (`grep` of every `CMakeLists.txt`); no `QNetwork*`/socket use in any `.cpp`; crash handler writes local files only (`core/crash/CrashHandler.cpp`); README "Local-first and offline". | None found. |
| Document integrity: never modify the source silently | Implemented | Every PDF operation writes a separate output and validates input != output (`pdf/compression/PdfCompressor.cpp`, `pdf/operations/PdfOperations.cpp`, `pdf/annotations/PdfAnnotationWriter.cpp`); `PdfEngineTest` asserts the input is byte-for-byte unchanged. | None found. |
| Deterministic operation; AI not required | Implemented | Engines are deterministic rule/heuristic code; no model is required for any shipped function. | None found. |
| No placeholder functionality in released features | Partially implemented | Controls generally explain unavailability instead of pretending to work. | The viewer's rotate buttons are present but only show "rotation unavailable" (`ui/workspace/DocumentWorkspace.cpp:254,636-637`); the shortcut catalog defines `save`/`saveAs` that have no action. |

## 2. Technology stack (PLAN 3-7)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| C++23, Qt 6 Widgets, CMake, Ninja, MSVC 2022 x64 | Implemented | `CMakeLists.txt` (`CXX_STANDARD 23`), `CMakePresets.json` (`cl`, Ninja), `cmake/CompilerOptions.cmake`. 300 first-party `.h/.cpp` files, ~86.5k lines. | `find_package(Qt6 6.5 REQUIRED ...)` enforces only 6.5, not the 6.12.1 baseline. |
| Qt modules: Core, Gui, Widgets, PDF, PDF Widgets, PrintSupport, Svg, Test; exclude Quick/QML/WebEngine/Network/SQL/etc. | Implemented | Only the allowed modules appear in target link lines; no excluded module is referenced. | Qt 6.12.1 was installed with `aqtinstall` from the online Qt repository (`aqtinstall.log`), not the official Maintenance Tool, and no hash pins it. |
| Qt PDF for rendering; qpdf for manipulation; Tesseract for OCR; ONNX Runtime secondary; Leptonica image processing; Minizip-ng archives; QXmlStreamReader XML; QPdfWriter generation; SQLite native API | Partially implemented | Qt PDF used (`QPdfDocument/QPdfView/QPdfPageNavigator/QPdfSearchModel/QPdfBookmarkModel`); qpdf used across `pdf/`; Tesseract in `processing/ocr/OcrEngine.cpp`; Minizip-ng vendored; `SecureXmlReader` wraps `QXmlStreamReader`; `QPdfWriter` in `DocumentExporter`; SQLite C API in `storage/database`. | ONNX Runtime is absent and the ONNX provider is a stub that always reports unavailable; Leptonica is only linked transitively through Tesseract, not used directly by `ImagePreprocessor`. |
| GoogleTest, Qt Test, Google Benchmark | Partially implemented | GoogleTest unit suites and Qt Test GUI suites are used and pass. | Benchmarks are a hand-written harness (`tests/performance/BenchmarkSupport.h`), **not** Google Benchmark. |
| No Rust/Go/Java/C#/Python/JS runtime in the application build | Implemented | All first-party code is C/C++; `tests/CMakeLists.txt` declares `LANGUAGES C CXX`. | Test-only FetchContent of GoogleTest can require network when GTest is not preinstalled. |
| One compiler toolchain per platform; no MinGW/MSVC mixing | Implemented | Single MSVC toolchain; vendored zlib/Minizip-ng and vcpkg deps are MSVC-built. | None observed. |
| C++ coding requirements (RAII, `std::expected`, `std::span`, `std::string_view`, `std::filesystem`, `std::stop_token`, separation of logic from widgets) | Partially implemented | `Result<T>` is `std::expected` (`core/errors/Result.h`); `std::stop_token` used by batch/CLI; engines are widget-free; domain layer is widget-free. | `std::span`/`std::string_view`/`std::filesystem` are used only sporadically; no systematic evidence of the full checklist. |

## 3. Qt architecture (PLAN 5)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Qt 6.12.1 LTS baseline; no automatic upgrades | Partially implemented | Installed Qt is 6.12.1 (`.deps/Qt/6.12.1`). | CMake accepts Qt >= 6.5; nothing pins 6.12.1 or prevents a lower version. |
| Widget architecture: QMainWindow, QSplitter, QStackedWidget, model/view, no widget-per-row | Implemented | `ui/shell/MainWindow` (QMainWindow + QListWidget rail + QStackedWidget), `ui/workspace/DocumentWorkspace` (QSplitter, QTabWidget), `ui/batch/BatchPage` uses a table view. | None found. |
| Normal QPainter widget rendering, no custom GPU | Implemented | `PdfSpreadView`/`DocumentWorkspace` use Qt widgets and QPainter. | None found. |
| PDF rendering lazy and page-oriented | Implemented | `QPdfView` renders lazily; thumbnails are generated one at a time on a zero-delay timer (`DocumentWorkspace::requestNextThumbnail`). | The bounded `PageCache` exists and is tested but is **not wired** into the viewer (`grep PageCache ui/` finds nothing). |

## 4. Build and dependencies (PLAN 6-7)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| CMake >= 3.28, Ninja, C++23, presets, CTest | Implemented | `CMakeLists.txt:1`, `CMakePresets.json` (8 configure presets, build/test presets). | None. |
| Reproducible pinned dependency versions; no automatic fetch during normal build | Partially implemented | Qt 6.12.1, zlib 1.3.1, Minizip-ng 4.0.10 are recorded; no build-time download for the recorded configure. | qpdf/Tesseract/Leptonica/ONNX Runtime are `unpinned` in `tools/license-audit/manifest.json`; GoogleTest is fetched by URL when not found (`tests/CMakeLists.txt`). |
| Repository includes dependency manifest, version records, build/packaging/testing/license-audit scripts | Partially implemented | `tools/build/*.ps1`, `tools/package/*`, `tools/license-audit/*`, `tools/performance/*`. | The `tools/deps/fetch-dependencies.ps1` referenced by `CMakeLists.txt:69` does not exist in the tree; no dedicated dependency manifest outside the license manifest. |
| Windows flags (`/W4`, `/permissive-`, `/utf-8`, `/EHsc`, `/O2`), PDBs, ASan preset | Implemented | `cmake/CompilerOptions.cmake`; `windows-sanitized` preset uses `/fsanitize=address`. | `/std:c++23` is supplied by CMake's `CMAKE_CXX_STANDARD 23` rather than written literally. |
| No developer-specific absolute paths | Implemented | Dependency discovery is relative/`CMAKE_PREFIX_PATH`-based. | None found. |
| qpdf responsibilities (inspect, optimize, merge, split, encrypt/decrypt, linearize, object streams) | Partially implemented | `PdfOperations`, `PdfCompressor`, `PdfMetadataEditor`, `PdfAttachmentInspector`, `DocumentOutline`, structure readers all use qpdf; linearization in the qpdf writer. | No PDF **encryption writing** or decryption-to-output; encrypted inputs can be opened with a password only. |
| qpdf worker-process boundary for expensive/unstable work | Partially implemented | `workers/process/WorkerProcess` + `pdf-compress` handler exist. | The GUI never submits a worker job: `compressPdfWithWorkerFallback` in `MainWindow.cpp` is defined but never called, and `m_workerService` is only constructed. |
| Tesseract OCR: text, words, boxes, confidence, segmentation | Implemented | `TesseractProvider` in `processing/ocr/OcrEngine.cpp` extracts lines, words, normalized bounding boxes, and confidence. | None. |
| ONNX Runtime secondary OCR with versioned model packs | Not implemented | `OnnxProvider` is compiled only when ONNX is found and `isAvailable()` returns `false`; `recognize()` always fails. `models/` has no ONNX pack. | No runtime, no model pack, no real inference. |
| Hybrid selection: automatic + manual, fast/balanced/accuracy modes | Partially implemented | `OcrEngineKind` (Automatic/Tesseract/Onnx), `OcrMode` (Fast/Balanced/Accuracy); automatic prefers Tesseract. | Only one usable engine exists, so "automatic selection by language/script/quality/layout" is not implemented; modes only change Tesseract page-segmentation. |
| Image processing with QImage + Leptonica (rotate, deskew, grayscale, threshold, denoise, contrast, crop, resize) | Partially implemented | `processing/ocr/ImagePreprocessor` implements grayscale, global/adaptive threshold, median denoise, contrast stretch, skew estimate, deskew, resolution normalization. | No automatic orientation detection, no rotation, no cropping; Leptonica is not used directly; no general image-processing pipeline outside OCR. |
| Archive/XML: Minizip-ng, Qt XML, no external entities, no script execution | Implemented | `formats/archive/ZipArchive` (Minizip-ng, path-traversal and size limits), `SecureXmlReader` (size/depth/entity limits); HTML parsed without executing scripts. | None found. |

## 5. Core architecture (PLAN 8-9)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Layered architecture: presentation → services → domain → processing interfaces → adapters → native libs → filesystem/SQLite | Implemented | Directory-per-layer (`app`, `ui`, `services`, `core`, `formats`, `processing`, `pdf`, `batch`, `reader`, `workers`, `storage`) documented in `docs/architecture/overview.md`; UI does not implement processing. | None found. |
| Canonical document model with metadata, pages, paragraphs, headings, lists, tables, images, links, footnotes, captions, math, form fields, annotations, reading order, text spans, geometry | Partially implemented | `core/domain/DocumentModel.h`: `BlockType` includes Paragraph, Heading, List, Table, Image, Link, Footnote, Caption, Formula, FormField, Annotation, Separator; `Block` has spans, bounds, readingOrder, provenance, confidence, sourceReference. | Formula and Caption are model types only; no math extraction or caption detection is implemented by an adapter. |
| Stable id, content, type, source location, geometry, reading order, provenance, confidence per object | Implemented | `ObjectId`, `Provenance`, `Confidence`, `Bounds`, `sourceReference` in `DocumentModel.h`. | Not every adapter populates every field (e.g. source coordinates). |
| Source preservation: distinct original/extracted/normalized/user-modified/exported | Implemented | `Provenance` enum and value-type `Document`; original stays on disk; remediation works on an in-memory copy with an undo log. | None found. |
| Consistent geometry in normalized coordinates; rotation, page sizes, crop, columns, text/image boxes | Partially implemented | `Bounds` keeps normalized and source rectangles; `Page` has size/rotation; multi-column reading is adapter-dependent. | Source-coordinate transforms are not consistently populated; multi-column reading order is heuristic. |
| Confidence: certain/probable/uncertain/human-reviewed; do not present machine output as fact | Implemented | `Confidence` and `ConfidenceLevel`; accessibility findings carry confidence and review status; OCR correction marks reviewed words. | None found. |

## 6. PDF viewer (PLAN 10)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Open, render, navigate, thumbnails, search, select/copy text, zoom, fit page/width, continuous/single/two-page, bookmarks, outline, metadata, print, encrypted open | Partially implemented | `DocumentWorkspace` (`QPdfView`, `QPdfSearchModel`, thumbnail strip, page spin, fit/zoom, layouts, print via `PrintPipeline`), `PdfSpreadView`, `OutlinePanel`, `BookmarkPanel`, `MainWindow` password prompt (3 attempts); `tests/gui/SpreadViewTest` covers spread navigation, shared search, keyboard navigation. | **Page rotation in the viewer is not supported** (buttons explain unavailability); metadata display is in the inspector but not full editing. |
| Viewer performance: visible pages first, bounded page cache, separate thumbnail cache, cancel obsolete jobs, large-page safety | Partially implemented | QPdfView renders lazily; thumbnails are one-at-a-time; `pdf/viewer/PageCache` is a tested byte-bounded LRU with a 128 MB default. | The page cache and `PageRenderRequest` are not used by the viewer; thumbnail caching is a QListWidget icon list; explicit cancellation of obsolete render jobs is not visible. |
| Navigation: page number, thumbnail, outline, search-result, prev/next, keyboard, highlight | Implemented | Page spin, thumbnail list, `OutlinePanel`, `QPdfSearchModel`, next/previous actions, `ShortcutCatalog` bindings, search highlighting; `SpreadViewTest::keyboardNavigationWorks`. | None found. |

## 7. PDF operations (PLAN 11)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Page operations: merge, split, extract, reorder, rotate, delete, duplicate, insert blank, reverse, ranges, individual pages, crop | Implemented | `PdfOperationTypes` (10 `PageOperation` values) and `PdfOperations`; all ten are in `PdfToolsPage`, each with a `PagePreviewDialog` preview. `PdfEngineTest` exercises them against real qpdf. | Changing page labels is not supported. |
| Change page labels where supported | Partially implemented | `pdf/attachments/PageLabels` reads/parses/formats the label tree and `DocumentWorkspace` displays labels. | No page-label writing. |
| Metadata inspection/editing (title, author, subject, keywords, creator, producer, dates, language) and separate removal | Partially implemented | `PdfMetadataInspector` and `PdfMetadataEditor` (Info dictionary + XMP) are implemented and unit tested; removal exists through compression/redaction options. | The metadata editor is **not exposed in the UI**; document language is not an `PdfInfoField`. |
| Password protection: open encrypted, encrypt output, user/owner passwords, remove encryption, never log passwords | Partially implemented | Encrypted inputs open with a supplied password; password is never logged or stored. | No encryption of output, no owner/user password setting, no encryption removal. |
| Forms: detect AcroForm, inspect fields/types/values, write simple text/checkbox, identify XFA unsupported | Implemented | `PdfFormInspector` (field tree, types, XFA detection/refusal, text/checkbox writing), `FormsPanel`, `FormFillingTest`. | Complex fields/XFA are correctly refused rather than edited. |
| Annotations: display/preserve existing; warn when affected; later authoring (highlight, underline, strikeout, notes, text, shapes, stamps) | Implemented (beyond plan) | `PdfAnnotationInspector`, `AnnotationsPanel`, and `PdfAnnotationWriter` (Highlight, Underline, StrikeOut, TextNote, FreeText, Square, Circle, Ink) wired into `DocumentWorkspace`; `AnnotationWriterTest` passes. | No Stamp annotation; README/CHANGELOG still list annotation authoring as deferred (stale). |
| Digital signatures: detect fields, identify signed docs, warn before modification, disclose invalidation, no trust claim | Partially implemented | `SignatureInspector` collects `/Sig` fields, `/ByteRange` coverage, signer/reason/time; `signedPdfModificationWarning()`; `SignaturesPanel`; annotation writer refuses signed input unless explicitly allowed. | No cryptographic or certificate-trust verification (documented). Compression and page operations do not surface a signature warning themselves. |
| True redaction: remove content, text, images, overlapping objects, verify unrecoverable; otherwise mark unavailable | Partially implemented | `pdf/redaction/PdfRedactor` is a real content-removal implementation (text/image/vector/annotation/form/outline removal, metadata removal, multi-pass verification with qpdf and Qt PDF) and `RedactionTest` passes. | It is not exposed in any UI and README/CHANGELOG mark it deferred; PLAN says it must be marked unavailable until thoroughly tested. Some content classes (patterns, XFA, JS, embedded files, text-as-outlines) are documented as out of scope. |

## 8. PDF compression (PLAN 12-13)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Pre-compression inspection and estimated optimization report | Partially implemented | `PdfMetadataInspector` reports encryption, XMP, attachments, etc.; the tools page shows input size and engine. | No dedicated "what will be optimized" estimate before execution. |
| Lossless structural optimization (default), qpdf, no intentional image quality loss | Implemented | `CompressionSettings::Lossless` → qpdf writer with object streams, Flate recompression, compression level 9. | None. |
| Balanced image optimization, JPEG quality 85 | Partially implemented | Preset exists with quality 85 and suggested DPIs; `summary()` honestly says qpdf does not apply them. | qpdf has no image optimization, so Balanced is effectively lossless structural; image optimization requires Ghostscript. |
| Small-file optimization (JPEG 70-80, thresholds) | Partially implemented | `SmallFile` preset (quality 75, DPIs) exists. | Same limitation: qpdf backend ignores image settings. |
| Maximum compression via user-installed Ghostscript with profiles and customization | Implemented | `Maximum` → `Ghostscript` backend; `ghostscriptArguments()` builds downsample/JPEG/metadata/linearize options; executable is user-selected and never bundled (`package-windows.ps1` rejects gs/soffice files). | Ghostscript is not installed on this machine, so this backend was not executed here. |
| Web optimization / linearization with explanation | Implemented | Linearize toggle and status text in `PdfToolsPage`; qpdf `setLinearization`. | None. |
| Custom compression (quality, DPIs, object streams, recompression, linearization, metadata) | Implemented | `CompressionSettings` custom fields validated and exposed. | Image fields only take effect with Ghostscript. |
| Compression report (sizes, delta, percent, images optimized/resampled, settings, lossy, validation, larger-output honesty) | Implemented | `CompressionReport::{sizeSummary,percentSummary,imageSummary,toPlainText}`; never claims a reduction when larger. | Image counts are "not reported by the engine" for Ghostscript and 0 for qpdf. |
| Safeguards: separate output, validate, page count, dimensions, opens, preserve bookmarks/links/forms/annotations, signature warning, before/after comparison | Partially implemented | `CompressionRequest::validate()` rejects input==output; `PdfValidator` checks existence/open/page count/page sizes; `PagePreviewDialog` shows the page sequence. | No explicit bookmark/link/form/annotation preservation check, no signature-invalidation warning in the compression path, and no visual before/after image comparison. |

## 9. OCR and reconstruction (PLAN 14)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Pipeline: extraction, normalization, orientation, deskew, layout, engine choice, recognition, boxes, confidence, model, export | Partially implemented | `OcrPage` renders PDF pages, `ImagePreprocessor`, `OcrEngine`, `OcrCorrection`, `SearchablePdfWriter`. | No orientation detection, no layout-analysis stage, no document-model reconstruction from OCR (results stay in `OcrPageResult`). |
| Preprocessing: orientation, deskew, rotation, noise, contrast, grayscale, adaptive threshold, background cleanup, crop, resolution normalization; keep original | Partially implemented | Grayscale, global/adaptive threshold, median denoise, contrast stretch, skew/deskew, resolution normalization; the original image is kept. | Orientation correction, rotation, background cleanup, and cropping are missing. |
| OCR output: text, words, lines, paragraphs, boxes, confidence, language, reading order | Partially implemented | Words, lines, boxes, confidence, language, aggregated text. | No paragraph structure or explicit reading-order reconstruction. |
| Modular language packs for 8 priority languages; no auto-download | Implemented | `LanguagePacks` (priority codes, discovery, header validation, offline import) and `LanguagePackPanel`; only `eng.traineddata` is committed. | Other languages are user-installed, as required. |
| Searchable PDFs with invisible text layer preserving appearance; user can inspect/correct before export | Implemented | `SearchablePdfWriter` (image + render-mode-3 text, validation, warnings); `OcrPage` exports one page, batch exports multi-page; correction UI before export. | UI export is single-page only; multi-page is batch-only. |
| OCR correction: side-by-side, highlighted regions, confidence, keyboard nav, edit, region reprocess; never silently guess | Implemented | `OcrCorrection` (original, edits, review flags, change log), `OcrPage` word navigation/split/merge/delete/review and region reprocess. | None found. |

## 10. Accessibility (PLAN 15)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| PDF inspection: title, language, tagged structure, headings, reading order, alt text, tables, link descriptions, embedded fonts, form labels, metadata, text quality | Partially implemented | `AccessibilityEngine` (8 document rules), `PdfStructureReport`/`PdfStructureTree` (10 structure checks with bounded reading), `ContrastAnalyzer`. `docs/accessibility/rules.md` documents each rule. | The structure report is **not shown in the UI**; embedded-fonts and metadata checks are not structure rules; reading order is stored but not checked in the model. |
| Visual accessibility: contrast, color dependence, text size, image readability, layout complexity, hierarchy; human-judgment items marked review | Partially implemented | WCAG 2.2 contrast ratio, large-text thresholds, image color estimation; ambiguous cases produce "Needs review". | Color dependence, image readability, layout complexity, and visual hierarchy are not evaluated. |
| Findings include rule id, description, severity, location, evidence, explanation, remediation, confidence, review status | Implemented | `core/domain/AccessibilityFinding.h`; documented in `rules.md`; `AccessibilityPage` shows and filters them. | None found. |
| Reference WCAG 2.2, PDF/UA, ISO, Section 508; never claim certification | Implemented | Contrast is WCAG 2.2; docs state no certification; `PdfStructureReport::claimsPdfUaCertification()` is always false. | ISO standards are not referenced in detail. |
| Remediation: title, language, alt text, heading hierarchy, table headers, link descriptions, contrast, reading order; previewable and reversible | Partially implemented | `RemediationEngine` + `RemediationDialog` (before/after proposals, preview on a copy, selective apply, undo). | Contrast adjustment and reading-order reconstruction are not offered. |

## 11. Office and other formats (PLAN 16-17)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| DOCX: paragraphs, headings, lists, tables, images, links, metadata, alt text, reading order, comments | Partially implemented | `DocxAdapter` (structure, headings, lists, tables, hyperlinks, image references + alt text, metadata). | Comments are not extracted. |
| XLSX: workbook/worksheet, values, formulas, shared strings, merged cells, dimensions, hidden sheets, tables, links, images, accessibility | Partially implemented | `XlsxAdapter` (sheets incl. hidden, shared strings, formulas as text, merged spans, hyperlinks, tables). | Embedded drawings/images are not extracted (documented). |
| PPTX: slides, titles, text boxes, shapes, images, notes, reading order, alt text, metadata | Partially implemented | `PptxAdapter` (slide order, titles, text, image refs + alt text, speaker notes). | Shape geometry is not modeled. |
| ODF: ODT, ODS, ODP reusing ZIP+XML | Implemented | `OdfAdapter` through `OfficePackage`/`SecureXmlReader`. | Layout not rendered. |
| Office rendering via optional user-installed LibreOffice; do not bundle; explain limits otherwise | Partially implemented | `OfficeRenderAdapter` and `LibreOfficeConverter` are compiled and unit tested; Settings exposes a LibreOffice path; support matrix explains the limitation. | They are **not registered** in the format registry or wired into the UI, so layout rendering is not reachable. |
| Format table (PDF, PNG, JPEG, TIFF, BMP, SVG, EPUB, HTML, Markdown, TXT, CSV, TSV, XML, JSON, YAML, RTF) | Partially implemented | `FormatDetector` + registered adapters cover all listed formats except SVG and RTF (`docs/formats/support-matrix.md`). | **SVG and RTF are detected only**; there is no SVG view/inspect adapter and no RTF adapter. |
| Every adapter advertises real capabilities; no false editability | Implemented | `AdapterCapabilities` with notes; no adapter advertises write-back. | None found. |

## 12. Reader environment (PLAN 18)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Reading modes: original layout, reflowable, single/multi-column, focused, full-screen, distraction-free | Partially implemented | Original layout in `DocumentWorkspace`; reflow in `ReaderPage`; focus mode, full-screen, reading ruler. | Single-column is the only reflow mode; no multi-column reflow. |
| Typography controls: font size, line height, margins, paragraph spacing, text width, alignment | Partially implemented | `ReaderPage` has font, size, line height, margin, text width, paragraph spacing. | No alignment control. |
| Interface uses Noto Sans; document keeps original typography in original-layout mode | Partially implemented | `ThemeManager` loads four Noto Sans faces and sets it as the application font. | A `QLabel#monospace` style uses Cascadia Mono/Consolas, a documented but real exception to "Noto Sans throughout". |
| Visual accessibility: light/dark/high-contrast, adjustable backgrounds/foregrounds, focus line, reading ruler, reduced clutter, keyboard nav | Partially implemented | Light/dark/high-contrast themes tested; reading ruler and focus mode; keyboard navigation. | No user-adjustable reading background/foreground colors; the "focus line" is focus mode rather than a movable focus line. |
| Bookmarks, annotations, search, TOC, position restoration, selection, copy, printing, local TTS | Implemented | `BookmarkService`, reader notes, `ReaderSearch` (literal/whole-word/regex), TOC combo, reading-position persistence, copy, print, `SpeechController` (Windows SAPI). | TTS is Windows-only and reports unavailable elsewhere. |

## 13. Batch (PLAN 19)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Add files/directories, recursive scan, filtering, duplicate detection, reorder, pause/resume/cancel, retry, remove failed, save config | Implemented | `BatchQueue` (`addFile(s)`, `addDirectory`, `contains`, `move`, `retryFailed`, JSON save/load), `BatchScheduler` (pause/resume/cancel/retry), `BatchPage` (save/load). | None found. |
| Per-job input, operation, output, config, progress, status, error, validation | Implemented | `BatchItem` fields; `BatchOperationProcessor` writes to a temp file, validates, and renames. | None found. |
| Recovery: interrupted detection, safe restart, checkpointing, partial cleanup, reports | Implemented | `BatchRecovery` journal; `BatchReport` Markdown/JSON; partial outputs are removed on failure. | Checkpointing within a single item is not implemented. |
| Resource controls: max concurrency, memory budget, max image resolution, max time, OCR engine, naming pattern | Partially implemented | Concurrency limit (`BatchScheduler::setConcurrency`), OCR engine via the operation, output naming. | No memory budget, image-resolution cap, or processing-time limit in the batch scheduler. |

## 14. UI and visual system (PLAN 20-23)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Professional native look; no web-dashboard styling | Implemented (subjective) | Native Qt Widgets shell, restrained QSS, no decorative shapes/gradients/charts. | Visual judgment is subjective; no screenshot evidence in the repo. |
| Noto Sans, no full-capitalized text, no small caps, sentence case | Implemented | Fonts embedded (`resources/fonts`); `tests/gui/AccessibilitySmokeTest::visibleLabelsAvoidFullyCapitalizedWords` passes; grep for fully-uppercase UI literals and `text-transform`/`small-caps` found none (acronyms such as PDF/OCR are used as words). | Monospace label exception noted above. |
| Light background `#FFFFFF`, text `#111111`; dark background `#000000`, text `#FFFFFF`; cobalt accent; no green/violet/purple accent system | Implemented | `resources/themes/light.qss` and `dark.qss`; `ThemeManager` palettes; GUI theme tests assert white/black canvases. | A yellow accent exists only in the high-contrast theme (intentional, WCAG AAA). |
| Prohibited decoration (dots, shapes, gradients, beige, fake progress, placeholder controls, unexplained icons, inconsistent spacing) | Partially implemented | No decorative shapes/gradients/charts found in QSS or code. | Rotate buttons and unused save shortcuts are the placeholder-like leftovers noted in Section 1. |
| Main layout: nav rail, document canvas, collapsible contextual inspector, home, workspaces, settings | Implemented | `MainWindow` navigation rail + page stack; `DocumentWorkspace` splitter with collapsible inspector tabs; `HomePage`, `AccessibilityPage`, `OcrPage`, `PdfToolsPage`, `BatchPage`, `SettingsPage`. | The inspector is a tab widget rather than a separately collapsible dock; acceptable but not the exact sketch. |
| Home: open document/folder, batch, recent, collections, quick PDF ops; not meaningless cards | Implemented | `HomePage`. | None found. |
| Settings: only real settings | Implemented | `SettingsPage` exposes theme, reader, OCR engine/mode/language packs, compression, batch concurrency, cache budget, Ghostscript, LibreOffice, diagnostics. | Keyboard-shortcut customization, storage, and accessibility-specific settings are absent. |
| Keyboard shortcuts (open, save, save as, search, next/prev page, zoom, fit, OCR, batch, cancel, settings) | Partially implemented | `ShortcutCatalog` defines all of them; `MainWindow` registers next/prev, zoom, fit, OCR, batch, settings; open/search/print have direct shortcuts. | `save`/`saveAs` are defined but not registered to any action; `cancelOperation` is defined but not registered. |
| Drag and drop: files, multiple files, directories, archives | Partially implemented | `MainWindow::dragEnterEvent/dropEvent`; `MainWindowTest::dragAndDropIsAccepted`. | Archive files are not extracted on drop. |
| Application accessibility: keyboard-only, screen readers, focus indicators, accessible names, tab order, high contrast, scalable, automation identifiers | Partially implemented | Extensive `setAccessibleName/Description` across the UI, high-contrast theme, keyboard navigation, DPI-aware manifest. | No explicit accessibility automation identifiers beyond Qt's accessible names; no screen-reader test evidence. |

## 15. Memory and performance (PLAN 24)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Idle memory ~50-80 MB private working set | Implemented (private bytes) / Partially (working set) | Measured GUI process: private bytes 55.6-57.9 MB; working set 112.7-116.9 MB (`docs/development/performance.md`, `tests/performance/results/20261207-163620-windows-release.txt`). | Working set exceeds the 80 MB reading of the target; both numbers are recorded honestly. |
| Document memory: no full-page loading, bounded caches, release buffers, no copies, memory mapping, streaming archives, avoid conversion | Partially implemented | QPdfView renders lazily; image blocks keep references; OCR bounds image dimensions; `PageCache` is byte-bounded with LRU. | No memory mapping anywhere (`grep` found none); adapters materialize all pages and text into the `Document` value; archives read entries into memory; the page cache is not used by the viewer. |
| Separate PDF/thumbnail/OCR/structure/temp caches, LRU, ~128 MB configurable | Partially implemented | `PageCache` is a tested LRU with a 128 MB default and a stored `performance/cacheBudgetMb` setting; separate full-page/thumbnail instances are possible. | Only one cache class exists and none is wired into the viewer; OCR/structure caches are absent. |
| OCR memory: load on demand, one worker, unload idle models, bound dimensions, tile large pages | Partially implemented | One Tesseract provider, image normalized to a max dimension, OCR on a worker thread. | No model unloading/tiling strategy; only one engine exists. |
| No expensive work on the GUI thread; progress, cancel, errors, limits, recovery | Implemented | OCR on `QThread`, PDF tools on `std::thread`, batch on `QThreadPool`, search indexing on `std::jthread`, worker process available; cancellation via atomics/`stop_token`. | The separate worker process is not actually used from the GUI (see Section 4). |
| Benchmarks: cold/warm startup, idle memory, PDF open, first page, navigation, OCR, compression, batch, cache, peak WS on a reference machine + public corpus | Partially implemented | `tests/performance` benchmarks for startup, memory, large document; recorded results with a machine description. | No cold/warm process startup, OCR throughput, compression throughput, or batch benchmarks; no public test corpus; the recorded GUI number may lag the source tree (noted in the results file). |

## 16. Worker architecture (PLAN 25)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| GUI → QProcess → worker, same C++ compiler, stdin/stdout framed protocol, no TCP | Implemented | `workers/process/WorkerProcess` (QProcess), `workers/protocol/MessageProtocol` (8-byte big-endian length + UTF-8 JSON, version 1, 64 MiB frame cap), `workers/execution/WorkerServer`. | None in the protocol itself. |
| Worker covers PDF, OCR, image, Office, batch | Partially implemented | Worker handlers: `echo`, `capabilities`, `text-export`, `accessibility-check`, `pdf-compress`; `WorkerProtocolTest` passes. | No OCR, image, Office, or batch operations in the worker. |
| Default one heavy worker, limited parallelism, explicit memory/time limits | Partially implemented | Startup and job timeouts in `WorkerProcess`; one process per service. | No memory limit; no Windows Job Object (`grep` found none); the GUI does not submit jobs at all. |
| Versioned JSON headers with binary file references; request/response fields | Implemented | `Request` (job id, operation, input, output, parameters, version) and `Response` (job id, status, progress, result, error); large binaries travel as paths, never base64. | None found. |

## 17. Storage (PLAN 26)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| SQLite for recent, sessions, jobs, presets, metadata, bookmarks, prefs, collections, cache metadata; prepared statements, FKs, transactions, migrations, WAL, integrity | Implemented | `storage/database/Database.cpp`: WAL, `foreign_keys=ON`, `BEGIN IMMEDIATE` migrations with a pre-migration backup, `PRAGMA user_version`, `integrity_check`, tables for recent documents, settings, jobs, bookmarks, collections, membership, reading positions; FTS5 search index. `DatabaseTest` passes. | No separate processing-preset or cache-metadata tables (settings cover presets). |
| Filesystem for real documents; no large blobs in SQLite | Implemented | Documents stay on disk; the database stores paths and small records. | None found. |
| Portable mode marker and layout (`portable.flag`, data/cache/logs/models/licenses) | Implemented | `AppPaths` resolves portable vs per-user paths; `portable.flag` staged by the packaging script; `--portable`/`--data-dir`. | None found. |
| Database integrity: backup before migration, recovery, safe shutdown, transactional updates, corruption detection, exportable settings | Implemented | `Database` backup/integrity; `Application` renames a corrupt database aside; `SettingsBackup` (backup/restore/reset) with a unit test. | None found. |

## 18. Security (PLAN 27)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| PDF: no embedded JS, no auto external links, validate structures, malformed objects, recursion limits, image limits, bounded decompression | Implemented | Qt PDF/qpdf based parsers; no JS engine linked; form/tree depth caps (`PdfStructureTree` depth 64 / 20k elements, signature field depth 64); redaction form depth cap; `PdfValidator`. | Image-dimension and decompression limits are largely delegated to Qt PDF/qpdf rather than enforced by Averunie. |
| Archive: path traversal, unsafe paths, nesting, total size, file count, compression-ratio, no overwrite | Implemented | `ZipArchive` limits (10k entries, 256 MiB/entry, 1 GiB total) and `isSafeEntryPath`; `MalformedDocumentsTest` covers traversal and compression-bomb corpora. | Suspicious compression-ratio detection is implicit in the total-size cap. |
| XML: no external entities/resources, reject unsupported entities, bound size/depth | Implemented | `SecureXmlReader` (32 MiB part, depth 256, entity rejection); fuzz corpus includes `external_entity.xml`, `deep_nesting.xml`. | None found. |
| Temporary files: app-owned dir, unpredictable names, restricted permissions, cleanup, no passwords in logs | Implemented | `AppPaths::temporaryDirectory` removed on shutdown; UUID temp names in compression; password fields are never logged. | Per-file permission hardening on Windows is delegated to the OS/AppData ACL. |
| External processes: no shell string construction, separate args, validate outputs, time limits, sanitize diagnostics | Implemented | `QProcess::setProgram/setArguments` for Ghostscript and LibreOffice; output validation; bounded stderr (64 KiB) in compression. | LibreOffice/Ghostscript execution timeouts are not uniformly enforced. |
| Worker isolation: reduced privileges, Job Object, no network, restricted FS, terminate unresponsive | Partially implemented | Worker has no network code; graceful terminate then kill; job timeout. | No Job Object, no reduced privileges, no filesystem restriction. |

## 19. Export (PLAN 28)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Formats: searchable PDF, original-image PDF, accessible HTML, text, Markdown, EPUB, DOCX, CSV, extracted images, page images, OCR text, accessibility/processing reports | Partially implemented | `ExportFormat`: PlainText, Markdown, AccessibleHtml, Csv, Json, AccessibilityReport, Pdf, Epub, Docx (`DocumentExporter`); searchable PDF via `SearchablePdfWriter`; OCR text; reports via `BatchReport`. | No original-image-only PDF export option, no extracted-images export, no per-page image export, and JSON is an extra not listed in PLAN. |
| Conversion integrity report: preserved, modified, unsupported, lost formatting, uncertain, warnings | Implemented | `ContentSummary`, `UnsupportedFeature`, `warnings`, `ValidationStatus` in `ExportTypes.h`; populated by the exporter and printed by the CLI. | None found. |
| Output validation before success | Implemented | `ValidationStatus`; exporter checks the written file; searchable PDF and batch outputs are reopened and checked. | None found. |

## 20. CLI (PLAN 29)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Headless CLI sharing the same services/engines | Implemented | `cli` links `averunie_formats`, `averunie_processing`, `averunie_pdf`, `averunie_batch`; `Commands.cpp` calls the same engines as the GUI (no second engine). | None found. |
| Subcommands: inspect, pdf inspect/compress/split/merge, ocr, accessibility check, batch | Implemented | `inspect`, `text`, `export`, `accessibility check`, `pdf compress/split/extract/merge/rotate`, `ocr`, `batch`. | `pdf inspect` is not a subcommand (inspection is `inspect`); extraction is implemented by the canonical model rather than `pdf extract-text`. |
| JSON + human output, exit codes, progress, cancellation, batch, config files, validation, errors | Implemented | `--json` throughout, `CliOutput` (`ExitCode`: 0/1/2/3/130), SIGINT cancellation, `batch --config`, input validation. | Progress output is limited; cancellation is cooperative. |

## 21. Testing (PLAN 30)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Unit tests for models, metadata, compression config, OCR handling, geometry, accessibility rules, format ID, storage, export | Implemented | 35+ GoogleTest suites in `tests/unit` (all passing in the recorded run). | Geometry transformations are covered indirectly, not by a dedicated suite. |
| Integration tests: PDF open/render/compress/OCR/searchable/Office/batch/export/portable | Partially implemented | `tests/integration/PdfEngineTest` (qpdf operations, compression, metadata, Tesseract) and `FormFillingTest`; `BatchOperationsTest`. | No integration test for Office extraction, batch end-to-end, or portable storage. |
| Regression corpus of real-world documents (all legally redistributable) | Not implemented | `tests/regression` runs malformed inputs from `tests/fuzz/corpus`. | There is no committed real-world corpus (scanned textbooks, multi-column, encrypted, large, multilingual, Office, large images). |
| OCR evaluation (CER/WER/layout/box/language accuracy) | Not implemented | No evaluation harness or metrics. | Required measurement is absent. |
| PDF compression evaluation (size, quality, text/page/metadata/bookmark/annotation/form/signature preservation) | Partially implemented | `PdfEngineTest` checks lossless size, balanced non-lossy, validation. | No visual-quality or preservation metrics. |
| Accessibility evaluation with positive/negative/edge cases per rule | Partially implemented | `AccessibilityEngineTest` (9 cases), `ContrastAnalyzerTest`, `PdfStructureTest`, `RemediationEngineTest`. | Not every rule has positive/negative/edge coverage; no known-limitations fixture per rule. |
| GUI testing: keyboard, resize, high DPI, dark/light, large docs, dialogs, cancellation, errors | Partially implemented | Five Qt Test suites: main window, themes, high contrast, accessibility names, spread view (including keyboard). | No high-DPI, large-document, dialog, cancellation, or error GUI tests. |
| Fuzzing: PDF boundaries, XML, ZIP, image decoders, OCR normalization | Partially implemented | `tests/fuzz` targets for zip/xml/detect/text with a corpus; MSVC deterministic driver and Clang libFuzzer. | No image-decoder or OCR-normalization fuzz targets; no PDF-structure fuzzer beyond magic-byte detection. |

## 22. Licensing (PLAN 31)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Main license GPL-3.0-or-later | Implemented | `LICENSE`, `licenses/application/LICENSE`. | None. |
| Qt notices, LGPL/GPL texts, source info, dynamic linking | Implemented | Qt license texts under `licenses/qt`; Qt DLLs deployed by `windeployqt`. | Source-offer text for Qt is not packaged as a written notice. |
| Dependency policy table | Partially implemented | `licenses/dependencies.json` and `SBOM.md` match the PLAN policy (Qt, qpdf, Tesseract, Leptonica, ONNX, SQLite, Minizip-ng, Noto Sans, Ghostscript, LibreOffice). | qpdf, Tesseract, Leptonica, ONNX Runtime are `unpinned` and `missing - requires review`; no ONNX model-pack audit because no pack exists. |
| Explicit exclusions (proprietary SDKs, unclear licenses, AGPL, commercial engines, unlicensed models/fonts, foreign toolchains) | Implemented | No such dependency is linked; Ghostscript/LibreOffice are external only. | ONNX model licensing cannot be assessed until a pack exists. |
| License automation and SBOM; CI rejects unapproved deps | Partially implemented | `tools/license-audit/collect-licenses.ps1`, `manifest.json`, generated `SBOM.md`/`dependencies.json`. | No CI step that rejects unapproved dependencies; the generator exists but the release still has unreviewed components. |

## 23. Packaging and distribution (PLAN 32)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Windows portable ZIP structure with exe/worker/cli, Qt DLLs, plugins, engines, models, fonts, licenses, data/cache/logs, `portable.flag`, README | Implemented (script) | `tools/package/package-windows.ps1` stages all of it, refuses Debug builds, rejects PDBs/Qt debug DLLs, rejects Ghostscript/LibreOffice, runs `--version` smoke checks, then zips. | Not executed in this audit (no package was produced here); `engines/` is absent because dependencies are statically linked. |
| Portable guarantees: no admin, installer, system config, registry, portable data, no network | Implemented | `AppPaths` portable mode; manifest `asInvoker`; no registry use. | None found. |
| Linux: portable archive, AppImage where practical, distro packages later | Partially implemented | `tools/package/package-linux.sh` and `linux.yml` exist. | Not verified on this machine; no AppImage. |
| macOS: bundle, ZIP, signing/notarization options | Partially implemented | `MACOSX_BUNDLE` target, `tools/package/package-macos.sh`, `macos.yml`. | Not verified on this machine; signing/notarization is not configured. |
| Equivalent core functionality on all platforms | Partially implemented | The code is portable C++; speech is Windows-only. | Linux/macOS were not built or tested; TTS reports unavailable outside Windows. |

## 24. Repository structure (PLAN 33)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Modular tree matching the specified layout | Partially implemented | The top-level modules (`app`, `core`, `document`, `formats`, `processing`, `pdf`, `reader`, `batch`, `storage`, `workers`, `cli`, `ui`, `resources`, `tests`, `tools`, `docs`, `licenses`) all exist. | Several specified subdirectories are absent or collapsed: `cmake/dependencies`, `cmake/packaging`, `cmake/compiler` (two flat `.cmake` files instead); `core/jobs`, `core/errors` has only `Result.h`; `document/*` beyond detection; `formats/` uses `office`/`text` instead of `docx`/`xlsx`/`pptx`/`html`/`markdown`/`csv`; `pdf/viewer` helpers only; `reader/rendering`/`typography`/`navigation`/`accessibility`; `workers/execution` exists but no `storage/cache`; `ui/components` exists. | Structure is functionally layered but not a literal match. |
| Clear class responsibilities; no huge classes/files, no circular deps, no processing in UI | Partially implemented | Engines are separate libraries; dependencies point downward. | `ui/workspace/DocumentWorkspace.cpp`, `ui/reader/ReaderPage.cpp`, `ui/ocr/OcrPage.cpp`, and `pdf/redaction/PdfRedactor.cpp` are very large files (Redactor ~1,450 lines); the ACCESSIBILITY/PDF logic lives behind engines, but UI files are heavy. |

## 25. Roadmap stages (PLAN 34)

| Stage | Status | Evidence | Gaps |
|---|---|---|---|
| 1 Foundation (C++23, CMake, Qt Widgets, window, theme, navigation, open, detection, logging, errors, SQLite, portable) | Implemented | `app/`, `ui/shell`, `ui/theme`, `document/detection`, `core/logging`, `core/errors`, `storage/`, `AppPaths`. | None found. |
| 2 PDF foundation (Qt PDF, viewer, navigation, search, thumbnails, printing, metadata, password, worker) | Partially implemented | Viewer, search, thumbnails, print, metadata inspection, password prompt. | Viewer rotation missing; the worker is not integrated. |
| 3 PDF operations (merge, split, extract, reorder, rotate, crop, metadata edit, encryption, structural optimization, compression reporting) | Partially implemented | All page operations, compression, validation. | Encryption editing and metadata editing in the UI are missing. |
| 4 OCR (Tesseract, Leptonica preprocessing, languages, correction, boxes, searchable PDF, ONNX, hybrid) | Partially implemented | Tesseract, QImage preprocessing, language packs, correction, boxes, searchable PDF. | ONNX/hybrid is a stub; no Leptonica preprocessing; no orientation detection. |
| 5 Accessibility (rule engine, structure, image descriptions, headings, reading order, tables, contrast, remediation previews, reports) | Partially implemented | 8 model rules, 10 structure checks, contrast, remediation preview/undo, report export. | Reading-order analysis, structure UI, and some remediation actions are missing. |
| 6 Document ecosystem (DOCX, XLSX, PPTX, ODT, ODS, ODP, EPUB, HTML, Markdown, CSV, TSV) | Implemented | All adapters registered; support matrix documents limits. | Functional tests exist for Office; per-format support matrix is present. |
| 7 Reader and batch infrastructure (reflow, prefs, bookmarks, batch OCR/compress/accessibility, recovery, export) | Implemented | `ReaderPage`, `BatchPage`, catalog operations, recovery, reports. | Batch resource limits are partial. |
| 8 Distribution (Windows portable, dependency collection, license inventory, release docs, tests, Linux/macOS packaging) | Partially implemented | Packaging scripts, license inventory, release docs, tests. | No actual release artifact was produced; license inventory has unreviewed components; Linux/macOS unverified. |
| 9 Quality and expansion (real-document testing, performance, security, memory, OCR, languages, advanced PDF, more accessibility, more formats) | Partially implemented | Benchmarks, static analysis, malformed-document tests, redaction/annotation work. | Real-world corpus, OCR evaluation, and multi-language OCR are missing. |

## 26. Release requirements (PLAN 35-36)

| Requirement | Status | Evidence | Gaps |
|---|---|---|---|
| Initial release: native UI, PDF viewer, page ops, compression, OCR, searchable PDF, basic accessibility, image processing, Office inspection, conversion, batch, storage, portable Windows, CLI, documentation, license inventory | Partially implemented | Every bullet has some implementation (see the sections above). | "Image processing" is OCR-only; the portable package has not been built; license inventory is incomplete; searchable PDF in the UI is single-page. |
| Do not falsely represent advanced Office rendering, complete PDF/UA validation, true redaction, or annotation editing | Implemented | README, CHANGELOG, rules.md and support matrix explicitly disclaim these; no UI shows a PDF/UA certification. | Note the inverse documentation drift: annotation authoring and redaction *are* implemented but still listed as deferred. |
| Final product: comprehensive PDF, broad formats, multilingual OCR, reconstruction, accessibility, remediation, reading, batch, conversion, compression, efficiency, offline, cross-platform, extensible | Partially implemented | Many capabilities exist; architecture is extensible. | Multilingual OCR, reconstruction, cross-platform verification, and several PDF/accessibility features are still missing. |

## 27. Non-negotiable engineering rules (PLAN 37)

| Rule | Status | Evidence |
|---|---|---|
| 1 C++23 only | Implemented | `CMAKE_CXX_STANDARD 23`, all first-party code C++. |
| 2 Qt 6 Widgets only for UI | Implemented | All UI is Qt Widgets; no QML/Quick. |
| 3 CMake and Ninja | Implemented | `CMakePresets.json`. |
| 4 No Rust/Go/Java/C#/Slint/Electron/Tauri/web frontend | Implemented | None present. |
| 5 No mixed compiler toolchains | Implemented | MSVC-only on Windows. |
| 6 No unnecessary dependencies | Partially implemented | Third-party set is small; ONNX Runtime is optional; SQLite/zlib/Minizip-ng are vendored. |
| 7 No unnecessary global toolchains | Implemented (this build) | Build uses MSVC/Qt from project-local `.deps`. |
| 8 No unclear-license bundles | Partially implemented | Ghostscript/LibreOffice not bundled; qpdf/Tesseract/Leptonica/ONNX license texts still missing. |
| 9 No mandatory network | Implemented | No network module. |
| 10 No uploading documents | Implemented | No network code. |
| 11 No embedded scripts | Implemented | No JS engine; XML entity resolution disabled. |
| 12 No silent source modification | Implemented | Separate outputs, input!=output validation. |
| 13 No false format-support claims | Implemented | Support matrix is explicit about limits. |
| 14 No false accessibility certification | Implemented | Disclaimed in docs/UI. |
| 15 No fake controls | Partially implemented | Rotate buttons explain unavailability; unused save shortcuts. |
| 16 No placeholders in released features | Partially implemented | Same as rule 15; ONNX provider reports unavailable rather than faking. |
| 17 Memory efficiency over abstraction | Partially implemented | Bounded caches and lazy rendering exist; the cache is unwired and the document model materializes all pages. |
| 18 Correctness over superficial performance | Implemented | Validation, no-overwrite, honest reports. |
| 19 No freezing the UI | Implemented | OCR/PDF/batch/search all off the GUI thread. |
| 20 Extensive regression tests | Partially implemented | 43 passing tests, but no real-world regression corpus. |

---

## Explicit deviations called out

1. **ONNX Runtime is not built and no model packs exist.** `ONNXRUNTIME_LIBRARY-NOTFOUND` in the configure cache; `OnnxProvider::isAvailable()` returns `false`; `models/` contains only `tesseract/eng.traineddata`. Neural OCR is a correctly-reported stub, not a working backend.
2. **No PDF signature trust verification.** `SignatureInspector` reports field structure, signer name, reason, time, and `/ByteRange` coverage only. Certificate chains and cryptographic validity are explicitly not checked, as PLAN allows.
3. **Office rendering is only through optional LibreOffice.** `OfficeRenderAdapter`/`LibreOfficeConverter` are compiled and unit-tested but not registered in the format registry or exposed in the UI; structural extraction works without it.
4. **Qt PDF version and Qt provisioning.** Qt 6.12.1 (`msvc2022_64`) is the installed tree, matching the PLAN baseline, but CMake accepts any Qt >= 6.5 and the tree was installed with `aqtinstall` from the online Qt repository (`aqtinstall.log`), unpinned by hash.
5. **Third-party vendoring choices.** SQLite (amalgamation), zlib, and Minizip-ng are vendored; qpdf/Tesseract/Leptonica come from vcpkg static-md; ONNX Runtime is absent. GoogleTest is fetched over the network at configure time when not preinstalled.
6. **Linux and macOS are not verified on this machine.** Presets, workflows, and packaging scripts exist, but no build or test was run; their workflow files themselves say they are unexecuted.
7. **RTF is not supported.** It is detected from `{\rtf` but has no adapter. SVG is likewise detected only, despite being listed as "view and inspect" in PLAN 17.
8. **UI text/visual rules.** No fully-capitalized labels were found (grep of literals and QSS, plus the passing GUI test `visibleLabelsAvoidFullyCapitalizedWords`). The one typography exception is the monospace label style (`Cascadia Mono`/`Consolas`). The viewer's rotate controls are the one placeholder-like control.
9. **Documentation drift.** README/CHANGELOG say annotation authoring and true redaction are deferred, but `PdfAnnotationWriter` is wired into the UI and `PdfRedactor` is implemented and tested (redaction is not exposed in the UI). Conversely, `PageCache` and `PdfStructureReport` are documented as library-only and indeed are not wired.

---

## Verified test run

`ctest --test-dir build/actions-agent` with Qt 6.12.1 on `PATH`:

```text
100% tests passed out of 43
Total Test time (real) = 50.95 sec
```

The 43 include 35 GoogleTest unit/integration suites, the malformed-document
regression suite, and 5 Qt Test GUI suites. This confirms the tested library
behavior; it does not cover the unwired features above.

---

## Prioritized remaining gaps that are actually achievable here

1. **Wire the processing worker into the GUI.** `compressPdfWithWorkerFallback` is dead code. Either call it from the batch/PDF paths or delete it and the unused `m_workerService`. Add OCR and Office handlers to the worker so it matches PLAN Part XIV.
2. **Wire `PageCache` into the PDF viewer** (full-page and thumbnail instances, configurable budget) and cancel obsolete render requests. The class is already tested; this is integration work.
3. **Expose the metadata editor and page-label writer** in the PDF tools/inspector, and add PDF encryption writing/removal. The editor library and label parser already exist; only page-label *writing* needs new code.
4. **Surface `PdfStructureReport` in the accessibility workspace** and add reading-order analysis plus the missing remediation actions (contrast, reading order).
5. **Real regression corpus and OCR evaluation.** Add legally redistributable real-world documents and a CER/WER harness; this is the largest PLAN testing gap and needs no new dependency.
6. **Fix compression honesty and safeguards.** Make Balanced/Small explicitly structural-only (already described) or route image options to Ghostscript; add a signature-invalidation warning and preservation checks to compression and page operations.
7. **Implement automatic orientation detection** (Tesseract OSD is already available with Tesseract) and cropping/background cleanup in OCR preprocessing.
8. **Expose the LibreOffice render adapter** in the registry/UI (already compiled and tested), guarded by its availability.
9. **Close licensing gaps:** pin qpdf/Tesseract/Leptonica versions, collect their license texts, and add a CI dependency-approval check. Add the missing `tools/deps/fetch-dependencies.ps1`.
10. **Replace the custom benchmark harness with Google Benchmark** (or record why it is an approved deviation) and add OCR/compression/batch/cold-start benchmarks on a public corpus.
11. **Add GUI tests for high-DPI, large documents, dialogs, cancellation, and error handling**, and add image-decoder/OCR-normalization fuzz targets.
12. **Fix the viewer rotation control.** Either implement view-level rotation or remove the buttons and document the limitation; do not leave a control that only explains it cannot work.
13. **Use `std::span`/`std::string_view`/`std::filesystem`/memory mapping** where the PLAN asks for them, especially memory-mapped large-file reads.
14. **Verify Linux and macOS builds** before claiming cross-platform consistency.
