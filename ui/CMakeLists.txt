add_library(averunie_ui STATIC
    theme/ThemeManager.cpp
    shell/MainWindow.cpp
    shell/ShortcutCatalog.cpp
    home/HomePage.cpp
    workspace/DocumentWorkspace.cpp
    workspace/PdfSpreadView.cpp
    settings/SettingsPage.cpp
    reader/ReaderPage.cpp
    accessibility/AccessibilityPage.cpp
    accessibility/RemediationDialog.cpp
    ocr/OcrPage.cpp
    pdf/PdfToolsPage.cpp
    pdf/PagePreviewDialog.cpp
    pdf/PdfComparisonDialog.cpp
    batch/BatchPage.cpp
    components/BookmarkPanel.cpp
    components/OutlinePanel.cpp
    components/FormsPanel.cpp
    components/SignaturesPanel.cpp
    components/ContrastReportWidget.cpp
    components/AnnotationsPanel.cpp
    components/AttachmentsPanel.cpp
    components/SearchResultsPanel.cpp
    components/LanguagePackPanel.cpp
)

target_include_directories(averunie_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

qt_add_resources(averunie_ui "averunie_resources"
    PREFIX "/"
    BASE "${CMAKE_SOURCE_DIR}/resources"
    FILES
        "${CMAKE_SOURCE_DIR}/resources/themes/light.qss"
        "${CMAKE_SOURCE_DIR}/resources/themes/dark.qss"
        "${CMAKE_SOURCE_DIR}/resources/themes/highcontrast.qss"
        "${CMAKE_SOURCE_DIR}/resources/icons/averunie.svg"
        "${CMAKE_SOURCE_DIR}/resources/fonts/NotoSans-Regular.ttf"
        "${CMAKE_SOURCE_DIR}/resources/fonts/NotoSans-Medium.ttf"
        "${CMAKE_SOURCE_DIR}/resources/fonts/NotoSans-SemiBold.ttf"
        "${CMAKE_SOURCE_DIR}/resources/fonts/NotoSans-Bold.ttf"
)

target_link_libraries(averunie_ui
    PUBLIC
        averunie_services
        averunie_reader
        averunie_processing
        averunie_pdf
        averunie_batch
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        averunie_build_options
)

if(AVERUNIE_HAVE_QT_PDF)
    target_link_libraries(averunie_ui PUBLIC Qt6::Pdf Qt6::PdfWidgets)
    target_compile_definitions(averunie_ui PUBLIC AVERUNIE_HAVE_QT_PDF)
endif()
if(Qt6PrintSupport_FOUND)
    target_link_libraries(averunie_ui PUBLIC Qt6::PrintSupport)
    target_compile_definitions(averunie_ui PUBLIC AVERUNIE_HAVE_PRINTSUPPORT)
endif()
