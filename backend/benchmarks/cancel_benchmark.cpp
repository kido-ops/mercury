#include "mercury/matching_engine.hpp"

#include <algorithm>
#include <cstdint>

#include "mercury/types.hpp"
#include "support/fixtures.hpp"

#include <benchmark/benchmark.h>

// Category D: cancellation scaling. Current cancel lookup is intentionally
// O(N) (see docs/decisions/0005-cancel-replace.md); this file is the evidence
// base for that claim, not an attempt to fix it. See
// docs/decisions/0007-baseline-benchmarks.md for methodology.

namespace {

using namespace mercury::bench;

enum class Position : std::uint8_t { Early, Middle, Late };

std::uint64_t id_at_position(int depth, Position position) {
  switch (position) {
  case Position::Early:
    return 1;
  case Position::Middle:
    return static_cast<std::uint64_t>(std::max(1, depth / 2));
  case Position::Late:
    return static_cast<std::uint64_t>(depth);
  }
  return 1;
}

// `depth` orders resting in one ask price level. `missing` targets an id that
// was never issued, isolating active_ids_'s O(log N) fast-negative path -
// deliberately not requiring the O(N) scan the other three positions do.
void run_cancel(benchmark::State& state, Position position, bool missing) {
  const int depth = static_cast<int>(state.range(0));
  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    seed_flat_level(engine, mercury::Side::Sell, 100, depth, 10, 1);
    const mercury::OrderId target{missing ? static_cast<std::uint64_t>(depth) + 1'000'000
                                          : id_at_position(depth, position)};

    time_manual(state, [&] { benchmark::DoNotOptimize(engine.cancel(target)); });
  }
  state.counters["book_depth"] = static_cast<double>(depth);
}

void BM_Cancel_Early(benchmark::State& state) { run_cancel(state, Position::Early, false); }
void BM_Cancel_Middle(benchmark::State& state) { run_cancel(state, Position::Middle, false); }
void BM_Cancel_Late(benchmark::State& state) { run_cancel(state, Position::Late, false); }
void BM_Cancel_Missing(benchmark::State& state) { run_cancel(state, Position::Late, true); }

BENCHMARK(BM_Cancel_Early)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime()
    ->Complexity();
BENCHMARK(BM_Cancel_Middle)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime()
    ->Complexity();
BENCHMARK(BM_Cancel_Late)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime()
    ->Complexity();
BENCHMARK(BM_Cancel_Missing)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime()
    ->Complexity();

} // namespace
