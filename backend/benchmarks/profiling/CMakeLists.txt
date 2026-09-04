# Phase 2B gprof amplification drivers. Deliberately independent of Google
# Benchmark and gtest: each is a plain executable linking only mercury::core,
# so a driver's own process is nothing but the target operation (plus the
# small amount of fixture/refill code documented in each file and in
# docs/decisions/0008-profiling-findings.md). Not part of the default build,
# not part of CI, never committed-to numbers on their own - they exist to
# generate gmon.out files for gprof and to report exact allocation counts.
#
# These are built in two configurations (see the ADR):
#   - the NORMAL build (this option only) - RelWithDebInfo, no -pg - used for
#     each driver's own self-timed cross-check numbers.
#   - a separate build tree with -DMERCURY_ENABLE_PROFILING=ON as well - adds
#     -pg globally (including to mercury_core) - used only to produce
#     gmon.out for gprof. Timing numbers from THAT build are never quoted;
#     only call counts / gprof's flat profile are.

add_library(mercury_profiling_alloc_counter STATIC alloc_counter.cpp)
target_include_directories(mercury_profiling_alloc_counter
                           PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mercury_profiling_alloc_counter PRIVATE mercury::warnings)

function(mercury_add_profiling_driver name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE mercury::core mercury::warnings
                                        mercury_profiling_alloc_counter)
endfunction()

mercury_add_profiling_driver(profile_cancel)
mercury_add_profiling_driver(profile_replace)
mercury_add_profiling_driver(profile_sweep)
mercury_add_profiling_driver(profile_rest_newlevel)
