cmake_minimum_required(VERSION 3.28)

project(Averunie
    VERSION 1.0.0
    DESCRIPTION "Local-first document accessibility and transformation environment"
    HOMEPAGE_URL "https://github.com/averunie/averunie"
    LANGUAGES C CXX
)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CompilerOptions)

option(AVERUNIE_BUILD_TESTS "Build the test suite" ON)
option(AVERUNIE_BUILD_CLI "Build the command-line interface" ON)
option(AVERUNIE_BUILD_WORKER "Build the processing worker" ON)
option(AVERUNIE_BUILD_BENCHMARKS "Build the performance benchmarks" OFF)
option(AVERUNIE_ENABLE_ONNX "Link ONNX Runtime for neural OCR when a model pack is available" OFF)

# Reuse a project-local dependency tree when one exists. This keeps the build
# self-contained without embedding developer-specific absolute paths.
if(NOT Qt6_DIR AND NOT DEFINED ENV{QT_ROOT})
    file(GLOB _averunie_qt_candidates
        "${CMAKE_CURRENT_SOURCE_DIR}/.deps/Qt/*/msvc2022_64/lib/cmake/Qt6"
        "${CMAKE_CURRENT_SOURCE_DIR}/.deps/Qt/*/gcc_64/lib/cmake/Qt6"
        "${CMAKE_CURRENT_SOURCE_DIR}/.deps/Qt/*/macos/lib/cmake/Qt6")
    if(_averunie_qt_candidates)
        list(SORT _averunie_qt_candidates)
        list(GET _averunie_qt_candidates -1 _averunie_qt_dir)
        list(APPEND CMAKE_PREFIX_PATH "${_averunie_qt_dir}")
    endif()
endif()
foreach(_averunie_dep_prefix ".deps/prefix")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_averunie_dep_prefix}")
        list(APPEND CMAKE_PREFIX_PATH "${CMAKE_CURRENT_SOURCE_DIR}/${_averunie_dep_prefix}")
    endif()
endforeach()
if(WIN32)
    # The vcpkg tree here is an MSVC/Windows build. Pointing a Linux or macOS
    # build at it would pull Windows libraries into the link line.
    foreach(_averunie_dep_prefix
            ".deps/vcpkg/installed/x64-windows-static-md"
            ".deps/vcpkg/installed/x64-windows")
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_averunie_dep_prefix}")
            list(APPEND CMAKE_PREFIX_PATH "${CMAKE_CURRENT_SOURCE_DIR}/${_averunie_dep_prefix}")
        endif()
    endforeach()
endif()
unset(_averunie_dep_prefix)

include(AverunieDependencies)

find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup(REQUIRES 6.12)

find_package(Qt6 QUIET COMPONENTS Pdf PdfWidgets PrintSupport Svg Test)
# On Windows Qt6Pdf.dll imports Qt6Network.dll, so windeployqt ships the Qt
# Network runtime with the portable package even though no first-party code
# uses it. The packaging script drops the TLS and network-information plugins
# that Qt Network can load on demand; Averunie never requests them.
if(Qt6Pdf_FOUND)
    set(AVERUNIE_HAVE_QT_PDF ON)
else()
    set(AVERUNIE_HAVE_QT_PDF OFF)
    message(WARNING "Qt PDF was not found. The PDF viewer will be disabled.")
endif()

if(Qt6Svg_FOUND)
    set(AVERUNIE_HAVE_QT_SVG ON)
else()
    set(AVERUNIE_HAVE_QT_SVG OFF)
endif()

# SQLite is used through its native C API. The public-domain amalgamation is
# vendored so that the build never depends on a system SQLite installation.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite/sqlite3.c")
    message(FATAL_ERROR "The vendored SQLite amalgamation is missing from third_party/sqlite. Restore it from the official SQLite amalgamation release (see third_party/sqlite/LICENSE.txt).")
endif()

add_library(averunie_sqlite STATIC third_party/sqlite/sqlite3.c)
target_include_directories(averunie_sqlite PUBLIC third_party/sqlite)
target_compile_definitions(averunie_sqlite PRIVATE
    SQLITE_ENABLE_FTS5
    SQLITE_ENABLE_JSON1
    SQLITE_DQS=0
    SQLITE_DEFAULT_FOREIGN_KEYS=1
    SQLITE_THREADSAFE=1
)
set_target_properties(averunie_sqlite PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_subdirectory(core)
add_subdirectory(document)
add_subdirectory(formats)
add_subdirectory(services)
add_subdirectory(processing)
add_subdirectory(pdf)
add_subdirectory(batch)
add_subdirectory(reader)
add_subdirectory(storage)
add_subdirectory(ui)
add_subdirectory(app)
if(AVERUNIE_BUILD_CLI)
    add_subdirectory(cli)
endif()
if(AVERUNIE_BUILD_WORKER)
    add_subdirectory(workers)
endif()
if(AVERUNIE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

