#include "mercury/order_book.hpp"

#include <cstdint>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "mercury/order.hpp"
#include "mercury/price_level.hpp"
#include "mercury/types.hpp"

#include <gtest/gtest.h>

namespace {

constexpr std::uint32_t kInstrument = 1;

mercury::Order order(std::uint64_t id, mercury::Side side, std::int64_t price,
                     std::int64_t quantity, std::uint32_t instrument = kInstrument) {
  return mercury::Order{mercury::OrderId{id}, mercury::InstrumentId{instrument}, side,
                        mercury::Price{price}, mercury::Quantity{quantity}};
}

mercury::Order bid(std::uint64_t id, std::int64_t price, std::int64_t quantity) {
  return order(id, mercury::Side::Buy, price, quantity);
}

mercury::Order ask(std::uint64_t id, std::int64_t price, std::int64_t quantity) {
  return order(id, mercury::Side::Sell, price, quantity);
}

// Lets best-price expectations compare whole optionals, which sidesteps any
// unchecked std::optional access in the assertion itself.
std::optional<mercury::Price> some_price(std::int64_t ticks) { return mercury::Price{ticks}; }

std::vector<std::uint64_t> ids_in_fifo_order(const mercury::PriceLevel& level) {
  std::vector<std::uint64_t> ids;
  for (const mercury::Order& resting : level) {
    ids.push_back(resting.id().value());
  }
  return ids;
}

// A full, stable textual snapshot of everything the book exposes. Used to
// assert that a rejected insertion changes nothing and that a replayed
// insertion sequence produces an identical book.
std::string snapshot(const mercury::OrderBook& book) {
  std::ostringstream out;
  out << "instrument=" << book.instrument().value() << " empty=" << book.empty()
      << " orders=" << book.order_count() << " bid_orders=" << book.bid_order_count()
      << " ask_orders=" << book.ask_order_count() << " bid_levels=" << book.bid_level_count()
      << " ask_levels=" << book.ask_level_count();

  out << " best_bid=";
  if (const std::optional<mercury::Price> best = book.best_bid(); best.has_value()) {
    out << best->ticks();
  } else {
    out << "none";
  }
  out << " best_ask=";
  if (const std::optional<mercury::Price> best = book.best_ask(); best.has_value()) {
    out << best->ticks();
  } else {
    out << "none";
  }

  const auto dump_level = [&out](char tag, const mercury::PriceLevel& level) {
    out << " " << tag << level.price().ticks() << "[qty=" << level.total_quantity() << ":";
    for (const std::uint64_t id : ids_in_fifo_order(level)) {
      out << id << ",";
    }
    out << "]";
  };
  book.for_each_bid_level([&](const mercury::PriceLevel& level) { dump_level('B', level); });
  book.for_each_ask_level([&](const mercury::PriceLevel& level) { dump_level('A', level); });
  return out.str();
}

// -------------------------------------------------------------------------
// Construction
// -------------------------------------------------------------------------

TEST(OrderBookTest, PreservesItsInstrument) {
  const mercury::OrderBook book{mercury::InstrumentId{7}};
  EXPECT_EQ(book.instrument(), mercury::InstrumentId{7});
}

TEST(OrderBookTest, NewBookIsEmpty) {
  const mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  EXPECT_TRUE(book.empty());
  EXPECT_EQ(book.order_count(), 0U);
  EXPECT_EQ(book.bid_order_count(), 0U);
  EXPECT_EQ(book.ask_order_count(), 0U);
  EXPECT_EQ(book.bid_level_count(), 0U);
  EXPECT_EQ(book.ask_level_count(), 0U);
}

TEST(OrderBookTest, NewBookHasNoBestPrices) {
  const mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  EXPECT_FALSE(book.best_bid().has_value());
  EXPECT_FALSE(book.best_ask().has_value());
}

// -------------------------------------------------------------------------
// Single order
// -------------------------------------------------------------------------

TEST(OrderBookTest, AddsASingleBid) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(bid(1, 100, 10));

