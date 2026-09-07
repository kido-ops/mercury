#ifndef MERCURY_TESTS_SUPPORT_BOOK_TESTING_HPP
#define MERCURY_TESTS_SUPPORT_BOOK_TESTING_HPP

// Shared test support for the engine-level suites (matching, cancel/replace,
// invariants, scenarios, generated). Everything here is expressed against the
// public const API of OrderBook / PriceLevel / MatchingEngine - no production
// friending, no container internals.
//
//   * fixtures          - make/buy/sell/ex, level_pairs, describe, fresh, ...
//   * assert_index_consistent(book)
//         Phase 2C: checks OrderBook's private location index against the
//         resting book in both directions. A friend of OrderBook (forward-
//         declared in order_book.hpp); called from ExpectBookInvariants
//         below, so every call site gets it for free.
//   * ExpectBookInvariants(book)
//         the canonical structural invariants that must hold after every
//         successful engine operation. Includes assert_index_consistent().
//   * ExpectExecutionInvariants(executions, incoming, book_after)
//         only the properties derivable from the returned vector, the submitted
//         order, and the post-op book. It makes NO claim about pre-op maker
//         state.
//   * BookSnapshot / snapshot_book(book)
//         a value capture of the book taken through the public API, so a caller
//         can freeze the pre-operation state.
//   * ExpectMakerTransitions(before, executions, book_after)
//         the transition properties that need the pre-op maker state: maker fill
//         price, FIFO victim order, exact partial reduction / disappearance.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/order.hpp"
#include "mercury/order_book.hpp"
#include "mercury/price_level.hpp"
#include "mercury/types.hpp"

#include <gtest/gtest.h>

namespace mercury {

// GoogleTest finds this by ADL for readable failure output. Defined once in
// support/book_testing.cpp so multiple test TUs can link.
void PrintTo(const Execution& execution, std::ostream* os);

} // namespace mercury

namespace mercury::test_support {

// ---------------------------------------------------------------------------
// Fixtures
// ---------------------------------------------------------------------------

inline constexpr std::uint32_t kInstrument = 1;

inline Order make(std::uint64_t id, Side side, std::int64_t price, std::int64_t quantity,
                  std::uint32_t instrument = kInstrument) {
  return Order{OrderId{id}, InstrumentId{instrument}, side, Price{price}, Quantity{quantity}};
}

inline Order buy(std::uint64_t id, std::int64_t price, std::int64_t quantity) {
  return make(id, Side::Buy, price, quantity);
}

inline Order sell(std::uint64_t id, std::int64_t price, std::int64_t quantity) {
  return make(id, Side::Sell, price, quantity);
}

inline Execution ex(std::uint64_t maker, std::uint64_t taker, Side aggressor, std::int64_t price,
                    std::int64_t quantity) {
  return Execution{
      InstrumentId{kInstrument}, OrderId{maker}, OrderId{taker}, aggressor, Price{price},
      Quantity{quantity}};
}

using IdQty = std::pair<std::uint64_t, std::int64_t>;

inline std::vector<IdQty> level_pairs(const PriceLevel* level) {
  std::vector<IdQty> out;
  if (level != nullptr) {
    for (const Order& order : *level) {
      out.emplace_back(order.id().value(), order.quantity().value());
    }
  }
  return out;
}

inline MatchingEngine fresh() { return MatchingEngine{InstrumentId{kInstrument}}; }

inline const PriceLevel* ask_at(const MatchingEngine& engine, std::int64_t price) {
  return engine.book().ask_level(Price{price});
}

inline const PriceLevel* bid_at(const MatchingEngine& engine, std::int64_t price) {
  return engine.book().bid_level(Price{price});
}

// replace() returns std::optional<std::vector<Execution>>. Comparing the whole
// optional against `applied({...})` asserts "applied" and the exact executions
// in one check and avoids an unchecked-optional dereference.
using Execs = std::vector<Execution>;
using ReplaceResult = std::optional<Execs>;

inline ReplaceResult applied(Execs executions) { return ReplaceResult{std::move(executions)}; }

// A stable textual view of the resting book, built only from public accessors.
inline std::string describe(const OrderBook& book) {
  std::ostringstream out;
  out << "n=" << book.order_count() << " nb=" << book.bid_order_count()
      << " na=" << book.ask_order_count() << " lb=" << book.bid_level_count()
      << " la=" << book.ask_level_count();

  out << " bb=";
  if (const std::optional<Price> bb = book.best_bid(); bb.has_value()) {
    out << bb->ticks();
  } else {
    out << '-';
  }
  out << " ba=";
  if (const std::optional<Price> ba = book.best_ask(); ba.has_value()) {
    out << ba->ticks();
  } else {
    out << '-';
  }

  const auto dump = [&out](char tag, const PriceLevel& level) {
    out << ' ' << tag << level.price().ticks() << '(';
    for (const Order& order : level) {
      out << order.id().value() << ':' << order.quantity().value() << ',';
    }
    out << ')';
  };
  book.for_each_bid_level([&](const PriceLevel& level) { dump('B', level); });
  book.for_each_ask_level([&](const PriceLevel& level) { dump('A', level); });
  return out.str();
}

// ---------------------------------------------------------------------------
// collect_resting_ids: every OrderId currently resting, in visit order.
// ---------------------------------------------------------------------------

inline std::vector<OrderId> collect_resting_ids(const OrderBook& book) {
  std::vector<OrderId> ids;
  book.for_each_bid_level([&](const PriceLevel& level) {
    for (const Order& order : level) {
      ids.push_back(order.id());
    }
  });
  book.for_each_ask_level([&](const PriceLevel& level) {
    for (const Order& order : level) {
      ids.push_back(order.id());
    }
  });
  return ids;
}

// ---------------------------------------------------------------------------
// BookSnapshot: a pre-operation value capture, public API only.
// ---------------------------------------------------------------------------

struct RestingView {
  OrderId id;
  Price price;
  Quantity quantity;
  Side side;
};

class BookSnapshot {
public:
  std::vector<RestingView> bids; // for_each_bid_level order, FIFO within a level
  std::vector<RestingView> asks; // for_each_ask_level order, FIFO within a level

