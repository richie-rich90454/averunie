# License inventory

This directory holds the license and notice texts that ship with Averunie, plus
the generated software bill of materials.

## Layout

| Directory | Contents |
|---|---|
| `application/` | The Averunie application license (GNU GPL-3.0-or-later) and its notices. |
| `qt/` | Qt 6 and Qt PDF license texts, including the LGPL/GPL texts required for dynamic linking. |
| `qpdf/` | qpdf license and notice texts. |
| `tesseract/` | Tesseract OCR license texts. |
| `leptonica/` | Leptonica license texts. |
| `onnxruntime/` | ONNX Runtime license and third-party notice texts. |
| `fonts/` | Font license texts, currently Noto Sans (SIL OFL 1.1). |
| `other/` | Everything else that is bundled: SQLite, Minizip-ng and any remaining component. |

## Policy

- Averunie is distributed under **GPL-3.0-or-later**. Qt is linked dynamically;
  do not change that without a documented legal analysis.
- Every component that is actually bundled in a release must be audited
  independently. The dependency table in `PLAN.md` is an architectural policy,
  not proof that a given release satisfies a license.
- License texts are copied verbatim from the local dependency tree. They are
  never reconstructed, paraphrased or guessed.
- If no license text is found, the generated SBOM records
  `missing - requires review`. A component in that state is **not** cleared for
  distribution until a human reviews its upstream license.
- `SBOM.md` and `dependencies.json` are generated artifacts. Do not edit them by
  hand. Regenerate them with:

  ```powershell
  pwsh tools/license-audit/collect-licenses.ps1
  ```

  Update `tools/license-audit/manifest.json` first when a dependency or its
  version changes.

## Release checklist

1. Pin every dependency version in the manifest (entries marked `unpinned` are
   not acceptable for a release).
2. Regenerate the SBOM against the actual release dependency tree.
3. Resolve every `missing - requires review` entry.
4. Include the whole `licenses/` directory in the portable package.
