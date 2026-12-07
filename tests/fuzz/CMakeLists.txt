# Optional fuzzing targets. Enable with -DAVERUNIE_BUILD_FUZZERS=ON.

option(AVERUNIE_BUILD_FUZZERS "Build the fuzzing targets" OFF)

if(AVERUNIE_BUILD_FUZZERS)
    set(AVERUNIE_FUZZ_CORPUS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/corpus")

    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        foreach(target zip xml detect text)
            add_executable(fuzz_${target} FuzzEntry.cpp)
            target_compile_definitions(fuzz_${target} PRIVATE
                AVERUNIE_FUZZ_ENTRY=averunie::fuzz::${target})
            target_compile_options(fuzz_${target} PRIVATE -fsanitize=fuzzer,address -g -O1)
            target_link_options(fuzz_${target} PRIVATE -fsanitize=fuzzer,address)
            target_link_libraries(fuzz_${target} PRIVATE
                averunie_formats Qt6::Core Qt6::Gui)
        endforeach()
    elseif(MSVC)
        # MSVC has no libFuzzer, so a deterministic driver walks the corpus.
        add_executable(averunie_fuzz_driver FuzzDriver.cpp)
        target_compile_definitions(averunie_fuzz_driver PRIVATE
            AVERUNIE_FUZZ_CORPUS_DIR="${AVERUNIE_FUZZ_CORPUS_DIR}")
        target_link_libraries(averunie_fuzz_driver PRIVATE
            averunie_formats Qt6::Core Qt6::Gui)
        add_test(NAME averunie_fuzz_corpus
            COMMAND averunie_fuzz_driver "${AVERUNIE_FUZZ_CORPUS_DIR}")
    else()
        message(STATUS
            "AVERUNIE_BUILD_FUZZERS: libFuzzer is unavailable for ${CMAKE_CXX_COMPILER_ID}; skipping")
    endif()
endif()
