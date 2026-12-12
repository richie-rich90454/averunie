add_library(averunie_formats STATIC
    DocumentAdapter.cpp
    pdf/PdfAdapter.cpp
    text/TextAdapter.cpp
    text/MappedFile.cpp
    images/ImageAdapter.cpp
    archive/ZipArchive.cpp
    office/OfficePackage.cpp
    office/DocxAdapter.cpp
    office/XlsxAdapter.cpp
    office/PptxAdapter.cpp
    office/OdfAdapter.cpp
    office/LibreOfficeConverter.cpp
    office/OfficeRenderAdapter.cpp
    epub/EpubAdapter.cpp
)

target_include_directories(averunie_formats PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_formats
    PUBLIC
        averunie_core
        averunie_document
        Qt6::Core
        Qt6::Gui
        averunie_build_options
)

if(AVERUNIE_HAVE_QT_PDF)
    target_link_libraries(averunie_formats PUBLIC Qt6::Pdf)
    target_compile_definitions(averunie_formats PUBLIC AVERUNIE_HAVE_QT_PDF)
endif()
if(AVERUNIE_HAVE_QT_SVG)
    target_link_libraries(averunie_formats PUBLIC Qt6::Svg)
    target_compile_definitions(averunie_formats PUBLIC AVERUNIE_HAVE_QT_SVG)
endif()
if(AVERUNIE_HAVE_QPDF)
    target_link_libraries(averunie_formats PUBLIC averunie_qpdf)
    target_compile_definitions(averunie_formats PUBLIC AVERUNIE_HAVE_QPDF)
endif()
if(AVERUNIE_HAVE_MINIZIP)
    target_link_libraries(averunie_formats PUBLIC averunie_minizip)
    target_compile_definitions(averunie_formats PUBLIC AVERUNIE_HAVE_MINIZIP)
endif()
