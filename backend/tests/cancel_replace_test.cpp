#include "mercury/matching_engine.hpp"

#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/order.hpp"
#include "mercury/order_book.hpp"
#include "mercury/price_level.hpp"
#include "mercury/types.hpp"

#include <gtest/gtest.h>

// cancel() and replace() must be usable without inspecting their result only by
// an explicit (void) cast; the [[nodiscard]] contract is part of the API.
static_assert(
    noexcept(std::declval<mercury::MatchingEngine&>().cancel(std::declval<mercury::OrderId>())),
    "MatchingEngine::cancel must be noexcept");

namespace {

constexpr std::uint32_t kInstrument = 1;

mercury::Order make(std::uint64_t id, mercury::Side side, std::int64_t price, std::int64_t quantity,
                    std::uint32_t instrument = kInstrument) {
  return mercury::Order{mercury::OrderId{id}, mercury::InstrumentId{instrument}, side,
                        mercury::Price{price}, mercury::Quantity{quantity}};
}

mercury::Order buy(std::uint64_t id, std::int64_t price, std::int64_t quantity) {
  return make(id, mercury::Side::Buy, price, quantity);
}

mercury::Order sell(std::uint64_t id, std::int64_t price, std::int64_t quantity) {
  return make(id, mercury::Side::Sell, price, quantity);
}

mercury::Execution ex(std::uint64_t maker, std::uint64_t taker, mercury::Side aggressor,
                      std::int64_t price, std::int64_t quantity) {
  return mercury::Execution{mercury::InstrumentId{kInstrument},
                            mercury::OrderId{maker},
                            mercury::OrderId{taker},
                            aggressor,
                            mercury::Price{price},
                            mercury::Quantity{quantity}};
}

using IdQty = std::pair<std::uint64_t, std::int64_t>;

std::vector<IdQty> level_pairs(const mercury::PriceLevel* level) {
  std::vector<IdQty> out;
  if (level != nullptr) {
    for (const mercury::Order& order : *level) {
      out.emplace_back(order.id().value(), order.quantity().value());
    }
  }
  return out;
}

// A stable textual view of the resting book, built only from public accessors.
std::string describe(const mercury::OrderBook& book) {
  std::ostringstream out;
  out << "n=" << book.order_count() << " nb=" << book.bid_order_count()
      << " na=" << book.ask_order_count() << " lb=" << book.bid_level_count()
      << " la=" << book.ask_level_count();

  out << " bb=";
  if (const std::optional<mercury::Price> bb = book.best_bid(); bb.has_value()) {
    out << bb->ticks();
  } else {
    out << '-';
  }
  out << " ba=";
  if (const std::optional<mercury::Price> ba = book.best_ask(); ba.has_value()) {
    out << ba->ticks();
  } else {
    out << '-';
  }

  const auto dump = [&out](char tag, const mercury::PriceLevel& level) {
    out << ' ' << tag << level.price().ticks() << '(';
    for (const mercury::Order& order : level) {
      out << order.id().value() << ':' << order.quantity().value() << ',';
    }
    out << ')';
  };
  book.for_each_bid_level([&](const mercury::PriceLevel& level) { dump('B', level); });
  book.for_each_ask_level([&](const mercury::PriceLevel& level) { dump('A', level); });
  return out.str();
}

// Every structural invariant the engine promises after a mutating call.
void ExpectBookInvariants(const mercury::OrderBook& book) {
  std::size_t bid_orders = 0;
  bool have_prev = false;
  std::int64_t prev_ticks = 0;
  book.for_each_bid_level([&](const mercury::PriceLevel& level) {
    EXPECT_GT(level.order_count(), 0U) << "empty bid level";
    if (have_prev) {
      EXPECT_GT(prev_ticks, level.price().ticks()) << "bid levels not strictly descending";
    }
    prev_ticks = level.price().ticks();
    have_prev = true;
    for (const mercury::Order& order : level) {
      EXPECT_GT(order.quantity().value(), 0) << "non-positive resting quantity";
      EXPECT_TRUE(book.contains(order.id())) << "resting id not active: " << order.id().value();
      ++bid_orders;
    }
  });

  std::size_t ask_orders = 0;
  have_prev = false;
  book.for_each_ask_level([&](const mercury::PriceLevel& level) {
    EXPECT_GT(level.order_count(), 0U) << "empty ask level";
    if (have_prev) {
      EXPECT_LT(prev_ticks, level.price().ticks()) << "ask levels not strictly ascending";
    }
    prev_ticks = level.price().ticks();
    have_prev = true;
    for (const mercury::Order& order : level) {
      EXPECT_GT(order.quantity().value(), 0) << "non-positive resting quantity";
      EXPECT_TRUE(book.contains(order.id())) << "resting id not active: " << order.id().value();
      ++ask_orders;
    }
  });

  EXPECT_EQ(bid_orders, book.bid_order_count());
  EXPECT_EQ(ask_orders, book.ask_order_count());
  EXPECT_EQ(bid_orders + ask_orders, book.order_count());

  if (book.best_bid().has_value() && book.best_ask().has_value()) {
    EXPECT_LT(book.best_bid(), book.best_ask()) << "book left crossed or locked";
  }
}

mercury::MatchingEngine fresh() {
  return mercury::MatchingEngine{mercury::InstrumentId{kInstrument}};
}

const mercury::PriceLevel* ask_at(const mercury::MatchingEngine& engine, std::int64_t price) {
  return engine.book().ask_level(mercury::Price{price});
}
const mercury::PriceLevel* bid_at(const mercury::MatchingEngine& engine, std::int64_t price) {
  return engine.book().bid_level(mercury::Price{price});
}

// replace() returns std::optional<std::vector<Execution>>. Tests compare the
// whole optional against an expected one - that asserts "applied" and the exact
// executions in a single check, and avoids an unchecked-optional-access on *.
using Execs = std::vector<mercury::Execution>;
using ReplaceResult = std::optional<Execs>;

ReplaceResult applied(Execs executions) { return ReplaceResult{std::move(executions)}; }

// ===========================================================================
// Cancellation
// ===========================================================================

// C1 --------------------------------------------------------------------------
TEST(CancelTest, CancelOnlyRestingBidEmptiesTheBook) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{1}));

  EXPECT_TRUE(engine.book().empty());
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_EQ(engine.book().bid_order_count(), 0U);
  EXPECT_EQ(engine.book().order_count(), 0U);
  EXPECT_FALSE(engine.book().best_bid().has_value());
  ExpectBookInvariants(engine.book());
}

