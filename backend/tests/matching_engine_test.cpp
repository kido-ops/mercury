#include "mercury/matching_engine.hpp"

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

// ---------------------------------------------------------------------------
// A. Empty book / non-crossing
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, IncomingBidIntoEmptyBookRests) {
  mercury::MatchingEngine engine = fresh();

  const std::vector<mercury::Execution> execs = engine.process(buy(1, 100, 10));

  EXPECT_TRUE(execs.empty());
  EXPECT_EQ(engine.book().order_count(), 1U);
  EXPECT_EQ(engine.book().bid_order_count(), 1U);
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{100}});
  EXPECT_FALSE(engine.book().best_ask().has_value());
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{1}));
  ExpectBookInvariants(engine.book());
}

TEST(MatchingEngineTest, IncomingAskIntoEmptyBookRests) {
  mercury::MatchingEngine engine = fresh();

  const std::vector<mercury::Execution> execs = engine.process(sell(1, 100, 10));

  EXPECT_TRUE(execs.empty());
  EXPECT_EQ(engine.book().ask_order_count(), 1U);
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{100}});
  EXPECT_FALSE(engine.book().best_bid().has_value());
  ExpectBookInvariants(engine.book());
}

TEST(MatchingEngineTest, NonCrossingBuyRests) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 101, 10));

  const std::vector<mercury::Execution> execs = engine.process(buy(2, 100, 5));

  EXPECT_TRUE(execs.empty());
  EXPECT_EQ(engine.book().order_count(), 2U);
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{100}});
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{101}});
  ExpectBookInvariants(engine.book());
}

TEST(MatchingEngineTest, NonCrossingSellRests) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));

  const std::vector<mercury::Execution> execs = engine.process(sell(2, 101, 5));

  EXPECT_TRUE(execs.empty());
  EXPECT_EQ(engine.book().order_count(), 2U);
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{100}});
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{101}});
  ExpectBookInvariants(engine.book());
}

TEST(MatchingEngineTest, NonCrossingProducesNoExecutionsAndFullRest) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 105, 50));

  const std::vector<mercury::Execution> execs = engine.process(buy(2, 100, 30));

  EXPECT_TRUE(execs.empty());
  const mercury::PriceLevel* level = engine.book().bid_level(mercury::Price{100});
  ASSERT_NE(level, nullptr);
  ASSERT_EQ(level->order_count(), 1U);
  EXPECT_EQ(level->front().quantity(), mercury::Quantity{30});
}

// ---------------------------------------------------------------------------
// B. Exact-price crossing
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, BuyMatchesAskAtEqualPrice) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));

  const std::vector<mercury::Execution> execs = engine.process(buy(2, 100, 10));

  const std::vector<mercury::Execution> expected = {ex(1, 2, mercury::Side::Buy, 100, 10)};
  EXPECT_EQ(execs, expected);
  EXPECT_TRUE(engine.book().empty());
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{2}));
  ExpectBookInvariants(engine.book());
}

TEST(MatchingEngineTest, SellMatchesBidAtEqualPrice) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));

  const std::vector<mercury::Execution> execs = engine.process(sell(2, 100, 10));

  const std::vector<mercury::Execution> expected = {ex(1, 2, mercury::Side::Sell, 100, 10)};
  EXPECT_EQ(execs, expected);
  EXPECT_TRUE(engine.book().empty());
  ExpectBookInvariants(engine.book());
}

// ---------------------------------------------------------------------------
// C. Execution price is the resting order's price
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, AggressiveBuyExecutesAtRestingAskPrice) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 50));

  const std::vector<mercury::Execution> execs = engine.process(buy(2, 105, 50));

  ASSERT_EQ(execs.size(), 1U);
  EXPECT_EQ(execs[0].price(), mercury::Price{100}); // resting price, not 105
  EXPECT_EQ(execs[0].quantity(), mercury::Quantity{50});
  EXPECT_TRUE(engine.book().empty());
}

TEST(MatchingEngineTest, AggressiveSellExecutesAtRestingBidPrice) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 50));

  const std::vector<mercury::Execution> execs = engine.process(sell(2, 95, 50));

  ASSERT_EQ(execs.size(), 1U);
  EXPECT_EQ(execs[0].price(), mercury::Price{100}); // resting price, not 95
  EXPECT_TRUE(engine.book().empty());
}

