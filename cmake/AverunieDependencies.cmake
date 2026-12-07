# Optional native dependencies.
#
# Every dependency is discovered from a project-local or system location.
# Nothing is installed globally and nothing is downloaded during a normal
# configure step. When an optional dependency is missing the corresponding
# adapter is compiled out and the application reports the capability as
# unavailable instead of pretending to support it.

# qpdf: structural PDF processing.
find_path(QPDF_INCLUDE_DIR qpdf/QPDF.hh)
find_library(QPDF_LIBRARY NAMES qpdf)
if(QPDF_INCLUDE_DIR AND QPDF_LIBRARY)
    set(AVERUNIE_HAVE_QPDF ON)
    add_library(averunie_qpdf UNKNOWN IMPORTED)
    set_target_properties(averunie_qpdf PROPERTIES
        IMPORTED_LOCATION "${QPDF_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${QPDF_INCLUDE_DIR}"
    )
    message(STATUS "qpdf found: ${QPDF_LIBRARY}")
else()
    set(AVERUNIE_HAVE_QPDF OFF)
    message(STATUS "qpdf not found: structural PDF processing is disabled")
endif()

# Tesseract: primary OCR engine.
find_path(TESSERACT_INCLUDE_DIR tesseract/baseapi.h)
find_library(TESSERACT_LIBRARY NAMES tesseract)
find_path(LEPTONICA_INCLUDE_DIR leptonica/allheaders.h)
find_library(LEPTONICA_LIBRARY NAMES leptonica leptonica-1.8x)
if(TESSERACT_INCLUDE_DIR AND TESSERACT_LIBRARY)
    set(AVERUNIE_HAVE_TESSERACT ON)
    add_library(averunie_tesseract UNKNOWN IMPORTED)
    set_target_properties(averunie_tesseract PROPERTIES
        IMPORTED_LOCATION "${TESSERACT_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${TESSERACT_INCLUDE_DIR}"
    )
    if(LEPTONICA_INCLUDE_DIR AND LEPTONICA_LIBRARY)
        add_library(averunie_leptonica UNKNOWN IMPORTED)
        set_target_properties(averunie_leptonica PROPERTIES
            IMPORTED_LOCATION "${LEPTONICA_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${LEPTONICA_INCLUDE_DIR}"
        )
        target_link_libraries(averunie_tesseract INTERFACE averunie_leptonica)
    endif()
    message(STATUS "Tesseract found: ${TESSERACT_LIBRARY}")
else()
    set(AVERUNIE_HAVE_TESSERACT OFF)
    message(STATUS "Tesseract not found: OCR is disabled")
endif()

# ONNX Runtime: secondary OCR engine.
find_path(ONNXRUNTIME_INCLUDE_DIR onnxruntime_cxx_api.h)
find_library(ONNXRUNTIME_LIBRARY NAMES onnxruntime)
if(ONNXRUNTIME_INCLUDE_DIR AND ONNXRUNTIME_LIBRARY)
    set(AVERUNIE_HAVE_ONNXRUNTIME ON)
    add_library(averunie_onnxruntime UNKNOWN IMPORTED)
    set_target_properties(averunie_onnxruntime PROPERTIES
        IMPORTED_LOCATION "${ONNXRUNTIME_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${ONNXRUNTIME_INCLUDE_DIR}"
    )
    message(STATUS "ONNX Runtime found: ${ONNXRUNTIME_LIBRARY}")
else()
    set(AVERUNIE_HAVE_ONNXRUNTIME OFF)
    message(STATUS "ONNX Runtime not found: neural OCR is disabled")
endif()

# Minizip-ng: ZIP-based document packages.
#
# The sources are vendored together with zlib so that archive support does not
# depend on a system package and is built with the same compiler as Averunie.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minizip-ng/CMakeLists.txt"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/CMakeLists.txt")
    set(_averunie_build_shared_backup "${BUILD_SHARED_LIBS}")
    set(BUILD_SHARED_LIBS OFF)
    set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib"
                     "${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib" EXCLUDE_FROM_ALL)
    # Pin FindZLIB to the vendored copy. Without this, a zlib that happens to
    # live next to the CMake executable (for example in an MSYS2 prefix) is
    # picked up and mixes foreign headers into an MSVC build.
    # zlib.h lives in the source tree while zconf.h is generated into the build
    # tree, so expose one combined include directory to FindZLIB.
    set(_averunie_zlib_include "${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib-include")
    file(MAKE_DIRECTORY "${_averunie_zlib_include}")
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/zlib.h"
              "${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib/zconf.h"
         DESTINATION "${_averunie_zlib_include}")
    set(ZLIB_INCLUDE_DIR "${_averunie_zlib_include}" CACHE PATH "" FORCE)
    set(ZLIB_LIBRARY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib/zlibstatic.lib"
        CACHE FILEPATH "" FORCE)
    set(ZLIB_LIBRARY_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib/zlibstaticd.lib"
        CACHE FILEPATH "" FORCE)
    if(NOT TARGET ZLIB::ZLIB)
        add_library(ZLIB::ZLIB ALIAS zlibstatic)
    endif()

    set(MZ_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(MZ_BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(MZ_COMPAT OFF CACHE BOOL "" FORCE)
    set(MZ_BZIP2 OFF CACHE BOOL "" FORCE)
    set(MZ_LZMA OFF CACHE BOOL "" FORCE)
    set(MZ_ZSTD OFF CACHE BOOL "" FORCE)
    set(MZ_LIBCOMP OFF CACHE BOOL "" FORCE)
    set(MZ_PKCRYPT OFF CACHE BOOL "" FORCE)
    set(MZ_WZAES OFF CACHE BOOL "" FORCE)
    set(MZ_OPENSSL OFF CACHE BOOL "" FORCE)
    set(MZ_ICONV OFF CACHE BOOL "" FORCE)
    set(MZ_SIGNING OFF CACHE BOOL "" FORCE)
    set(MZ_FETCH_LIBS OFF CACHE BOOL "" FORCE)
    set(MZ_ZLIB ON CACHE BOOL "" FORCE)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/third_party/minizip-ng"
                     "${CMAKE_CURRENT_BINARY_DIR}/third_party/minizip-ng" EXCLUDE_FROM_ALL)
    set(BUILD_SHARED_LIBS "${_averunie_build_shared_backup}")

    set(AVERUNIE_HAVE_MINIZIP ON)
    add_library(averunie_minizip INTERFACE)
    target_link_libraries(averunie_minizip INTERFACE MINIZIP::minizip)
    # Adapters include headers as <minizip-ng/mz.h>, matching an installed
    # layout, while the vendored source tree keeps them at its root.
    target_include_directories(averunie_minizip INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib"
        "${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib")
    message(STATUS "Minizip-ng: using the vendored source tree")
else()
    set(AVERUNIE_HAVE_MINIZIP OFF)
    message(STATUS "Minizip-ng not vendored: ZIP package extraction is unavailable")
endif()

# Ghostscript is never linked. It is discovered at runtime as an optional
# user-installed external executable for maximum PDF compression.
