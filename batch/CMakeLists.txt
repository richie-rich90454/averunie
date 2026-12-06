add_library(averunie_batch STATIC
    queue/BatchQueue.cpp
    scheduling/BatchScheduler.cpp
    recovery/BatchRecovery.cpp
    reporting/BatchReport.cpp
)

target_include_directories(averunie_batch PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_batch
    PUBLIC
        Qt6::Core
        averunie_build_options
)
