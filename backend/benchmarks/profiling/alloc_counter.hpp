#ifndef MERCURY_BENCHMARKS_PROFILING_ALLOC_COUNTER_HPP
#define MERCURY_BENCHMARKS_PROFILING_ALLOC_COUNTER_HPP

// Exact heap-allocation counting for Phase 2B profiling drivers only. This
// header's .cpp overrides the global operator new/delete for whatever
// executable links it - never linked into mercury_core, the real benchmark
// binary, or the test binaries, so nothing outside these throwaway drivers is
// affected. Single-threaded by design (the drivers are single-threaded); not
// safe to use concurrently.
//
// Coverage: plain new/delete, new[]/delete[], sized delete, nothrow new, and
// the C++17 over-aligned forms (operator new/delete(..., std::align_val_t)).
// Mercury's own types (Order, Execution, PriceLevel, the OrderId/Price/etc.
// value types) have no alignas beyond their natural alignment, so the
// aligned-new path is expected to see zero calls; the Phase 2B report states
// the actually-observed count rather than assuming this.
//
// Usage: wrap ONLY the exact operation being measured in an AllocScope -
// never fixture/bank construction, never refill code. See each driver's
// comments and docs/decisions/0008-profiling-findings.md.

#include <cstdint>

namespace mercury::profiling {

struct AllocStats {
  std::uint64_t count = 0;
  std::uint64_t bytes = 0;
};

// Process-wide totals, updated by the overridden operator new/delete in
// alloc_counter.cpp. Not reset automatically; AllocScope reads deltas.
extern AllocStats g_alloc_stats;

class AllocScope {
public:
  explicit AllocScope(AllocStats& accumulate_into) noexcept
      : target_(accumulate_into), before_(g_alloc_stats) {}

  ~AllocScope() {
    target_.count += g_alloc_stats.count - before_.count;
    target_.bytes += g_alloc_stats.bytes - before_.bytes;
  }

  AllocScope(const AllocScope&) = delete;
  AllocScope& operator=(const AllocScope&) = delete;

private:
  AllocStats& target_;
  AllocStats before_;
};

} // namespace mercury::profiling

#endif // MERCURY_BENCHMARKS_PROFILING_ALLOC_COUNTER_HPP
