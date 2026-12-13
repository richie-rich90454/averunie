# Averunie documentation

This directory holds the documentation for Averunie. The top-level
[README.md](../README.md) is the introduction, and [PLAN.md](../PLAN.md) is the
governing product and architecture specification. Everything else is listed
below.

## Documents

### User guide

| Document | What it covers |
|---|---|
| [user-guide/README.md](user-guide/README.md) | Opening documents, the window, shortcuts, privacy, and data locations |
| [user-guide/installation.md](user-guide/installation.md) | Installing from the portable package, Windows installer, Linux archives and `.deb`, and macOS zip or `.dmg`; first launch; uninstall |
| [user-guide/workspaces.md](user-guide/workspaces.md) | What each workspace does, screen by screen |
| [user-guide/faq.md](user-guide/faq.md) | Offline operation, formats, OCR language data, Qt PDF, data storage, and resetting |

### Formats and accessibility

| Document | What it covers |
|---|---|
| [formats/support-matrix.md](formats/support-matrix.md) | Every registered adapter, what it extracts, and its limits |
| [accessibility/rules.md](accessibility/rules.md) | Each automated accessibility rule, its outcomes, and what it cannot decide |

### Architecture

| Document | What it covers |
|---|---|
| [architecture/overview.md](architecture/overview.md) | Layering, CMake targets, the canonical model, the PDF, batch, reader, and worker subsystems, threading, and memory strategy |
| [architecture/decisions.md](architecture/decisions.md) | Architecture decision records for the choices that shape the product |

### Development

| Document | What it covers |
|---|---|
| [development/building.md](development/building.md) | Prerequisites, dependency discovery, presets, targets, tests, and platform notes |
| [development/coding-standards.md](development/coding-standards.md) | Language, Qt, naming, comment, UI, error-handling, and test conventions |
| [development/contributing-deep.md](development/contributing-deep.md) | Code map, how to add an adapter, PDF operation, OCR engine, or workspace, testing strategy, and review checklist |
| [development/releasing.md](development/releasing.md) | Versioning, packaging, checksums, and publishing |
| [development/release-checklist.md](development/release-checklist.md) | The ordered release checklist, from version bump to rollback |
| [development/performance.md](development/performance.md) | Recorded benchmark numbers, the reference machine, and the memory budget |
| [development/static-analysis.md](development/static-analysis.md) | MSVC `/analyze` and clang-tidy commands, triage policy, and findings |
| [development/plan-compliance.md](development/plan-compliance.md) | A per-requirement audit of the source tree against PLAN.md |

## Suggested reading order

**Users**

1. [../README.md](../README.md)
2. [user-guide/installation.md](user-guide/installation.md)
3. [user-guide/README.md](user-guide/README.md)
4. [user-guide/workspaces.md](user-guide/workspaces.md)
5. [formats/support-matrix.md](formats/support-matrix.md)
6. [user-guide/faq.md](user-guide/faq.md)

**Contributors**

1. [../README.md](../README.md)
2. [architecture/overview.md](architecture/overview.md)
3. [architecture/decisions.md](architecture/decisions.md)
4. [development/building.md](development/building.md)
5. [development/coding-standards.md](development/coding-standards.md)
6. [development/contributing-deep.md](development/contributing-deep.md)
7. [accessibility/rules.md](accessibility/rules.md) and
   [formats/support-matrix.md](formats/support-matrix.md) for the area you touch

**Maintainers**

1. [development/building.md](development/building.md)
2. [development/plan-compliance.md](development/plan-compliance.md)
3. [development/performance.md](development/performance.md)
4. [development/static-analysis.md](development/static-analysis.md)
5. [development/releasing.md](development/releasing.md)
6. [development/release-checklist.md](development/release-checklist.md)

## Documentation conventions

- American English, sentence case, no emojis.
- Describe what the code does today. When a capability is partial or depends
  on an optional engine, say so instead of implying full support.
- Measurements live in the documents that record them
  (`plan-compliance.md`, `performance.md`, `static-analysis.md`) and are not
  copied elsewhere as if they were guarantees.
