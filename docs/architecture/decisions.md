# Architecture decisions

These records capture the decisions that shape Averunie: the context that
forced each choice, what was decided, and what follows from it. They describe
the current source tree. The governing specification is
[PLAN.md](../../PLAN.md); the layered structure is in
[overview.md](overview.md).

Each record is immutable in intent: revise a decision by adding a new record
that supersedes it, not by rewriting history.

---

## ADR-0001: Native Qt Widgets instead of a web UI

**Status:** Accepted

**Context.** Averunie is a document tool that must run fully offline, stay
responsive while parsing untrusted files, and feel like a mature desktop
application. A web UI would pull in a browser engine, a JavaScript toolchain,
and a second runtime, all of which the project explicitly excludes.

**Decision.** Build the interface with Qt 6 Widgets and C++23 only. Use
`QMainWindow`, `QStackedWidget`, `QSplitter`, model/view classes, and normal
`QPainter` rendering. Do not use QML, Qt Quick, Qt WebEngine, or a separate web
frontend.

**Consequences.**

- One language and one toolchain for the whole application; the GUI, CLI, and
  worker share the same engines.
- The UI layer stays free of processing logic and is testable with Qt Test.
- Widgets keep the application usable without dedicated graphics hardware.
- Custom visual work is more manual than in a web stack, and the look depends
  on Qt style sheets rather than CSS frameworks.
- Qt is deployed as shared libraries under LGPL terms.

---

## ADR-0002: A canonical document model

**Status:** Accepted

**Context.** Documents arrive as PDF, Office packages, EPUB, images, plain
text, and more. Every consumer (reader, accessibility, OCR, export, batch)
would otherwise need format-specific code.

**Decision.** Define one format-independent value type, `Document`, in
`core/domain/DocumentModel.h`. Adapters convert their format into it, and
engines consume only it. The model carries pages, typed blocks, text spans,
tables, images, links, lists, metadata, outline, form fields, annotations,
reading order, geometry, provenance, and confidence.

**Consequences.**

- New formats and new engines compose without touching each other.
- The original file remains the source of truth on disk; the model is a
  derived representation and is never written back over the source.
- `Provenance` and `Confidence` keep extracted or recognized content from
  being presented as certain fact.
- Some source-specific detail is lost in the conversion. Adapters advertise
  their real capabilities through `AdapterCapabilities` instead of pretending
  the model is lossless.
- The model materializes all pages in memory; memory is bounded elsewhere
  (lazy rendering, references to images rather than raw bytes, bounded
  caches).

---

## ADR-0003: Worker process isolation

**Status:** Accepted

**Context.** PDF processing, OCR, and batch work can crash, leak, or consume
large amounts of memory while handling untrusted documents. A fault in the GUI
process would close the application and lose the user's session.

**Decision.** Run heavy work through a separate `AverunieWorker` process
started with `QProcess`, speaking a versioned framed JSON protocol over
standard input and output. On Windows, place the child in a Job Object with a
memory cap, a single active process, and kill-on-close. Fall back to
in-process execution only when the worker is unavailable.

**Consequences.**

- A worker crash or memory spike does not take down the GUI, and a job can be
  cancelled by terminating the worker.
- Large binary content travels as file paths, never as base64 JSON.
- The worker adds a build target, a protocol to version, and startup latency
  for small jobs.
- Isolation is partial: the Windows Job Object is not a sandbox. It does not
  drop privileges, restrict the filesystem, or block network access, and the
  non-Windows path has no job isolation.
- Only some operations run in the worker today (`text-export`,
  `accessibility-check`, `pdf-compress`, `ocr-text`, `ocr-searchable-pdf`,
  plus `echo` and `capabilities`).

---

## ADR-0004: SQLite for application storage

**Status:** Accepted

**Context.** The application needs to remember recent documents, settings,
bookmarks, reading positions, collections, sessions, job history, and a
full-text index, in both portable and per-user modes, with no server.

**Decision.** Use SQLite through its native C API, vendored as the
public-domain amalgamation under `third_party/sqlite`. Use WAL mode, foreign
keys, prepared statements, explicit transactions, `PRAGMA user_version`
migrations, integrity checking, and a backup before migration.

**Consequences.**

- One embedded, transactional, well-understood store with an FTS5 index, no
  daemon and no network.
- Documents themselves stay on the filesystem and are referenced by path; the
  database holds only small structured records.
- Portable mode keeps the database inside the package; per-user mode keeps it
  in the standard application data location.
- Schema changes need migrations and a pre-migration backup. A corrupt
  database is renamed aside so the application still starts.

---

## ADR-0005: Qt PDF for rendering

**Status:** Accepted

**Context.** The PDF viewer needs rendering, text selection, search, outlines,
navigation, and printing integration, on a codebase that already uses Qt
Widgets.

