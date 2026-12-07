averunie_add_test(averunie_malformed_documents_test MalformedDocumentsTest.cpp
    LIBRARIES averunie_formats Qt6::Core Qt6::Gui)

target_compile_definitions(averunie_malformed_documents_test PRIVATE
    AVERUNIE_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../fuzz/corpus")

averunie_add_test(averunie_corpus_documents_test CorpusDocumentsTest.cpp MAIN own
    LIBRARIES averunie_formats averunie_processing Qt6::Core Qt6::Gui)

target_compile_definitions(averunie_corpus_documents_test PRIVATE
    AVERUNIE_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../corpus")
