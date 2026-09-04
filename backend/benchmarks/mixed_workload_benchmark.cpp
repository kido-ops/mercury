#include "mercury/matching_engine.hpp"

#include <cstdint>
#include <vector>

#include "support/fixtures.hpp"

#include <benchmark/benchmark.h>

// Category F: a small deterministic mixed process/cancel/replace workload,
// measuring the engine as a whole rather than one isolated primitive. The mix
// is synthetic - see fixtures.hpp's generate_mixed_workload - and is not a
// claim about real exchange order flow. See
// docs/decisions/0007-baseline-benchmarks.md for methodology.

namespace {

using namespace mercury::bench;

// The script is generated once, outside any timed region, and is not itself
// what is measured. Each iteration replays the identical script against a
// fresh engine; the reset itself is excluded via time_manual() (see
// docs/decisions/0007-baseline-benchmarks.md - state.PauseTiming()/ResumeTiming()
// were found unreliable for this and are not used anywhere in this suite).
// This is the one category whose timed region is deliberately large -
// Google Benchmark's natural calibration keeps iteration count modest without
// an explicit Iterations() cap.
void BM_MixedWorkload(benchmark::State& state) {
  const int op_count = static_cast<int>(state.range(0));
  const std::vector<BenchOp> ops = generate_mixed_workload(op_count);

  for (auto _ : state) {
    mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
    time_manual(state, [&] { replay(engine, ops); });
  }
  state.SetItemsProcessed(state.iterations() * op_count);
  state.counters["op_count"] = static_cast<double>(op_count);
}
BENCHMARK(BM_MixedWorkload)->Arg(500)->Arg(2000)->Arg(5000)->UseManualTime();

} // namespace