**Decision.** Render PDFs with Qt PDF (`QPdfDocument`, `QPdfView`,
`QPdfPageRenderer`, `QPdfSearchModel`, `QPdfBookmarkModel`,
`QPdfPageNavigator`) rather than maintaining a separate PDFium integration.
Keep rendering lazy and page-oriented.

**Consequences.**

- Native widget integration, search, outlines, and page navigation come for
  free, and the PDFium build pipeline stays Qt's responsibility.
- Qt PDF is an optional configure-time dependency: without it the build still
  succeeds, but the viewer is disabled and the PDF adapter reports that PDF
  support is unavailable.
- The viewer's full-page cache and render scheduling are Qt internals with no
  public API. Averunie owns only its thumbnail (32 MiB) and print caches.
- Qt PDF is deployed as a shared library and pulls in `Qt6Network.dll` even
  though Averunie opens no connection.

---

## ADR-0006: qpdf for structural PDF work

**Status:** Accepted

**Context.** Page operations, metadata, encryption, attachments, structure
reading, and compression all need to inspect and rewrite PDF object graphs safely.

**Decision.** Use the qpdf C++ library for structural work: inspection,
optimization, merge, split, page selection, encryption and decryption with
supplied credentials, linearization, object streams, and stream compression.
Route expensive or unstable operations through a worker boundary where
practical.

**Consequences.**

- One audited engine handles the hard structural cases, and every operation can
  write a separate, validated output instead of editing the source.
- qpdf is optional at build time. Without it, structural features fail with
  `ExternalToolUnavailable` instead of pretending to work.
- qpdf's final write cannot be interrupted, so cancellation is cooperative and
  may wait for the write to finish.
- Image downsampling is not qpdf's job: image-optimizing compression presets
  need a user-installed Ghostscript.

---

## ADR-0007: Tesseract primary, ONNX secondary OCR

**Status:** Accepted

**Context.** OCR must work offline on ordinary CPUs, support multiple
languages, and still allow better recognition on difficult documents without
making a neural model a requirement.

**Decision.** Define one `OcrProvider` interface with interchangeable
backends. Tesseract is the primary CPU engine. ONNX Runtime is an optional
secondary engine that loads a versioned recognition-only model pack. Automatic
selection prefers Tesseract when it is available; the user can choose an
engine and a fast, balanced, or accuracy-focused mode. Never run both engines
on every page.

**Consequences.**

- The application works with Tesseract alone, and language support depends on
  installed `traineddata` files, which are never downloaded.
- ONNX is compiled in only when the runtime is found. The Release preset here
  enables it and ships an Apache-2.0 PP-OCRv5 pack under `models/onnx/default`;
  Debug builds cannot link this ONNX package because of a schema-registry
  assertion.
- Model weights have their own license, separate from the runtime's MIT
  license, so each pack must be reviewed before distribution.
- Two engines mean two sets of preprocessing assumptions and two evaluation
  paths, and the hybrid selection is simpler than the specification's full
  list of selection factors.

---

## ADR-0008: Portable-first distribution

**Status:** Accepted

**Context.** Users may run Averunie on managed machines without administrator
rights, from a USB drive, or next to their documents. The application has no
server component and no registry requirement.

**Decision.** Ship the Windows portable ZIP as the primary distribution. Detect
portable mode from a `portable.flag` marker beside the executable or from
`--portable`, and keep data, cache, logs, and models in that directory.
Otherwise use standard per-user locations; `--data-dir` overrides the data
directory. Provide an optional per-user Windows installer, Linux archives and
`.deb`, and macOS zip and `.dmg` as secondary packages.

**Consequences.**

- No installer, administrator rights, registry entries, or network access are
  required for ordinary operation.
- The same binary works from removable media, and uninstalling can be as simple
  as deleting the folder, though per-user data outside the package must be
  removed separately.
- Packaging scripts must assemble Qt and its plugins, and the package is large
  because it carries the shared Qt runtime.
- Installed builds use per-user application data, so portable and installed
  modes do not share settings.

---

## ADR-0009: Honest capability reporting

**Status:** Accepted

**Context.** Document tooling tends to overstate what it did: "compressed"
when the file grew, "accessible" when a heuristic passed, "supported" when a
file merely opened, or "redacted" when a black box was painted over text.

**Decision.** Report the real outcome everywhere. Adapters advertise actual
capabilities. Optional engines report `ExternalToolUnavailable` instead of
empty success. Every operation validates its output and reports what was
preserved, changed, or lost. Accessibility checks are advisory and never claim
PDF/UA or WCAG certification. Redaction succeeds only after the removed content
is re-analyzed and verified absent. Compression never claims a reduction when
the output is larger.

**Consequences.**

- Users can trust a success message, and a failure is explained in plain text.
- More code is spent on validation, read-back, and preservation reports, and
  some operations are slower because they reopen their output.
- Some features are visibly marked unavailable instead of appearing complete.
- The interface hides or disables controls that cannot act, which can look
  sparser than a competitor that offers non-functional buttons.
