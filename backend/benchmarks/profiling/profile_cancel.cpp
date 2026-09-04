// Phase 2B gprof amplification driver for Category D (cancel), priority
// targets BM_Cancel_Early/Middle/Late/Missing at depth 10,000. NOT a Phase 2A
// benchmark: no Google Benchmark, and the only latency number this prints is
// a plain std::chrono cross-check, explicitly labeled as inflated by -pg
// overhead whenever this binary was built with MERCURY_ENABLE_PROFILING=ON.
// See docs/decisions/0008-profiling-findings.md for the full methodology.
//
// Amplification design (the point of the exercise: make the target operation
// dominate the process, not fixture rebuild):
//
//   1. Build ONE ask-side price level of kDepth resting orders, once.
//   2. Repeat, for `iterations` rounds:
//        a. cancel() the order at the requested relative position
//           (Early = current front, Middle = current middle, Late = current
//           back, Missing = a never-issued id - no scan, no mutation at all).
//        b. Missing aside, IMMEDIATELY append one fresh replacement order to
//           the back of the SAME level, restoring depth to EXACTLY kDepth
//           before the next round. No periodic bulk rebuild, no drift.
//
// Why step (b) does not contaminate attribution for the functions we actually
// care about: refill goes through MatchingEngine::process -> match_and_rest
// -> OrderBook::add_order -> insert_into_side -> PriceLevel::append (an
// append onto an EXISTING level, so std::map::try_emplace finds the existing
// node - no new level, no active_ids_ scan). Cancel goes through
// MatchingEngine::cancel -> OrderBook::remove_resting -> active_ids_.contains
// -> scan_remove_impl -> PriceLevel::remove. These are entirely disjoint
// functions, so gprof's call counts and self-time for
// remove_resting/scan_remove_impl/PriceLevel::remove are not mixed with
// refill's cost regardless of what fraction of total process time refill
// takes. What IS shared: MatchingEngine::process's caller-side bookkeeping
// (instrument/duplicate-id checks) is exercised only by refill, never by
// cancel, so it is also unambiguous which side it belongs to.
//
// The relative order of resting ids is tracked locally in this driver (a
// plain std::deque<uint64_t> mirroring the book's FIFO) rather than read back
// through the engine, so picking "front/middle/back" costs zero extra engine
// calls and adds no public API surface.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <string>

#include "alloc_counter.hpp"
#include "mercury/matching_engine.hpp"
#include "profiling_support.hpp"

namespace {
using namespace mercury::profiling;

constexpr int kDepth = 10000;
constexpr std::int64_t kPrice = 100;
constexpr std::int64_t kQty = 10;
constexpr std::uint64_t kMissingIdBase = 1'000'000'000ULL;

enum class Position : std::uint8_t { Early, Middle, Late, Missing };

Position parse_position(const std::string& s) {
  if (s == "early") {
    return Position::Early;
  }
  if (s == "middle") {
    return Position::Middle;
  }
  if (s == "late") {
    return Position::Late;
  }
  if (s == "missing") {
    return Position::Missing;
  }
  std::fprintf(stderr, "usage: profile_cancel <early|middle|late|missing> [iterations]\n");
  std::exit(2);
}

int run(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: profile_cancel <early|middle|late|missing> [iterations]\n");
    return 2;
  }
  const Position position = parse_position(argv[1]);
  const long iterations = argc >= 3 ? std::strtol(argv[2], nullptr, 10) : 300000L;

  mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
  std::deque<std::uint64_t> ids;
  std::uint64_t next_id = 1;
  for (int i = 0; i < kDepth; ++i) {
    engine.process(make_order(next_id, mercury::Side::Sell, kPrice, kQty));
    ids.push_back(next_id);
    ++next_id;
  }

  mercury::profiling::AllocStats target_alloc;
  std::chrono::steady_clock::duration target_time{};
  long target_ops = 0;

  for (long i = 0; i < iterations; ++i) {
    std::uint64_t target_id = 0;
    if (position == Position::Missing) {
      target_id = kMissingIdBase + static_cast<std::uint64_t>(i);
    } else if (position == Position::Early) {
      target_id = ids.front();
      ids.pop_front();
    } else if (position == Position::Late) {
      target_id = ids.back();
      ids.pop_back();
    } else {
      const std::size_t mid = ids.size() / 2;
      target_id = ids[mid];
      ids.erase(ids.begin() + static_cast<std::deque<std::uint64_t>::difference_type>(mid));
    }

    bool removed = false;
    {
      mercury::profiling::AllocScope scope(target_alloc);
      const auto start = std::chrono::steady_clock::now();
      removed = engine.cancel(mercury::OrderId{target_id});
      const auto end = std::chrono::steady_clock::now();
      target_time += end - start;
      ++target_ops;
    }

    if (position == Position::Missing) {
      if (removed) {
        std::fprintf(stderr, "invariant violated: missing id was actually resting\n");
        return 1;
      }
    } else {
      if (!removed) {
        std::fprintf(stderr, "invariant violated: expected cancel to succeed\n");
        return 1;
      }
      // Refill: disjoint code path (see file header). Deliberately outside
      // target_alloc / target_time.
      engine.process(make_order(next_id, mercury::Side::Sell, kPrice, kQty));
      ids.push_back(next_id);
      ++next_id;
    }
  }

  const double avg_ns = target_ops > 0
                            ? std::chrono::duration<double, std::nano>(target_time).count() /
                                  static_cast<double>(target_ops)
                            : 0.0;
  std::printf("profile_cancel position=%s depth=%d target_ops=%ld\n", argv[1], kDepth, target_ops);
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
    std::fprintf(stderr, "profile_cancel: unhandled exception: %s\n", ex.what());
    return 1;
  }
}