// ---------------------------------------------------------------------------
// D. Full fill removes the resting order, its level, and its id
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, EqualQuantitiesRemoveRestingOrderLevelAndId) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));

  engine.process(buy(2, 100, 10));

  EXPECT_EQ(engine.book().ask_level(mercury::Price{100}), nullptr);
  EXPECT_EQ(engine.book().ask_level_count(), 0U);
  EXPECT_EQ(engine.book().ask_order_count(), 0U);
  EXPECT_FALSE(engine.book().best_ask().has_value());
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));
}

// ---------------------------------------------------------------------------
// E. Incoming partial fill: resting consumed, remainder rests unchanged
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, IncomingRemainderRestsWithOriginalFields) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 101, 40));

  const std::vector<mercury::Execution> execs = engine.process(buy(2, 101, 100));

  const std::vector<mercury::Execution> expected = {ex(1, 2, mercury::Side::Buy, 101, 40)};
  EXPECT_EQ(execs, expected);

  EXPECT_EQ(engine.book().ask_level_count(), 0U);
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));

  const mercury::PriceLevel* level = engine.book().bid_level(mercury::Price{101});
  ASSERT_NE(level, nullptr);
  ASSERT_EQ(level->order_count(), 1U);
  const mercury::Order& remainder = level->front();
  EXPECT_EQ(remainder.id(), mercury::OrderId{2});
  EXPECT_EQ(remainder.side(), mercury::Side::Buy);
  EXPECT_EQ(remainder.price(), mercury::Price{101});
  EXPECT_EQ(remainder.instrument(), mercury::InstrumentId{kInstrument});
  EXPECT_EQ(remainder.quantity(), mercury::Quantity{60});
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{2}));
  ExpectBookInvariants(engine.book());
}

// ---------------------------------------------------------------------------
// F. Resting partial fill: incoming consumed, resting keeps position + qty
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, RestingOrderPartiallyFilledKeepsReducedQtyAndFifoPosition) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 101, 100));
  engine.process(sell(3, 101, 20)); // rests behind #1

  const std::vector<mercury::Execution> execs = engine.process(buy(2, 101, 40));

  const std::vector<mercury::Execution> expected = {ex(1, 2, mercury::Side::Buy, 101, 40)};
  EXPECT_EQ(execs, expected);

  EXPECT_FALSE(engine.book().contains(mercury::OrderId{2})); // fully filled, never rested
  EXPECT_EQ(engine.book().ask_order_count(), 2U);

  const std::vector<IdQty> expected_level = {{1, 60}, {3, 20}}; // #1 still ahead of #3
  EXPECT_EQ(level_pairs(engine.book().ask_level(mercury::Price{101})), expected_level);
  ExpectBookInvariants(engine.book());
}

// ---------------------------------------------------------------------------
// G. FIFO at one price
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, SamePriceExecutesOldestFirst) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 20));
  engine.process(sell(2, 100, 30));
  engine.process(sell(3, 100, 40));

  const std::vector<mercury::Execution> execs = engine.process(buy(10, 100, 35));

  const std::vector<mercury::Execution> expected = {ex(1, 10, mercury::Side::Buy, 100, 20),
                                                    ex(2, 10, mercury::Side::Buy, 100, 15)};
  EXPECT_EQ(execs, expected);

  const std::vector<IdQty> expected_level = {{2, 15}, {3, 40}};
  EXPECT_EQ(level_pairs(engine.book().ask_level(mercury::Price{100})), expected_level);
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{10}));
  ExpectBookInvariants(engine.book());
}

TEST(MatchingEngineTest, PartialFillOfHeadPreservesPriority) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 50));
  engine.process(sell(2, 100, 50));

  const std::vector<mercury::Execution> execs = engine.process(buy(3, 100, 20));

  const std::vector<mercury::Execution> expected = {ex(1, 3, mercury::Side::Buy, 100, 20)};
  EXPECT_EQ(execs, expected);

  const std::vector<IdQty> expected_level = {{1, 30}, {2, 50}};
  EXPECT_EQ(level_pairs(engine.book().ask_level(mercury::Price{100})), expected_level);
  ExpectBookInvariants(engine.book());
}

