// Phase 2B gprof amplification driver for Category C (sweep), priority
// targets BM_Process_Sweep at levels_touched = 64 and 256. See
// docs/decisions/0008-profiling-findings.md.
//
// A sweep fully drains every level it touches - the levels are gone
// afterward, so unlike cancel this operation is not naturally reusable and
// refill genuinely costs a comparable order of magnitude to the sweep itself
// (re-seeding L brand-new price levels is L calls to the same process()/
// add_order()/try_emplace() path Rest_NewLevel measures - not "cheap" the way
// cancel's single-level append refill is). This is exactly the case the
// review called out as especially prone to setup contamination, so this
// driver does NOT claim a clean overall CPU-share number for the sweep as a
// whole.
//
// Instead, the design leans on function disjointness. Refill seeds SELL
// orders on a side with no resting BUY liquidity, so every refill call's
// process() sees an empty book_.best_bid() and returns immediately -
// it calls MatchingEngine::process, match_and_rest, OrderBook::best_bid,
// OrderBook::add_order, insert_into_side, std::map::try_emplace, and
// PriceLevel::append, and NEVER calls crosses(), OrderBook::best_ask,
// OrderBook::ask_level, OrderBook::consume_front/consume_front_impl, or
// PriceLevel::remove_front. The sweep call is the only thing in this whole
// driver that ever calls that second set of functions (it is a crossing BUY
// against the ask side). So: gprof's overall CPU share is a genuine MIX of
// sweep and refill and is NOT reported as "the cost of a sweep" - but the
// call counts and self-time gprof attributes specifically to
// best_ask/ask_level/crosses/consume_front_impl/PriceLevel::remove_front are
// provably sweep-only, and those are what the Phase 2B report relies on.
//
// Loop shape: seed L levels once, then repeat: (1) one sweep call that clears
// all L levels exactly (wrapped for allocation/self-time), (2) re-seed L
// fresh levels at the SAME L prices (now empty), so level count returns to
// exactly L every round with no drift. The sweep taker's own OrderId is a
// fixed constant reused every round: because the sweep is sized to clear
// exactly, the taker's id never rests and is never added to active_ids_, so
// re-using it is safe (OrderBook::add_order's duplicate-id check never sees
// it) and avoids unbounded id growth.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <utility>

#include "alloc_counter.hpp"
#include "mercury/matching_engine.hpp"
#include "profiling_support.hpp"

namespace {
using namespace mercury::profiling;

constexpr std::int64_t kBasePrice = 100;
constexpr std::int64_t kQtyPerLevel = 10;
constexpr std::uint64_t kSweepTakerId = 8'000'000'000ULL;

void seed_levels(mercury::MatchingEngine& engine, int levels, std::uint64_t& next_id) {
  for (int lvl = 0; lvl < levels; ++lvl) {
    engine.process(make_order(next_id, mercury::Side::Sell,
                              kBasePrice + static_cast<std::int64_t>(lvl), kQtyPerLevel));
    ++next_id;
  }
}

int run(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: profile_sweep <levels> [iterations]\n");
    return 2;
  }
  const int levels = static_cast<int>(std::strtol(argv[1], nullptr, 10));
  const long iterations = argc >= 3 ? std::strtol(argv[2], nullptr, 10) : 20000L;
  if (levels <= 0) {
    std::fprintf(stderr, "levels must be positive\n");
    return 2;
  }

  mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
  std::uint64_t next_id = 1;
  seed_levels(engine, levels, next_id); // one-time base construction, not measured

  const std::int64_t sweep_limit = kBasePrice + levels - 1;
  const std::int64_t sweep_qty = kQtyPerLevel * levels;

  mercury::profiling::AllocStats target_alloc;
  std::chrono::steady_clock::duration target_time{};
  long target_ops = 0;

  for (long i = 0; i < iterations; ++i) {
    std::size_t fills = 0;
    {
      mercury::profiling::AllocScope scope(target_alloc);
      const auto start = std::chrono::steady_clock::now();
      auto executions =
          engine.process(make_order(kSweepTakerId, mercury::Side::Buy, sweep_limit, sweep_qty));
      const auto end = std::chrono::steady_clock::now();
      target_time += end - start;
      ++target_ops;
      fills = executions.size();
    }
    if (std::cmp_not_equal(fills, levels)) {
      std::fprintf(stderr, "invariant violated: sweep filled %zu levels, expected %d\n", fills,
                   levels);
      return 1;
    }
    // Refill: disjoint code path (see file header). Deliberately outside
    // target_alloc / target_time.
    seed_levels(engine, levels, next_id);
  }

  const double avg_ns = target_ops > 0
                            ? std::chrono::duration<double, std::nano>(target_time).count() /
                                  static_cast<double>(target_ops)
                            : 0.0;
  std::printf("profile_sweep levels=%d target_ops=%ld\n", levels, target_ops);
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
    std::fprintf(stderr, "profile_sweep: unhandled exception: %s\n", ex.what());
    return 1;
  }
}
