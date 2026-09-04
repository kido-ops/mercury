#include "mercury/matching_engine.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/types.hpp"
#include "support/book_testing.hpp"
#include "support/reference_engine.hpp"
#include "support/sequence_harness.hpp"

#include <gtest/gtest.h>

namespace {

using namespace mercury::test_support;

constexpr std::int64_t kMaxTick = std::numeric_limits<std::int64_t>::max();

// Produces one valid operation. Process ops always use a brand-new id, so they
// can never duplicate an active one; cancels/replaces target a currently-resting
// id (observed from the book), occasionally a definitely-unused one so the
// "miss" path is exercised. Magnitudes stay far below the int64 ceiling.
Op generate_next(std::mt19937_64& rng, const mercury::MatchingEngine& engine,
                 std::uint64_t& next_id, bool huge_prices) {
  const BookSnapshot snap = snapshot_book(engine.book());
  std::vector<std::uint64_t> resting;
  resting.reserve(snap.bids.size() + snap.asks.size());
  for (const RestingView& view : snap.bids) {
    resting.push_back(view.id.value());
  }
  for (const RestingView& view : snap.asks) {
    resting.push_back(view.id.value());
  }

  const auto rand_in = [&rng](std::int64_t lo, std::int64_t hi) {
    return std::uniform_int_distribution<std::int64_t>{lo, hi}(rng);
  };
  const auto rand_qty = [&] { return rand_in(1, 1'000'000); };
  const auto rand_price = [&]() -> std::int64_t {
    if (huge_prices) {
      return rand_in(kMaxTick - 15, kMaxTick);
    }
    if (std::uniform_int_distribution<int>{0, 9}(rng) == 0) {
      return rand_in(1, 1'000'000); // occasional far price -> deep rests / deep crosses
    }
    return rand_in(90, 110); // tight band -> frequent crosses, sweeps, partial fills
  };
  const auto pick_resting = [&] {
    return resting[std::uniform_int_distribution<std::size_t>{0, resting.size() - 1}(rng)];
  };

  const int roll = std::uniform_int_distribution<int>{0, 99}(rng);

  if (roll < 55 || resting.empty()) {
    const std::uint64_t id = next_id++;
    const bool is_sell = (rng() & 1U) != 0U;
    return is_sell ? psell(id, rand_price(), rand_qty()) : pbuy(id, rand_price(), rand_qty());
  }

  if (roll < 75) {
    if (std::uniform_int_distribution<int>{0, 9}(rng) == 0) {
      return ocancel(next_id + 5'000'000); // never allocated -> a miss
    }
    return ocancel(pick_resting());
  }

  const std::uint64_t id = pick_resting();
  const RestingView* view = snap.find(mercury::OrderId{id});
  if (view == nullptr) {
    return ocancel(id); // unreachable: `id` came from `snap`
  }
  const std::int64_t cur_price = view->price.ticks();
  const std::int64_t cur_qty = view->quantity.value();
  const std::int64_t delta = rand_in(1, 5);

  switch (std::uniform_int_distribution<int>{0, 4}(rng)) {
  case 0:
    return oreplace(id, cur_price, cur_qty); // no-op
  case 1:
    return oreplace(id, cur_price, std::max<std::int64_t>(1, cur_qty / 2)); // same-price downsize
  case 2:
    return oreplace(id, cur_price, cur_qty + rand_in(1, 1000)); // same-price upsize
  case 3:
    return oreplace(id, std::max<std::int64_t>(1, cur_price - delta), rand_qty()); // move down
  default:
    return oreplace(id, cur_price <= kMaxTick - delta ? cur_price + delta : cur_price - delta,
                    rand_qty()); // move up
  }
}

void run_generated(std::uint64_t seed, bool huge_prices, int op_count) {
  std::mt19937_64 rng{seed};
  std::uint64_t next_id = 1;

  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  Script recorded;
  recorded.reserve(static_cast<std::size_t>(op_count));
  std::vector<mercury::Execution> generated_log;

  for (int i = 0; i < op_count; ++i) {
    const Op op = generate_next(rng, engine, next_id, huge_prices);
    recorded.push_back(op);
    const std::vector<mercury::Execution> execs = apply_op(engine, oracle, op);
    generated_log.insert(generated_log.end(), execs.begin(), execs.end());
  }

  EXPECT_FALSE(generated_log.empty()) << "generator produced no matching at all";

  // Exact replay of the recorded script into a fresh engine + oracle pair.
  mercury::MatchingEngine replay_engine = fresh();
  ReferenceEngine replay_oracle{mercury::InstrumentId{kInstrument}};
  const std::vector<mercury::Execution> replay_log = run(replay_engine, replay_oracle, recorded);

  EXPECT_EQ(generated_log, replay_log);
  EXPECT_EQ(describe(engine.book()), describe(replay_engine.book()));
  EXPECT_EQ(engine.book().order_count(), replay_engine.book().order_count());
  EXPECT_EQ(engine.book().best_bid(), replay_engine.book().best_bid());
  EXPECT_EQ(engine.book().best_ask(), replay_engine.book().best_ask());
}

constexpr int kOps = 1000;

TEST(GeneratedDifferentialTest, Seed1) { run_generated(1U, /*huge_prices=*/false, kOps); }
TEST(GeneratedDifferentialTest, Seed2) { run_generated(2U, /*huge_prices=*/false, kOps); }
TEST(GeneratedDifferentialTest, Seed42) { run_generated(42U, /*huge_prices=*/false, kOps); }
TEST(GeneratedDifferentialTest, Seed1337) { run_generated(1337U, /*huge_prices=*/false, kOps); }
TEST(GeneratedDifferentialTest, Seed2024HugePrices) {
  run_generated(2024U, /*huge_prices=*/true, kOps);
}

} // namespace