  EXPECT_FALSE(book.empty());
  EXPECT_EQ(book.order_count(), 1U);
  EXPECT_EQ(book.bid_order_count(), 1U);
  EXPECT_EQ(book.ask_order_count(), 0U);
  EXPECT_EQ(book.bid_level_count(), 1U);
  EXPECT_EQ(book.ask_level_count(), 0U);

  EXPECT_EQ(book.best_bid(), some_price(100));
  EXPECT_FALSE(book.best_ask().has_value());
  EXPECT_TRUE(book.contains(mercury::OrderId{1}));
}

TEST(OrderBookTest, AddsASingleAsk) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(ask(1, 100, 10));

  EXPECT_EQ(book.order_count(), 1U);
  EXPECT_EQ(book.ask_order_count(), 1U);
  EXPECT_EQ(book.bid_order_count(), 0U);
  EXPECT_EQ(book.ask_level_count(), 1U);

  EXPECT_EQ(book.best_ask(), some_price(100));
  EXPECT_FALSE(book.best_bid().has_value());
}

// -------------------------------------------------------------------------
// Price priority
// -------------------------------------------------------------------------

TEST(OrderBookTest, HighestBidIsBestRegardlessOfInsertionOrder) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(bid(1, 100, 10));
  book.add_order(bid(2, 102, 10));
  book.add_order(bid(3, 101, 10));
  book.add_order(bid(4, 99, 10));

  EXPECT_EQ(book.best_bid(), some_price(102));
  EXPECT_EQ(book.bid_level_count(), 4U);
}

TEST(OrderBookTest, LowestAskIsBestRegardlessOfInsertionOrder) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(ask(1, 105, 10));
  book.add_order(ask(2, 103, 10));
  book.add_order(ask(3, 104, 10));
  book.add_order(ask(4, 106, 10));

  EXPECT_EQ(book.best_ask(), some_price(103));
  EXPECT_EQ(book.ask_level_count(), 4U);
}

TEST(OrderBookTest, ForEachLevelVisitsInPricePriorityOrder) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(bid(1, 100, 10));
  book.add_order(bid(2, 102, 10));
  book.add_order(bid(3, 101, 10));
  book.add_order(ask(4, 105, 10));
  book.add_order(ask(5, 103, 10));
  book.add_order(ask(6, 104, 10));

  std::vector<std::int64_t> bid_prices;
  book.for_each_bid_level([&bid_prices](const mercury::PriceLevel& level) {
    bid_prices.push_back(level.price().ticks());
  });
  std::vector<std::int64_t> ask_prices;
  book.for_each_ask_level([&ask_prices](const mercury::PriceLevel& level) {
    ask_prices.push_back(level.price().ticks());
  });

  EXPECT_EQ(bid_prices, (std::vector<std::int64_t>{102, 101, 100})); // highest first
  EXPECT_EQ(ask_prices, (std::vector<std::int64_t>{103, 104, 105})); // lowest first
}

// -------------------------------------------------------------------------
// FIFO priority within a price level
// -------------------------------------------------------------------------

TEST(OrderBookTest, BidsAtOnePricePreserveInsertionOrder) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(bid(101, 100, 50));
  book.add_order(bid(102, 101, 20));
  book.add_order(bid(103, 100, 30));

  const mercury::PriceLevel* level = book.bid_level(mercury::Price{100});
  ASSERT_NE(level, nullptr);
  EXPECT_EQ(ids_in_fifo_order(*level), (std::vector<std::uint64_t>{101, 103}));

  const mercury::PriceLevel* top = book.bid_level(mercury::Price{101});
  ASSERT_NE(top, nullptr);
  EXPECT_EQ(ids_in_fifo_order(*top), (std::vector<std::uint64_t>{102}));
}