  // Returns a pointer into `bids`/`asks` (stable for the snapshot's lifetime),
  // or nullptr. A raw pointer rather than std::optional so callers can use it
  // without an unchecked-optional-access lint after a null check.
  [[nodiscard]] const RestingView* find(OrderId id) const {
    for (const RestingView& view : bids) {
      if (view.id == id) {
        return &view;
      }
    }
    for (const RestingView& view : asks) {
      if (view.id == id) {
        return &view;
      }
    }
    return nullptr;
  }
};

inline BookSnapshot snapshot_book(const OrderBook& book) {
  BookSnapshot snap;
  book.for_each_bid_level([&](const PriceLevel& level) {
    for (const Order& order : level) {
      snap.bids.push_back(RestingView{.id = order.id(),
                                      .price = order.price(),
                                      .quantity = order.quantity(),
                                      .side = order.side()});
    }
  });
  book.for_each_ask_level([&](const PriceLevel& level) {
    for (const Order& order : level) {
      snap.asks.push_back(RestingView{.id = order.id(),
                                      .price = order.price(),
                                      .quantity = order.quantity(),
                                      .side = order.side()});
    }
  });
  return snap;
}

// ---------------------------------------------------------------------------
// assert_index_consistent: Phase 2C location-index invariant
// (docs/decisions/0009-order-location-index.md). The friend named in
// order_book.hpp's forward declaration, so it alone may reach OrderBook's
// private bids_/asks_/locations_ - no index internals are exposed publicly
// just for this check. Folded into ExpectBookInvariants below so every
// existing call site across the suite gets this check for free.
//
// Two directions, because either alone misses failure modes the other
// catches:
//   1. index -> book: every locations_ entry names a real level at the right
//      price, and the node it points at really is that id, at that
//      side/price.
//   2. book -> index: every order actually resting in a level (found by
//      walking the level, not the index) has a matching locations_ entry
//      whose iterator is pointer-identical to the node just visited - not
//      merely an entry with the same id pointing somewhere else. Also totals
//      resting orders so a stale extra locations_ entry (removed from the
//      book but left in the index) is caught even though direction 1
//      wouldn't see it.
// ---------------------------------------------------------------------------

inline void assert_index_consistent(const OrderBook& book) {
  // bids_/asks_ are different std::map instantiations (different
  // comparators), so this can't be a single ternary - each branch must find
  // its level in its own map type.
  const auto check_location = [&](OrderId id, const OrderBook::OrderLocation& loc, bool found) {
    ASSERT_TRUE(found) << "locations_[" << id.value() << "] names a price with no level";

    const Order& indexed = *loc.it;
    EXPECT_EQ(indexed.id(), id) << "locations_[" << id.value()
                                << "]'s handle points at a different order";
    EXPECT_EQ(indexed.price(), loc.price)
        << "locations_[" << id.value() << "]'s price disagrees with the order's actual price";
    EXPECT_EQ(indexed.side(), loc.side)
        << "locations_[" << id.value() << "]'s side disagrees with the order's actual side";
  };
  for (const auto& [id, loc] : book.locations_) {
    if (loc.side == Side::Buy) {
      check_location(id, loc, book.bids_.contains(loc.price));
    } else {
      check_location(id, loc, book.asks_.contains(loc.price));
    }
  }

  std::size_t resting = 0;
  const auto check_side = [&](const auto& side_map, Side expect_side) {
    for (const auto& [price, level] : side_map) {
      for (auto it = level.begin(); it != level.end(); ++it) {
        ++resting;
        const auto loc_it = book.locations_.find(it->id());
        ASSERT_NE(loc_it, book.locations_.end())
            << "resting order " << it->id().value() << " has no locations_ entry";
        EXPECT_EQ(loc_it->second.side, expect_side);
        EXPECT_EQ(loc_it->second.price, price);
        EXPECT_TRUE(loc_it->second.it == it)
            << "locations_[" << it->id().value() << "]'s handle does not point at its actual node";
      }
    }
  };
  check_side(book.bids_, Side::Buy);
  check_side(book.asks_, Side::Sell);

  EXPECT_EQ(resting, book.locations_.size())
      << "locations_ has stale entries with no corresponding resting order";
}

// ---------------------------------------------------------------------------
// ExpectBookInvariants: the canonical structural invariants (plan §3A).
// Purely additive relative to the Phase 1C/1D helper it replaces.
// Phase 2C added the assert_index_consistent() call: every call site across
// the suite now also checks the location index for free.
// ---------------------------------------------------------------------------

namespace detail {

// Walk one side; assert the per-level and per-order structure; append resting
// ids and per-side order/level counts. `expect_side` is the side every order on
// this map must carry; `descending` selects the strict price ordering.
template <typename ForEachLevel>
void check_side(const OrderBook& book, InstrumentId instrument, Side expect_side, bool descending,
                ForEachLevel&& for_each_level, std::vector<OrderId>& resting_ids,
                std::size_t& order_count, std::size_t& level_count,
                std::optional<Price>& first_level_price) {
  order_count = 0;
  level_count = 0;
  first_level_price.reset();
  bool have_prev = false;
  std::int64_t prev_ticks = 0;

  for_each_level([&](const PriceLevel& level) {
    ++level_count;
    EXPECT_GT(level.order_count(), 0U) << "empty price level at " << level.price().ticks();
    if (!first_level_price.has_value()) {
      first_level_price = level.price();
    }
    if (have_prev) {
      if (descending) {
        EXPECT_GT(prev_ticks, level.price().ticks()) << "bid levels not strictly descending";
      } else {
        EXPECT_LT(prev_ticks, level.price().ticks()) << "ask levels not strictly ascending";
      }
    }
    prev_ticks = level.price().ticks();
    have_prev = true;

    std::size_t in_level = 0;
    Quantity::value_type level_sum = 0;
    for (const Order& order : level) {
      EXPECT_GT(order.quantity().value(), 0) << "non-positive resting quantity";
      EXPECT_EQ(order.instrument(), instrument) << "resting order on the wrong instrument";
      EXPECT_EQ(order.price(), level.price()) << "resting order not at its level's price";
      EXPECT_EQ(order.side(), expect_side) << "resting order on the wrong side";
      EXPECT_TRUE(book.contains(order.id())) << "resting id not active: " << order.id().value();
      resting_ids.push_back(order.id());
      level_sum += order.quantity().value();
      ++in_level;
      ++order_count;
    }
    EXPECT_EQ(in_level, level.order_count())
        << "PriceLevel::order_count() disagrees with its orders";
    EXPECT_EQ(level_sum, level.total_quantity())
        << "PriceLevel::total_quantity() disagrees with the sum of its orders";
  });
}

} // namespace detail

inline void ExpectBookInvariants(const OrderBook& book) {
  assert_index_consistent(book);

  const InstrumentId instrument = book.instrument();
  std::vector<OrderId> resting_ids;

  std::size_t bid_orders = 0;
  std::size_t bid_levels = 0;
  std::optional<Price> first_bid_price;
  detail::check_side(
      book, instrument, Side::Buy, /*descending=*/true,
      [&](auto&& visit) { book.for_each_bid_level(visit); }, resting_ids, bid_orders, bid_levels,
      first_bid_price);

  std::size_t ask_orders = 0;
  std::size_t ask_levels = 0;
  std::optional<Price> first_ask_price;
  detail::check_side(
      book, instrument, Side::Sell, /*descending=*/false,
      [&](auto&& visit) { book.for_each_ask_level(visit); }, resting_ids, ask_orders, ask_levels,
      first_ask_price);

  // Level counts agree with what was actually visited.
  EXPECT_EQ(bid_levels, book.bid_level_count());
  EXPECT_EQ(ask_levels, book.ask_level_count());

  // best_bid / best_ask agree with the first visible level, and with emptiness.
  EXPECT_EQ(book.best_bid(), first_bid_price) << "best_bid() disagrees with the first bid level";
  EXPECT_EQ(book.best_ask(), first_ask_price) << "best_ask() disagrees with the first ask level";
  EXPECT_EQ(book.best_bid().has_value(), book.bid_level_count() > 0);
  EXPECT_EQ(book.best_ask().has_value(), book.ask_level_count() > 0);

  // Order counts agree.
  EXPECT_EQ(bid_orders, book.bid_order_count());
  EXPECT_EQ(ask_orders, book.ask_order_count());
  EXPECT_EQ(bid_orders + ask_orders, book.order_count());

  // Every active id corresponds to exactly one resting order: no duplicate
  // resting id, and |resting| == order_count() (== active_ids_.size()).
  std::vector<OrderId> sorted_ids = resting_ids;
  std::ranges::sort(sorted_ids);
  EXPECT_TRUE(std::ranges::adjacent_find(sorted_ids) == sorted_ids.end())
      << "an OrderId is resting more than once";
  EXPECT_EQ(resting_ids.size(), book.order_count())
      << "resting-order count disagrees with order_count() / active-id tracking";

  // Engine-managed book is never matchably crossed or locked.
  if (book.best_bid().has_value() && book.best_ask().has_value()) {
    EXPECT_LT(book.best_bid(), book.best_ask()) << "book left crossed or locked";
  }
}

// ---------------------------------------------------------------------------
// ExpectExecutionInvariants: only what executions + incoming + book_after can
// establish (plan §3B, clauses 10, 11, 12, 13, 14a, 15a, 16, 17).
// ---------------------------------------------------------------------------

inline void ExpectExecutionInvariants(const std::vector<Execution>& executions,
                                      const Order& incoming, const OrderBook& book_after) {
  const Side taker_side = incoming.side();
  const std::int64_t limit = incoming.price().ticks();

  Quantity::value_type executed = 0;
  std::optional<std::int64_t> prev_price;
  for (const Execution& e : executions) {
    EXPECT_GT(e.quantity().value(), 0) << "execution with non-positive quantity";
    EXPECT_EQ(e.instrument(), incoming.instrument());
    EXPECT_NE(e.maker(), e.taker());
    EXPECT_EQ(e.taker(), incoming.id());
    EXPECT_EQ(e.aggressor(), taker_side);

    if (taker_side == Side::Buy) {
      EXPECT_LE(e.price().ticks(), limit) << "buy fill above the incoming limit";
    } else {
      EXPECT_GE(e.price().ticks(), limit) << "sell fill below the incoming limit";
    }
    if (prev_price.has_value()) {
      if (taker_side == Side::Buy) {
        EXPECT_GE(e.price().ticks(), *prev_price) << "buy sweep prices not non-decreasing";
      } else {
        EXPECT_LE(e.price().ticks(), *prev_price) << "sell sweep prices not non-increasing";
      }
    }
    prev_price = e.price().ticks();
    executed += e.quantity().value();
  }

  EXPECT_LE(executed, incoming.quantity().value()) << "executed more than the incoming quantity";

  // Conservation. The submitted id can only reappear in the book as this op's
  // own remainder (dup-id is rejected; replace frees the id before re-matching),
  // and the remainder always rests at the incoming price on the incoming side.
  if (book_after.contains(incoming.id())) {
    const PriceLevel* level = incoming.side() == Side::Buy ? book_after.bid_level(incoming.price())
                                                           : book_after.ask_level(incoming.price());
    ASSERT_NE(level, nullptr) << "incoming id active but no level at its price";
    const Order* remainder = nullptr;
    for (const Order& order : *level) {
      if (order.id() == incoming.id()) {
        remainder = &order;
      }
    }
    ASSERT_NE(remainder, nullptr) << "incoming id active but not at its own price level";
    EXPECT_EQ(remainder->side(), incoming.side());
    EXPECT_EQ(remainder->instrument(), incoming.instrument());
    EXPECT_EQ(remainder->price(), incoming.price());
    EXPECT_EQ(executed + remainder->quantity().value(), incoming.quantity().value())
        << "executed + resting remainder != incoming quantity";
  } else {
    EXPECT_EQ(executed, incoming.quantity().value())
        << "incoming did not survive but executed != incoming quantity";
  }
}

// ---------------------------------------------------------------------------
// ExpectMakerTransitions: the properties that need the pre-op maker state
// (plan §3B, clauses 14b, 15b, 18). `before` is captured with snapshot_book().
// ---------------------------------------------------------------------------

inline void ExpectMakerTransitions(const BookSnapshot& before,
                                   const std::vector<Execution>& executions,
                                   const OrderBook& book_after) {
  if (executions.empty()) {
    return;
  }

  std::vector<OrderId> maker_order;               // distinct makers, first-seen order
  std::map<OrderId, Quantity::value_type> filled; // maker -> total filled this op

  for (const Execution& e : executions) {
    if (!filled.contains(e.maker())) {
      maker_order.push_back(e.maker());
    }
    filled[e.maker()] += e.quantity().value();

    const RestingView* pre = before.find(e.maker());
    ASSERT_NE(pre, nullptr) << "maker " << e.maker().value()
                            << " was not resting before the operation";
    EXPECT_EQ(e.price(), pre->price) << "fill price != the maker's pre-op resting price";
  }

  // Per-maker transition: full consume => gone; partial => still at front of its
  // (unchanged) level, reduced by exactly the fill.
  for (const OrderId maker : maker_order) {
    const RestingView* pre = before.find(maker);
    ASSERT_NE(pre, nullptr);
    const Quantity::value_type f = filled[maker];
    EXPECT_LE(f, pre->quantity.value()) << "maker filled beyond its resting quantity";

    if (f == pre->quantity.value()) {
      EXPECT_FALSE(book_after.contains(maker)) << "fully consumed maker still active";
    } else {
      EXPECT_TRUE(book_after.contains(maker)) << "partially consumed maker no longer active";
      const PriceLevel* level = pre->side == Side::Buy ? book_after.bid_level(pre->price)
                                                       : book_after.ask_level(pre->price);
      ASSERT_NE(level, nullptr) << "partially consumed maker's price level vanished";
      EXPECT_EQ(level->front().id(), maker) << "partially consumed maker no longer at the front";
      EXPECT_EQ(level->front().quantity().value(), pre->quantity.value() - f)
          << "partially consumed maker not reduced by exactly the fill";
    }
  }

  // FIFO victim order: a crossing op only ever hits one opposite side. At each
  // price it touched, the makers (first-seen order) must be a prefix of that
  // level's pre-op FIFO order.
  const Side maker_side = opposite(executions.front().aggressor());
  const std::vector<RestingView>& pre_side = maker_side == Side::Buy ? before.bids : before.asks;

  std::map<std::int64_t, std::vector<OrderId>> pre_fifo;
  for (const RestingView& view : pre_side) {
    pre_fifo[view.price.ticks()].push_back(view.id);
  }
  std::map<std::int64_t, std::vector<OrderId>> touched_fifo;
  for (const OrderId maker : maker_order) {
    const RestingView* pre = before.find(maker);
    ASSERT_NE(pre, nullptr);
    touched_fifo[pre->price.ticks()].push_back(maker);
  }
  for (const auto& [price_ticks, touched] : touched_fifo) {
    const std::vector<OrderId>& full = pre_fifo[price_ticks];
    ASSERT_LE(touched.size(), full.size());
    for (std::size_t i = 0; i < touched.size(); ++i) {
      EXPECT_EQ(touched[i], full[i])
          << "FIFO victim order violated at price " << price_ticks << ", position " << i;
    }
  }
}

} // namespace mercury::test_support

#endif // MERCURY_TESTS_SUPPORT_BOOK_TESTING_HPP
