add_executable(averunie_cli main.cpp Commands.cpp CliOutput.cpp)

target_include_directories(averunie_cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_definitions(averunie_cli PRIVATE AVERUNIE_VERSION="${PROJECT_VERSION}")
target_link_libraries(averunie_cli
    PRIVATE
        averunie_formats
        averunie_processing
        averunie_pdf
        averunie_batch
        Qt6::Core
        Qt6::Gui
        averunie_build_options
)

set_target_properties(averunie_cli PROPERTIES OUTPUT_NAME "averunie-cli")

install(TARGETS averunie_cli RUNTIME DESTINATION .)
