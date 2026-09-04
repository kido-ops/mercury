#include "mercury/matching_engine.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/order.hpp"
#include "mercury/order_book.hpp"
#include "mercury/price_level.hpp"
#include "mercury/types.hpp"
#include "support/book_testing.hpp"

#include <gtest/gtest.h>

namespace {

using namespace mercury::test_support;

// ===========================================================================
// 3A. Book-structure invariants - each clause checked on representative books
//     through the public const API (no private access).
// ===========================================================================

TEST(BookInvariantTest, EveryRestingOrderCarriesItsInstrumentAndLevelPrice) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  engine.process(buy(2, 100, 20));
  engine.process(buy(3, 99, 5));
  engine.process(sell(4, 105, 7));
  engine.process(sell(5, 106, 9));

  const mercury::OrderBook& book = engine.book();
  book.for_each_bid_level([&](const mercury::PriceLevel& level) {
    for (const mercury::Order& order : level) {
      EXPECT_EQ(order.instrument(), book.instrument());
      EXPECT_EQ(order.price(), level.price());
      EXPECT_EQ(order.side(), mercury::Side::Buy);
    }
  });
  book.for_each_ask_level([&](const mercury::PriceLevel& level) {
    for (const mercury::Order& order : level) {
      EXPECT_EQ(order.instrument(), book.instrument());
      EXPECT_EQ(order.price(), level.price());
      EXPECT_EQ(order.side(), mercury::Side::Sell);
    }
  });
  ExpectBookInvariants(book);
}

TEST(BookInvariantTest, RestingIdsAreUniqueAndMatchOrderCount) {
  mercury::MatchingEngine engine = fresh();
  for (std::uint64_t id = 1; id <= 6; ++id) {
    engine.process(buy(id, 100 - static_cast<std::int64_t>(id % 3), 10));
  }
  engine.process(sell(100, 130, 4));

  std::vector<mercury::OrderId> ids = collect_resting_ids(engine.book());
  EXPECT_EQ(ids.size(), engine.book().order_count());
  std::ranges::sort(ids);
  EXPECT_TRUE(std::ranges::adjacent_find(ids) == ids.end());
  for (const mercury::OrderId id : ids) {
    EXPECT_TRUE(engine.book().contains(id));
  }
}

TEST(BookInvariantTest, BestPriceAgreesWithFirstVisibleLevelAndEmptiness) {
  mercury::MatchingEngine engine = fresh();
  EXPECT_FALSE(engine.book().best_bid().has_value());
  EXPECT_EQ(engine.book().bid_level_count(), 0U);

  engine.process(buy(1, 100, 10));
  engine.process(buy(2, 102, 10));
  engine.process(buy(3, 98, 10));

  std::optional<mercury::Price> first_bid;
  engine.book().for_each_bid_level([&](const mercury::PriceLevel& level) {
    if (!first_bid.has_value()) {
      first_bid = level.price();
    }
  });
  EXPECT_EQ(engine.book().best_bid(), first_bid);
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{102}});

  // Cancelling the best recomputes it from the next visible level.
  ASSERT_TRUE(engine.cancel(mercury::OrderId{2}));
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{100}});
  ExpectBookInvariants(engine.book());
}

TEST(BookInvariantTest, LevelCountsAndTotalsMatchWhatIsVisited) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 11));
  engine.process(sell(2, 100, 9));
  engine.process(sell(3, 101, 30));
  engine.process(sell(4, 103, 40));

  std::size_t visited_levels = 0;
  engine.book().for_each_ask_level([&](const mercury::PriceLevel& level) {
    ++visited_levels;
    mercury::Quantity::value_type sum = 0;
    std::size_t orders = 0;
    for (const mercury::Order& order : level) {
      sum += order.quantity().value();
      ++orders;
    }
    EXPECT_EQ(sum, level.total_quantity());
    EXPECT_EQ(orders, level.order_count());
  });
  EXPECT_EQ(visited_levels, engine.book().ask_level_count());
  EXPECT_EQ(engine.book().ask_level(mercury::Price{100})->total_quantity(), 20);
}

