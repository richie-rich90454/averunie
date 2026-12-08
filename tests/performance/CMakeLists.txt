# Performance benchmarks.
#
# These are console executables, not part of the unit-test suite. They are
# wired into the test tree so that the windows-release preset can build them:
#
#     add_subdirectory(performance)
#
# and run through tools/performance/run-benchmarks.ps1.

add_executable(averunie_startup_benchmark StartupBenchmark.cpp)
target_link_libraries(averunie_startup_benchmark
    PRIVATE
        averunie_storage
        averunie_core
        averunie_document
        averunie_formats
        averunie_pdf
        Qt6::Core
        Qt6::Gui
)

add_executable(averunie_memory_benchmark MemoryBenchmark.cpp)
target_link_libraries(averunie_memory_benchmark
    PRIVATE
        averunie_pdf
        averunie_core
        Qt6::Core
        Qt6::Gui
)
if(WIN32)
    # GetProcessMemoryInfo lives in psapi on the MSVC toolchain.
    target_link_libraries(averunie_memory_benchmark PRIVATE psapi)
endif()

add_executable(averunie_large_document_benchmark LargeDocumentBenchmark.cpp)
target_link_libraries(averunie_large_document_benchmark
    PRIVATE averunie_pdf averunie_core Qt6::Core Qt6::Gui)
if(WIN32)
    target_link_libraries(averunie_large_document_benchmark PRIVATE psapi)
endif()

find_package(benchmark CONFIG QUIET)
if(benchmark_FOUND)
    add_executable(averunie_google_benchmarks GoogleBenchmarkMain.cpp)
    target_link_libraries(averunie_google_benchmarks
        PRIVATE averunie_pdf averunie_document Qt6::Core Qt6::Gui benchmark::benchmark)
endif()
