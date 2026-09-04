#include <cstdint>
#include <deque>
#include <map>
#include <set>

#include "mercury/order.hpp"
#include "mercury/price_level.hpp"
#include "mercury/types.hpp"
#include "support/fixtures.hpp"

#include <benchmark/benchmark.h>

// Phase 2B decomposition primitives. SUPPORTING evidence only for the
// Cancel_Early and Rest_NewLevel/Sweep investigations in
// docs/decisions/0008-profiling-findings.md - these measure bare standard-
// library containers (the exact types OrderBook/PriceLevel use internally)
// in isolation, at the same N/L values as the corresponding Phase 2A
// benchmarks. This is NOT an exact decomposition: cache state, allocator
// state, optimizer context, and surrounding control flow all differ between
// an isolated call here and the same call embedded inside OrderBook's real
// code, so composite_latency != sum(these primitive latencies) is expected.
// Use these only to test whether a hypothesis's magnitude/scaling is
// plausible, never as a precise breakdown.

namespace {
using namespace mercury::bench;

// --- std::set<OrderId>: the exact type behind OrderBook::active_ids_ -------
// Directly answers "is active_ids_'s O(log N) contribution large enough to
// explain Cancel_Early's observed growth, on its own, at the same N?"

void BM_Primitive_SetContains(benchmark::State& state) {
  const int n = static_cast<int>(state.range(0));
  std::set<mercury::OrderId> ids;
  for (int i = 1; i <= n; ++i) {
    ids.insert(mercury::OrderId{static_cast<std::uint64_t>(i)});
  }
  const mercury::OrderId target{static_cast<std::uint64_t>((n / 2) + 1)};
  for (auto _ : state) {
    benchmark::DoNotOptimize(ids.contains(target));
  }
  state.counters["n"] = static_cast<double>(n);
}
BENCHMARK(BM_Primitive_SetContains)->Arg(10)->Arg(100)->Arg(1000)->Arg(10000);

// Mutating: rebuilt every iteration (untimed), one erase timed manually - the
// same discipline Phase 2A's cancel/replace benchmarks use (ADR 0007).
void BM_Primitive_SetErase(benchmark::State& state) {
  const int n = static_cast<int>(state.range(0));
  for (auto _ : state) {
    std::set<mercury::OrderId> ids;
    for (int i = 1; i <= n; ++i) {
      ids.insert(mercury::OrderId{static_cast<std::uint64_t>(i)});
    }
    const mercury::OrderId target{static_cast<std::uint64_t>((n / 2) + 1)};
    time_manual(state, [&] { benchmark::DoNotOptimize(ids.erase(target)); });
  }
  state.counters["n"] = static_cast<double>(n);
}
BENCHMARK(BM_Primitive_SetErase)
    ->Arg(10)
    ->Arg(100)
    ->Arg(1000)
    ->Arg(10000)
    ->Iterations(kRebuildIterations)
    ->UseManualTime();

// --- std::deque<Order>: the exact type behind PriceLevel::orders_ ----------
// Front erase only - Cancel_Early's shape: the target is always at position
// 0, so PriceLevel::remove's find_if terminates in one comparison and the
// erase is deque::erase(begin()). Held at constant size via an untimed
// push_back refill after each timed pop_front; refill here is itself O(1),
// so this does not reintroduce the N:1 rebuild-contamination problem seen
// elsewhere in this phase - no Iterations() cap is needed.
void BM_Primitive_DequeFrontErase(benchmark::State& state) {
  const int n = static_cast<int>(state.range(0));
  std::deque<mercury::Order> orders;
  for (int i = 1; i <= n; ++i) {
    orders.push_back(make_order(static_cast<std::uint64_t>(i), mercury::Side::Sell, 100, 10));
  }
  auto next_id = static_cast<std::uint64_t>(n) + 1;
  for (auto _ : state) {
    time_manual(state, [&] { orders.pop_front(); });
    orders.push_back(make_order(next_id, mercury::Side::Sell, 100, 10));
    ++next_id;
  }
  state.counters["n"] = static_cast<double>(n);
}
BENCHMARK(BM_Primitive_DequeFrontErase)->Arg(10)->Arg(100)->Arg(1000)->Arg(10000)->UseManualTime();

// --- std::map<Price, PriceLevel>: the exact type behind OrderBook's level
// maps (bids_/asks_) --------------------------------------------------------

// Non-mutating: find an existing key. Supports the Sweep redundant-lookup
// investigation (H3).
void BM_Primitive_MapFind(benchmark::State& state) {
  const int l = static_cast<int>(state.range(0));
  std::map<mercury::Price, mercury::PriceLevel> levels;
  for (int i = 0; i < l; ++i) {
    const mercury::Price price{1 + i};
    levels.try_emplace(price, price);
  }
  const mercury::Price target{1 + (l / 2)};
  for (auto _ : state) {
    benchmark::DoNotOptimize(levels.find(target));
  }
  state.counters["l"] = static_cast<double>(l);
}
BENCHMARK(BM_Primitive_MapFind)->Arg(10)->Arg(100)->Arg(1000)->Arg(10000);

// Mutating (grows): supports the Rest_NewLevel investigation. Grows forever
// rather than rebuilding every iteration - rebuild-per-iteration is exactly
// the wrong shape for measuring "insert one more distinct entry" (see the
// ADR's discussion of profile_rest_newlevel.cpp for the general argument).
void BM_Primitive_MapTryEmplace(benchmark::State& state) {
  const int l = static_cast<int>(state.range(0));
  std::map<mercury::Price, mercury::PriceLevel> levels;
  for (int i = 0; i < l; ++i) {
    const mercury::Price price{1 + i};
    levels.try_emplace(price, price);
  }
  int next = l;
  for (auto _ : state) {
    const mercury::Price price{1 + next};
    benchmark::DoNotOptimize(levels.try_emplace(price, price));
    ++next;
  }
  state.counters["existing_l"] = static_cast<double>(l);
}
BENCHMARK(BM_Primitive_MapTryEmplace)->Arg(10)->Arg(100)->Arg(1000)->Arg(10000);

} // namespace
