# Static analysis

Averunie is audited with two static analyzers on Windows/MSVC: the MSVC
`/analyze` engine and `clang-tidy`. This page records the exact commands, the
tool versions they were run with, and how findings are triaged. The analysis
build tree is `build/analysis` (ignored by Git, like every `build*` directory).

## Toolchain

| Tool | Version |
|---|---|
| MSVC compiler (`cl`) | 19.50.35723 (Visual Studio 18 Community, toolset 14.50.35717) |
| MSVC code analysis (`/analyze`) | Ships with the same toolset |
| clang-tidy | LLVM 22.1.8 (`C:\Program Files\LLVM\bin\clang-tidy.exe`) |
| CMake | 4.4.2 |
| Ninja | Bundled with the Visual Studio environment |
| Qt | 6.12.1, `msvc2022_64` |

Run every command from a shell where `vcvars64.bat` has been called, otherwise
`cl` cannot find the standard library headers.

## Preparing the analysis build

```powershell
& 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat'
cmake -S . -B build/analysis -G Ninja -DCMAKE_BUILD_TYPE=Debug `
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DAVERUNIE_BUILD_TESTS=ON
cmake --build build/analysis --parallel
```

`compile_commands.json` in `build/analysis` is the input for both analyzers. It
contains one entry per translation unit, including the `/external:I` paths for
Qt, so the analyzers see exactly the same flags as the normal build.

## MSVC `/analyze`

For each first-party translation unit in `compile_commands.json` (third-party
and generated sources are skipped), replay the compile command with:

```text
/analyze /analyze:only /analyze:WX-
```

`/analyze:only` runs the analysis without emitting an object file.
`/analyze:WX-` keeps warnings non-fatal. Set `VSLANG=1033` to get English
messages; without it the analyzer output is localized.

The helper script used for this audit lives at
`build/analysis/run-msvc-analyze.ps1` (build output, not committed). It writes
the raw warning lines to `build/analysis/msvc-analyze-findings.txt`.

## clang-tidy

```powershell
& 'C:\Program Files\LLVM\bin\clang-tidy.exe' -p build/analysis <file> `
    --checks='-*,bugprone-*,performance-*,modernize-use-override,cppcoreguidelines-owning-memory' `
    --extra-arg-before=--driver-mode=cl --quiet
```

`--driver-mode=cl` makes clang parse the MSVC command line from the compile
database. One log per translation unit is written to
`build/analysis/clang-tidy/`, and the parsed diagnostics to
`build/analysis/clang-tidy-parsed.csv`. The helper script is
`build/analysis/run-clang-tidy.ps1`.

## Verifying a fix

```powershell
$env:PATH = 'C:\Users\rjian\Desktop\averunie\.deps\Qt\6.12.1\msvc2022_64\bin;' + $env:PATH
cmake --build build/analysis --parallel
ctest --test-dir build/analysis --output-on-failure
```

The Qt `bin` directory must be on `PATH` (or the executables must be deployed);
without it the test executables fail to start with `0xc0000135`
(`STATUS_DLL_NOT_FOUND`).

## Triage policy

Every finding is classified as one of:

- **Real defect** - fixed in the source. A fix is only accepted after the
  analysis build compiles and the full CTest suite passes.
- **False positive** - the analyzer cannot see a guarantee that the code
  already provides (test macros, Qt ownership, SAL annotations, SQLite
  idioms). No change.
- **Style-only** - a valid suggestion with no correctness impact (enum base
  size, parameter passing, branch duplication). No change unless the file is
  being edited anyway.

Warnings are never suppressed wholesale and `CMakeLists.txt` is not changed to
hide analyzer output.

## Audit results

### MSVC `/analyze`

116 translation units analyzed.

| Code | Raw | Meaning | Triage |
|---|---|---|---|
| C28241 | 7,987 | Unrecognized SAL annotation in `sal.h` | False positive (system headers) |
| C28285 | 6,197 | SAL syntax warning in `sal.h` | False positive (system headers) |
| C6326 | 1,993 | Constant comparison | False positive (GoogleTest/Qt test macros) |
| C28243 | 765 | SAL precondition too strong | False positive (system headers) |
| C6262 | 2 | Function uses too much stack | 1 fixed (`WorkerServer.cpp`), 1 in `formats/archive` (owned elsewhere) |
| C28020 | 1 | Parameter out of range | False positive (analyzer misreads a static lookup-table lambda) |

After the fixes, re-analyzing the changed translation units produced no
warnings.

### clang-tidy

116 translation units analyzed, 1,152 diagnostics (1,140 warnings, 12
`clang-diagnostic-error` entries). The most frequent checks:

| Check | Count | Triage |
|---|---|---|
| `performance-enum-size` | 445 | Style-only; changing enum base types is ABI/format churn for no runtime gain |
| `cppcoreguidelines-owning-memory` | 387 | False positive; Qt parent-child ownership |
| `bugprone-narrowing-conversions` | 90 | Style-only; deliberate `qsizetype` to `int` in domain accessors |
| `bugprone-easily-swappable-parameters` | 46 | Style-only |
| `bugprone-unchecked-optional-access` | 46 | False positive in tests (`QVERIFY(x.has_value())` then `x.value()`) and one real re-entrancy hazard fixed in `DocumentService` |
| `performance-unnecessary-value-param` | 42 | Style-only |
| `bugprone-implicit-widening-of-multiplication-result` | 23 | False positive where the product fits in `int` (for example `64 * 1024 * 1024`) |
| `performance-no-automatic-move` | 17 | Style-only |
| `clang-diagnostic-error` | 12 | Tool limitation, see below |
| `bugprone-reserved-identifier` | 6 | Third-party SQLite headers |
| `bugprone-branch-clone` | 5 | Style-only; identical bodies are intentional |
| `bugprone-float-loop-counter` | 2 | False positive; steps are exact binary fractions |
| `bugprone-string-literal-with-embedded-nul` | 2 | Real defect, fixed |

## Fixes from this audit

| File | Finding | Fix |
|---|---|---|
| `document/detection/FormatDetector.cpp` | `bugprone-string-literal-with-embedded-nul`: `startsWith("II*\0")` truncates at the NUL, so the TIFF magic check only compared 2-3 bytes | Compare explicit 4-byte buffers: `header.startsWith(QByteArray("II*\0", 4))` |
| `workers/execution/WorkerServer.cpp` | C6262: 64 KiB stack buffer in `run()` | Read into a heap-allocated `QByteArray` |
| `services/DocumentService.cpp` | `bugprone-unchecked-optional-access`: `*m_document` read after emitting `documentOpened`, which a slot could react to by closing the document | Copy the document before emitting and return the copy |

## Known limitations

- **clang-tidy parse failures.** Six translation units abort with
  `clang-diagnostic-error` because clang rejects a default member initializer
  used inside a default argument
  (`batch/operations/BatchOperationProcessor.h`). MSVC accepts it and the code
  builds cleanly; the affected files are
  `batch/operations/BatchOperationProcessor.cpp`,
  `processing/ocr/SearchablePdfWriter.cpp`, `tests/unit/BatchOperationsTest.cpp`,
  `tests/unit/SearchablePdfWriterTest.cpp`, `ui/batch/BatchPage.cpp`, and
  `ui/ocr/OcrPage.cpp`.
- **Localized MSVC output.** Without `VSLANG=1033` the analyzer messages are
  localized, which garbles the text in the saved logs. Warning codes and
  file/line locations remain readable.
- **SAL noise.** Most raw MSVC warnings come from analyzing the SAL annotations
  in `sal.h`, not from first-party code.
