add_library(averunie_core STATIC
    crash/CrashHandler.cpp
    logging/Logger.cpp
    services/SettingsService.cpp
    services/BookmarkService.cpp
    services/CollectionService.cpp
    services/SearchService.cpp
    services/SettingsBackup.cpp
    services/SessionService.cpp
)

target_include_directories(averunie_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_core
    PUBLIC
        Qt6::Core
        averunie_storage
        averunie_build_options
)

target_compile_definitions(averunie_core PRIVATE AVERUNIE_VERSION="${PROJECT_VERSION}")

if(WIN32)
    target_link_libraries(averunie_core PUBLIC dbghelp)
endif()
