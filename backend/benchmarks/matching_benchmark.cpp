#include "mercury/matching_engine.hpp"

#include <cstdint>

#include "mercury/types.hpp"
#include "support/fixtures.hpp"

#include <benchmark/benchmark.h>

// Categories B (one-level matching) and C (multi-level sweep). See
// docs/decisions/0007-baseline-benchmarks.md for methodology, including why
// every case here uses manual timing (state.SetIterationTime() via
// time_manual()) rather than state.PauseTiming()/ResumeTiming().

namespace {

using namespace mercury::bench;

// One resting ask; the taker buys the exact same quantity -> both sides fully
// consumed, nothing rests. Setup: one process() call per iteration, excluded
// from the timed region by time_manual().
void BM_Process_ExactMatch(benchmark::State& state) {
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    engine.process(make_order(1, mercury::Side::Sell, 100, 50));

    time_manual(state, [&] {
      benchmark::DoNotOptimize(engine.process(make_order(2, mercury::Side::Buy, 100, 50)));
    });
  }
}
BENCHMARK(BM_Process_ExactMatch)->UseManualTime();

// Resting maker larger than the taker: the maker is reduced in place (keeps
// its FIFO position), the taker is fully filled, nothing new rests.
void BM_Process_PartialMaker(benchmark::State& state) {
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    engine.process(make_order(1, mercury::Side::Sell, 100, 500));

    time_manual(state, [&] {
      benchmark::DoNotOptimize(engine.process(make_order(2, mercury::Side::Buy, 100, 50)));
    });
  }
}
BENCHMARK(BM_Process_PartialMaker)->UseManualTime();

// Resting maker smaller than the taker: the maker is fully consumed and
// removed, the taker's remainder rests.
void BM_Process_PartialTaker(benchmark::State& state) {
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    engine.process(make_order(1, mercury::Side::Sell, 100, 50));

    time_manual(state, [&] {
      benchmark::DoNotOptimize(engine.process(make_order(2, mercury::Side::Buy, 100, 500)));
    });
  }
}
BENCHMARK(BM_Process_PartialTaker)->UseManualTime();

// One aggressive buy sweeping `levels` touched ask levels, one maker per
// level, sized so the sweep clears exactly (no remainder). ->Complexity()
// fits the observed scaling with levels touched.
void BM_Process_Sweep(benchmark::State& state) {
  const int levels = static_cast<int>(state.range(0));
  constexpr std::int64_t kQtyPerLevel = 10;
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    seed_distinct_levels(engine, mercury::Side::Sell, levels, kQtyPerLevel, /*first_price=*/100,
                         /*step=*/1, /*first_id=*/1);
    const std::int64_t sweep_limit = 100 + static_cast<std::int64_t>(levels) - 1;
    const std::int64_t sweep_qty = kQtyPerLevel * levels;

    time_manual(state, [&] {
      benchmark::DoNotOptimize(engine.process(make_order(
          static_cast<std::uint64_t>(levels) + 1, mercury::Side::Buy, sweep_limit, sweep_qty)));
    });
  }
  state.counters["levels_touched"] = static_cast<double>(levels);
}
BENCHMARK(BM_Process_Sweep)
    ->Arg(1)
    ->Arg(4)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256)
    ->Iterations(kRebuildIterations)
    ->UseManualTime()
    ->Complexity();

// Same sweep shape at a fixed depth, but each level has several stacked
// makers, to expose FIFO-stack traversal cost within a sweep (not just
// level-to-level movement).
void BM_Process_Sweep_StackedMakers(benchmark::State& state) {
  constexpr int kLevels = 16;
  constexpr int kMakersPerLevel = 4;
  constexpr std::int64_t kQtyPerMaker = 10;
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    seed_stacked_levels(engine, mercury::Side::Sell, kLevels, kMakersPerLevel, kQtyPerMaker,
                        /*first_price=*/100, /*step=*/1, /*first_id=*/1);
    const std::int64_t sweep_limit = 100 + kLevels - 1;
    const std::int64_t sweep_qty = kQtyPerMaker * kMakersPerLevel * kLevels;

    time_manual(state, [&] {
      benchmark::DoNotOptimize(
          engine.process(make_order(static_cast<std::uint64_t>(kLevels * kMakersPerLevel) + 1,
                                    mercury::Side::Buy, sweep_limit, sweep_qty)));
    });
  }
}
BENCHMARK(BM_Process_Sweep_StackedMakers)->Iterations(kRebuildIterations)->UseManualTime();

} // namespace
