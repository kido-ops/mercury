#ifndef MERCURY_BENCHMARKS_PROFILING_PROFILING_SUPPORT_HPP
#define MERCURY_BENCHMARKS_PROFILING_PROFILING_SUPPORT_HPP

// Minimal, dependency-free helpers shared by the Phase 2B profiling drivers.
// Deliberately NOT backend/benchmarks/support/fixtures.hpp: that header pulls
// in <benchmark/benchmark.h>, and these drivers must link only mercury::core
// (no Google Benchmark, no gtest) so a driver's process is nothing but
// Mercury's own code plus the small amount of driver-local loop/refill logic
// documented in each .cpp.

#include <cstdint>

#include "mercury/order.hpp"
#include "mercury/types.hpp"

namespace mercury::profiling {

inline constexpr std::uint32_t kInstrument = 1;

inline Order make_order(std::uint64_t id, Side side, std::int64_t price, std::int64_t quantity) {
  return Order{OrderId{id}, InstrumentId{kInstrument}, side, Price{price}, Quantity{quantity}};
}

} // namespace mercury::profiling

#endif // MERCURY_BENCHMARKS_PROFILING_PROFILING_SUPPORT_HPP