// C2 --------------------------------------------------------------------------
TEST(CancelTest, CancelOnlyRestingAskEmptiesTheBook) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{1}));

  EXPECT_TRUE(engine.book().empty());
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_EQ(engine.book().ask_order_count(), 0U);
  EXPECT_FALSE(engine.book().best_ask().has_value());
  ExpectBookInvariants(engine.book());
}

// C3 --------------------------------------------------------------------------
TEST(CancelTest, CancelHeadOfALevelKeepsTheRestInOrder) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 100, 20));
  engine.process(sell(3, 100, 30));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{1}));

  const std::vector<IdQty> expected = {{2, 20}, {3, 30}};
  EXPECT_EQ(level_pairs(ask_at(engine, 100)), expected);
  EXPECT_EQ(engine.book().ask_order_count(), 2U);
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{100}});
  ExpectBookInvariants(engine.book());
}

// C4 --------------------------------------------------------------------------
TEST(CancelTest, CancelMiddleOfALevelClosesTheGap) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 100, 20));
  engine.process(sell(3, 100, 30));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{2}));

  const std::vector<IdQty> expected = {{1, 10}, {3, 30}};
  EXPECT_EQ(level_pairs(ask_at(engine, 100)), expected);
  ExpectBookInvariants(engine.book());
}

