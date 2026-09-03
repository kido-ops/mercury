# ---------------------------------------------------------------------------
# mercury_core
#
# The deterministic exchange core. Phase 1A added the fundamental domain value
# types (identifiers, integer-tick Price, Quantity, Side, Order). Phase 1B adds
# the baseline single-instrument limit order book (PriceLevel, OrderBook):
# structure, price levels, FIFO ordering, insertion and read-only inspection -
# no matching yet. The library keeps a clean dependency direction: it depends
# on nothing outside the standard library.
# ---------------------------------------------------------------------------
add_library(mercury_core)
add_library(mercury::core ALIAS mercury_core)

target_sources(mercury_core PRIVATE src/version.cpp src/domain.cpp src/price_level.cpp
                                    src/order_book.cpp)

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
