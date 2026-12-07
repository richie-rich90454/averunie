# Windows resources

This directory contains the Windows executable resources for `Averunie.exe`:

- `averunie.manifest` - asInvoker execution level, per-monitor v2 DPI awareness,
  long-path awareness, and Windows 10/11 `supportedOS` compatibility.
- `averunie.rc` - `VERSIONINFO`, the application icon, and the manifest resource.
- `averunie.ico` - multi-size icon generated from `resources/icons/averunie.svg`.
- `generate-icons.ps1` - regenerates `averunie.ico` with ImageMagick.

## Required CMake wiring

`app/CMakeLists.txt` must add the resource script to the `averunie` target on
Windows. The exact snippet:

```cmake
if(WIN32)
    enable_language(RC)

    target_sources(averunie PRIVATE
        resources/averunie.rc
    )
    target_compile_definitions(averunie PRIVATE
        AVERUNIE_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
        AVERUNIE_VERSION_MINOR=${PROJECT_VERSION_MINOR}
        AVERUNIE_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    )
endif()
```

The version numbers come from the project version declared in the top-level
`CMakeLists.txt` (`project(Averunie VERSION ...)`), so they stay in sync with
the application version. `AVERUNIE_VERSION` itself is already passed to the
target as a quoted string by `app/CMakeLists.txt`.

Because `averunie.rc` embeds `averunie.manifest` as `RT_MANIFEST`, do not also
pass `/MANIFESTUAC`; the two would disagree. If you prefer the linker-generated
manifest instead, remove the `1 24 "averunie.manifest"` line from the `.rc`
file and use:

```cmake
if(MSVC)
    target_link_options(averunie PRIVATE
        "/MANIFESTUAC:level='asInvoker' uiAccess='false'"
    )
endif()
```

## Regenerating the icon

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File app/resources/generate-icons.ps1
```

The script requires ImageMagick 7 (`magick.exe`). It searches
`C:\Program Files\ImageMagick-7.1.2-Q16` first, then `PATH`, and fails with an
error rather than producing a missing or malformed icon.