// C5 --------------------------------------------------------------------------
TEST(CancelTest, CancelTailOfALevel) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 100, 20));
  engine.process(sell(3, 100, 30));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{3}));

  const std::vector<IdQty> expected = {{1, 10}, {2, 20}};
  EXPECT_EQ(level_pairs(ask_at(engine, 100)), expected);
  ExpectBookInvariants(engine.book());
}

// C6 --------------------------------------------------------------------------
TEST(CancelTest, CancelFromMultiLevelBookLeavesEverythingElseUntouched) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 101, 20));
  engine.process(sell(3, 102, 30));
  engine.process(buy(4, 99, 5));
  engine.process(buy(5, 98, 15));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{2}));

  EXPECT_EQ(ask_at(engine, 101), nullptr);
  EXPECT_EQ(engine.book().ask_level_count(), 2U);
  EXPECT_EQ(engine.book().ask_order_count(), 2U);
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{100}});
  // Bid side entirely undisturbed.
  EXPECT_EQ(engine.book().bid_order_count(), 2U);
  EXPECT_EQ(engine.book().bid_level_count(), 2U);
  EXPECT_EQ(level_pairs(bid_at(engine, 99)), (std::vector<IdQty>{{4, 5}}));
  EXPECT_EQ(level_pairs(bid_at(engine, 98)), (std::vector<IdQty>{{5, 15}}));
  ExpectBookInvariants(engine.book());
}

// C7 --------------------------------------------------------------------------
TEST(CancelTest, CancelLastOrderAtAPriceErasesTheLevel) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 101, 20));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{1}));

  EXPECT_EQ(ask_at(engine, 100), nullptr);
  EXPECT_EQ(engine.book().ask_level_count(), 1U);
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{101}});
  ExpectBookInvariants(engine.book());
}

// C8 --------------------------------------------------------------------------
TEST(CancelTest, CancelBestBidPromotesTheNextLevel) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  engine.process(buy(2, 99, 10));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{1}));

  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{99}});
  ExpectBookInvariants(engine.book());
}

// C9 --------------------------------------------------------------------------
TEST(CancelTest, CancelBestAskPromotesTheNextLevel) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 101, 10));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{1}));

  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{101}});
  ExpectBookInvariants(engine.book());
}

// C10 -------------------------------------------------------------------------
TEST(CancelTest, CancelUnknownIdIsANoOp) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  const std::string before = describe(engine.book());

  EXPECT_FALSE(engine.cancel(mercury::OrderId{999}));

  EXPECT_EQ(describe(engine.book()), before);
  ExpectBookInvariants(engine.book());
}

// C11 -------------------------------------------------------------------------
TEST(CancelTest, CancelAlreadyFilledIdIsANoOp) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(buy(2, 100, 10)); // fills and removes resting #1; #2 never rests
  const std::string before = describe(engine.book());

  EXPECT_FALSE(engine.cancel(mercury::OrderId{1}));
  EXPECT_FALSE(engine.cancel(mercury::OrderId{2}));

  EXPECT_EQ(describe(engine.book()), before);
}

// C12 -------------------------------------------------------------------------
TEST(CancelTest, CancelledIdIsFreeToReuse) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  ASSERT_TRUE(engine.cancel(mercury::OrderId{1}));

  EXPECT_NO_THROW(engine.process(buy(1, 105, 5)));

  EXPECT_TRUE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{105}});
  ExpectBookInvariants(engine.book());
}

