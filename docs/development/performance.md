# Performance benchmarks

Measured numbers for the hot paths and memory budget in `PLAN.md` sections 24
and 30. Raw output for the recorded run is in
`tests/performance/results/20261207-163620-windows-release.txt`.

These are one machine's numbers, not guarantees. They are only comparable
between runs on the same hardware, toolchain, build type and corpus.

## Reference machine

| Item | Value |
| --- | --- |
| Host | `laptop` |
| OS | Windows 11, x86_64 |
| CPU | Intel64 Family 6 Model 197 Stepping 2, GenuineIntel |
| Compiler | MSVC 19.50.35723.0 (VS 18, toolset 14.50.35717) |
| Build | CMake 4.4.2, Ninja, `Release` |
| Qt | 6.12.1 (`msvc2022_64`) |

## Reproducing

From the repository root, in a shell with the MSVC x64 environment loaded
(`. tools/build/vs-environment.ps1; Get-VsDevEnvironment -Architecture x64`):

```powershell
cmake --preset windows-release -B build/benchmarks `
    -DAVERUNIE_BUILD_TESTS=ON -DAVERUNIE_BUILD_BENCHMARKS=ON
cmake --build build/benchmarks --target averunie_startup_benchmark averunie_memory_benchmark

# Qt DLLs must be on PATH:
$env:PATH = "$PWD\.deps\Qt\6.12.1\msvc2022_64\bin;$env:PATH"

build\benchmarks\averunie_startup_benchmark.exe
build\benchmarks\averunie_startup_benchmark.exe --json
build\benchmarks\averunie_memory_benchmark.exe
build\benchmarks\averunie_memory_benchmark.exe --json
```

`tools/performance/run-benchmarks.ps1` wraps the same steps, but currently
looks for the executables under `build/benchmarks/tests/performance/` while
CMake emits them into `build/benchmarks/`. Run them manually until that path is
fixed.

## Startup and throughput

Median figures from the recorded run. Cold and warm *process* startup are
measured out of process, so the first figure is the in-process service cost
only.

| Benchmark | Metric | Value |
| --- | --- | --- |
| Application services | Initialize (median) | 10.29 ms |
| Format detection | Throughput | 116,822 ops/s |
| Format detection | Latency | 8,560 ns/op |
| Document model | Build 500 pages | 27.32 ms |
| Document model | Pages per second | 18,305 pages/s |
| Page cache | Hit latency | 69.1 ns/op |
| Page cache | Miss latency | 41.5 ns/op |

A second run gave 10.65 ms, 193,046 ops/s (5,180 ns/op), 25.40 ms,
19,681 pages/s, 69.9 ns/op and 38.6 ns/op. Format-detection throughput varies
by roughly 2x between runs; it is a single short pass and should be read as an
order of magnitude. Miss latency below hit latency is expected: a miss is a
hash lookup with no image copy or refcount work.

## Memory

### In-process benchmark

| Phase | Private bytes | Peak working set |
| --- | --- | --- |
| Baseline (Qt console process) | 2.33 MB | 11.48 MB |
| After 500-page synthetic document | 12.84 MB | 21.77 MB |
| Peak while caching 50 rendered pages | 145.08 MB | 153.78 MB |

### Cache budget verification

The 128 MB page cache stayed inside its budget: after inserting 50 images of
1600x1200 ARGB32, it held **124.5 MB of 128.0 MB** with **33 evictions**, and
the benchmark exited 0 (`Within budget = 1`). The peak private bytes of
145.08 MB are essentially baseline + document + cache (2.3 + 12.8 + 124.5)
plus allocator overhead, which confirms the cache is the dominant, bounded
component and that eviction works.

### Real GUI process (idle)

The in-process benchmarks do not measure the 50-80 MB idle target from
`PLAN.md` 24.1 directly: they are console processes without the widget
toolkit or a main window. To check it, `build/windows-release/Averunie.exe`
was launched with Qt on PATH, allowed to stabilize, sampled, and closed.

| Metric | Value |
| --- | --- |
| Private bytes (`PrivateMemorySize64`) | 55.6-57.9 MB |
| Working set (`WorkingSet64`) | 112.7-116.9 MB |
| Threads / handles | 10 / 970 |

### Comparison against the target

`PLAN.md` 24.1 asks for approximately **50-80 MB private working set** for the
empty GUI after startup and stabilization.

- **Private bytes: 55.6-57.9 MB - within target.** This is the memory the
  process itself owns, and it sits in the lower half of the 50-80 MB band.
- **Working set: 112.7-116.9 MB - above target.** Working set also counts
  shared, read-only pages of the Qt DLLs mapped into the process, so it is
  larger than private bytes by construction.

Which number applies depends on how "private working set" is read. If it means
private committed memory, the target is met. If it means total working set,
the process is about 33-37 MB over the 80 MB ceiling, and closing that gap
would mean reducing mapped Qt code/data or trimming what is loaded at startup.
Both numbers are recorded so the gap is not hidden either way.
