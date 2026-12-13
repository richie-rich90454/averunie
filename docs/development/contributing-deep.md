# Contributing in depth

This page complements [CONTRIBUTING.md](../../CONTRIBUTING.md) with the details
a change needs: where code lives, how to extend each subsystem, how the tests
are organized, and what a reviewer checks. Read
[coding-standards.md](coding-standards.md) and
[architecture/overview.md](../architecture/overview.md) first.

## Code map

| Directory | Responsibility | Start here |
|---|---|---|
| `app/` | Entry point, application bootstrap, crash-handler install, service wiring | `app/main/main.cpp`, `app/bootstrap/Application.cpp` |
| `ui/` | Qt Widgets shell, workspaces, components, theme | `ui/shell/MainWindow.cpp`, `ui/workspace/DocumentWorkspace.cpp` |
| `services/` | Application coordination shared by GUI, CLI, and worker | `services/DocumentService.cpp`, `services/ProcessingWorkerService.cpp` |
| `formats/` | Format adapters producing the canonical model | `formats/DocumentAdapter.h`, `formats/FormatRegistry.cpp` |
| `document/` | Format detection from extension and magic bytes | `document/detection/FormatDetector.cpp` |
| `processing/` | Accessibility, contrast, remediation, OCR, export | `processing/accessibility/`, `processing/ocr/`, `processing/export/` |
| `pdf/` | PDF operations, compression, inspection, metadata, encryption, redaction, annotations, printing, validation, viewer helpers | `pdf/operations/`, `pdf/security/`, `pdf/redaction/` |
| `batch/` | Queue, scheduler, recovery, reporting, operation catalog | `batch/queue/BatchQueue.cpp`, `batch/operations/` |
| `reader/` | Reader search and speech | `reader/ReaderSearch.cpp`, `reader/SpeechController.cpp` |
| `workers/` | Worker protocol, process management, request execution | `workers/protocol/MessageProtocol.h`, `workers/execution/WorkerServer.cpp` |
| `storage/` | SQLite database and filesystem locations | `storage/database/Database.cpp`, `storage/filesystem/AppPaths.cpp` |
| `core/` | Domain model, errors, settings, bookmarks, collections, search, sessions, crash handling | `core/domain/DocumentModel.h`, `core/errors/Result.h` |
| `cli/` | Headless command-line interface | `cli/Commands.cpp` |
| `tests/` | Unit, regression, integration, GUI, evaluation, fuzz, and performance tests | `tests/CMakeLists.txt` |
| `tools/` | Build, dependency, packaging, license-audit, and performance scripts | `tools/package/`, `tools/build/` |
| `docs/` | This documentation | `docs/README.md` |

Dependencies point downward: `ui` -> `services`/`reader`/`processing`/`pdf`/`batch`,
`services` -> `formats`/`storage`/worker libraries, `formats` -> `document`/`core`,
`core` -> `storage`. Do not create an upward dependency or put processing logic in
a widget.

## Adding a document format adapter

1. Create a class under `formats/` that derives from `DocumentAdapter`
   (`formats/DocumentAdapter.h`) and implements `id()`, `displayName()`,
   `supports(DocumentFormat)`, `capabilities()`, and
   `load(path, LoadOptions)`. Never modify the input file.
2. Set only the capabilities that are real (`canReadStructure`,
   `canExtractText`, `canExtractImages`, `canInspectAccessibility`,
   `canRender`, `canWriteBack`) and explain limits in `notes`.
3. Fill the canonical model: pages, typed blocks, spans, tables, images as
   source references, metadata, outline, and provenance. Use `Bounds` for
   geometry and set `Provenance`/`Confidence` for anything inferred.
4. Treat the file as untrusted. Bound sizes and recursion, reject unsafe paths,
   disable external XML entities, and use `ZipArchive`/`SecureXmlReader` for
   package formats.
5. Register the adapter in `createDefaultFormatRegistry()`
   (`formats/FormatRegistry.cpp`).
6. Add the extension and magic bytes to `document/detection/FormatDetector.cpp`
   if the format is new.
7. Update [formats/support-matrix.md](../formats/support-matrix.md) with what
   is and is not extracted.
8. Add a unit test for the adapter and a regression fixture if the format can
   be malformed.

## Adding a PDF operation

1. Add a request struct in `pdf/operations/PdfOperationTypes.h` (plus an enum
   value if it is a page operation). Implement `validate()` for paths, ranges,
   and parameters, including rejecting input == output.
2. Implement the operation in `pdf/operations/PdfOperations.cpp` through qpdf.
   Write to a separate output, and never overwrite the input.
3. Preserve what can be preserved. Page operations reorder or crop inside the
   source document where possible so the outline, links, forms, annotations,
   attachments, language, and metadata survive. Record page-bound losses as
   `Expected` with a reason.
