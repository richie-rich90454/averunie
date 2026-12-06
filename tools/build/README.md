# Windows build notes

Scripts for building and testing Averunie on Windows with MSVC x64 and Ninja.

| Script | Purpose |
|---|---|
| `build-windows.ps1` | Import the MSVC x64 environment, configure and build a preset. |
| `test-windows.ps1` | Configure the `windows-tests` preset, build it and run CTest. |
| `vs-environment.ps1` | Helper that locates Visual Studio and imports its environment into the current process. |

## Prerequisites

- Windows x64.
- Visual Studio 2022 with the **Desktop development with C++** workload
  (MSVC v143 toolset and Windows SDK).
- CMake 3.28 or newer, Ninja and CTest on `PATH`.
- Qt 6.5 or newer. The top-level `CMakeLists.txt` looks for Qt under
  `.deps/Qt/*/msvc2022_64` or a prefix at `.deps/prefix`. Alternatively set
  `CMAKE_PREFIX_PATH` (or `Qt6_DIR`) in the environment before configuring.
- The vendored SQLite amalgamation at `third_party/sqlite/sqlite3.c`.

The scripts use `vswhere.exe` to find Visual Studio and `vcvars64.bat` (or
`VsDevCmd.bat`) to import the compiler environment. Only the current PowerShell
process is modified; system configuration is never changed and nothing is
installed globally.

## Usage

From the repository root:

```powershell
pwsh tools/build/build-windows.ps1                 # windows-release
pwsh tools/build/build-windows.ps1 -Preset windows-debug
pwsh tools/build/test-windows.ps1                  # configure, build and run CTest
```

Available presets: `windows-release`, `windows-debug`, `windows-tests`.
Build output goes to `build/<preset>/`.

## Notes

- Configure with `CMAKE_PREFIX_PATH` set if Qt is installed outside `.deps`:

  ```powershell
  $env:CMAKE_PREFIX_PATH = 'C:\Qt\6.12.1\msvc2022_64'
  pwsh tools/build/build-windows.ps1
  ```

- Use the `windows-release` preset before running
  `tools/package/package-windows.ps1`; the packaging script refuses Debug builds.
- If `cl.exe` is still missing after the environment import, verify the C++
  workload is installed in Visual Studio.