TEST(OrderBookTest, AsksAtOnePricePreserveInsertionOrder) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(ask(201, 100, 5));
  book.add_order(ask(202, 100, 6));
  book.add_order(ask(203, 100, 7));

  const mercury::PriceLevel* level = book.ask_level(mercury::Price{100});
  ASSERT_NE(level, nullptr);
  EXPECT_EQ(ids_in_fifo_order(*level), (std::vector<std::uint64_t>{201, 202, 203}));
}

// -------------------------------------------------------------------------
// Price levels
// -------------------------------------------------------------------------

TEST(OrderBookTest, OrdersAtTheSamePriceShareOneLevel) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(bid(1, 100, 4));
  book.add_order(bid(2, 100, 6));

  EXPECT_EQ(book.bid_level_count(), 1U);
  const mercury::PriceLevel* level = book.bid_level(mercury::Price{100});
  ASSERT_NE(level, nullptr);
  EXPECT_EQ(level->order_count(), 2U);
  EXPECT_EQ(level->total_quantity(), 10);
}

TEST(OrderBookTest, DifferentPricesCreateDifferentLevels) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(bid(1, 100, 4));
  book.add_order(bid(2, 101, 6));

  EXPECT_EQ(book.bid_level_count(), 2U);

  const mercury::PriceLevel* lower = book.bid_level(mercury::Price{100});
  const mercury::PriceLevel* upper = book.bid_level(mercury::Price{101});
  ASSERT_NE(lower, nullptr);
  ASSERT_NE(upper, nullptr);
  EXPECT_EQ(lower->order_count(), 1U);
  EXPECT_EQ(upper->order_count(), 1U);
  EXPECT_EQ(book.ask_level(mercury::Price{100}), nullptr);
}

TEST(OrderBookTest, TotalQuantityPerLevelIsCorrect) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(bid(1, 100, 50));
  book.add_order(bid(2, 100, 30));
  book.add_order(bid(3, 100, 20));
  book.add_order(ask(4, 105, 11));
  book.add_order(ask(5, 105, 9));

  const mercury::PriceLevel* bids = book.bid_level(mercury::Price{100});
  const mercury::PriceLevel* asks = book.ask_level(mercury::Price{105});
  ASSERT_NE(bids, nullptr);
  ASSERT_NE(asks, nullptr);
  EXPECT_EQ(bids->total_quantity(), 100);
  EXPECT_EQ(asks->total_quantity(), 20);
}

// -------------------------------------------------------------------------
// Mixed book
// -------------------------------------------------------------------------

TEST(OrderBookTest, BidsAndAsksAreIndependentAndBothBestsAreVisible) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(bid(1, 100, 10));
  book.add_order(bid(2, 99, 10));
  book.add_order(ask(3, 105, 10));
  book.add_order(ask(4, 106, 10));
  book.add_order(ask(5, 105, 10));

  EXPECT_EQ(book.order_count(), 5U);
  EXPECT_EQ(book.bid_order_count(), 2U);
  EXPECT_EQ(book.ask_order_count(), 3U);
  EXPECT_EQ(book.bid_level_count(), 2U);
  EXPECT_EQ(book.ask_level_count(), 2U);

  EXPECT_EQ(book.best_bid(), some_price(100));
  EXPECT_EQ(book.best_ask(), some_price(105));
}

// -------------------------------------------------------------------------
// Validation and failure-state consistency
// -------------------------------------------------------------------------

TEST(OrderBookTest, RejectsOrderForADifferentInstrument) {
  mercury::OrderBook book{mercury::InstrumentId{1}};

  EXPECT_THROW(book.add_order(order(1, mercury::Side::Buy, 100, 10, /*instrument=*/2)),
               std::invalid_argument);
}

TEST(OrderBookTest, RejectsADuplicateActiveOrderId) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(bid(1, 100, 10));

  // Same id, deliberately different side/price/quantity - still a duplicate.
  EXPECT_THROW(book.add_order(ask(1, 105, 99)), std::invalid_argument);
}