// C13 -------------------------------------------------------------------------
TEST(CancelTest, CancelDoesNotDisturbFifoOfSurvivors) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 100, 10));
  engine.process(sell(3, 100, 10));
  engine.process(sell(4, 100, 10));

  ASSERT_TRUE(engine.cancel(mercury::OrderId{2}));

  const std::vector<mercury::Execution> execs = engine.process(buy(10, 100, 30));
  const std::vector<mercury::Execution> expected = {ex(1, 10, mercury::Side::Buy, 100, 10),
                                                    ex(3, 10, mercury::Side::Buy, 100, 10),
                                                    ex(4, 10, mercury::Side::Buy, 100, 10)};
  EXPECT_EQ(execs, expected);
  EXPECT_TRUE(engine.book().empty());
}

// C14 -------------------------------------------------------------------------
TEST(CancelTest, InvariantsHoldAfterSeveralCancelsOnAMixedBook) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(sell(2, 101, 20));
  engine.process(sell(3, 101, 30));
  engine.process(sell(4, 102, 40));
  engine.process(buy(5, 99, 10));
  engine.process(buy(6, 98, 20));
  engine.process(buy(7, 98, 25));

  ASSERT_TRUE(engine.cancel(mercury::OrderId{2}));
  ExpectBookInvariants(engine.book());
  ASSERT_TRUE(engine.cancel(mercury::OrderId{1}));
  ExpectBookInvariants(engine.book());
  ASSERT_TRUE(engine.cancel(mercury::OrderId{7}));
  ExpectBookInvariants(engine.book());

  EXPECT_EQ(engine.book().ask_order_count(), 2U);
  EXPECT_EQ(engine.book().bid_order_count(), 2U);
  EXPECT_EQ(engine.book().order_count(), 4U);
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{101}});
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{99}});
  EXPECT_EQ(level_pairs(ask_at(engine, 101)), (std::vector<IdQty>{{3, 30}}));
  EXPECT_EQ(level_pairs(bid_at(engine, 98)), (std::vector<IdQty>{{6, 20}}));
}

// C15 -------------------------------------------------------------------------
TEST(CancelTest, ProcessAndCancelReplayIsDeterministic) {
  const auto run = [](mercury::MatchingEngine& engine) {
    engine.process(sell(1, 101, 50));
    engine.process(sell(2, 102, 40));
    engine.process(buy(3, 100, 30));
    engine.process(buy(4, 99, 60));
    (void)engine.cancel(mercury::OrderId{2});
    (void)engine.cancel(mercury::OrderId{3});
    engine.process(sell(5, 99, 20));
    (void)engine.cancel(mercury::OrderId{999});
  };

  mercury::MatchingEngine engine_a = fresh();
  mercury::MatchingEngine engine_b = fresh();
  run(engine_a);
  run(engine_b);

  EXPECT_EQ(describe(engine_a.book()), describe(engine_b.book()));
  ExpectBookInvariants(engine_a.book());
}

// C16 -------------------------------------------------------------------------
TEST(CancelTest, CancelReturnContract) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));

  EXPECT_TRUE(engine.cancel(mercury::OrderId{1}));  // a real removal
  EXPECT_FALSE(engine.cancel(mercury::OrderId{1})); // already gone
  EXPECT_FALSE(engine.cancel(mercury::OrderId{2})); // never seen
  // cancel() itself is noexcept (asserted at namespace scope with a
  // non-throwing argument expression); only OrderId{0} construction can throw.
}

// ===========================================================================
// Modify / replace
// ===========================================================================

// R1 --------------------------------------------------------------------------
TEST(ReplaceTest, SamePriceDecreaseKeepsFifoSlot) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 50));
  engine.process(sell(2, 100, 50));

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{1}, mercury::Price{100}, mercury::Quantity{30});

  EXPECT_EQ(execs, applied({}));
  EXPECT_EQ(level_pairs(ask_at(engine, 100)), (std::vector<IdQty>{{1, 30}, {2, 50}}));
  EXPECT_EQ(engine.book().ask_order_count(), 2U);
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{1}));
  ExpectBookInvariants(engine.book());
}

