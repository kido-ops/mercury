#include "mercury/matching_engine.hpp"

#include <cstdint>

#include "mercury/types.hpp"
#include "support/fixtures.hpp"

#include <benchmark/benchmark.h>

// Category E: replacement. All five variants target the LAST-inserted order
// (worst-case lookup position) in a `depth`-deep single ask level, so they are
// directly comparable to each other and to BM_Cancel_Late. See
// docs/decisions/0007-baseline-benchmarks.md for methodology, including why
// every case here uses manual timing (time_manual()) rather than
// state.PauseTiming()/ResumeTiming().

namespace {

using namespace mercury::bench;

constexpr std::int64_t kRestingPrice = 100;
constexpr std::int64_t kRestingQty = 10;

// Same price, same quantity: the no-op branch, zero mutation once the target
// is located.
void BM_Replace_NoOp(benchmark::State& state) {
  const int depth = static_cast<int>(state.range(0));
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    seed_flat_level(engine, mercury::Side::Sell, kRestingPrice, depth, kRestingQty, 1);
    const mercury::OrderId target{static_cast<std::uint64_t>(depth)};

    time_manual(state, [&] {
      benchmark::DoNotOptimize(
          engine.replace(target, mercury::Price{kRestingPrice}, mercury::Quantity{kRestingQty}));
    });
  }
  state.counters["book_depth"] = static_cast<double>(depth);
}
BENCHMARK(BM_Replace_NoOp)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime();

// Same price, smaller quantity: the fast in-slot downsize path (keeps FIFO
// position).
void BM_Replace_Downsize(benchmark::State& state) {
  const int depth = static_cast<int>(state.range(0));
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    seed_flat_level(engine, mercury::Side::Sell, kRestingPrice, depth, kRestingQty, 1);
    const mercury::OrderId target{static_cast<std::uint64_t>(depth)};

    time_manual(state, [&] {
      benchmark::DoNotOptimize(
          engine.replace(target, mercury::Price{kRestingPrice}, mercury::Quantity{4}));
    });
  }
  state.counters["book_depth"] = static_cast<double>(depth);
}
BENCHMARK(BM_Replace_Downsize)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime();

// Same price, larger quantity: loses FIFO priority -> general path (remove,
// then re-rest at the back via match_and_rest; no opposite liquidity, so no
// actual cross occurs here).
void BM_Replace_Upsize(benchmark::State& state) {
  const int depth = static_cast<int>(state.range(0));
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    seed_flat_level(engine, mercury::Side::Sell, kRestingPrice, depth, kRestingQty, 1);
    const mercury::OrderId target{static_cast<std::uint64_t>(depth)};

    time_manual(state, [&] {
      benchmark::DoNotOptimize(
          engine.replace(target, mercury::Price{kRestingPrice}, mercury::Quantity{40}));
    });
  }
  state.counters["book_depth"] = static_cast<double>(depth);
}
BENCHMARK(BM_Replace_Upsize)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime();

// Price change to an empty price, no opposite liquidity: general path, rests
// without crossing.
void BM_Replace_MoveNonCrossing(benchmark::State& state) {
  const int depth = static_cast<int>(state.range(0));
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    seed_flat_level(engine, mercury::Side::Sell, kRestingPrice, depth, kRestingQty, 1);
    const mercury::OrderId target{static_cast<std::uint64_t>(depth)};

    time_manual(state, [&] {
      benchmark::DoNotOptimize(engine.replace(target, mercury::Price{kRestingPrice + 5},
                                              mercury::Quantity{kRestingQty}));
    });
  }
  state.counters["book_depth"] = static_cast<double>(depth);
}
BENCHMARK(BM_Replace_MoveNonCrossing)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime();

// Price change that crosses: one small fixed bid is seeded to cross against
// (id offset well clear of the ask-side fixture ids); book depth on the
// *replaced* (ask) side stays the controlled variable.
void BM_Replace_MoveCrossing(benchmark::State& state) {
  const int depth = static_cast<int>(state.range(0));
  constexpr std::int64_t kCrossPrice = 90;
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    seed_flat_level(engine, mercury::Side::Sell, kRestingPrice, depth, kRestingQty, 1);
    engine.process(make_order(static_cast<std::uint64_t>(depth) + 1'000'000, mercury::Side::Buy,
                              kCrossPrice, kRestingQty));
    const mercury::OrderId target{static_cast<std::uint64_t>(depth)};

    time_manual(state, [&] {
      benchmark::DoNotOptimize(
          engine.replace(target, mercury::Price{kCrossPrice}, mercury::Quantity{kRestingQty}));
    });
  }
  state.counters["book_depth"] = static_cast<double>(depth);
}
BENCHMARK(BM_Replace_MoveCrossing)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime();

} // namespace
