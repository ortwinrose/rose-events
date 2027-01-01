include(FetchContent)
# Found installed, as vcpkg provides them; else built from source at the versions of the vcpkg baseline
set(BENCHMARK_ENABLE_TESTING OFF)
set(BENCHMARK_ENABLE_INSTALL OFF)
set(BENCHMARK_ENABLE_WERROR OFF)
FetchContent_Declare(benchmark
   URL https://github.com/google/benchmark/archive/refs/tags/v1.9.5.tar.gz
   URL_HASH SHA256=9631341c82bac4a288bef951f8b26b41f69021794184ece969f8473977eaa340
   FIND_PACKAGE_ARGS CONFIG)
FetchContent_MakeAvailable(benchmark)

add_executable(benchEvents benchEvents.cpp)
target_link_libraries(benchEvents PRIVATE benchmark::benchmark benchmark::benchmark_main rose-events::rose-events)
rose_events_warnings(benchEvents)