// ---------------------------------------------------------------------------
// H. Multi-level sweeping
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, BuySweepsAsksLowToHigh) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 20));
  engine.process(sell(2, 101, 30));
  engine.process(sell(3, 102, 50));

  const std::vector<mercury::Execution> execs = engine.process(buy(10, 102, 70));

  const std::vector<mercury::Execution> expected = {ex(1, 10, mercury::Side::Buy, 100, 20),
                                                    ex(2, 10, mercury::Side::Buy, 101, 30),
                                                    ex(3, 10, mercury::Side::Buy, 102, 20)};
  EXPECT_EQ(execs, expected);

  EXPECT_EQ(engine.book().ask_level(mercury::Price{100}), nullptr);
  EXPECT_EQ(engine.book().ask_level(mercury::Price{101}), nullptr);
  const std::vector<IdQty> expected_level = {{3, 30}};
  EXPECT_EQ(level_pairs(engine.book().ask_level(mercury::Price{102})), expected_level);
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{102}});
  EXPECT_FALSE(engine.book().best_bid().has_value()); // taker fully consumed
  ExpectBookInvariants(engine.book());
}

TEST(MatchingEngineTest, SellSweepsBidsHighToLow) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 102, 20));
  engine.process(buy(2, 101, 30));
  engine.process(buy(3, 100, 50));

  const std::vector<mercury::Execution> execs = engine.process(sell(10, 100, 70));

  const std::vector<mercury::Execution> expected = {ex(1, 10, mercury::Side::Sell, 102, 20),
                                                    ex(2, 10, mercury::Side::Sell, 101, 30),
                                                    ex(3, 10, mercury::Side::Sell, 100, 20)};
  EXPECT_EQ(execs, expected);

  const std::vector<IdQty> expected_level = {{3, 30}};
  EXPECT_EQ(level_pairs(engine.book().bid_level(mercury::Price{100})), expected_level);
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{100}});
  ExpectBookInvariants(engine.book());
}

// ---------------------------------------------------------------------------
// I. Limit protection
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, BuyStopsWhenNextAskAboveLimit) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 20));
  engine.process(sell(2, 102, 30));

  const std::vector<mercury::Execution> execs = engine.process(buy(10, 101, 100));

  const std::vector<mercury::Execution> expected = {ex(1, 10, mercury::Side::Buy, 100, 20)};
  EXPECT_EQ(execs, expected);

  const std::vector<IdQty> expected_bid = {{10, 80}};
  EXPECT_EQ(level_pairs(engine.book().bid_level(mercury::Price{101})), expected_bid);
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{101}});
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{102}});
  EXPECT_EQ(engine.book().ask_level(mercury::Price{100}), nullptr);
  ExpectBookInvariants(engine.book());
}

TEST(MatchingEngineTest, SellStopsWhenNextBidBelowLimit) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 20));
  engine.process(buy(2, 98, 30));

  const std::vector<mercury::Execution> execs = engine.process(sell(10, 99, 100));

  const std::vector<mercury::Execution> expected = {ex(1, 10, mercury::Side::Sell, 100, 20)};
  EXPECT_EQ(execs, expected);

  const std::vector<IdQty> expected_ask = {{10, 80}};
  EXPECT_EQ(level_pairs(engine.book().ask_level(mercury::Price{99})), expected_ask);
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{99}});
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{98}});
  ExpectBookInvariants(engine.book());
}

// ---------------------------------------------------------------------------
// J. Duplicate active OrderId
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, DuplicateActiveOrderIdRejectedBeforeMatching) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  const std::string before = describe(engine.book());

  EXPECT_THROW(engine.process(buy(1, 90, 5)), std::invalid_argument); // would not cross anyway
  EXPECT_THROW(engine.process(buy(1, 100, 5)),
               std::invalid_argument); // would cross - still rejected

  EXPECT_EQ(describe(engine.book()), before);
}

TEST(MatchingEngineTest, IdOfFullyFilledRestingOrderBecomesReusable) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(buy(2, 100, 10)); // fills and removes resting #1
  ASSERT_FALSE(engine.book().contains(mercury::OrderId{1}));

  EXPECT_NO_THROW(engine.process(sell(1, 105, 5))); // id 1 free to reuse

  EXPECT_TRUE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{105}});
}

// ---------------------------------------------------------------------------
// K. Wrong instrument
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, WrongInstrumentRejectedBeforeMatching) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  const std::string before = describe(engine.book());

  EXPECT_THROW(engine.process(make(2, mercury::Side::Buy, 100, 10, /*instrument=*/2)),
               std::invalid_argument);

  EXPECT_EQ(describe(engine.book()), before);
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{2}));
}