// R2 --------------------------------------------------------------------------
TEST(ReplaceTest, SamePriceIncreaseGoesToBackOfLevel) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 50));
  engine.process(sell(2, 100, 50));

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{1}, mercury::Price{100}, mercury::Quantity{80});

  EXPECT_EQ(execs, applied({}));
  EXPECT_EQ(level_pairs(ask_at(engine, 100)), (std::vector<IdQty>{{2, 50}, {1, 80}}));
  EXPECT_EQ(engine.book().ask_order_count(), 2U);
  ExpectBookInvariants(engine.book());
}

// R3 --------------------------------------------------------------------------
TEST(ReplaceTest, NoOpReplaceLeavesTheLevelUnchanged) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 50));
  engine.process(sell(2, 100, 50));
  const std::string before = describe(engine.book());

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{1}, mercury::Price{100}, mercury::Quantity{50});

  EXPECT_EQ(execs, applied({}));
  EXPECT_EQ(describe(engine.book()), before);
  ExpectBookInvariants(engine.book());
}

// R4 --------------------------------------------------------------------------
TEST(ReplaceTest, PriceChangeWhenAloneAtOldPriceMovesTheLevel) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 50));
  engine.process(sell(2, 102, 10));

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{1}, mercury::Price{101}, mercury::Quantity{50});

  EXPECT_EQ(execs, applied({}));
  EXPECT_EQ(ask_at(engine, 100), nullptr);
  EXPECT_EQ(level_pairs(ask_at(engine, 101)), (std::vector<IdQty>{{1, 50}}));
  EXPECT_EQ(engine.book().order_count(), 2U);
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{101}});
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{1}));
  ExpectBookInvariants(engine.book());
}

// R5 --------------------------------------------------------------------------
TEST(ReplaceTest, PriceChangeIntoExistingLevelLandsAtTheBack) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 50));
  engine.process(sell(2, 101, 20));
  engine.process(sell(3, 101, 30));

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{1}, mercury::Price{101}, mercury::Quantity{50});

  EXPECT_EQ(execs, applied({}));
  EXPECT_EQ(ask_at(engine, 100), nullptr);
  EXPECT_EQ(level_pairs(ask_at(engine, 101)), (std::vector<IdQty>{{2, 20}, {3, 30}, {1, 50}}));
  ExpectBookInvariants(engine.book());
}

// R6 --------------------------------------------------------------------------
TEST(ReplaceTest, MoreAggressiveReplaceCrossesAndFullyExecutes) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(10, 99, 50));
  engine.process(sell(20, 100, 50));

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{10}, mercury::Price{101}, mercury::Quantity{50});

  EXPECT_EQ(execs, applied({ex(20, 10, mercury::Side::Buy, 100, 50)}));
  EXPECT_TRUE(engine.book().empty());
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{10}));
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{20}));
  ExpectBookInvariants(engine.book());
}

// R7 --------------------------------------------------------------------------
TEST(ReplaceTest, MoreAggressiveReplaceCrossesPartiallyThenRestsRemainder) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(10, 99, 50));
  engine.process(sell(20, 100, 30));

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{10}, mercury::Price{101}, mercury::Quantity{50});

  EXPECT_EQ(execs, applied({ex(20, 10, mercury::Side::Buy, 100, 30)}));

  ASSERT_NE(bid_at(engine, 101), nullptr);
  const mercury::Order& remainder = bid_at(engine, 101)->front();
  EXPECT_EQ(remainder.id(), mercury::OrderId{10});
  EXPECT_EQ(remainder.side(), mercury::Side::Buy);
  EXPECT_EQ(remainder.price(), mercury::Price{101});
  EXPECT_EQ(remainder.quantity(), mercury::Quantity{20});
  EXPECT_EQ(remainder.instrument(), mercury::InstrumentId{kInstrument});
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{10}));
  EXPECT_FALSE(engine.book().best_ask().has_value());
  ExpectBookInvariants(engine.book());
}

