add_library(averunie_document STATIC
    detection/FormatDetector.cpp
)

target_include_directories(averunie_document PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_document
    PUBLIC
        Qt6::Core
        averunie_build_options
)
