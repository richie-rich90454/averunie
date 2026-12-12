find_package(GTest QUIET)
if(NOT GTest_FOUND)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    if(EXISTS "${CMAKE_SOURCE_DIR}/third_party/googletest/CMakeLists.txt")
        add_subdirectory("${CMAKE_SOURCE_DIR}/third_party/googletest"
                         "${CMAKE_BINARY_DIR}/third_party/googletest" EXCLUDE_FROM_ALL)
    else()
        include(FetchContent)
        FetchContent_Declare(
            googletest
            URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        FetchContent_MakeAvailable(googletest)
    endif()
endif()

function(averunie_add_test name source)
    add_executable(${name} ${source})
    cmake_parse_arguments(ARG "" "MAIN" "LIBRARIES" ${ARGN})
    set(test_main GTest::gtest_main)
    if(ARG_MAIN STREQUAL "own")
        set(test_main GTest::gtest)
    endif()
    target_link_libraries(${name} PRIVATE ${test_main} ${ARG_LIBRARIES})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

averunie_add_test(averunie_worker_protocol_test unit/WorkerProtocolTest.cpp
    LIBRARIES averunie_worker_protocol averunie_worker_execution Qt6::Core)
averunie_add_test(averunie_accessibility_test unit/AccessibilityEngineTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_ocr_preprocessor_test unit/OcrPreprocessorTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_batch_queue_test unit/BatchQueueTest.cpp MAIN own
    LIBRARIES averunie_batch Qt6::Core)
averunie_add_test(averunie_pdf_tools_test unit/PdfToolsTest.cpp
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_export_test unit/ExportTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_page_cache_test unit/PageCacheTest.cpp
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_database_test unit/DatabaseTest.cpp MAIN own
    LIBRARIES averunie_core averunie_storage Qt6::Core)
averunie_add_test(averunie_settings_service_test unit/SettingsServiceTest.cpp MAIN own
    LIBRARIES averunie_core averunie_storage Qt6::Core)
averunie_add_test(averunie_pdf_metadata_test unit/PdfMetadataTest.cpp
    LIBRARIES averunie_pdf Qt6::Core)
averunie_add_test(averunie_office_adapter_test unit/OfficeAdapterTest.cpp
    LIBRARIES averunie_formats Qt6::Core Qt6::Gui)
averunie_add_test(averunie_office_document_integration_test unit/OfficeDocumentIntegrationTest.cpp
    LIBRARIES averunie_formats Qt6::Core Qt6::Gui)
averunie_add_test(averunie_epub_fidelity_test unit/EpubFidelityTest.cpp
    LIBRARIES averunie_formats Qt6::Core Qt6::Gui)
averunie_add_test(averunie_bookmark_service_test unit/BookmarkServiceTest.cpp MAIN own
    LIBRARIES averunie_core averunie_storage Qt6::Core)
averunie_add_test(averunie_speech_controller_test unit/SpeechControllerTest.cpp MAIN own
    LIBRARIES averunie_reader Qt6::Core)
averunie_add_test(averunie_libreoffice_converter_test unit/LibreOfficeConverterTest.cpp
    LIBRARIES averunie_formats Qt6::Core)
averunie_add_test(averunie_searchable_pdf_test unit/SearchablePdfWriterTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_remediation_test unit/RemediationEngineTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_forms_signatures_test unit/FormsSignaturesTest.cpp
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_form_inheritance_test unit/FormInheritanceTest.cpp
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_signature_verifier_test unit/SignatureVerifierTest.cpp
    LIBRARIES averunie_pdf Qt6::Core)
averunie_add_test(averunie_pdf_encryption_test unit/PdfEncryptionTest.cpp MAIN own
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_contrast_analyzer_test unit/ContrastAnalyzerTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_annotations_test unit/AnnotationsTest.cpp
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_annotation_writer_test unit/AnnotationWriterTest.cpp MAIN own
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_redaction_test unit/RedactionTest.cpp MAIN own
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)

if(Qt6PrintSupport_FOUND)
    averunie_add_test(averunie_print_pipeline_test unit/PrintPipelineTest.cpp MAIN own
        LIBRARIES averunie_pdf Qt6::Core Qt6::Gui Qt6::PrintSupport)
endif()
averunie_add_test(averunie_attachments_test unit/AttachmentsTest.cpp
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_pdf_structure_test unit/PdfStructureTest.cpp
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_pdf_remediation_writer_test unit/PdfRemediationWriterTest.cpp
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_preservation_test unit/PreservationTest.cpp MAIN own
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_preservation_across_writers_test unit/PreservationAcrossWritersTest.cpp MAIN own
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_language_packs_test unit/LanguagePacksTest.cpp
    LIBRARIES averunie_processing Qt6::Core)
averunie_add_test(averunie_export_formats_test unit/ExportFormatsTest.cpp MAIN own
    LIBRARIES averunie_processing averunie_formats Qt6::Core Qt6::Gui)
averunie_add_test(averunie_image_export_test unit/ImageExportTest.cpp MAIN own
    LIBRARIES averunie_processing averunie_formats Qt6::Core Qt6::Gui)
averunie_add_test(averunie_reader_search_test unit/ReaderSearchTest.cpp MAIN own
    LIBRARIES averunie_reader Qt6::Core)
averunie_add_test(averunie_batch_operations_test unit/BatchOperationsTest.cpp MAIN own
    LIBRARIES averunie_batch averunie_processing averunie_formats averunie_pdf
              Qt6::Core Qt6::Gui)
averunie_add_test(averunie_batch_resource_limits_test unit/BatchResourceLimitsTest.cpp MAIN own
    LIBRARIES averunie_batch Qt6::Core Qt6::Gui)
averunie_add_test(averunie_collection_service_test unit/CollectionServiceTest.cpp MAIN own
    LIBRARIES averunie_core averunie_storage Qt6::Core)
averunie_add_test(averunie_ocr_correction_test unit/OcrCorrectionTest.cpp
    LIBRARIES averunie_processing Qt6::Core)
averunie_add_test(averunie_onnx_provider_test unit/OnnxProviderTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_orientation_test unit/OrientationTest.cpp MAIN own
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_image_cleanup_test unit/ImageCleanupTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_layout_analysis_test unit/LayoutAnalysisTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_ocr_layout_pipeline_test unit/OcrLayoutPipelineTest.cpp MAIN own
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_ocr_tiling_test unit/OcrTilingTest.cpp MAIN own
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_accessibility_depth_test unit/AccessibilityDepthTest.cpp
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_reading_order_wiring_test unit/ReadingOrderWiringTest.cpp
    LIBRARIES averunie_ui averunie_processing averunie_pdf Qt6::Core Qt6::Gui Qt6::Widgets)
averunie_add_test(averunie_merge_outline_test unit/MergeOutlineTest.cpp MAIN own
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_merge_metadata_test unit/MergeMetadataTest.cpp MAIN own
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_merge_forms_test unit/MergeFormsTest.cpp MAIN own
    LIBRARIES averunie_pdf Qt6::Core Qt6::Gui)
averunie_add_test(averunie_mapped_file_test unit/MappedFileTest.cpp
    LIBRARIES averunie_formats Qt6::Core)
averunie_add_test(averunie_orientation_box_test unit/OrientationBoxTest.cpp MAIN own
    LIBRARIES averunie_processing Qt6::Core Qt6::Gui)
averunie_add_test(averunie_search_service_test unit/SearchServiceTest.cpp MAIN own
    LIBRARIES averunie_core averunie_storage Qt6::Core Qt6::Gui)
averunie_add_test(averunie_settings_backup_test unit/SettingsBackupTest.cpp MAIN own
    LIBRARIES averunie_core averunie_storage Qt6::Core)
averunie_add_test(averunie_session_service_test unit/SessionServiceTest.cpp MAIN own
    LIBRARIES averunie_core averunie_storage Qt6::Core)
averunie_add_test(averunie_crash_handler_test unit/CrashHandlerTest.cpp
    LIBRARIES averunie_core Qt6::Core)
averunie_add_test(averunie_worker_process_limits_test unit/WorkerProcessLimitsTest.cpp MAIN own
    LIBRARIES averunie_worker_process Qt6::Core)
averunie_add_test(averunie_worker_batch_operation_test unit/WorkerBatchOperationTest.cpp MAIN own
    LIBRARIES averunie_worker_protocol averunie_worker_execution averunie_batch
              Qt6::Core Qt6::Gui)

if(AVERUNIE_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()
if(AVERUNIE_HAVE_ONNXRUNTIME)
    add_subdirectory(onnx)
endif()
add_subdirectory(regression)
add_subdirectory(integration)
add_subdirectory(evaluation)

if(AVERUNIE_BUILD_BENCHMARKS)
    add_subdirectory(performance)
endif()

if(Qt6Test_FOUND)
    add_subdirectory(gui)
endif()
