#ifndef MERCURY_PRICE_LEVEL_HPP
#define MERCURY_PRICE_LEVEL_HPP

#include <cstddef>
#include <deque>

#include "mercury/order.hpp"
#include "mercury/types.hpp"

namespace mercury {

/// Every resting order sitting at a single Price, held in strict time priority:
/// the order at the front was inserted first and ranks ahead of the orders
/// behind it. Time priority here is *positional* - it is the order of
/// insertion, not any timestamp. Phase 1B deliberately has no clock.
///
/// Mutation is driven by the OrderBook. append() adds resting liquidity (the
/// level-local counterpart of OrderBook::add_order). The matching mutators,
/// remove_front() for a full fill and reduce_front() for a partial one, are
/// private and reachable only by OrderBook (declared `friend`), so an
/// arbitrary consumer cannot consume liquidity out from under the book's
/// active-id and count bookkeeping. A partial fill leaves the order at the
/// front, so its time priority survives.
///
/// Phase 1D adds two more OrderBook-only mutators for cancellation and
/// modify/replace: remove(OrderId) takes an order out from anywhere in the
/// queue (not just the front), and reduce(OrderId, new_quantity) shrinks an
/// order in its current slot so a same-price downsize keeps its FIFO position.
/// Both do a linear scan of the level; they are the honest baseline, not a
/// performance claim (see docs/decisions/0005-cancel-replace.md).
///
/// FIFO storage is a std::deque<Order>. Rationale: a level is conceptually a
/// queue - append at the back, consume from the front as orders match.
/// std::deque is the standard container whose complexity guarantees match that
/// access pattern (amortised O(1) push_back, O(1) pop_front) without the O(n)
/// shifting a std::vector front-erase would cost or the per-node indirection of
/// a list. It is the honest baseline, not a performance claim; Phase 2 will
/// benchmark it against alternatives. See
/// docs/decisions/0003-order-book-baseline.md.
class PriceLevel {
public:
  using const_iterator = std::deque<Order>::const_iterator;

  explicit PriceLevel(Price price) noexcept : price_{price} {}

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
  /// guarantee: if it throws, the level is unchanged.
  void append(const Order& order);

private:
  friend class OrderBook;

  /// Remove the fully-filled front order. Precondition: !empty(). Does not
  /// throw: no allocation, and Order's destructor is trivial. OrderBook-only:
  /// it does not touch the book's active-id set or order counts.
  void remove_front() noexcept;

  /// Reduce the front order's quantity by `filled`, in place, so it keeps its
  /// FIFO position. Precondition: !empty() and
  /// 0 < filled < front().quantity().value() (a full fill is remove_front()).
  /// OrderBook-only.
  void reduce_front(Quantity::value_type filled);

  /// Remove the resting order with `id` from anywhere in this level, closing the
  /// gap and preserving the relative order of the survivors. Linear scan.
  /// Returns true if an order was removed, false if `id` is not at this level.
  /// noexcept: erasing shifts trivially-copyable Orders, which neither allocates
  /// nor throws. OrderBook-only: it does not touch the book's active-id set or
  /// order counts.
  bool remove(OrderId id) noexcept;

  /// Reduce the resting order with `id` to `new_quantity`, in its current slot,
  /// so it keeps its FIFO position. Linear scan. Returns true if the order was
  /// found and reduced, false if `id` is not at this level. Precondition (when
  /// found): 0 < new_quantity < that order's current quantity - a no-op resize
  /// and a full removal are the caller's to detect, not this method's.
  /// OrderBook-only.
  bool reduce(OrderId id, Quantity::value_type new_quantity);

  Price price_;
  std::deque<Order> orders_;
};

} // namespace mercury

#endif // MERCURY_PRICE_LEVEL_HPP
