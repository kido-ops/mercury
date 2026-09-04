#ifndef MERCURY_BENCHMARKS_SUPPORT_FIXTURES_HPP
#define MERCURY_BENCHMARKS_SUPPORT_FIXTURES_HPP

// Deterministic, benchmark-only fixture helpers. Deliberately independent of
// backend/tests/support/ (which links gtest and the differential oracle) so
// mercury_core_benchmarks never pulls a test dependency: only mercury::core
// and Google Benchmark. Every helper here builds state through MatchingEngine
// / OrderBook's public API - no private access, no container assumptions.
//
// See docs/decisions/0007-baseline-benchmarks.md for the methodology this
// supports (Pause/Resume rebuild discipline, fixed iteration counts for
// O(N)-setup benchmarks, deterministic-over-random construction).

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <random>
#include <utility>
#include <vector>

#include "mercury/matching_engine.hpp"
#include "mercury/order.hpp"
#include "mercury/types.hpp"

#include <benchmark/benchmark.h>

namespace mercury::bench {

inline constexpr std::uint32_t kInstrument = 1;

// Benchmarks whose per-iteration fixture rebuild is O(book size) fix this
// iteration count (via Benchmark::Iterations) instead of letting Google
// Benchmark's auto-calibration run - which targets accumulated *timed* time
// and would otherwise multiply an O(N) paused rebuild by potentially millions
// of iterations. Applied uniformly (not scaled per size) for a single,
// easy-to-state policy; see ADR 0007.
inline constexpr int kRebuildIterations = 64;

// Every benchmark whose per-iteration body includes fixture rebuild that must
// not be timed uses THIS - plain std::chrono around exactly the operation
// under test, reported via state.SetIterationTime() with the benchmark
// registered ->UseManualTime() - and never state.PauseTiming()/ResumeTiming().
//
// This is not a style preference: it was empirically required. An initial
// version of this suite used PauseTiming()/ResumeTiming() to exclude an O(N)
// per-iteration rebuild ahead of a cheap timed op (e.g. cancelling an unknown
// id, which should cost ~tens of ns regardless of book size). Cross-checked
// against a plain std::chrono measurement taken outside Google Benchmark
// entirely, the Pause/Resume-based numbers were wrong by one to two orders of
// magnitude and scaled with the *rebuild* size, not the operation - i.e. the
// paused region's cost was leaking into the reported time. Switching to
// SetIterationTime()/UseManualTime() reproduced the std::chrono ground truth
// closely. See docs/decisions/0007-baseline-benchmarks.md for the full
// investigation; every number quoted in that record and its end-of-phase
// report was taken through this manual-time path.
//
// Note when reading results: with UseManualTime(), Google Benchmark's "Time"
// column is the value passed to SetIterationTime() (the thing actually being
// measured); its "CPU" column reflects the whole loop body, rebuild included,
// and is expected to look much larger - it is not a mistake, and it is not
// the number to quote.
template <typename Fn> void time_manual(benchmark::State& state, Fn&& fn) {
  const auto start = std::chrono::steady_clock::now();
  std::forward<Fn>(fn)();
  const auto end = std::chrono::steady_clock::now();
  state.SetIterationTime(std::chrono::duration<double>(end - start).count());
}

inline Order make_order(std::uint64_t id, Side side, std::int64_t price, std::int64_t quantity,
                        std::uint32_t instrument = kInstrument) {
  return Order{OrderId{id}, InstrumentId{instrument}, side, Price{price}, Quantity{quantity}};
}

// Rests `count` orders sequentially at one price on `side`, ids
// first_id..first_id+count-1 (first_id = the front/oldest of the FIFO queue).
inline void seed_flat_level(MatchingEngine& engine, Side side, std::int64_t price, int count,
                            std::int64_t quantity, std::uint64_t first_id) {
  for (int i = 0; i < count; ++i) {
    engine.process(make_order(first_id + static_cast<std::uint64_t>(i), side, price, quantity));
  }
}

// Rests one order per price across `level_count` distinct prices on `side`.
inline void seed_distinct_levels(MatchingEngine& engine, Side side, int level_count,
                                 std::int64_t quantity, std::int64_t first_price, std::int64_t step,
                                 std::uint64_t first_id) {
  for (int i = 0; i < level_count; ++i) {
    const std::int64_t price = first_price + (static_cast<std::int64_t>(i) * step);
    engine.process(make_order(first_id + static_cast<std::uint64_t>(i), side, price, quantity));
  }
}

// `level_count` distinct prices on `side`, each with `makers_per_level`
// stacked orders (FIFO depth > 1 per level).
inline void seed_stacked_levels(MatchingEngine& engine, Side side, int level_count,
                                int makers_per_level, std::int64_t quantity,
                                std::int64_t first_price, std::int64_t step,
                                std::uint64_t first_id) {
  std::uint64_t id = first_id;
  for (int level = 0; level < level_count; ++level) {
    const std::int64_t price = first_price + (static_cast<std::int64_t>(level) * step);
    for (int maker = 0; maker < makers_per_level; ++maker) {
      engine.process(make_order(id, side, price, quantity));
      ++id;
    }
  }
}

// ---------------------------------------------------------------------------
// Mixed workload (Category F)
// ---------------------------------------------------------------------------

struct BenchOp {
  enum class Kind : std::uint8_t { ProcessBuy, ProcessSell, Cancel, Replace };
  Kind kind;
  std::uint64_t id;
  std::int64_t price; // ProcessBuy / ProcessSell / Replace
  std::int64_t qty;   // ProcessBuy / ProcessSell / Replace
};

// A deterministic, fixed-seed (never std::random_device), bounded-magnitude
// script: ~60% resting/crossing process calls (fresh ids, so never a duplicate
// active id), ~20% cancel, ~20% replace, targeting previously issued ids
// (cancelling/replacing an id that has already fully filled or been removed is
// a normal, valid, safe outcome - not an error - so no live engine simulation
// is needed to generate a valid script). Generated once; not itself timed.
//
// This is a deliberately synthetic mix for measurement purposes, not a claim
// about real exchange order flow.
inline std::vector<BenchOp> generate_mixed_workload(int op_count) {
  std::mt19937_64 rng{0xC0FFEEULL};
  std::uniform_int_distribution<int> roll{0, 99};
  std::uniform_int_distribution<int> side_bit{0, 1};
  std::uniform_int_distribution<std::int64_t> price_band{90, 110};
  std::uniform_int_distribution<std::int64_t> qty_dist{1, 500};

  std::vector<BenchOp> ops;
  ops.reserve(static_cast<std::size_t>(op_count));
  std::vector<std::uint64_t> issued;
  std::uint64_t next_id = 1;

  for (int i = 0; i < op_count; ++i) {
    const int r = roll(rng);
    if (r < 60 || issued.empty()) {
      const BenchOp::Kind kind =
          side_bit(rng) == 0 ? BenchOp::Kind::ProcessBuy : BenchOp::Kind::ProcessSell;
      const std::uint64_t id = next_id++;
      ops.push_back(
          BenchOp{.kind = kind, .id = id, .price = price_band(rng), .qty = qty_dist(rng)});
      issued.push_back(id);
    } else if (r < 80) {
      std::uniform_int_distribution<std::size_t> pick{0, issued.size() - 1};
      ops.push_back(
          BenchOp{.kind = BenchOp::Kind::Cancel, .id = issued[pick(rng)], .price = 0, .qty = 0});
    } else {
      std::uniform_int_distribution<std::size_t> pick{0, issued.size() - 1};
      ops.push_back(BenchOp{.kind = BenchOp::Kind::Replace,
                            .id = issued[pick(rng)],
                            .price = price_band(rng),
                            .qty = qty_dist(rng)});
    }
  }
  return ops;
}

inline void replay(MatchingEngine& engine, const std::vector<BenchOp>& ops) {
  for (const BenchOp& op : ops) {
    switch (op.kind) {
    case BenchOp::Kind::ProcessBuy:
      benchmark::DoNotOptimize(engine.process(make_order(op.id, Side::Buy, op.price, op.qty)));
      break;
    case BenchOp::Kind::ProcessSell:
      benchmark::DoNotOptimize(engine.process(make_order(op.id, Side::Sell, op.price, op.qty)));
      break;
    case BenchOp::Kind::Cancel:
      benchmark::DoNotOptimize(engine.cancel(OrderId{op.id}));
      break;
    case BenchOp::Kind::Replace:
      benchmark::DoNotOptimize(engine.replace(OrderId{op.id}, Price{op.price}, Quantity{op.qty}));
      break;
    }
  }
}

} // namespace mercury::bench

#endif // MERCURY_BENCHMARKS_SUPPORT_FIXTURES_HPP