TEST(OrderBookTest, WrongInstrumentRejectionLeavesTheBookUnchanged) {
  mercury::OrderBook book{mercury::InstrumentId{1}};
  book.add_order(bid(1, 100, 10));
  book.add_order(ask(2, 105, 10));
  const std::string before = snapshot(book);

  EXPECT_THROW(book.add_order(order(3, mercury::Side::Buy, 101, 10, /*instrument=*/2)),
               std::invalid_argument);

  EXPECT_EQ(snapshot(book), before);
  EXPECT_FALSE(book.contains(mercury::OrderId{3}));
}

TEST(OrderBookTest, DuplicateRejectionLeavesTheBookUnchanged) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};
  book.add_order(bid(1, 100, 10));
  book.add_order(bid(2, 100, 20));
  book.add_order(ask(3, 105, 10));
  const std::string before = snapshot(book);

  EXPECT_THROW(book.add_order(bid(2, 100, 20)), std::invalid_argument);
  EXPECT_THROW(book.add_order(ask(1, 200, 5)), std::invalid_argument);

  EXPECT_EQ(snapshot(book), before);
}

TEST(OrderBookTest, RejectionAtANewPriceDoesNotLeaveAnEmptyLevel) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};
  book.add_order(bid(1, 100, 10));

  // Duplicate id at a price that has no level yet: it must not create one.
  EXPECT_THROW(book.add_order(bid(1, 102, 10)), std::invalid_argument);

  EXPECT_EQ(book.bid_level_count(), 1U);
  EXPECT_EQ(book.bid_level(mercury::Price{102}), nullptr);
}

// -------------------------------------------------------------------------
// Crossed book: allowed in Phase 1B, and strictly no matching
// -------------------------------------------------------------------------

TEST(OrderBookTest, CrossingBidAndAskRestSideBySideWithNoTrade) {
  mercury::OrderBook book{mercury::InstrumentId{kInstrument}};

  book.add_order(ask(1, 100, 10));
  book.add_order(bid(2, 101, 10)); // crosses the resting ask

  // Both orders still rest; nothing was executed or removed.
  EXPECT_EQ(book.order_count(), 2U);
  EXPECT_EQ(book.bid_order_count(), 1U);
  EXPECT_EQ(book.ask_order_count(), 1U);
  EXPECT_TRUE(book.contains(mercury::OrderId{1}));
  EXPECT_TRUE(book.contains(mercury::OrderId{2}));

  // best_bid (101) sits above best_ask (100): the book is openly crossed and
  // no match was attempted.
  EXPECT_EQ(book.best_bid(), some_price(101));
  EXPECT_EQ(book.best_ask(), some_price(100));

  const mercury::PriceLevel* bid_side = book.bid_level(mercury::Price{101});
  const mercury::PriceLevel* ask_side = book.ask_level(mercury::Price{100});
  ASSERT_NE(bid_side, nullptr);
  ASSERT_NE(ask_side, nullptr);
  EXPECT_EQ(bid_side->total_quantity(), 10);
  EXPECT_EQ(ask_side->total_quantity(), 10);
}

// -------------------------------------------------------------------------
// Determinism
// -------------------------------------------------------------------------

TEST(OrderBookTest, ReplayingTheSameSequenceProducesTheSameBook) {
  const auto build = [] {
    mercury::OrderBook book{mercury::InstrumentId{kInstrument}};
    book.add_order(bid(1, 100, 50));
    book.add_order(bid(2, 101, 20));
    book.add_order(bid(3, 100, 30));
    book.add_order(ask(4, 105, 10));
    book.add_order(ask(5, 103, 15));
    book.add_order(ask(6, 105, 25));
    book.add_order(bid(7, 99, 5));
    return book;
  };

  EXPECT_EQ(snapshot(build()), snapshot(build()));
}

// -------------------------------------------------------------------------
// Compile-time contracts (deliberately minimal - no size/ABI assertions)
// -------------------------------------------------------------------------

static_assert(!std::is_default_constructible_v<mercury::OrderBook>);
static_assert(std::is_same_v<decltype(std::declval<const mercury::OrderBook>().best_bid()),
                             std::optional<mercury::Price>>);

} // namespace
