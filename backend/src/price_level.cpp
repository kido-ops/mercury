#include "mercury/price_level.hpp"

#include <iterator>

namespace mercury {

Quantity::value_type PriceLevel::total_quantity() const noexcept {
  Quantity::value_type sum = 0;
  for (const Order& order : orders_) {
    sum += order.quantity().value();
  }
  return sum;
}

PriceLevel::iterator PriceLevel::append(const Order& order) {
  orders_.push_back(order);
  return std::prev(orders_.end());
}

void PriceLevel::remove_front() noexcept { orders_.pop_front(); }

void PriceLevel::reduce_front(Quantity::value_type filled) {
  Order& head = orders_.front();
  head = head.with_reduced_quantity(filled);
}

void PriceLevel::remove_at(iterator it) noexcept { orders_.erase(it); }

void PriceLevel::reduce_at(iterator it, Quantity::value_type new_quantity) {
  const Quantity::value_type filled = it->quantity().value() - new_quantity;
  *it = it->with_reduced_quantity(filled); // in-slot: FIFO position preserved
}

} // namespace mercury
