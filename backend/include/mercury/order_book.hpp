#ifndef MERCURY_ORDER_BOOK_HPP
#define MERCURY_ORDER_BOOK_HPP

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>

#include "mercury/node_pool.hpp"
#include "mercury/order.hpp"
#include "mercury/price_level.hpp"
#include "mercury/types.hpp"

namespace mercury {

class OrderBook;

// Forward-declared so OrderBook can grant it friendship below. Defined only in
// test code (backend/tests/support/book_testing.hpp); production code never
// calls it. This is the "friend/test helper" seam Phase 2C uses to check the
// location index against the resting book without putting index internals in
// the public API - see docs/decisions/0009-order-location-index.md.
namespace test_support {
void assert_index_consistent(const OrderBook& book);
} // namespace test_support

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
/// matchable crossed liquidity.
///
/// add_order() stays public as the low-level resting operation. Every other
/// mutation is private and reachable only by MatchingEngine (declared
/// `friend`), so an arbitrary consumer cannot desynchronise the location index
/// or the order counts:
///   * consume_front() removes/reduces filled liquidity at the front of a
///     level (Phase 1C matching);
///   * remove_resting() / reduce_resting() locate an order anywhere by
///     OrderId and take it out or shrink it in place (Phase 1D
///     cancel / modify-replace), and find_resting() peeks one by OrderId.
/// The public order-management surface is MatchingEngine::process / cancel /
/// replace; because replace routes removals and re-matching back through the
/// engine's matching path, a book the engine manages is never left crossed.
///
/// Phase 1D's by-id operations did a linear scan (docs/decisions/0005-cancel-replace.md);
/// Phase 2A/2B measured and profiled that scan (docs/decisions/0007,
/// 0008-profiling-findings.md) and Phase 2C replaced it with an
/// OrderId -> {Side, Price, stable-handle} index (`locations_`, below), so
/// find_resting/remove_resting/reduce_resting are now O(log N) with no scan.
/// See docs/decisions/0009-order-location-index.md.
class OrderBook {
public:
  explicit OrderBook(InstrumentId instrument);

  // The containers' allocators point at *pools_, which lives on the heap.
  //  - Move construction is safe: the unique_ptr moves, the heap NodePools
  //    stays put, and the moved maps keep allocators that still point at it.
  //  - Move assignment is not: the defaulted version would destroy this book's
  //    pools while its old nodes are still alive. Deleted.
  //  - Copying would make two books share one pool. Deleted.
  OrderBook(const OrderBook&) = delete;
  OrderBook& operator=(const OrderBook&) = delete;
  OrderBook(OrderBook&&) noexcept = default;
  OrderBook& operator=(OrderBook&&) = delete;
  ~OrderBook() = default;

  [[nodiscard]] InstrumentId instrument() const noexcept { return instrument_; }

  /// Rest a limit order in the book.
  ///
  /// Throws std::invalid_argument if the order is for a different instrument,
  /// or if its OrderId is already active in this book. On any rejection the
  /// book is left exactly as it was (strong exception guarantee). This follows
  /// the Phase 1A rule: validate at the ingestion boundary, keep inspection
  /// non-throwing.
  void add_order(const Order& order);

  [[nodiscard]] bool empty() const noexcept { return locations_.empty(); }
  [[nodiscard]] std::size_t order_count() const noexcept { return locations_.size(); }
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
  [[nodiscard]] bool contains(OrderId id) const noexcept { return locations_.contains(id); }

  /// Container nodes currently drawn from this book's pools (diagnostics and
  /// leak tests: an empty book holds zero).
  [[nodiscard]] std::size_t pooled_nodes() const noexcept {
    return pools_ ? pools_->live_blocks() : 0;
  }

private:
  friend class MatchingEngine;
  friend void test_support::assert_index_consistent(const OrderBook&);

  /// Consume `quantity` from the front (highest time-priority) resting order of
  /// the level at (side, price). The MatchingEngine calls this as it fills an
  /// incoming order against resting liquidity, always for the current best
  /// level on `side`.
  ///
  /// If `quantity` equals the front order's quantity that order is fully
  /// removed: its OrderId leaves the location index, the side's order count
  /// drops by one, and the price level is erased once it becomes empty.
  /// Otherwise the front order's quantity is reduced in place, keeping its
  /// FIFO position; counts and the index are unchanged (the order keeps the
  /// same node, so its indexed iterator stays valid).
  ///
  /// Precondition: a level exists at `price` on `side` and
  /// 0 < quantity <= that level's front order quantity. Under a valid
  /// precondition it does not throw and does not allocate.
  void consume_front(Side side, Price price, Quantity::value_type quantity);

