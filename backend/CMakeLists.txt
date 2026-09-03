# ---------------------------------------------------------------------------
# mercury_core
#
# Phase 0: this library exists only to prove that the build, link, test,
# sanitizer, formatting and CI machinery works end to end. It deliberately
# contains no trading-domain logic.
# ---------------------------------------------------------------------------
add_library(mercury_core)
add_library(mercury::core ALIAS mercury_core)

target_sources(mercury_core PRIVATE src/version.cpp)

target_include_directories(
  mercury_core PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_compile_features(mercury_core PUBLIC cxx_std_20)

# Warnings are a private build concern of Mercury's own translation units.
target_link_libraries(mercury_core PRIVATE mercury::warnings)

if(MERCURY_BUILD_TESTS)
  add_subdirectory(tests)
endif()

if(MERCURY_BUILD_BENCHMARKS)
  add_subdirectory(benchmarks)
endif()