TEST(BookInvariantTest, FullConsumptionLeavesNoEmptyLevel) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 101, 10));

  engine.process(buy(3, 100, 10)); // consumes the whole 100 level

  EXPECT_EQ(engine.book().ask_level(mercury::Price{100}), nullptr);
  EXPECT_EQ(engine.book().ask_level_count(), 1U);
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{101}});
  ExpectBookInvariants(engine.book());
}

// ===========================================================================
// 3B. Self-contained execution invariants (ExpectExecutionInvariants).
// ===========================================================================

TEST(ExecutionInvariantTest, HoldOverAMultiLevelSweep) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 20));
  engine.process(sell(2, 101, 30));
  engine.process(sell(3, 102, 50));

  const mercury::Order incoming = buy(10, 102, 70);
  const std::vector<mercury::Execution> execs = engine.process(incoming);

  ExpectExecutionInvariants(execs, incoming, engine.book());
  ASSERT_EQ(execs.size(), 3U);
  EXPECT_EQ(execs[0].price(), mercury::Price{100});
  EXPECT_EQ(execs[1].price(), mercury::Price{101});
  EXPECT_EQ(execs[2].price(), mercury::Price{102});
  ExpectBookInvariants(engine.book());
}

TEST(ExecutionInvariantTest, HoldWhenIncomingCrossesPartiallyAndRests) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 30));

  const mercury::Order incoming = buy(2, 100, 80);
  const std::vector<mercury::Execution> execs = engine.process(incoming);

  ExpectExecutionInvariants(execs, incoming, engine.book()); // conservation: 30 + 50 == 80
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{2}));
  ExpectBookInvariants(engine.book());
}

TEST(ExecutionInvariantTest, HoldForANonCrossingRest) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 105, 10));

  const mercury::Order incoming = buy(2, 100, 25);
  const std::vector<mercury::Execution> execs = engine.process(incoming);

  EXPECT_TRUE(execs.empty());
  ExpectExecutionInvariants(execs, incoming, engine.book()); // 0 + 25 == 25
  ExpectBookInvariants(engine.book());
}

// ===========================================================================
// 3B. Transition invariants (ExpectMakerTransitions) on tiny hand-built books.
// ===========================================================================

TEST(MakerTransitionTest, FullAndPartialConsumeAtOnePrice) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 20));
  engine.process(sell(2, 100, 30));

  const BookSnapshot before = snapshot_book(engine.book());
  const mercury::Order incoming = buy(9, 100, 35);
  const std::vector<mercury::Execution> execs = engine.process(incoming);

  ExpectMakerTransitions(before, execs, engine.book());

  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));
  ASSERT_NE(engine.book().ask_level(mercury::Price{100}), nullptr);
  EXPECT_EQ(engine.book().ask_level(mercury::Price{100})->front().id(), mercury::OrderId{2});
  EXPECT_EQ(engine.book().ask_level(mercury::Price{100})->front().quantity(),
            mercury::Quantity{15});
}

TEST(MakerTransitionTest, FifoVictimOrderIsAPrefixOfThePreOpQueue) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 100, 10));
  engine.process(sell(3, 100, 10)); // #3 must remain untouched

  const BookSnapshot before = snapshot_book(engine.book());
  const mercury::Order incoming = buy(9, 100, 15);
  const std::vector<mercury::Execution> execs = engine.process(incoming);

  ExpectMakerTransitions(before, execs, engine.book());
  ASSERT_EQ(execs.size(), 2U);
  EXPECT_EQ(execs[0].maker(), mercury::OrderId{1});
  EXPECT_EQ(execs[1].maker(), mercury::OrderId{2});
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{3}));
}

// ===========================================================================
// 8. Edge / invalid-input and arithmetic-boundary tests.
// ===========================================================================

TEST(EdgeInputTest, WrongInstrumentIsRejectedAndInvariantsHold) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  const std::string before = describe(engine.book());

  EXPECT_THROW(engine.process(make(2, mercury::Side::Buy, 100, 10, /*instrument=*/2)),
               std::invalid_argument);

  EXPECT_EQ(describe(engine.book()), before);
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{2}));
  ExpectBookInvariants(engine.book());
}

TEST(EdgeInputTest, DuplicateActiveIdIsRejectedAndInvariantsHold) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  const std::string before = describe(engine.book());

  EXPECT_THROW(engine.process(buy(1, 100, 5)), std::invalid_argument); // would have crossed

  EXPECT_EQ(describe(engine.book()), before);
  ExpectBookInvariants(engine.book());
}

