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
/// Phase 1B scope - IMPORTANT
/// --------------------------
/// This book only *rests* orders; it does not match. If a buy at 101 is added
/// while an ask at 100 rests, both simply sit in the book: the prices cross and
/// no trade occurs. A crossed book is therefore a normal, expected state in
/// Phase 1B and must NOT be read as exchange behaviour - matching (Phase 1C)
/// will make a crossed resting book impossible. There is likewise no
/// cancellation, modification, fill, or quantity mutation yet.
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
};

} // namespace mercury

#endif // MERCURY_ORDER_BOOK_HPP
