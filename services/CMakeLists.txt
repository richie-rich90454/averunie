add_library(averunie_services STATIC
    DocumentService.cpp
    ProcessingWorkerService.cpp
)

target_include_directories(averunie_services PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_services
    PUBLIC
        averunie_core
        averunie_formats
        averunie_worker_process
        averunie_worker_protocol
        Qt6::Core
        averunie_build_options
)
