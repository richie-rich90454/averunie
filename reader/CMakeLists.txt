add_library(averunie_reader STATIC
    speech/SpeechService.cpp
    speech/SpeechController.cpp
    search/ReaderSearch.cpp
)

target_include_directories(averunie_reader PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_reader
    PUBLIC
        averunie_core
        Qt6::Core
        averunie_build_options
)

if(WIN32)
    target_link_libraries(averunie_reader PRIVATE sapi ole32 oleaut32 uuid)
endif()