  /// Best level on a side in one lookup: `best_ask()` followed by
  /// `ask_level(price)` (or the bid equivalents) are the same std::map key
  /// looked up twice (docs/decisions/0008-profiling-findings.md, finding 3).
  /// MatchingEngine's sweep loop uses these instead. std::nullopt when the
  /// side is empty.
  [[nodiscard]] std::optional<std::pair<Price, const PriceLevel*>> best_bid_level() const noexcept;
  [[nodiscard]] std::optional<std::pair<Price, const PriceLevel*>> best_ask_level() const noexcept;

  /// Peek at the resting order with `id`, returning a copy (never a pointer
  /// into a level, which a later mutation could dangle), or std::nullopt if no
  /// such order is resting. O(log N): one lookup in the location index, no
  /// scan. Used by replace() to read an order's side / price / quantity before
  /// deciding between the in-slot fast path and the remove-then-rematch
  /// general path.
  [[nodiscard]] std::optional<Order> find_resting(OrderId id) const noexcept;

  /// Remove the resting order with `id` from wherever it sits: erase it from its
  /// level's queue, drop `id` from the location index, decrement that side's
  /// order count, and erase the level if it became empty. Returns the removed
  /// order, or std::nullopt if `id` was not resting. noexcept and fully atomic -
  /// it either removes the order or changes nothing. O(log N): one index
  /// lookup, one level lookup (to check emptiness / possibly erase it), no
  /// scan. Backs MatchingEngine::cancel and the replace() general path.
  std::optional<Order> remove_resting(OrderId id) noexcept;

  /// Shrink the resting order with `id` to `new_quantity` in its current queue
  /// slot, so it keeps its FIFO position; counts and the location index are
  /// unchanged (same node). This is replace()'s same-price downsize fast path.
  /// O(log N): one index lookup, no scan. Precondition: `id` is resting and
  /// 0 < new_quantity < its current quantity.
  void reduce_resting(OrderId id, Quantity::value_type new_quantity);

  InstrumentId instrument_;

  // Declared before every container so it is constructed first and destroyed
  // last: all list, level-map and index nodes are carved from these pools
  // (ADR 0014) instead of one malloc/free per node.
  std::unique_ptr<NodePools> pools_;

  template <typename Compare>
  using LevelMap =
      std::map<Price, PriceLevel, Compare, PoolAllocator<std::pair<const Price, PriceLevel>>>;

  // Baseline representation (internal only - see
  // docs/decisions/0003-order-book-baseline.md). Each side is an ordered map
  // whose comparator puts the best price at begin(), so best-price lookup and
  // priority-order traversal need no extra bookkeeping. The concrete type is
  // private on purpose: Phase 2 may benchmark and replace it.
  LevelMap<std::greater<>> bids_; // highest price first
  LevelMap<std::less<>> asks_;    // lowest price first

  // Where a resting order actually sits: which side/price it's at (to find or
  // erase its level) and a handle straight to its node (to act on it with no
  // scan). `it` is a PriceLevel::iterator - valid for as long as this order
  // rests, unaffected by any other insertion/erasure anywhere in the book,
  // because the level's storage is now std::list (see price_level.hpp). This
  // struct also replaces Phase 1D's active_ids_ membership set: `locations_`
  // is both the duplicate-id/contains() check and the location index, one
  // source of truth instead of two. See
  // docs/decisions/0009-order-location-index.md.
  struct OrderLocation {
    Side side;
    Price price;
    PriceLevel::iterator it;
  };
  std::map<OrderId, OrderLocation, std::less<OrderId>,
           PoolAllocator<std::pair<const OrderId, OrderLocation>>>
      locations_;

  std::size_t bid_order_count_ = 0;
  std::size_t ask_order_count_ = 0;

  // Shared body of consume_front() for whichever side map applies. Declared
  // here, defined (and instantiated for both sides) in order_book.cpp.
  template <typename LevelMap>
  void consume_front_impl(LevelMap& side, std::size_t& side_order_count, Price price,
                          Quantity::value_type quantity);

  // Shared body of add_order() for whichever side map applies: creates the
  // level if needed, appends, and indexes the result, rolling back on
  // exception so the book is left exactly as found. Defined (and instantiated
  // for both sides) in order_book.cpp.
  template <typename LevelMap> void insert_into_side(LevelMap& side, const Order& order);

  // Shared body of remove_resting() for whichever side map applies: erases the
  // node at `loc.it` via the level found at `loc.price`, fixes the side count,
  // and drops an emptied level. Defined (and instantiated for both sides) in
  // order_book.cpp. Does not touch locations_ - the caller erases the index
  // entry once this returns.
  template <typename LevelMap>
  void remove_from_side(LevelMap& side, std::size_t& side_order_count, const OrderLocation& loc);

  // Mutable PriceLevel* for a location's (side, price), or nullptr - used by
  // reduce_resting() to reach the level that owns `loc.it`. O(log #levels).
  [[nodiscard]] PriceLevel* level_for(const OrderLocation& loc) noexcept;
};

} // namespace mercury

#endif // MERCURY_ORDER_BOOK_HPP
