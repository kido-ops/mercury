include(FetchContent)

# Google Benchmark, pinned for reproducibility.
FetchContent_Declare(
  benchmark
  GIT_REPOSITORY https://github.com/google/benchmark.git
  GIT_TAG v1.9.0
  GIT_SHALLOW TRUE)

set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(benchmark)

add_executable(
  mercury_core_benchmarks
  version_benchmark.cpp
  insertion_benchmark.cpp
  matching_benchmark.cpp
  cancel_benchmark.cpp
  replace_benchmark.cpp
  mixed_workload_benchmark.cpp
  profiling_decomposition_benchmark.cpp)

# So benchmark sources can `#include "support/fixtures.hpp"`.
target_include_directories(mercury_core_benchmarks PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(
  mercury_core_benchmarks PRIVATE mercury::core mercury::warnings
                                  benchmark::benchmark_main)

# Phase 2B gprof amplification drivers: plain executables (no Google
# Benchmark, no gtest), off by default, built only when explicitly requested.
# See backend/benchmarks/profiling/ and docs/decisions/0008-profiling-findings.md.
if(MERCURY_BUILD_PROFILING_DRIVERS)
  add_subdirectory(profiling)
endif()