// ---------------------------------------------------------------------------
// L. Book invariants after a partial multi-level sweep
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, InvariantsHoldAfterMultiLevelPartialSweep) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 20));
  engine.process(sell(2, 101, 30));
  engine.process(sell(3, 102, 50));
  engine.process(buy(4, 98, 15));
  engine.process(buy(5, 97, 25));

  const std::vector<mercury::Execution> execs = engine.process(buy(10, 101, 70));

  const std::vector<mercury::Execution> expected = {ex(1, 10, mercury::Side::Buy, 100, 20),
                                                    ex(2, 10, mercury::Side::Buy, 101, 30)};
  EXPECT_EQ(execs, expected);
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{101}});
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{102}});
  ExpectBookInvariants(engine.book());
}

// ---------------------------------------------------------------------------
// M. Determinism
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, ReplayProducesIdenticalExecutionsAndBook) {
  const auto run = [](mercury::MatchingEngine& engine) {
    std::vector<mercury::Execution> all;
    const std::vector<mercury::Order> sequence = {
        sell(1, 101, 50), sell(2, 102, 40), buy(3, 100, 30), buy(4, 101, 60),
        sell(5, 100, 20), buy(6, 103, 80),  sell(7, 99, 10)};
    for (const mercury::Order& order : sequence) {
      const std::vector<mercury::Execution> execs = engine.process(order);
      all.insert(all.end(), execs.begin(), execs.end());
    }
    return all;
  };

  mercury::MatchingEngine engine_a = fresh();
  mercury::MatchingEngine engine_b = fresh();
  const std::vector<mercury::Execution> execs_a = run(engine_a);
  const std::vector<mercury::Execution> execs_b = run(engine_b);

  EXPECT_EQ(execs_a, execs_b);
  EXPECT_FALSE(execs_a.empty());
  EXPECT_EQ(describe(engine_a.book()), describe(engine_b.book()));
  ExpectBookInvariants(engine_a.book());
}

// ---------------------------------------------------------------------------
// Extra: uncrossed guarantee, aggressor side, no mutation of the input
// ---------------------------------------------------------------------------

TEST(MatchingEngineTest, EqualPriceLiquidityDoesNotRemainAfterProcessing) {
  mercury::MatchingEngine engine = fresh();

  engine.process(sell(1, 100, 10));
  engine.process(buy(2, 100, 10)); // exact match empties the book
  EXPECT_FALSE(engine.book().best_bid().has_value());
  EXPECT_FALSE(engine.book().best_ask().has_value());

  engine.process(sell(3, 100, 10));
  engine.process(buy(4, 100, 4)); // partial: resting #3 keeps 6, taker done
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{100}});
  EXPECT_FALSE(engine.book().best_bid().has_value());
  ExpectBookInvariants(engine.book()); // one-sided, so never "locked"

  engine.process(buy(5, 100, 6)); // clears the rest
  EXPECT_TRUE(engine.book().empty());
}

TEST(MatchingEngineTest, EveryExecutionCarriesTheAggressorSide) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 101, 10));
  const std::vector<mercury::Execution> buy_execs = engine.process(buy(3, 101, 20));
  ASSERT_EQ(buy_execs.size(), 2U);
  for (const mercury::Execution& e : buy_execs) {
    EXPECT_EQ(e.aggressor(), mercury::Side::Buy);
    EXPECT_EQ(e.taker(), mercury::OrderId{3});
  }

  mercury::MatchingEngine engine2 = fresh();
  engine2.process(buy(1, 100, 10));
  engine2.process(buy(2, 99, 10));
  const std::vector<mercury::Execution> sell_execs = engine2.process(sell(3, 99, 20));
  ASSERT_EQ(sell_execs.size(), 2U);
  for (const mercury::Execution& e : sell_execs) {
    EXPECT_EQ(e.aggressor(), mercury::Side::Sell);
  }
}

TEST(MatchingEngineTest, ProcessDoesNotMutateTheIncomingOrder) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 101, 40));

  const mercury::Order incoming = buy(2, 101, 100);
  engine.process(incoming);

  EXPECT_EQ(incoming.id(), mercury::OrderId{2});
  EXPECT_EQ(incoming.side(), mercury::Side::Buy);
  EXPECT_EQ(incoming.price(), mercury::Price{101});
  EXPECT_EQ(incoming.quantity(), mercury::Quantity{100});
  EXPECT_EQ(incoming.instrument(), mercury::InstrumentId{kInstrument});
}

} // namespace
