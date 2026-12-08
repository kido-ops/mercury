# ---------------------------------------------------------------------------
# mercury_core
#
# The deterministic exchange core. Phase 1A added the fundamental domain value
# types (identifiers, integer-tick Price, Quantity, Side, Order). Phase 1B added
# the baseline single-instrument limit order book (PriceLevel, OrderBook).
# Phase 1C adds price-time-priority matching (Execution, MatchingEngine): the
# engine drives the book's matching primitives to cross incoming orders against
# resting liquidity and rest the remainder. The library keeps a clean
# dependency direction: it depends on nothing outside the standard library.
# ---------------------------------------------------------------------------
add_library(mercury_core)
add_library(mercury::core ALIAS mercury_core)

target_sources(
  mercury_core
  PRIVATE src/version.cpp
          src/domain.cpp
          src/price_level.cpp
          src/order_book.cpp
          src/matching_engine.cpp
          src/node_pool.cpp)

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

# Phase 3A: the TCP order-entry gateway (mercury_order_entry + mercury_gateway +
# mercury_server). Added after tests/ so its own test target can reuse the
# GoogleTest targets that backend/tests fetches. mercury_core gains no
# dependency; see docs/decisions/0010-tcp-order-entry-gateway.md.
if(MERCURY_BUILD_GATEWAY)
  add_subdirectory(gateway)
endif()

# Phase 4: agent-based market simulator (mercury_sim). Depends on mercury_core
# only; added after tests/ to reuse the fetched GoogleTest targets.
add_subdirectory(sim)

# Phase 5: WebAssembly bindings, built only by the Emscripten toolchain.
if(EMSCRIPTEN)
  add_subdirectory(wasm)
endif()
