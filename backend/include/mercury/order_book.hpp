#ifndef MERCURY_ORDER_BOOK_HPP
#define MERCURY_ORDER_BOOK_HPP

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>

#include "mercury/order.hpp"
#include "mercury/price_level.hpp"
#include "mercury/types.hpp"

namespace mercury {

/// A single-instrument limit order book: the resting bids and asks for one
/// InstrumentId, grouped into price levels and kept in price-time priority.
///
/// Priority
/// --------
///   * Bids: higher price is better. Visited highest-price first.
///   * Asks: lower price is better. Visited lowest-price first.
///   * Within a level: first inserted, first in line (see PriceLevel).
///
/// The internal container holding the price levels is deliberately not part of
/// this interface. Inspection is done through best_bid()/best_ask(), the
/// bid_level(Price)/ask_level(Price) lookups, the level counts, and the
/// for_each_*_level visitors - none of which name a container type - so the
/// baseline std::map can be replaced in Phase 2 without an API break.
///
/// Matching vs. resting - IMPORTANT
/// --------------------------------
/// OrderBook is the low-level resting-liquidity structure. add_order() rests an
/// order; it never matches, so adding a buy at 101 while an ask at 100 rests
/// leaves the book crossed, and that is allowed here. Keeping the book
/// uncrossed is the MatchingEngine's job (Phase 1C): incoming orders go through
/// MatchingEngine::process(), which trades against resting liquidity first and
/// only rests the remainder, so a book the engine manages never keeps
/// matchable crossed liquidity. add_order() stays public as the low-level
/// resting operation; consume_front() - the primitive that removes or reduces
/// filled liquidity - is private and reachable only by MatchingEngine
/// (declared `friend`), so an arbitrary consumer cannot desynchronise the
/// active-id set or the order counts. There is still no cancellation or
/// arbitrary modification.
class OrderBook {
public:
  explicit OrderBook(InstrumentId instrument) noexcept : instrument_{instrument} {}

  [[nodiscard]] InstrumentId instrument() const noexcept { return instrument_; }

  /// Rest a limit order in the book.
  ///
  /// Throws std::invalid_argument if the order is for a different instrument,
  /// or if its OrderId is already active in this book. On any rejection the
  /// book is left exactly as it was (strong exception guarantee). This follows
  /// the Phase 1A rule: validate at the ingestion boundary, keep inspection
  /// non-throwing.
  void add_order(const Order& order);

  [[nodiscard]] bool empty() const noexcept { return active_ids_.empty(); }
  [[nodiscard]] std::size_t order_count() const noexcept { return active_ids_.size(); }
  [[nodiscard]] std::size_t bid_order_count() const noexcept { return bid_order_count_; }
  [[nodiscard]] std::size_t ask_order_count() const noexcept { return ask_order_count_; }
  [[nodiscard]] std::size_t bid_level_count() const noexcept { return bids_.size(); }
  [[nodiscard]] std::size_t ask_level_count() const noexcept { return asks_.size(); }

  /// Best price on each side. std::nullopt when that side is empty - never a
  /// sentinel Price, because Price{0} is intentionally unconstructable.
  [[nodiscard]] std::optional<Price> best_bid() const noexcept;
  [[nodiscard]] std::optional<Price> best_ask() const noexcept;

  /// The level resting at an exact price on one side, or nullptr if none.
  [[nodiscard]] const PriceLevel* bid_level(Price price) const noexcept;
  [[nodiscard]] const PriceLevel* ask_level(Price price) const noexcept;

  /// Visit every bid level in price priority (highest price first), passing
  /// each as `const PriceLevel&`. Use this only when the whole book really is
  /// needed; a single level is better reached through bid_level(Price). The
  /// visitor must not mutate the book. Representation-independent: no container
  /// type appears in this signature.
  template <typename Visitor> void for_each_bid_level(Visitor&& visitor) const {
    for (const auto& entry : bids_) {
      visitor(entry.second);
    }
  }

  /// Visit every ask level in price priority (lowest price first). See
  /// for_each_bid_level.
  template <typename Visitor> void for_each_ask_level(Visitor&& visitor) const {
    for (const auto& entry : asks_) {
      visitor(entry.second);
    }
  }

  /// Whether an OrderId is currently resting anywhere in this book.
  [[nodiscard]] bool contains(OrderId id) const noexcept { return active_ids_.contains(id); }

private:
  friend class MatchingEngine;

  /// Consume `quantity` from the front (highest time-priority) resting order of
  /// the level at (side, price). The MatchingEngine calls this as it fills an
  /// incoming order against resting liquidity, always for the current best
  /// level on `side`.
  ///
  /// If `quantity` equals the front order's quantity that order is fully
  /// removed: its OrderId leaves active tracking, the side's order count drops
  /// by one, and the price level is erased once it becomes empty. Otherwise the
  /// front order's quantity is reduced in place, keeping its FIFO position;
  /// counts and active-id tracking are unchanged.
  ///
  /// Precondition: a level exists at `price` on `side` and
  /// 0 < quantity <= that level's front order quantity. Under a valid
  /// precondition it does not throw and does not allocate.
  void consume_front(Side side, Price price, Quantity::value_type quantity);

  InstrumentId instrument_;

  // Baseline representation (internal only - see
  // docs/decisions/0003-order-book-baseline.md). Each side is an ordered map
  // whose comparator puts the best price at begin(), so best-price lookup and
  // priority-order traversal need no extra bookkeeping. The concrete type is
  // private on purpose: Phase 2 may benchmark and replace it.
  std::map<Price, PriceLevel, std::greater<>> bids_; // highest price first
  std::map<Price, PriceLevel, std::less<>> asks_;    // lowest price first

  // Membership set for duplicate-OrderId rejection. It holds ids only, not
  // locations: it is not an order index and must not grow into one for
  // cancellation (Phase 1C+). std::set reuses the total order OrderId already
  // defines, so it needs no std::hash specialisation.
  std::set<OrderId> active_ids_;

  std::size_t bid_order_count_ = 0;
  std::size_t ask_order_count_ = 0;

  // Shared body of consume_front() for whichever side map applies. Declared
  // here, defined (and instantiated for both sides) in order_book.cpp.
  template <typename LevelMap>
  void consume_front_impl(LevelMap& side, std::size_t& side_order_count, Price price,
                          Quantity::value_type quantity);
};

} // namespace mercury

#endif // MERCURY_ORDER_BOOK_HPP
