#include "mercury/price_level.hpp"

#include <algorithm>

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

bool PriceLevel::remove(OrderId id) noexcept {
  const auto it =
      std::ranges::find_if(orders_, [id](const Order& order) { return order.id() == id; });
  if (it == orders_.end()) {
    return false;
  }
  orders_.erase(it);
  return true;
}

bool PriceLevel::reduce(OrderId id, Quantity::value_type new_quantity) {
  const auto it =
      std::ranges::find_if(orders_, [id](const Order& order) { return order.id() == id; });
  if (it == orders_.end()) {
    return false;
  }
  const Quantity::value_type filled = it->quantity().value() - new_quantity;
  *it = it->with_reduced_quantity(filled); // in-slot: FIFO position preserved
  return true;
}

} // namespace mercury
