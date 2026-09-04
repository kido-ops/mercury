// Phase 2B gprof amplification driver for Category E (replace), priority
// targets BM_Replace_{NoOp,Downsize,Upsize,MoveNonCrossing,MoveCrossing} at
// depth 10,000. See profile_cancel.cpp and
// docs/decisions/0008-profiling-findings.md for the shared methodology.
//
// All five variants target the order at the BACK of a kDepth-deep ask level
// (the worst-case scan position, matching Phase 2A's replace_benchmark.cpp),
// and are each amplified differently because they mutate the book
// differently - a universal harness would not fit all five:
//
//   NoOp             - no mutation at all (same price, same quantity).
//                      Loop the identical call forever; zero refill needed.
//   Downsize         - mutates quantity only, never removes the order or
//                      changes its position. The target starts with an
//                      artificially large quantity; each round decreases the
//                      requested quantity by one. Zero refill, zero drift.
//   Upsize           - same price, strictly increasing quantity every round,
//                      so it always takes the general path (remove, then
//                      re-rest at the back via match_and_rest). The SAME
//                      order is removed and re-added every round, so it lands
//                      back at the back of the SAME level automatically -
//                      depth stays exactly kDepth with no external refill.
//   MoveNonCrossing  - ping-pongs the target between two prices (kPrice,
//                      kPrice2), both empty of opposite-side liquidity. Self-
//                      sustaining like Upsize, BUT the two directions of the
//                      ping-pong are NOT symmetric: moving kPrice2 -> kPrice
//                      finds the target only after a full miss-scan of
//                      kPrice's (now kDepth-1)-deep level, then a 1-element
//                      hit at kPrice2; moving kPrice -> kPrice2 finds it
//                      directly in the kDepth-deep level at kPrice. This is a
//                      real limitation of this amplification harness relative
//                      to Phase 2A's single-level, single-direction
//                      MoveNonCrossing benchmark - reported as such, not
//                      hidden. Total comparisons per round are still ~kDepth
//                      either way.
//   MoveCrossing     - crosses and therefore fully executes the target order
//                      (it does not rest), so it cannot be reused. Each round
//                      refills exactly one fresh counter-bid and one fresh
//                      ask target appended to the back of the kDepth-deep
//                      level - both O(1)/O(log 1) single-level appends,
//                      disjoint from the scan/cross functions being profiled
//                      (see profile_cancel.cpp's disjointness argument).

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <optional>
#include <string>
#include <vector>

#include "alloc_counter.hpp"
#include "mercury/execution.hpp"
#include "mercury/matching_engine.hpp"
#include "profiling_support.hpp"

