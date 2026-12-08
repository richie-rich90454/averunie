# Optional native dependencies.
#
# Every dependency is discovered from a project-local or system location.
# Nothing is installed globally and nothing is downloaded during a normal
# configure step. When an optional dependency is missing the corresponding
# adapter is compiled out and the application reports the capability as
# unavailable instead of pretending to support it.

# zlib is shared by Minizip-ng and by the LibArchive dependency of Tesseract.
# Build the vendored copy first and pin FindZLIB, so a zlib that happens to sit
# next to the CMake executable (for example in an MSYS2 prefix) can never be
# mixed into an MSVC build.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/CMakeLists.txt")
    if(NOT TARGET zlibstatic)
        set(_averunie_build_shared_backup "${BUILD_SHARED_LIBS}")
        set(BUILD_SHARED_LIBS OFF)
        set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib"
                         "${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib" EXCLUDE_FROM_ALL)
        set(BUILD_SHARED_LIBS "${_averunie_build_shared_backup}")
    endif()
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
endif()

# qpdf: structural PDF processing.
find_package(qpdf CONFIG QUIET)
if(qpdf_FOUND AND TARGET qpdf::libqpdf)
    set(AVERUNIE_HAVE_QPDF ON)
    add_library(averunie_qpdf INTERFACE)
    target_link_libraries(averunie_qpdf INTERFACE qpdf::libqpdf)
    # qpdf's exported target names its zlib dependency as a bare library
    # (libzs/libzsd), so the dependency prefix must be on the link path.
    get_filename_component(_averunie_qpdf_prefix "${qpdf_DIR}/../.." ABSOLUTE)
    target_link_directories(averunie_qpdf INTERFACE
        "${_averunie_qpdf_prefix}/lib"
        "${_averunie_qpdf_prefix}/debug/lib")
    unset(_averunie_qpdf_prefix)
    message(STATUS "qpdf found: ${qpdf_DIR}")
else()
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
endif()

# Tesseract: primary OCR engine. Leptonica comes in transitively through the
# Tesseract CMake package when it is available.
find_package(Leptonica CONFIG QUIET)
find_package(Tesseract CONFIG QUIET)
if(Tesseract_FOUND AND TARGET Tesseract::libtesseract)
    set(AVERUNIE_HAVE_TESSERACT ON)
    add_library(averunie_tesseract INTERFACE)
    target_link_libraries(averunie_tesseract INTERFACE Tesseract::libtesseract)
    # vcpkg's LibArchive config references several codec libraries by bare
    # name; provide them explicitly for both configurations.
    get_filename_component(_averunie_tess_prefix "${Tesseract_DIR}/../.." ABSOLUTE)
    target_link_directories(averunie_tesseract INTERFACE
        "${_averunie_tess_prefix}/lib"
        "${_averunie_tess_prefix}/debug/lib")
    target_link_libraries(averunie_tesseract INTERFACE
        $<$<CONFIG:Debug>:bz2d> $<$<NOT:$<CONFIG:Debug>>:bz2>
        $<$<CONFIG:Debug>:lz4d> $<$<NOT:$<CONFIG:Debug>>:lz4>
        zstd
        xmllite)
    unset(_averunie_tess_prefix)
    if(TARGET leptonica)
        add_library(averunie_leptonica INTERFACE)
        target_link_libraries(averunie_leptonica INTERFACE leptonica)
    endif()
    message(STATUS "Tesseract found: ${Tesseract_DIR}")
else()
    find_path(TESSERACT_INCLUDE_DIR tesseract/baseapi.h)
    find_library(TESSERACT_LIBRARY NAMES tesseract tesseract55)
    find_path(LEPTONICA_INCLUDE_DIR leptonica/allheaders.h)
    find_library(LEPTONICA_LIBRARY NAMES leptonica leptonica-1.87.0 leptonica-1.8x)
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
endif()

