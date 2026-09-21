# Gateway tests. A separate executable from mercury_core_tests so the core test
# binary never links Asio. Registered into the same `ctest` run via
# gtest_discover_tests.
#
# Layers:
#   wire_test                  - byte-exact binary codec + framing; pure, no Asio.
#                                Expected byte arrays are written by hand, never
#                                produced by the encoder under test.
#   order_entry_service_test   - drives a real MatchingEngine through the
#                                adapter; no sockets
#   server_loopback_test       - real Asio over an ephemeral loopback port;
#                                deterministic, no sleeps

add_executable(
  mercury_gateway_tests
  wire_test.cpp
  order_entry_service_test.cpp
  server_loopback_test.cpp
  # Reused verbatim from the core suite for ExpectBookInvariants() /
  # PrintTo(Execution). Compiled in here so the differential test can assert
  # the same structural invariants the core suite uses.
  ${CMAKE_SOURCE_DIR}/backend/tests/support/book_testing.cpp)

target_include_directories(
  mercury_gateway_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                ${CMAKE_SOURCE_DIR}/backend/tests)

target_link_libraries(
  mercury_gateway_tests PRIVATE mercury::gateway mercury::order_entry
                                mercury::warnings GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(mercury_gateway_tests)
