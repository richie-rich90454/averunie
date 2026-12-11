# Shared compiler configuration for every Averunie target.
#
# The project builds with one native toolchain per platform:
#   Windows  MSVC 2022 (x64)
#   Linux    GCC
#   macOS    Apple Clang

add_library(averunie_build_options INTERFACE)

if(MSVC)
    target_compile_options(averunie_build_options INTERFACE
        /W4
        /permissive-
        /Zc:__cplusplus
        /utf-8
        /EHsc
        /MP
    )
    target_compile_definitions(averunie_build_options INTERFACE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        target_compile_options(averunie_build_options INTERFACE /O2 /Gy /Gw)
    endif()
else()
    target_compile_options(averunie_build_options INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        -Wconversion
        -Wno-unused-parameter
    )
    # QT_NO_CAST_FROM_ASCII is intentionally not defined: the MSVC build never
    # enforced it, and enabling it only on GCC/Clang made otherwise identical
    # code fail to compile.
endif()