# ONNX Runtime: secondary OCR engine.
#
# The static ONNX Runtime is enormous and no licensed model pack ships with
# Averunie, so it is linked only when explicitly requested.
if(AVERUNIE_ENABLE_ONNX)
    # ONNX Runtime's exported config pulls in ONNX, which requires protoc.
    if(NOT Protobuf_PROTOC_EXECUTABLE)
        find_program(Protobuf_PROTOC_EXECUTABLE NAMES protoc
            HINTS "${CMAKE_CURRENT_SOURCE_DIR}/.deps/vcpkg/installed/x64-windows-static-md/tools/protobuf")
    endif()
    if(Protobuf_PROTOC_EXECUTABLE)
        # Config-mode protobuf uses a lowercase package prefix.
        set(protobuf_PROTOC_EXECUTABLE "${Protobuf_PROTOC_EXECUTABLE}" CACHE FILEPATH "" FORCE)
    endif()
    # ONNX Runtime's config depends on config-mode protobuf; without this
    # preference CMake picks the FindProtobuf module, whose FOUND variable has
    # a different case and makes the dependency look missing.
    set(_averunie_prefer_config "${CMAKE_FIND_PACKAGE_PREFER_CONFIG}")
    set(CMAKE_FIND_PACKAGE_PREFER_CONFIG ON)
    find_package(onnxruntime CONFIG QUIET)
    set(CMAKE_FIND_PACKAGE_PREFER_CONFIG "${_averunie_prefer_config}")
    unset(_averunie_prefer_config)
    if(onnxruntime_FOUND AND TARGET onnxruntime::onnxruntime)
        set(AVERUNIE_HAVE_ONNXRUNTIME ON)
        add_library(averunie_onnxruntime INTERFACE)
        # ONNX Runtime already contains its own ONNX schema implementation.
        # Linking vcpkg's separate ONNX schema library registers every operator
        # twice and aborts at model load, so keep only the proto messages.
        find_package(nlohmann_json CONFIG QUIET)
        get_target_property(_averunie_onnx_links onnxruntime::onnxruntime
                            INTERFACE_LINK_LIBRARIES)
        string(REPLACE "ONNX::onnx;" "" _averunie_onnx_links "${_averunie_onnx_links}")
        string(REPLACE ";ONNX::onnx" "" _averunie_onnx_links "${_averunie_onnx_links}")
        if(TARGET nlohmann_json::nlohmann_json)
            string(REPLACE "nlohmann_json::nlohmann_json_proto"
                           "nlohmann_json::nlohmann_json" _averunie_onnx_links
                   "${_averunie_onnx_links}")
        endif()
        target_link_libraries(averunie_onnxruntime INTERFACE ${_averunie_onnx_links})
        unset(_averunie_onnx_links)
        get_filename_component(_averunie_onnx_prefix "${onnxruntime_DIR}/../.." ABSOLUTE)
        target_include_directories(averunie_onnxruntime INTERFACE
            "${_averunie_onnx_prefix}/include/onnxruntime")
        unset(_averunie_onnx_prefix)
        message(STATUS "ONNX Runtime enabled: ${onnxruntime_DIR}")
    else()
        set(AVERUNIE_HAVE_ONNXRUNTIME OFF)
        message(WARNING "AVERUNIE_ENABLE_ONNX was requested but ONNX Runtime was not found")
    endif()
else()
    set(AVERUNIE_HAVE_ONNXRUNTIME OFF)
    message(STATUS "ONNX Runtime not enabled (optional; set AVERUNIE_ENABLE_ONNX=ON)")
endif()

# Minizip-ng: ZIP-based document packages.
#
# The sources are vendored together with zlib so that archive support does not
# depend on a system package and is built with the same compiler as Averunie.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minizip-ng/CMakeLists.txt"
   AND TARGET zlibstatic)
    set(_averunie_build_shared_backup "${BUILD_SHARED_LIBS}")
    set(BUILD_SHARED_LIBS OFF)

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