// R8 --------------------------------------------------------------------------
TEST(ReplaceTest, LessAggressiveReplaceJustReRests) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{1}, mercury::Price{98}, mercury::Quantity{10});

  EXPECT_EQ(execs, applied({}));
  EXPECT_EQ(bid_at(engine, 100), nullptr);
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{98}});
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{1}));
  ExpectBookInvariants(engine.book());
}

// R9 --------------------------------------------------------------------------
TEST(ReplaceTest, ReplacementThatFullyExecutesLeavesIdInactive) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(buy(2, 99, 10));

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{2}, mercury::Price{100}, mercury::Quantity{10});

  EXPECT_EQ(execs, applied({ex(1, 2, mercury::Side::Buy, 100, 10)}));
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{2}));
  EXPECT_FALSE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_TRUE(engine.book().empty());
  ExpectBookInvariants(engine.book());
}

// R10 -------------------------------------------------------------------------
TEST(ReplaceTest, ReplacementThatRestsReactivatesIdWithNewTerms) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));

  const ReplaceResult execs =
      engine.replace(mercury::OrderId{1}, mercury::Price{105}, mercury::Quantity{25});

  EXPECT_EQ(execs, applied({}));
  ASSERT_TRUE(engine.book().contains(mercury::OrderId{1}));
  ASSERT_NE(bid_at(engine, 105), nullptr);
  const mercury::Order& resting = bid_at(engine, 105)->front();
  EXPECT_EQ(resting.id(), mercury::OrderId{1});
  EXPECT_EQ(resting.side(), mercury::Side::Buy);
  EXPECT_EQ(resting.price(), mercury::Price{105});
  EXPECT_EQ(resting.quantity(), mercury::Quantity{25});
  EXPECT_EQ(resting.instrument(), mercury::InstrumentId{kInstrument});
  ExpectBookInvariants(engine.book());
}

// R11 -------------------------------------------------------------------------
TEST(ReplaceTest, UnknownIdReturnsNulloptAndChangesNothing) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(1, 100, 10));
  const std::string before = describe(engine.book());

  EXPECT_FALSE(
      engine.replace(mercury::OrderId{999}, mercury::Price{100}, mercury::Quantity{5}).has_value());

  EXPECT_EQ(describe(engine.book()), before);
}

// R12 -------------------------------------------------------------------------
TEST(ReplaceTest, AlreadyFilledIdReturnsNullopt) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 10));
  engine.process(buy(2, 100, 10)); // #1 filled and gone, #2 never rested
  const std::string before = describe(engine.book());

  EXPECT_FALSE(
      engine.replace(mercury::OrderId{1}, mercury::Price{101}, mercury::Quantity{5}).has_value());
  EXPECT_FALSE(
      engine.replace(mercury::OrderId{2}, mercury::Price{101}, mercury::Quantity{5}).has_value());

  EXPECT_EQ(describe(engine.book()), before);
}

// R13 -------------------------------------------------------------------------
TEST(ReplaceTest, ReplaceKeepsTheSameOrderId) {
  mercury::MatchingEngine engine = fresh();
  engine.process(buy(7, 100, 10));

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{7}, mercury::Price{103}, mercury::Quantity{40}).has_value());

  ASSERT_NE(bid_at(engine, 103), nullptr);
  EXPECT_EQ(bid_at(engine, 103)->front().id(), mercury::OrderId{7});
  EXPECT_TRUE(engine.book().contains(mercury::OrderId{7}));
}

// R14 -------------------------------------------------------------------------
TEST(ReplaceTest, ChainedReplacesReachAConsistentEndState) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 100));

  ASSERT_TRUE(engine.replace(mercury::OrderId{1}, mercury::Price{100}, mercury::Quantity{60})
                  .has_value()); // downsize in slot
  ExpectBookInvariants(engine.book());
  EXPECT_EQ(level_pairs(ask_at(engine, 100)), (std::vector<IdQty>{{1, 60}}));

  ASSERT_TRUE(engine.replace(mercury::OrderId{1}, mercury::Price{101}, mercury::Quantity{60})
                  .has_value()); // price move
  ExpectBookInvariants(engine.book());
  EXPECT_EQ(ask_at(engine, 100), nullptr);
  EXPECT_EQ(level_pairs(ask_at(engine, 101)), (std::vector<IdQty>{{1, 60}}));
}

