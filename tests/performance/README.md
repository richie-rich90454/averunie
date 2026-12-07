# Performance benchmarks

Console benchmarks for the hot paths and memory budget described in
`PLAN.md` sections 8.2, 24.1 and 24.6. They are plain executables, not part of
the unit-test suite.

## What is measured

`averunie_startup_benchmark`:

- **Application services** - median time to initialize `AppPaths`, open the
  SQLite database, create `SettingsService` and build the default
  `FormatRegistry`. Cold and warm *process* startup are measured out of
  process, so this isolates the in-process service cost instead.
- **Format detection** - throughput over 10,000 synthetic paths with mixed
  extensions and header bytes.
- **Document model** - construction time for a synthetic 500-page `Document`.
- **Page cache** - hit and miss latency against a preloaded `PageCache`.

`averunie_memory_benchmark`:

- Peak working set and private bytes (`GetProcessMemoryInfo` on Windows) while
  building the 500-page document and while inserting 50 bounded page images
  into a 128 MB `PageCache`. The process exits non-zero if the cache ever
  exceeds its byte budget.

## Running

On Windows, from the repository root:

```powershell
tools/performance/run-benchmarks.ps1
```

The script configures with the `windows-release` preset (with the test tree
enabled), builds both benchmarks into `build/benchmarks`, runs them, and writes
the results to `build/benchmarks/results/<timestamp>/`:

| File | Contents |
| --- | --- |
| `machine.json`, `machine.txt` | Timestamp and machine description |
| `startup.txt`, `memory.txt` | Human-readable tables |
| `startup.json`, `memory.json` | Machine-readable results |

Running manually:

```powershell
cmake --preset windows-release -B build/benchmarks -DAVERUNIE_BUILD_TESTS=ON
cmake --build build/benchmarks --target averunie_startup_benchmark averunie_memory_benchmark
build/benchmarks/tests/performance/averunie_startup_benchmark.exe
build/benchmarks/tests/performance/averunie_memory_benchmark.exe --json
```

`tests/CMakeLists.txt` must contain `add_subdirectory(performance)` for the
benchmark targets to exist.

## Interpreting the numbers

- The table columns are benchmark, metric, value and unit. `--json` prints the
  same measurements with the machine description and a UTC timestamp.
- Latency figures are medians over a small number of runs; they are sensitive
  to background load, so close other work before measuring.
- Memory figures are process-wide and include Qt and the runtime. Compare
  deltas between phases rather than absolute values.
- **Numbers are only comparable when measured on a fixed reference machine**
  with the same toolchain, build type and test corpus. Do not compare results
  from different machines or debug builds.