TEST(EdgeInputTest, ReplaceCannotChangeTheInstrument) {
  // replace() has no InstrumentId parameter, so an instrument change is not
  // expressible; a replacement always keeps the engine's instrument.
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{1}, mercury::Price{103}, mercury::Quantity{40}).has_value());

  ASSERT_NE(engine.book().bid_level(mercury::Price{103}), nullptr);
  EXPECT_EQ(engine.book().bid_level(mercury::Price{103})->front().instrument(),
            engine.book().instrument());
}

TEST(EdgeInputTest, UnknownIdCancelAndReplaceAreNoOps) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  const std::string before = describe(engine.book());

  EXPECT_FALSE(engine.cancel(mercury::OrderId{999}));
  EXPECT_FALSE(
      engine.replace(mercury::OrderId{999}, mercury::Price{100}, mercury::Quantity{5}).has_value());

  EXPECT_EQ(describe(engine.book()), before);
  ExpectBookInvariants(engine.book());
}

TEST(ArithmeticBoundaryTest, MinimumPriceAndQuantityRoundTrip) {
  mercury::MatchingEngine engine = fresh();

  engine.process(sell(1, 1, 1));
  engine.process(sell(2, 1, 1));
  const mercury::Order incoming = buy(3, 1, 1);
  const std::vector<mercury::Execution> execs = engine.process(incoming);

  const std::vector<mercury::Execution> expected = {ex(1, 3, mercury::Side::Buy, 1, 1)};
  EXPECT_EQ(execs, expected);
  ExpectExecutionInvariants(execs, incoming, engine.book());

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{2}, mercury::Price{2}, mercury::Quantity{1}).has_value());
  EXPECT_TRUE(engine.cancel(mercury::OrderId{2}));
  EXPECT_TRUE(engine.book().empty());
  ExpectBookInvariants(engine.book());
}

TEST(ArithmeticBoundaryTest, LargeValidPricesCompareAndMatchSafely) {
  constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
  constexpr std::int64_t kQty = 1'000'000'000; // 1e9, far below the int64 ceiling

  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, kMax - 1, kQty));
  engine.process(sell(2, kMax, kQty));

  const mercury::Order incoming = buy(3, kMax, 2 * kQty);
  const std::vector<mercury::Execution> execs = engine.process(incoming);

  ExpectExecutionInvariants(execs, incoming, engine.book());
  ASSERT_EQ(execs.size(), 2U);
  EXPECT_EQ(execs[0].price(), mercury::Price{kMax - 1});
  EXPECT_EQ(execs[1].price(), mercury::Price{kMax});
  EXPECT_TRUE(engine.book().empty());

  // A limit just below the top of the range does not cross.
  mercury::MatchingEngine engine2 = fresh();
  engine2.process(sell(1, kMax, kQty));
  EXPECT_TRUE(engine2.process(buy(2, kMax - 2, kQty)).empty());
  EXPECT_EQ(engine2.book().best_bid(), std::optional<mercury::Price>{mercury::Price{kMax - 2}});
  ExpectBookInvariants(engine2.book());
}

TEST(ArithmeticBoundaryTest, LargeButSafeLevelTotalDoesNotOverflow) {
  // PriceLevel::total_quantity() sums int64 with no cap (documented risk in
  // ADR 0006). This exercises a realistic large regime: 10 x 1e14 == 1e15,
  // ~9200x below INT64_MAX, so no overflow and the sum is exact. Runs under
  // UBSan in the sanitizer job.
  constexpr std::int64_t kBig = 100'000'000'000'000; // 1e14

  mercury::MatchingEngine engine = fresh();
  for (std::uint64_t id = 1; id <= 10; ++id) {
    engine.process(sell(id, 100, kBig));
  }

  const mercury::PriceLevel* level = engine.book().ask_level(mercury::Price{100});
  ASSERT_NE(level, nullptr);
  EXPECT_EQ(level->total_quantity(), 10 * kBig); // 1e15, exact
  EXPECT_EQ(level->order_count(), 10U);
  ExpectBookInvariants(engine.book());
}

} // namespace
