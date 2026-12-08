include(FetchContent)

# GoogleTest via FetchContent keeps the toolchain reproducible: the exact
# revision is pinned here rather than depending on whatever the host provides.
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.15.2
  GIT_SHALLOW TRUE)

# Do not install GoogleTest as part of `cmake --install`, and use the shared
# CRT on Windows so the test binary links cleanly.
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(googletest)

add_executable(
  mercury_core_tests
  version_test.cpp
  types_test.cpp
  order_test.cpp
  price_level_test.cpp
  order_book_test.cpp
  execution_test.cpp
  matching_engine_test.cpp
  cancel_replace_test.cpp
  invariant_test.cpp
  sequence_test.cpp
  generated_test.cpp
  order_location_index_test.cpp
  node_pool_test.cpp
  support/book_testing.cpp
  support/reference_engine.cpp)

# So the engine-level suites can `#include "support/book_testing.hpp"`.
target_include_directories(mercury_core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(
  mercury_core_tests PRIVATE mercury::core mercury::warnings
                             GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(mercury_core_tests)
