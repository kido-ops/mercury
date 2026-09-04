// Phase 2B gprof amplification driver for Category A's BM_Process_Rest_NewLevel
// at a large existing-level count. See docs/decisions/0008-profiling-findings.md.
//
// This is the target the review specifically flagged as hardest to amplify
// cleanly: "creating a new price level" and "fixture setup" are not merely
// similar, they are THE SAME OPERATION (both are process() calls that create
// a brand-new price level). A naive "rebuild N levels, then time one more"
// loop repeated many times would have an N:1 contamination ratio (rebuilding
// N levels of setup work for every 1 level of signal) - exactly the trap
// being guarded against.
//
// The fix: never rebuild. Build a one-time base of kBaseLevels distinct
// levels, then keep adding ONE MORE brand-new distinct level per iteration,
// forever, without ever removing anything. Every iteration of the
// amplification loop, without exception, performs the exact target
// operation - there is no separate "setup" step inside the loop at all. The
// only non-target work in the whole process is the single one-time base
// construction before the loop starts, which is a fixed, small, one-time
// cost relative to `iterations` further insertions (documented, not hidden).
//
// The one honest caveat: existing_levels drifts upward over the run, from
// kBaseLevels to kBaseLevels + iterations - 1, rather than staying pinned at
// exactly kBaseLevels. This driver reports that range explicitly.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>

#include "alloc_counter.hpp"
#include "mercury/matching_engine.hpp"
#include "profiling_support.hpp"

namespace {
using namespace mercury::profiling;

constexpr int kBaseLevels = 10000;

int run(int argc, char** argv) {
  const long iterations = argc >= 2 ? std::strtol(argv[1], nullptr, 10) : 500000L;

  mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
  std::uint64_t next_id = 1;
  std::int64_t next_price = 1;
  for (int i = 0; i < kBaseLevels; ++i) {
    engine.process(make_order(next_id, mercury::Side::Buy, next_price, 10));
    ++next_id;
    next_price += 2;
  }

  mercury::profiling::AllocStats target_alloc;
  std::chrono::steady_clock::duration target_time{};
  long target_ops = 0;

  for (long i = 0; i < iterations; ++i) {
    mercury::profiling::AllocScope scope(target_alloc);
    const auto start = std::chrono::steady_clock::now();
    engine.process(make_order(next_id, mercury::Side::Buy, next_price, 10));
    const auto end = std::chrono::steady_clock::now();
    target_time += end - start;
    ++target_ops;
    ++next_id;
    next_price += 2;
  }

  const double avg_ns = target_ops > 0
                            ? std::chrono::duration<double, std::nano>(target_time).count() /
                                  static_cast<double>(target_ops)
                            : 0.0;
  std::printf(
      "profile_rest_newlevel base_levels=%d target_ops=%ld existing_levels_range=[%d,%ld]\n",
      kBaseLevels, target_ops, kBaseLevels, static_cast<long>(kBaseLevels) + target_ops - 1);
  std::printf(
      "  self-timed avg (this build; -pg-inflated if MERCURY_ENABLE_PROFILING): %.1f ns/op\n",
      avg_ns);
  std::printf(
      "  allocations: total_count=%llu total_bytes=%llu avg_count/op=%.4f avg_bytes/op=%.2f\n",
      static_cast<unsigned long long>(target_alloc.count),
      static_cast<unsigned long long>(target_alloc.bytes),
      target_ops > 0 ? static_cast<double>(target_alloc.count) / static_cast<double>(target_ops)
                     : 0.0,
      target_ops > 0 ? static_cast<double>(target_alloc.bytes) / static_cast<double>(target_ops)
                     : 0.0);
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  try {
    return run(argc, argv);
  } catch (const std::exception& ex) {
    std::fprintf(stderr, "profile_rest_newlevel: unhandled exception: %s\n", ex.what());
    return 1;
  }
}
