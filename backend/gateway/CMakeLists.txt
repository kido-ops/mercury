# ---------------------------------------------------------------------------
# TCP order-entry gateway.
#
#   mercury_order_entry  application layer - Command / Response value types, the
#                        Phase 3B compact binary codec (wire.*: framing, decode,
#                        encode) and the OrderEntryService adapter onto
#                        MatchingEngine. Depends on mercury::core ONLY. It has
#                        no Asio / socket dependency and cannot acquire one:
#                        that boundary is enforced here by what is linked.
#
#   mercury_gateway      transport layer - the Asio acceptor (TcpServer) and the
#                        per-connection Session state machine. Depends on
#                        mercury::order_entry and mercury::asio.
#
#   mercury_server       the server executable.
#
# See docs/decisions/0010-tcp-order-entry-gateway.md (Phase 3A architecture) and
# docs/decisions/0011-binary-order-entry-protocol.md (Phase 3B wire format).
# ---------------------------------------------------------------------------
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/asio.cmake)

# --- application layer: no Asio ------------------------------------------------
add_library(mercury_order_entry)
add_library(mercury::order_entry ALIAS mercury_order_entry)

target_sources(
  mercury_order_entry
  PRIVATE src/wire.cpp
          src/order_entry_service.cpp)

target_include_directories(
  mercury_order_entry PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_compile_features(mercury_order_entry PUBLIC cxx_std_20)
target_link_libraries(mercury_order_entry PUBLIC mercury::core)
target_link_libraries(mercury_order_entry PRIVATE mercury::warnings)

# --- transport layer: Asio --------------------------------------------------
add_library(mercury_gateway)
add_library(mercury::gateway ALIAS mercury_gateway)

target_sources(mercury_gateway PRIVATE src/session.cpp src/tcp_server.cpp)

target_include_directories(
  mercury_gateway PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_compile_features(mercury_gateway PUBLIC cxx_std_20)
target_link_libraries(mercury_gateway PUBLIC mercury::order_entry mercury::asio)
target_link_libraries(mercury_gateway PRIVATE mercury::warnings)

# --- server executable ------------------------------------------------------
add_executable(mercury_server app/main.cpp)
target_link_libraries(mercury_server PRIVATE mercury::gateway mercury::warnings)

if(MERCURY_BUILD_TESTS)
  add_subdirectory(tests)
endif()
