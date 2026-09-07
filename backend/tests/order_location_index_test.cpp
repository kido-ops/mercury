#include "mercury/matching_engine.hpp"

#include <cstdint>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/order.hpp"
#include "mercury/order_book.hpp"
#include "mercury/price_level.hpp"
#include "mercury/types.hpp"
#include "support/book_testing.hpp"

#include <gtest/gtest.h>

// Phase 2C: targeted tests for OrderBook's location index
// (docs/decisions/0009-order-location-index.md). assert_index_consistent()
// itself lives in support/book_testing.hpp, folded into ExpectBookInvariants
// so the whole suite checks it for free; the tests here additionally call it
// directly after each mutation for a tighter failure signal.

namespace {

using namespace mercury::test_support;

TEST(OrderLocationIndexTest, IndexAgreesWithBookAfterEachAdd) {
  mercury::MatchingEngine engine = fresh();
  assert_index_consistent(engine.book());

  engine.process(buy(1, 100, 10));
  assert_index_consistent(engine.book());
  engine.process(buy(2, 100, 20)); // same level
  assert_index_consistent(engine.book());
  engine.process(buy(3, 99, 5)); // new level
  assert_index_consistent(engine.book());
  engine.process(sell(4, 105, 7)); // new side
  assert_index_consistent(engine.book());
}

TEST(OrderLocationIndexTest, NoStaleEntryAfterFullFill) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  assert_index_consistent(engine.book());

  const std::vector<mercury::Execution> fills = engine.process(buy(2, 100, 10));
  ASSERT_EQ(fills.size(), 1U);
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{2}));
  assert_index_consistent(engine.book());
}

TEST(OrderLocationIndexTest, NoStaleEntryAfterCancel) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  engine.process(buy(2, 100, 20));
  engine.process(buy(3, 100, 30));
  assert_index_consistent(engine.book());

  ASSERT_TRUE(engine.cancel(mercury::OrderId{2})); // middle of the level
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{2}));
  assert_index_consistent(engine.book());

  ASSERT_TRUE(engine.cancel(mercury::OrderId{1})); // now-front
  ASSERT_TRUE(engine.cancel(mercury::OrderId{3})); // last survivor: level erased
  EXPECT_TRUE(engine.book().empty());
  assert_index_consistent(engine.book());
}

TEST(OrderLocationIndexTest, ReplaceUpdatesIndexCorrectly) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  assert_index_consistent(engine.book());

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{1}, mercury::Price{100}, mercury::Quantity{40}).has_value());
  assert_index_consistent(engine.book());

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{1}, mercury::Price{95}, mercury::Quantity{40}).has_value());
  assert_index_consistent(engine.book());
}

TEST(OrderLocationIndexTest, SamePriceDecreasePreservesFifoAndIndex) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 30));
  engine.process(buy(2, 100, 50));
  assert_index_consistent(engine.book());

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{1}, mercury::Price{100}, mercury::Quantity{10}).has_value());
  assert_index_consistent(engine.book());

  const mercury::PriceLevel* level = engine.book().bid_level(mercury::Price{100});
  ASSERT_NE(level, nullptr);
  ASSERT_EQ(level->order_count(), 2U);
  EXPECT_EQ(level->begin()->id(), mercury::OrderId{1}) << "downsize must keep its FIFO slot";
}

TEST(OrderLocationIndexTest, SamePriceIncreaseLosesFifoIndexRelocates) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  engine.process(buy(2, 100, 20));
  assert_index_consistent(engine.book());

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{1}, mercury::Price{100}, mercury::Quantity{999}).has_value());
  assert_index_consistent(engine.book());

  const mercury::PriceLevel* level = engine.book().bid_level(mercury::Price{100});
  ASSERT_NE(level, nullptr);
  ASSERT_EQ(level->order_count(), 2U);
  EXPECT_EQ(level->begin()->id(), mercury::OrderId{2})
      << "same-price increase must lose FIFO priority";
}

TEST(OrderLocationIndexTest, PriceChangeReplaceRelocatesIndex) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  engine.process(buy(2, 99, 10));
  assert_index_consistent(engine.book());

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{1}, mercury::Price{98}, mercury::Quantity{10}).has_value());
  EXPECT_EQ(engine.book().bid_level(mercury::Price{100}), nullptr)
      << "old, now-empty level must be gone";
  ASSERT_NE(engine.book().bid_level(mercury::Price{98}), nullptr);
  assert_index_consistent(engine.book());
}

TEST(OrderLocationIndexTest, PartialFillKeepsIndexValid) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 500));
  assert_index_consistent(engine.book());

  const std::vector<mercury::Execution> fills = engine.process(buy(2, 100, 50));
  ASSERT_EQ(fills.size(), 1U);
  ASSERT_TRUE(engine.book().contains(mercury::OrderId{1}));
  assert_index_consistent(engine.book());

  // The reduced maker must still be cancellable/replaceable through the index.
  ASSERT_TRUE(engine.cancel(mercury::OrderId{1}));
  assert_index_consistent(engine.book());
}

TEST(OrderLocationIndexTest, CompleteMatchRemovesIndexEntry) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));

  const std::vector<mercury::Execution> fills = engine.process(buy(2, 100, 10));
  ASSERT_EQ(fills.size(), 1U);
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_EQ(engine.book().bid_level(mercury::Price{100}), nullptr);
  EXPECT_EQ(engine.book().ask_level(mercury::Price{100}), nullptr);
  assert_index_consistent(engine.book());
}

TEST(OrderLocationIndexTest, ReusedOrderIdWorksAfterFullRemoval) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  ASSERT_TRUE(engine.cancel(mercury::OrderId{1}));
  assert_index_consistent(engine.book());

  engine.process(sell(1, 105, 20)); // same id, reused
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{1}));
  assert_index_consistent(engine.book());
}

TEST(OrderLocationIndexTest, MultiLevelSweepLeavesIndexConsistent) {
  mercury::MatchingEngine engine = fresh();
  for (std::uint64_t i = 0; i < 20; ++i) {
    engine.process(sell(i + 1, 100 + static_cast<std::int64_t>(i), 10));
  }
  assert_index_consistent(engine.book());

  const std::vector<mercury::Execution> fills = engine.process(buy(1000, 119, 200));
  ASSERT_EQ(fills.size(), 20U) << "sweep must clear all 20 levels";
  EXPECT_TRUE(engine.book().empty());
  assert_index_consistent(engine.book());
}

} // namespace
