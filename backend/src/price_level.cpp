#include "mercury/price_level.hpp"

namespace mercury {

Quantity::value_type PriceLevel::total_quantity() const noexcept {
  Quantity::value_type sum = 0;
  for (const Order& order : orders_) {
    sum += order.quantity().value();
  }
  return sum;
}

void PriceLevel::append(const Order& order) { orders_.push_back(order); }

void PriceLevel::remove_front() noexcept { orders_.pop_front(); }

void PriceLevel::reduce_front(Quantity::value_type filled) {
  Order& head = orders_.front();
  head = head.with_reduced_quantity(filled);
}

} // namespace mercury
