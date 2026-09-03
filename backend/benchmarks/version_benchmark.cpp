#include "mercury/version.hpp"

#include <benchmark/benchmark.h>

namespace {

// Phase 0 smoke benchmark. It exists purely to prove the Google Benchmark
// wiring compiles, links and runs. The reported timing is meaningless and
// must not be quoted anywhere.
void BM_Version(benchmark::State& state) {
  for (auto _ : state) {
    benchmark::DoNotOptimize(mercury::version());
  }
}

BENCHMARK(BM_Version);

} // namespace

BENCHMARK_MAIN();
