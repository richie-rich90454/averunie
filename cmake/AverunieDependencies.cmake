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
find_path(MINIZIP_INCLUDE_DIR minizip-ng/mz.h)
find_library(MINIZIP_LIBRARY NAMES minizip-ng minizip)
if(MINIZIP_INCLUDE_DIR AND MINIZIP_LIBRARY)
    set(AVERUNIE_HAVE_MINIZIP ON)
    add_library(averunie_minizip UNKNOWN IMPORTED)
    set_target_properties(averunie_minizip PROPERTIES
        IMPORTED_LOCATION "${MINIZIP_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${MINIZIP_INCLUDE_DIR}"
    )
    message(STATUS "Minizip-ng found: ${MINIZIP_LIBRARY}")
else()
    set(AVERUNIE_HAVE_MINIZIP OFF)
    message(STATUS "Minizip-ng not found: ZIP package extraction uses the Qt fallback")
endif()

# Ghostscript is never linked. It is discovered at runtime as an optional
# user-installed external executable for maximum PDF compression.