namespace {
using namespace mercury::profiling;

constexpr int kDepth = 10000;
constexpr std::int64_t kPrice = 100;
constexpr std::int64_t kPrice2 = 105;
constexpr std::int64_t kCrossPrice = 90;
constexpr std::int64_t kQty = 10;

enum class Variant : std::uint8_t { NoOp, Downsize, Upsize, MoveNonCrossing, MoveCrossing };

Variant parse_variant(const std::string& s) {
  if (s == "noop") {
    return Variant::NoOp;
  }
  if (s == "downsize") {
    return Variant::Downsize;
  }
  if (s == "upsize") {
    return Variant::Upsize;
  }
  if (s == "movenoncrossing") {
    return Variant::MoveNonCrossing;
  }
  if (s == "movecrossing") {
    return Variant::MoveCrossing;
  }
  std::fprintf(stderr, "usage: profile_replace <noop|downsize|upsize|movenoncrossing|movecrossing> "
                       "[iterations]\n");
  std::exit(2);
}

void report(const char* variant, long target_ops, std::chrono::steady_clock::duration target_time,
            const mercury::profiling::AllocStats& target_alloc) {
  const double avg_ns = target_ops > 0
                            ? std::chrono::duration<double, std::nano>(target_time).count() /
                                  static_cast<double>(target_ops)
                            : 0.0;
  std::printf("profile_replace variant=%s depth=%d target_ops=%ld\n", variant, kDepth, target_ops);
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
}

int run(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr,
                 "usage: profile_replace <noop|downsize|upsize|movenoncrossing|movecrossing> "
                 "[iterations]\n");
    return 2;
  }
  const Variant variant = parse_variant(argv[1]);
  const long iterations = argc >= 3 ? std::strtol(argv[2], nullptr, 10) : 300000L;

  mercury::MatchingEngine engine{mercury::InstrumentId{kInstrument}};
  std::uint64_t next_id = 1;
  const std::int64_t initial_target_qty = variant == Variant::Downsize ? 2'000'000 : kQty;
  for (int i = 0; i < kDepth; ++i) {
    const bool is_target = (i == kDepth - 1);
    engine.process(
        make_order(next_id, mercury::Side::Sell, kPrice, is_target ? initial_target_qty : kQty));
    ++next_id;
  }
  mercury::OrderId target{static_cast<std::uint64_t>(kDepth)};

  mercury::profiling::AllocStats target_alloc;
  std::chrono::steady_clock::duration target_time{};
  long target_ops = 0;

  switch (variant) {
  case Variant::NoOp: {
    for (long i = 0; i < iterations; ++i) {
      mercury::profiling::AllocScope scope(target_alloc);
      const auto start = std::chrono::steady_clock::now();
      auto result = engine.replace(target, mercury::Price{kPrice}, mercury::Quantity{kQty});
      const auto end = std::chrono::steady_clock::now();
      target_time += end - start;
      ++target_ops;
      if (!result.has_value()) {
        std::fprintf(stderr, "invariant violated: replace(NoOp) returned nullopt\n");
        return 1;
      }
    }
    break;
  }
  case Variant::Downsize: {
    std::int64_t qty = initial_target_qty;
    for (long i = 0; i < iterations; ++i) {
      --qty;
      mercury::profiling::AllocScope scope(target_alloc);
      const auto start = std::chrono::steady_clock::now();
      auto result = engine.replace(target, mercury::Price{kPrice}, mercury::Quantity{qty});
      const auto end = std::chrono::steady_clock::now();
      target_time += end - start;
      ++target_ops;
      if (!result.has_value()) {
        std::fprintf(stderr, "invariant violated: replace(Downsize) returned nullopt\n");
        return 1;
      }
    }
    break;
  }
  case Variant::Upsize: {
    std::int64_t qty = kQty;
    for (long i = 0; i < iterations; ++i) {
      ++qty;
      mercury::profiling::AllocScope scope(target_alloc);
      const auto start = std::chrono::steady_clock::now();
      auto result = engine.replace(target, mercury::Price{kPrice}, mercury::Quantity{qty});
      const auto end = std::chrono::steady_clock::now();
      target_time += end - start;
      ++target_ops;
      if (!result.has_value()) {
        std::fprintf(stderr, "invariant violated: replace(Upsize) returned nullopt\n");
        return 1;
      }
    }
    break;
  }
  case Variant::MoveNonCrossing: {
    bool at_price1 = true;
    for (long i = 0; i < iterations; ++i) {
      const std::int64_t dest = at_price1 ? kPrice2 : kPrice;
      at_price1 = !at_price1;
      mercury::profiling::AllocScope scope(target_alloc);
      const auto start = std::chrono::steady_clock::now();
      auto result = engine.replace(target, mercury::Price{dest}, mercury::Quantity{kQty});
      const auto end = std::chrono::steady_clock::now();
      target_time += end - start;
      ++target_ops;
      if (!result.has_value()) {
        std::fprintf(stderr, "invariant violated: replace(MoveNonCrossing) returned nullopt\n");
        return 1;
      }
    }
    break;
  }
  case Variant::MoveCrossing: {
    std::uint64_t bid_id = 9'000'000'000ULL;
    engine.process(make_order(bid_id, mercury::Side::Buy, kCrossPrice, kQty));
    for (long i = 0; i < iterations; ++i) {
      std::optional<std::vector<mercury::Execution>> result;
      {
        mercury::profiling::AllocScope scope(target_alloc);
        const auto start = std::chrono::steady_clock::now();
        result = engine.replace(target, mercury::Price{kCrossPrice}, mercury::Quantity{kQty});
        const auto end = std::chrono::steady_clock::now();
        target_time += end - start;
        ++target_ops;
      }
      if (!result.has_value() || result->empty()) {
        std::fprintf(stderr, "invariant violated: replace(MoveCrossing) did not execute\n");
        return 1;
      }
      // Refill: disjoint single-level appends (see file header). Deliberately
      // outside target_alloc / target_time.
      ++bid_id;
      engine.process(make_order(bid_id, mercury::Side::Buy, kCrossPrice, kQty));
      target = mercury::OrderId{next_id};
      engine.process(make_order(next_id, mercury::Side::Sell, kPrice, kQty));
      ++next_id;
    }
    break;
  }
  }

  report(argv[1], target_ops, target_time, target_alloc);
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  try {
    return run(argc, argv);
  } catch (const std::exception& ex) {
    std::fprintf(stderr, "profile_replace: unhandled exception: %s\n", ex.what());
    return 1;
  }
}
