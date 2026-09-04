#include "mercury/order_book.hpp"

#include <cassert>
#include <optional>
#include <stdexcept>

namespace mercury {

namespace {

/// Place an order into one side's level map. Creates the level if this is the
/// first order at that price. Strong exception guarantee: if append() throws
/// (only std::bad_alloc is possible), a level that was created solely for this
/// order is removed again, so the side is left exactly as it was found.
///
/// A small file-local template rather than duplicated code: the two sides
/// differ only in their comparator, and the rollback logic is worth keeping
/// single-sourced for correctness.
template <typename LevelMap> void insert_into_side(LevelMap& side, const Order& order) {
  const auto [level_it, level_created] = side.try_emplace(order.price(), order.price());
  try {
    level_it->second.append(order);
  } catch (...) {
    if (level_created) {
      side.erase(level_it);
    }
    throw;
  }
}

} // namespace

void OrderBook::add_order(const Order& order) {
  if (order.instrument() != instrument_) {
    throw std::invalid_argument{"OrderBook::add_order: order is for a different instrument"};
  }
  if (active_ids_.contains(order.id())) {
    throw std::invalid_argument{"OrderBook::add_order: OrderId is already active in this book"};
  }

  // Reserve the id first. std::set::insert has the strong guarantee, so if it
  // throws the book is untouched. If a later step throws, undo this one.
  const auto id_it = active_ids_.insert(order.id()).first;

  try {
    if (order.side() == Side::Buy) {
      insert_into_side(bids_, order);
      ++bid_order_count_;
    } else {
      insert_into_side(asks_, order);
      ++ask_order_count_;
    }
  } catch (...) {
    active_ids_.erase(id_it);
    throw;
  }
}

std::optional<Price> OrderBook::best_bid() const noexcept {
  if (bids_.empty()) {
    return std::nullopt;
  }
  return bids_.begin()->first;
}

std::optional<Price> OrderBook::best_ask() const noexcept {
  if (asks_.empty()) {
    return std::nullopt;
  }
  return asks_.begin()->first;
}

const PriceLevel* OrderBook::bid_level(Price price) const noexcept {
  const auto it = bids_.find(price);
  return it == bids_.end() ? nullptr : &it->second;
}

const PriceLevel* OrderBook::ask_level(Price price) const noexcept {
  const auto it = asks_.find(price);
  return it == asks_.end() ? nullptr : &it->second;
}

template <typename LevelMap>
void OrderBook::consume_front_impl(LevelMap& side, std::size_t& side_order_count, Price price,
                                   Quantity::value_type quantity) {
  const auto it = side.find(price);
  assert(it != side.end() && "consume_front: no level at that price");

  PriceLevel& level = it->second;
  assert(!level.empty());

  const Quantity::value_type available = level.front().quantity().value();
  assert(quantity > 0 && quantity <= available);

  if (quantity == available) {
    const OrderId maker_id = level.front().id();
    level.remove_front();
    active_ids_.erase(maker_id);
    --side_order_count;
    if (level.empty()) {
      side.erase(it);
    }
  } else {
    level.reduce_front(quantity);
  }
}

void OrderBook::consume_front(Side side, Price price, Quantity::value_type quantity) {
  if (side == Side::Buy) {
    consume_front_impl(bids_, bid_order_count_, price, quantity);
  } else {
    consume_front_impl(asks_, ask_order_count_, price, quantity);
  }
}

template <typename LevelMap>
std::optional<Order> OrderBook::scan_remove_impl(LevelMap& side, std::size_t& side_order_count,
                                                 OrderId id) {
  for (auto it = side.begin(); it != side.end(); ++it) {
    PriceLevel& level = it->second;

    std::optional<Order> found;
    for (const Order& order : level) {
      if (order.id() == id) {
        found = order;
        break;
      }
    }
    if (!found.has_value()) {
      continue;
    }

    [[maybe_unused]] const bool erased = level.remove(id);
    assert(erased && "scan_remove_impl: level lost the id between find and remove");
    --side_order_count;
    if (level.empty()) {
      side.erase(it);
    }
    return found;
  }
  return std::nullopt;
}

template <typename LevelMap>
bool OrderBook::scan_reduce_impl(LevelMap& side, OrderId id, Quantity::value_type new_quantity) {
  for (auto& entry : side) {
    if (entry.second.reduce(id, new_quantity)) {
      return true;
    }
  }
  return false;
}

std::optional<Order> OrderBook::find_resting(OrderId id) const noexcept {
  if (!active_ids_.contains(id)) {
    return std::nullopt;
  }
  for (const auto& entry : bids_) {
    for (const Order& order : entry.second) {
      if (order.id() == id) {
        return order;
      }
    }
  }
  for (const auto& entry : asks_) {
    for (const Order& order : entry.second) {
      if (order.id() == id) {
        return order;
      }
    }
  }
  return std::nullopt;
}

std::optional<Order> OrderBook::remove_resting(OrderId id) noexcept {
  if (!active_ids_.contains(id)) {
    return std::nullopt;
  }

  std::optional<Order> removed = scan_remove_impl(bids_, bid_order_count_, id);
  if (!removed.has_value()) {
    removed = scan_remove_impl(asks_, ask_order_count_, id);
  }
  if (removed.has_value()) {
    active_ids_.erase(id);
  }
  return removed;
}

void OrderBook::reduce_resting(OrderId id, Quantity::value_type new_quantity) {
  assert(active_ids_.contains(id) && "reduce_resting: id is not active");
  if (scan_reduce_impl(bids_, id, new_quantity)) {
    return;
  }
  [[maybe_unused]] const bool reduced = scan_reduce_impl(asks_, id, new_quantity);
  assert(reduced && "reduce_resting: id is active but not resting on either side");
}

} // namespace mercury
