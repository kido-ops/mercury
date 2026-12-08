# ---------------------------------------------------------------------------
# Phase 4: deterministic agent-based market simulator.
#
#   mercury_sim      the simulator library. Depends on mercury::core ONLY - the
#                    matching engine stays unaware of agents, accounts and time.
#   mercury_sim_run  command-line driver: runs N steps, prints the tape hash and
#                    throughput (the only place a wall clock is read).
#
# -ffp-contract=off forbids the compiler from fusing a*b+c into an FMA. FMA
# rounds once instead of twice, so fused and unfused builds (e.g. arm64 vs
# wasm32) would drift apart bit by bit. With it off, every floating-point
# operation the simulator performs is a correctly-rounded IEEE basic op and the
# tape is bit-identical across platforms. See docs/decisions/0012.
# ---------------------------------------------------------------------------
add_library(mercury_sim)
add_library(mercury::sim ALIAS mercury_sim)

target_sources(mercury_sim PRIVATE src/simulator.cpp src/stylized.cpp)
target_include_directories(
  mercury_sim PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mercury_sim PUBLIC cxx_std_20)
target_link_libraries(mercury_sim PUBLIC mercury::core)
target_link_libraries(mercury_sim PRIVATE mercury::warnings)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(mercury_sim PRIVATE -ffp-contract=off)
endif()

if(NOT EMSCRIPTEN)
  add_executable(mercury_sim_run app/main.cpp)
  target_link_libraries(mercury_sim_run PRIVATE mercury::sim mercury::warnings)

  # Research driver: crash-depth experiment (docs/research, web/research).
  add_executable(mercury_crash_experiment app/crash_experiment.cpp)
  target_link_libraries(mercury_crash_experiment PRIVATE mercury::sim mercury::warnings)

  add_executable(mercury_stylized_facts app/stylized_facts.cpp)
  target_link_libraries(mercury_stylized_facts PRIVATE mercury::sim mercury::warnings)
endif()

if(MERCURY_BUILD_TESTS AND NOT EMSCRIPTEN)
  add_executable(mercury_sim_tests tests/simulator_test.cpp
                                   ${PROJECT_SOURCE_DIR}/backend/tests/support/book_testing.cpp)
  target_include_directories(mercury_sim_tests PRIVATE ${PROJECT_SOURCE_DIR}/backend/tests)
  target_link_libraries(mercury_sim_tests PRIVATE mercury::sim mercury::warnings GTest::gtest_main)
  include(GoogleTest)
  gtest_discover_tests(mercury_sim_tests)
endif()
