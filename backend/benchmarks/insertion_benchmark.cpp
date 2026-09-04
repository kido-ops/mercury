#include "mercury/matching_engine.hpp"

#include <cstdint>

#include "mercury/types.hpp"
#include "support/fixtures.hpp"

#include <benchmark/benchmark.h>

// Category A: resting / non-crossing insertion. See
// docs/decisions/0007-baseline-benchmarks.md for the rebuild/iteration-count
// methodology these benchmarks follow.

namespace {

using namespace mercury::bench;

// Resting a non-crossing order into a genuinely empty book. Rebuild: a fresh
// MatchingEngine per iteration - O(1), so no Iterations() cap is needed.
void BM_Process_Rest_Empty(benchmark::State& state) {
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    time_manual(state, [&] {
      benchmark::DoNotOptimize(engine.process(make_order(1, mercury::Side::Buy, 100, 10)));
    });
  }
}
BENCHMARK(BM_Process_Rest_Empty)->UseManualTime();

// Appending to an EXISTING price level. PriceLevel::append is an O(1) deque
// push_back regardless of how many orders already sit at that price, so this
// benchmark is deliberately NOT rebuilt every iteration: the level is seeded
// once to a starting depth and left to grow for the rest of the run. A flat
// result across "starting depth" is the finding itself, not an artifact of a
// held-fixed size.
void BM_Process_Rest_SamePrice(benchmark::State& state) {
  const int starting_depth = static_cast<int>(state.range(0));
  mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
  seed_flat_level(engine, mercury::Side::Buy, 100, starting_depth, 10, 1);

  std::uint64_t next_id = static_cast<std::uint64_t>(starting_depth) + 1;
  for (auto _ : state) {
    benchmark::DoNotOptimize(engine.process(make_order(next_id, mercury::Side::Buy, 100, 10)));
    ++next_id;
  }
  state.counters["starting_depth"] = static_cast<double>(starting_depth);
}
BENCHMARK(BM_Process_Rest_SamePrice)->Arg(1)->Arg(10)->Arg(100)->Arg(1000)->Arg(10000);

// Creating a brand-new price level (one level-map node) while `existing_levels`
// other distinct levels already exist on that side. Also the general
// "cost vs. book size" family: ->Complexity() lets Google Benchmark fit the
// observed shape rather than assuming one.
void BM_Process_Rest_NewLevel(benchmark::State& state) {
  const int existing_levels = static_cast<int>(state.range(0));
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    seed_distinct_levels(engine, mercury::Side::Buy, existing_levels, 10, /*first_price=*/1,
                         /*step=*/2, /*first_id=*/1);
    // Every seeded price is odd (first_price=1, step=2); this one is even and
    // above the highest seeded price, so it is guaranteed to be a new level.
    const std::int64_t new_price = 1 + (static_cast<std::int64_t>(existing_levels) * 2) + 1;

    time_manual(state, [&] {
      benchmark::DoNotOptimize(engine.process(make_order(
          static_cast<std::uint64_t>(existing_levels) + 1, mercury::Side::Buy, new_price, 10)));
    });
  }
  state.counters["existing_levels"] = static_cast<double>(existing_levels);
}
BENCHMARK(BM_Process_Rest_NewLevel)
    ->Arg(1)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime()
    ->Complexity();

} // namespace
