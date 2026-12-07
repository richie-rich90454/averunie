averunie_add_test(averunie_pdf_engine_test PdfEngineTest.cpp MAIN own
    LIBRARIES averunie_pdf averunie_processing Qt6::Core Qt6::Gui)

set_tests_properties(averunie_pdf_engine_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
