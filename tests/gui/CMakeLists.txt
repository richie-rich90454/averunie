if(Qt6Test_FOUND)
    qt_add_executable(averunie_gui_main_window_test MainWindowTest.cpp)
    target_link_libraries(averunie_gui_main_window_test PRIVATE
        averunie_ui averunie_services averunie_formats averunie_storage averunie_core
        Qt6::Widgets Qt6::Test)
    add_test(NAME averunie_gui_main_window_test COMMAND averunie_gui_main_window_test)

    qt_add_executable(averunie_gui_theme_manager_test ThemeManagerTest.cpp)
    target_link_libraries(averunie_gui_theme_manager_test PRIVATE
        averunie_ui Qt6::Widgets Qt6::Test)
    add_test(NAME averunie_gui_theme_manager_test COMMAND averunie_gui_theme_manager_test)

    qt_add_executable(averunie_gui_accessibility_smoke_test AccessibilitySmokeTest.cpp)
    target_link_libraries(averunie_gui_accessibility_smoke_test PRIVATE
        averunie_ui averunie_services averunie_formats averunie_storage averunie_core
        Qt6::Widgets Qt6::Test)
    add_test(NAME averunie_gui_accessibility_smoke_test COMMAND averunie_gui_accessibility_smoke_test)
endif()

set_target_properties(averunie_gui_main_window_test averunie_gui_theme_manager_test averunie_gui_accessibility_smoke_test
    PROPERTIES WIN32_EXECUTABLE FALSE)

# CTest starts the executables without the Qt runtime on PATH, so point each
# test at the directory holding the Qt DLLs it was linked against.
foreach(_averunie_gui_test IN ITEMS
        averunie_gui_main_window_test averunie_gui_theme_manager_test averunie_gui_accessibility_smoke_test)
    set_tests_properties(${_averunie_gui_test} PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()

qt_add_executable(averunie_gui_high_contrast_theme_test HighContrastThemeTest.cpp)
target_link_libraries(averunie_gui_high_contrast_theme_test PRIVATE
    averunie_ui Qt6::Widgets Qt6::Test)
add_test(NAME averunie_gui_high_contrast_theme_test COMMAND averunie_gui_high_contrast_theme_test)
set_target_properties(averunie_gui_high_contrast_theme_test PROPERTIES WIN32_EXECUTABLE FALSE)
set_tests_properties(averunie_gui_high_contrast_theme_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(averunie_gui_spread_view_test SpreadViewTest.cpp)
target_link_libraries(averunie_gui_spread_view_test PRIVATE
    averunie_ui averunie_services averunie_formats averunie_storage averunie_core
    Qt6::Widgets Qt6::Test)
add_test(NAME averunie_gui_spread_view_test COMMAND averunie_gui_spread_view_test)
set_target_properties(averunie_gui_spread_view_test PROPERTIES WIN32_EXECUTABLE FALSE)
set_tests_properties(averunie_gui_spread_view_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(averunie_gui_security_tools_test SecurityToolsTest.cpp)
target_link_libraries(averunie_gui_security_tools_test PRIVATE
    averunie_ui averunie_services averunie_formats averunie_storage averunie_core
    Qt6::Widgets Qt6::Test)
add_test(NAME averunie_gui_security_tools_test COMMAND averunie_gui_security_tools_test)
set_target_properties(averunie_gui_security_tools_test PROPERTIES WIN32_EXECUTABLE FALSE)
set_tests_properties(averunie_gui_security_tools_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(averunie_gui_pdf_workspace_test PdfWorkspaceTest.cpp)
target_link_libraries(averunie_gui_pdf_workspace_test PRIVATE
    averunie_ui averunie_services averunie_formats averunie_storage averunie_core
    Qt6::Widgets Qt6::Test)
target_compile_definitions(averunie_gui_pdf_workspace_test PRIVATE
    AVERUNIE_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../corpus")
add_test(NAME averunie_gui_pdf_workspace_test COMMAND averunie_gui_pdf_workspace_test)
set_target_properties(averunie_gui_pdf_workspace_test PROPERTIES WIN32_EXECUTABLE FALSE)
set_tests_properties(averunie_gui_pdf_workspace_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(averunie_gui_rotation_test RotationTest.cpp)
target_link_libraries(averunie_gui_rotation_test PRIVATE
    averunie_ui averunie_services averunie_formats averunie_storage averunie_core
    Qt6::Widgets Qt6::Test)
target_compile_definitions(averunie_gui_rotation_test PRIVATE
    AVERUNIE_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../corpus")
add_test(NAME averunie_gui_rotation_test COMMAND averunie_gui_rotation_test)
set_target_properties(averunie_gui_rotation_test PROPERTIES WIN32_EXECUTABLE FALSE)
set_tests_properties(averunie_gui_rotation_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(averunie_gui_signatures_panel_test SignaturesPanelTest.cpp)
target_link_libraries(averunie_gui_signatures_panel_test PRIVATE
    averunie_ui averunie_services averunie_formats averunie_storage averunie_core
    Qt6::Widgets Qt6::Test)
add_test(NAME averunie_gui_signatures_panel_test COMMAND averunie_gui_signatures_panel_test)
set_target_properties(averunie_gui_signatures_panel_test PROPERTIES WIN32_EXECUTABLE FALSE)
set_tests_properties(averunie_gui_signatures_panel_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(averunie_gui_thumbnail_cache_test ThumbnailCacheTest.cpp)
target_link_libraries(averunie_gui_thumbnail_cache_test PRIVATE
    averunie_ui averunie_services averunie_formats averunie_storage averunie_core
    Qt6::Widgets Qt6::Test)
add_test(NAME averunie_gui_thumbnail_cache_test COMMAND averunie_gui_thumbnail_cache_test)
set_target_properties(averunie_gui_thumbnail_cache_test PROPERTIES WIN32_EXECUTABLE FALSE)
set_tests_properties(averunie_gui_thumbnail_cache_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
