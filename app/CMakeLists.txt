qt_add_executable(averunie
    main/main.cpp
    bootstrap/Application.cpp
)

target_include_directories(averunie PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_definitions(averunie PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:AVERUNIE_VERSION="${PROJECT_VERSION}">
)
target_link_libraries(averunie
    PRIVATE
        averunie_ui
        Qt6::Widgets
)

set_target_properties(averunie PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE TRUE
    OUTPUT_NAME "Averunie"
)

install(TARGETS averunie
    BUNDLE DESTINATION .
    RUNTIME DESTINATION .
)
