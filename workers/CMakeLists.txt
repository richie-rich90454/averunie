add_library(averunie_worker_protocol STATIC
    protocol/MessageProtocol.cpp
)
target_include_directories(averunie_worker_protocol PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_worker_protocol
    PUBLIC
        Qt6::Core
        averunie_core
        averunie_build_options
)

add_library(averunie_worker_execution STATIC
    execution/WorkerServer.cpp
)
target_link_libraries(averunie_worker_execution
    PUBLIC
        averunie_worker_protocol
        averunie_processing
        averunie_formats
        averunie_pdf
        averunie_batch
        Qt6::Core
        Qt6::Gui
        averunie_build_options
)
target_compile_definitions(averunie_worker_execution PUBLIC AVERUNIE_WORKER_DOCUMENT_OPERATIONS)

add_library(averunie_worker_process STATIC
    process/WorkerProcess.cpp
)
target_link_libraries(averunie_worker_process
    PUBLIC
        averunie_worker_protocol
        Qt6::Core
        averunie_build_options
)

qt_add_executable(AverunieWorker
    main.cpp
)
target_link_libraries(AverunieWorker
    PRIVATE
        averunie_worker_execution
        averunie_worker_process
        averunie_worker_protocol
        Qt6::Core
        averunie_build_options
)
target_compile_definitions(AverunieWorker PRIVATE AVERUNIE_VERSION="${PROJECT_VERSION}")

install(TARGETS AverunieWorker RUNTIME DESTINATION .)
