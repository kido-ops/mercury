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

} // namespace mercury