// R15 -------------------------------------------------------------------------
TEST(ReplaceTest, CrossingReplaceNeverLeavesTheBookCrossed) {
  mercury::MatchingEngine engine = fresh();
  engine.process(sell(1, 100, 50));
  engine.process(sell(2, 101, 50));
  engine.process(buy(3, 98, 50));
  engine.process(buy(4, 97, 50));

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{4}, mercury::Price{100}, mercury::Quantity{30}).has_value());
  ExpectBookInvariants(engine.book());

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{3}, mercury::Price{101}, mercury::Quantity{100}).has_value());
  ExpectBookInvariants(engine.book());
  EXPECT_FALSE(engine.book().best_ask().has_value());
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{101}});
}

// R16 -------------------------------------------------------------------------
TEST(ReplaceTest, ProcessCancelReplaceReplayIsDeterministic) {
  const auto run = [](mercury::MatchingEngine& engine) {
    std::vector<mercury::Execution> all;
    const auto feed = [&all](const std::vector<mercury::Execution>& v) {
      all.insert(all.end(), v.begin(), v.end());
    };
    feed(engine.process(sell(1, 101, 50)));
    feed(engine.process(sell(2, 102, 40)));
    feed(engine.process(buy(3, 100, 30)));
    (void)engine.cancel(mercury::OrderId{2});
    feed(engine.process(buy(4, 101, 60)));
    if (const auto r =
            engine.replace(mercury::OrderId{3}, mercury::Price{103}, mercury::Quantity{45});
        r.has_value()) {
      feed(*r);
    }
    feed(engine.process(sell(5, 100, 20)));
    if (const auto r =
            engine.replace(mercury::OrderId{1}, mercury::Price{101}, mercury::Quantity{25});
        r.has_value()) {
      feed(*r);
    }
    (void)engine.cancel(mercury::OrderId{4});
    return all;
  };

  mercury::MatchingEngine engine_a = fresh();
  mercury::MatchingEngine engine_b = fresh();
  const std::vector<mercury::Execution> execs_a = run(engine_a);
  const std::vector<mercury::Execution> execs_b = run(engine_b);

  EXPECT_EQ(execs_a, execs_b);
  EXPECT_EQ(describe(engine_a.book()), describe(engine_b.book()));
  ExpectBookInvariants(engine_a.book());
}

// R17 -------------------------------------------------------------------------
TEST(ReplaceTest, InvariantsHoldAfterEveryStepOfAScriptedSequence) {
  mercury::MatchingEngine engine = fresh();

  engine.process(sell(1, 100, 40));
  ExpectBookInvariants(engine.book());
  engine.process(sell(2, 101, 40));
  ExpectBookInvariants(engine.book());
  engine.process(buy(3, 98, 40));
  ExpectBookInvariants(engine.book());

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{1}, mercury::Price{100}, mercury::Quantity{20}).has_value());
  ExpectBookInvariants(engine.book());

  ASSERT_TRUE(
      engine.replace(mercury::OrderId{3}, mercury::Price{99}, mercury::Quantity{40}).has_value());
  ExpectBookInvariants(engine.book());

  ASSERT_TRUE(engine.cancel(mercury::OrderId{2}));
  ExpectBookInvariants(engine.book());

  ASSERT_TRUE(engine.replace(mercury::OrderId{3}, mercury::Price{100}, mercury::Quantity{40})
                  .has_value()); // now crosses the resting ask #1
  ExpectBookInvariants(engine.book());
}

} // namespace
