add_library(averunie_storage STATIC
    database/Database.cpp
    filesystem/AppPaths.cpp
)

target_include_directories(averunie_storage PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(averunie_storage
    PUBLIC
        Qt6::Core
        averunie_sqlite
        averunie_build_options
)
