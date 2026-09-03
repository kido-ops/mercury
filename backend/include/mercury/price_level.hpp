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
/// Phase 1B scope: a level only grows. There is no removal, fill, or quantity
/// mutation - those arrive with matching in Phase 1C. The only mutation exposed
/// is append(), which the OrderBook calls; every other member is read-only.
///
/// FIFO storage is a std::deque<Order>. Rationale: a level is conceptually a
/// queue - append at the back now, and in Phase 1C consume from the front as
/// orders match. std::deque is the standard container whose complexity
/// guarantees match that access pattern (amortised O(1) push_back, O(1)
/// pop_front) without the O(n) shifting a std::vector front-erase would cost or
/// the per-node indirection of a list. It is the honest baseline, not a
/// performance claim; Phase 2 will benchmark it against alternatives. See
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

  /// FIFO iteration: begin() is the highest time priority (first to trade when
  /// matching arrives in Phase 1C), end() the lowest. Const-only - consumers
  /// and tests can read the queue but never mutate it through this view.
  [[nodiscard]] const_iterator begin() const noexcept { return orders_.begin(); }
  [[nodiscard]] const_iterator end() const noexcept { return orders_.end(); }

  /// Append an order behind everyone already resting at this price. The caller
  /// (OrderBook) guarantees order.price() == price(). Strong exception
  /// guarantee: if it throws, the level is unchanged.
  void append(const Order& order);

private:
  Price price_;
  std::deque<Order> orders_;
};

} // namespace mercury

#endif // MERCURY_PRICE_LEVEL_HPP