4. Validate the output (page count, page sizes, and that it opens) before
   reporting success.
5. Expose it in `ui/pdf/PdfToolsPage.cpp` with a preview when the result is a
   page sequence, and add a CLI subcommand only if it fits the documented
   interface.
6. Add unit coverage in `tests/unit/PdfEngineTest.cpp` and preservation
   coverage in `tests/unit/PreservationAcrossWritersTest.cpp`.

## Adding an OCR engine

1. Derive from `OcrProvider` (`processing/ocr/OcrEngine.h`) and implement
   `name()`, `isAvailable()`, and `recognize(image, options)`.
2. Return `OcrPageResult` with words, lines, boxes in the caller's page
   coordinates, confidence, language, and canonical blocks with reading order.
   Map boxes back through any rotation or tiling exactly once.
3. Register the provider in `OcrEngine`'s constructor, under the matching
   `#ifdef`, and extend `selectProvider` only if the automatic policy should
   change.
4. Wire availability into the UI (`ui/ocr/OcrPage.cpp`): disable the control and
   explain why when the engine is missing, never show a working button.
5. Add the dependency to CMake as an optional interface target, following the
   existing `averunie_tesseract`/`averunie_onnxruntime` pattern.
6. Add tests for recognition, box mapping, and unavailable paths. Accuracy
   belongs in `tests/evaluation`.

## Adding a UI workspace

1. Create the page class under `ui/<name>/`, deriving from `QWidget` (or the
   pattern used by the neighboring workspace).
2. Keep processing out of the widget: call engines and services, and move long
   work to a worker thread with progress, cancellation, and error reporting.
3. Add the page to the `QStackedWidget` and the navigation rail in
   `ui/shell/MainWindow.cpp`.
4. Wire `DocumentService` signals (`documentOpened`, `documentClosed`) so the
   page follows the active document, and reload on demand rather than keeping
   every document loaded.
5. Use `ShortcutCatalog` for any shortcut, set `objectName` on styled widgets,
   and set accessible names and descriptions on interactive controls.
6. Follow the theme: sentence case, Noto Sans, no decorative shapes or
   gradients, and light/dark/high-contrast support.
7. Add a Qt Test smoke test under `tests/gui/` and document the workspace in
   [user-guide/workspaces.md](../user-guide/workspaces.md).

## Testing strategy

| Suite | Location | Purpose | Tool |
|---|---|---|---|
| Unit | `tests/unit` | Engines, model, storage, protocol, individual classes | GoogleTest |
| Regression | `tests/regression` | Corpus documents and malformed input | GoogleTest |
| Integration | `tests/integration` | PDF engine, form filling, Office extraction, batch, printing | GoogleTest |
| GUI | `tests/gui` | Main window, themes, spread view, security tools, rotation, signatures, thumbnails | Qt Test |
| Evaluation | `tests/evaluation` | OCR accuracy (CER, WER, box IoU) | GoogleTest |
| Fuzz | `tests/fuzz` | ZIP, XML, format detection, text | libFuzzer (Clang) or a deterministic corpus driver (MSVC) |
| Performance | `tests/performance` | Startup, memory, format detection, model construction, page cache | Google Benchmark and custom drivers |

Guidelines:

- New non-trivial logic gets a unit test. Accessibility rules need positive,
  negative, and edge cases.
- Malformed input goes in the regression suite, not only the unit suite.
- Test the failure path as well as the success path: missing engine, bad
  password, unreadable geometry, truncated package.
- Prefer deterministic tests over anything that depends on the machine. Skip
  with an explicit message when an engine or language data is absent.
- Do not weaken a test to make a change pass.

Run the suite with a test preset:

```powershell
cmake --preset windows-tests
cmake --build --preset windows-tests
ctest --preset windows-tests
```

## Review checklist

Before asking for review, and when reviewing a change:

- [ ] The change builds without new warnings on the available platform.
- [ ] The full test suite passes, and new behavior has a test.
- [ ] The input is never modified; outputs are separate and validated.
- [ ] Every new control performs a real action, or is disabled with a reason.
- [ ] Failures are explicit (`ExternalToolUnavailable`, validation error), not
      empty results or silent fallbacks.
- [ ] Untrusted input is bounded: sizes, depth, entry counts, paths, entities.
- [ ] No network code, telemetry, or remote resource was introduced.
- [ ] No new dependency without a license review and a recorded version.
- [ ] Documentation matches the code, including the support matrix and any
      "deferred" list.
- [ ] `PLAN.md` is not contradicted; if the architecture changed, an ADR in
      [architecture/decisions.md](../architecture/decisions.md) explains why.
- [ ] Strings are in American English and the UI stays in sentence case.
- [ ] The commit is focused and uses a conventional message.
