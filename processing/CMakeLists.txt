add_library(averunie_processing STATIC
    accessibility/AccessibilityEngine.cpp
    accessibility/RemediationEngine.cpp
    accessibility/ContrastAnalyzer.cpp
    ocr/ImagePreprocessor.cpp
    ocr/OcrEngine.cpp
    ocr/SearchablePdfWriter.cpp
    ocr/LanguagePacks.cpp
    ocr/OcrCorrection.cpp
    ocr/OnnxOcrProvider.cpp
    ocr/LayoutAnalysis.cpp
    export/DocumentExporter.cpp
)

target_include_directories(averunie_processing PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_processing
    PUBLIC
        averunie_core
        Qt6::Core
        Qt6::Gui
        averunie_build_options
)

if(AVERUNIE_HAVE_TESSERACT)
    target_link_libraries(averunie_processing PUBLIC averunie_tesseract)
    target_compile_definitions(averunie_processing PUBLIC AVERUNIE_HAVE_TESSERACT)
endif()
if(AVERUNIE_HAVE_ONNXRUNTIME)
    target_link_libraries(averunie_processing PUBLIC averunie_onnxruntime)
    target_compile_definitions(averunie_processing PUBLIC AVERUNIE_HAVE_ONNXRUNTIME)
endif()
if(AVERUNIE_HAVE_QT_PDF)
    target_link_libraries(averunie_processing PUBLIC Qt6::Pdf)
    target_compile_definitions(averunie_processing PUBLIC AVERUNIE_HAVE_QT_PDF)
endif()
