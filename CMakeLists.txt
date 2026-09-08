cmake_minimum_required(VERSION 3.24)

project(
  Mercury
  VERSION 0.0.0
  DESCRIPTION "Educational, performance-oriented electronic trading system"
  LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Language standard
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Tooling integration
# ---------------------------------------------------------------------------
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Give single-config generators a reasonable default without overriding a
# choice the user (or a preset) already made.
get_property(mercury_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT mercury_is_multi_config AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE
      RelWithDebInfo
      CACHE STRING "Build type" FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release
                                              RelWithDebInfo MinSizeRel)
endif()

# Detect whether Mercury is the top-level project (vs. added via add_subdirectory).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(MERCURY_IS_TOP_LEVEL ON)
else()
  set(MERCURY_IS_TOP_LEVEL OFF)
endif()

# ---------------------------------------------------------------------------
# Build options
# ---------------------------------------------------------------------------
option(MERCURY_BUILD_TESTS "Build Mercury unit tests" ON)
option(MERCURY_BUILD_BENCHMARKS "Build Mercury benchmarks" ON)
option(MERCURY_BUILD_GATEWAY "Build the Phase 3A TCP order-entry gateway and server" ON)
option(MERCURY_ENABLE_ASAN "Build with AddressSanitizer" OFF)
option(MERCURY_ENABLE_UBSAN "Build with UndefinedBehaviorSanitizer" OFF)
option(MERCURY_ENABLE_PROFILING "Build with gprof (-pg) instrumentation, including mercury_core" OFF)
option(MERCURY_BUILD_PROFILING_DRIVERS "Build Phase 2B gprof amplification drivers (backend/benchmarks/profiling)" OFF)

# ---------------------------------------------------------------------------
# Shared, opt-in compile/link option carriers
#
# These INTERFACE targets are attached explicitly to Mercury's own targets.
# Nothing here is injected globally, so third-party code pulled in via
# FetchContent is never built with Mercury's warning or sanitizer flags.
# ---------------------------------------------------------------------------
add_library(mercury_warnings INTERFACE)
add_library(mercury::warnings ALIAS mercury_warnings)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(
    mercury_warnings
    INTERFACE -Wall
              -Wextra
              -Wpedantic
              -Wconversion
              -Wsign-conversion
              -Wshadow)
elseif(MSVC)
  target_compile_options(mercury_warnings INTERFACE /W4)
endif()

# Sanitizers: only meaningful on GCC/Clang. The flags must reach both the
# compile and link steps, so they are added globally *only* when explicitly
# requested. Default builds (and therefore benchmark builds) are untouched.
if(MERCURY_ENABLE_ASAN OR MERCURY_ENABLE_UBSAN)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "MERCURY_ENABLE_ASAN/UBSAN require GCC or Clang.")
  endif()

  set(mercury_sanitizer_flags -fno-omit-frame-pointer)
  if(MERCURY_ENABLE_ASAN)
    list(APPEND mercury_sanitizer_flags -fsanitize=address)
  endif()
  if(MERCURY_ENABLE_UBSAN)
    list(APPEND mercury_sanitizer_flags -fsanitize=undefined
         -fno-sanitize-recover=all)
  endif()

  add_compile_options(${mercury_sanitizer_flags})
  add_link_options(${mercury_sanitizer_flags})
  message(STATUS "Mercury sanitizer flags: ${mercury_sanitizer_flags}")
endif()

# Phase 2B profiling build: -pg (gprof instrumentation) applied globally, the
# same way sanitizer flags are, so it reaches mercury_core's own object files
# (a separately compiled static library, not just the profiling driver
# executables that link it) as well as anything else in the build. Off by
# default; never applied to the normal build, CI, or Phase 2A benchmark
# numbers. GCC only - Clang's gprof-format output support is inconsistent, and
# this project's benchmarked/profiled build has always used g++. See
# docs/decisions/0008-profiling-findings.md.
if(MERCURY_ENABLE_PROFILING)
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(FATAL_ERROR "MERCURY_ENABLE_PROFILING requires GCC (gprof).")
  endif()
  add_compile_options(-pg)
  add_link_options(-pg)
  message(STATUS "Mercury profiling: -pg enabled (gprof)")
endif()

# ---------------------------------------------------------------------------
# Testing
# ---------------------------------------------------------------------------
if(MERCURY_BUILD_TESTS)
  enable_testing()
endif()

# ---------------------------------------------------------------------------
# Subdirectories
# ---------------------------------------------------------------------------
add_subdirectory(backend)
