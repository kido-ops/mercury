#ifndef MERCURY_PRICE_LEVEL_HPP
#define MERCURY_PRICE_LEVEL_HPP

#include <cstddef>
#include <list>

#include "mercury/node_pool.hpp"
#include "mercury/order.hpp"
#include "mercury/types.hpp"

namespace mercury {

/// Every resting order sitting at a single Price, held in strict time priority:
/// the order at the front was inserted first and ranks ahead of the orders
/// behind it. Time priority here is *positional* - it is the order of
/// insertion, not any timestamp. Phase 1B deliberately has no clock.
///
/// Mutation is driven by the OrderBook. append() adds resting liquidity (the
/// level-local counterpart of OrderBook::add_order) and returns an iterator to
/// the new node so OrderBook can index it directly. The matching mutators,
/// remove_front() for a full fill and reduce_front() for a partial one, are
/// private and reachable only by OrderBook (declared `friend`), so an
/// arbitrary consumer cannot consume liquidity out from under the book's
/// location-index and count bookkeeping. A partial fill leaves the order at
/// the front, so its time priority survives.
///
/// Phase 2C adds two more OrderBook-only mutators for cancellation and
/// modify/replace: remove_at(iterator) takes an order out from anywhere in the
/// queue given a handle OrderBook already holds (not just the front), and
/// reduce_at(iterator, new_quantity) shrinks an order in its current slot so a
/// same-price downsize keeps its FIFO position. Neither scans: OrderBook's
/// location index (docs/decisions/0009-order-location-index.md) hands them the
/// exact node. Phase 1D's by-id remove(OrderId)/reduce(OrderId, quantity), which
/// did their own linear scan, are retired now that the index makes them
/// unnecessary.
///
/// FIFO storage is a std::list<Order>. Phase 1B chose std::deque for this
/// (docs/decisions/0003-order-book-baseline.md) specifically because nothing
/// yet needed a stable per-order handle. Phase 2B profiling
/// (docs/decisions/0008-profiling-findings.md) found that cancel/replace need
/// exactly that: a handle usable after arbitrary other insertions and removals
/// in the same level. std::deque does not offer it - erasing from the middle
/// invalidates every iterator and reference in that deque - while std::list's
/// erase(it) invalidates only `it` itself and never touches iterators to any
/// other node. front()/pop_front()/push_back() keep the same O(1) complexity
/// class as before; the trade is a per-order heap allocation (a list node)
/// instead of deque's chunked storage, and worse locality when a level is
/// scanned in full (total_quantity(), invariant checks). See
/// docs/decisions/0009-order-location-index.md for the measured trade-off.
class PriceLevel {
private:
  // Declared ahead of the public section, private throughout: append() (below)
  // needs to name this type as its return type, and a member function's return
  // type is resolved at the point it's parsed, not deferred to a complete-class
  // context the way a body or default argument would be. Access stays private
  // either way - only OrderBook (friend, see below) can hold one.
  using OrderList = std::list<Order, PoolAllocator<Order>>;
  using iterator = OrderList::iterator;

public:
  using const_iterator = OrderList::const_iterator;

  explicit PriceLevel(Price price) noexcept : price_{price} {}
  /// Level whose list nodes come from an OrderBook's NodePools (ADR 0014).
  PriceLevel(Price price, const PoolAllocator<Order>& alloc) noexcept
      : price_{price}, orders_{alloc} {}

  [[nodiscard]] Price price() const noexcept { return price_; }
  [[nodiscard]] bool empty() const noexcept { return orders_.empty(); }
  [[nodiscard]] std::size_t order_count() const noexcept { return orders_.size(); }

  /// Sum of the quantities of every order at this level. Computed on demand
  /// from the contained orders; nothing is cached. A cached running total is a
  /// possible Phase 2+ optimisation, to be justified by a benchmark rather
  /// than assumed here.
  [[nodiscard]] Quantity::value_type total_quantity() const noexcept;

  /// FIFO iteration: begin() is the highest time priority, end() the lowest.
  /// Const-only - consumers and tests can read the queue but never mutate it
  /// through this view.
  [[nodiscard]] const_iterator begin() const noexcept { return orders_.begin(); }
  [[nodiscard]] const_iterator end() const noexcept { return orders_.end(); }

  /// The highest time-priority resting order: the next one to trade when this
  /// level is the best on its side. Precondition: !empty().
  [[nodiscard]] const Order& front() const noexcept { return orders_.front(); }

  /// Append an order behind everyone already resting at this price. The caller
  /// (OrderBook) guarantees order.price() == price(). Strong exception
  /// guarantee: if it throws, the level is unchanged. Returns an iterator to
  /// the new node - std::list::push_back never invalidates any other iterator
  /// in this level, so OrderBook can keep this handle in its location index
  /// for as long as the order rests, across any other append/erase on this or
  /// any other level.
  iterator append(const Order& order);

private:
  friend class OrderBook;

  // `iterator` (the stable per-order handle append() returns) is declared
  // above, ahead of the public section - see the comment there. Valid from the
  // moment append() returns it until this exact node is erased (via
  // remove_at(), remove_front(), or destruction of the level); unaffected by
  // any other insertion or erasure in this list, and by anything happening to
  // any other price level. Never exposed publicly - see
  // docs/decisions/0009-order-location-index.md for why OrderBook, not a
  // caller, is the only thing allowed to hold one.

  /// Remove the fully-filled front order. Precondition: !empty(). Does not
  /// throw: no allocation, and Order's destructor is trivial. OrderBook-only:
  /// it does not touch the book's location index or order counts.
  void remove_front() noexcept;

  /// Reduce the front order's quantity by `filled`, in place, so it keeps its
  /// FIFO position. Precondition: !empty() and
  /// 0 < filled < front().quantity().value() (a full fill is remove_front()).
  /// OrderBook-only.
  void reduce_front(Quantity::value_type filled);

  /// Remove the order at `it` from anywhere in this level, preserving the
  /// relative order of the survivors. `it` must be a valid iterator into this
  /// level's list (OrderBook gets it from its location index, itself populated
  /// by append()). O(1), no scan. noexcept: erasing a list node neither
  /// allocates nor throws. OrderBook-only: it does not touch the book's
  /// location index or order counts.
  void remove_at(iterator it) noexcept;

  /// Reduce the order at `it` to `new_quantity`, in its current slot, so it
  /// keeps its FIFO position. O(1), no scan. Precondition:
  /// 0 < new_quantity < that order's current quantity - a no-op resize and a
  /// full removal are the caller's to detect, not this method's. OrderBook-only.
  /// static: unlike remove_at, this only ever touches *it, never orders_ - see
  /// price_level.cpp.
  static void reduce_at(iterator it, Quantity::value_type new_quantity);

  Price price_;
  OrderList orders_;
};

} // namespace mercury

#endif // MERCURY_PRICE_LEVEL_HPP
