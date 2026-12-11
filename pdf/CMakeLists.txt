add_library(averunie_pdf STATIC
    operations/PdfOperations.cpp
    compression/PdfCompressor.cpp
    validation/PdfValidator.cpp
    viewer/PageCache.cpp
    metadata/PdfMetadataEditor.cpp
    metadata/PdfMetadataInspector.cpp
    navigation/DocumentOutline.cpp
    accessibility/PdfStructureTree.cpp
    accessibility/PdfStructureReport.cpp
    accessibility/PdfRemediationWriter.cpp
    forms/PdfFormInspector.cpp
    security/SignatureInspector.cpp
    security/SignatureVerifier.cpp
    security/PdfEncryption.cpp
    annotations/PdfAnnotationInspector.cpp
    annotations/PdfAnnotationWriter.cpp
    redaction/PdfRedactor.cpp
    preservation/DocumentPreservation.cpp
    attachments/PdfAttachmentInspector.cpp
    attachments/PageLabels.cpp
)

target_include_directories(averunie_pdf PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_pdf
    PUBLIC
        averunie_core
        Qt6::Core
        Qt6::Gui
        averunie_build_options
)

if(AVERUNIE_HAVE_QPDF)
    target_link_libraries(averunie_pdf PUBLIC averunie_qpdf)
    target_compile_definitions(averunie_pdf PUBLIC AVERUNIE_HAVE_QPDF)
endif()
if(AVERUNIE_HAVE_QT_PDF)
    target_link_libraries(averunie_pdf PUBLIC Qt6::Pdf)
    target_compile_definitions(averunie_pdf PUBLIC AVERUNIE_HAVE_QT_PDF)
endif()
if(Qt6PrintSupport_FOUND)
    target_sources(averunie_pdf PRIVATE printing/PrintPipeline.cpp)
    target_link_libraries(averunie_pdf PUBLIC Qt6::PrintSupport)
    target_compile_definitions(averunie_pdf PUBLIC AVERUNIE_HAVE_PRINTSUPPORT)
endif()

find_package(OpenSSL QUIET)
if(OpenSSL_FOUND)
    target_link_libraries(averunie_pdf PUBLIC OpenSSL::Crypto)
    target_compile_definitions(averunie_pdf PUBLIC AVERUNIE_HAVE_OPENSSL)
    if(WIN32)
        target_link_libraries(averunie_pdf PUBLIC crypt32 ws2_32)
    endif()
endif()
