#include "mercury/order_book.hpp"

#include <cassert>
#include <optional>
#include <stdexcept>
#include <utility>

namespace mercury {

OrderBook::OrderBook(InstrumentId instrument)
    : instrument_{instrument}, pools_{std::make_unique<NodePools>()},
      bids_{PoolAllocator<std::pair<const Price, PriceLevel>>{*pools_}},
      asks_{PoolAllocator<std::pair<const Price, PriceLevel>>{*pools_}},
      locations_{PoolAllocator<std::pair<const OrderId, OrderLocation>>{*pools_}} {}

void OrderBook::add_order(const Order& order) {
  if (order.instrument() != instrument_) {
    throw std::invalid_argument{"OrderBook::add_order: order is for a different instrument"};
  }
  if (locations_.contains(order.id())) {
    throw std::invalid_argument{"OrderBook::add_order: OrderId is already active in this book"};
  }

  if (order.side() == Side::Buy) {
    insert_into_side(bids_, order);
    ++bid_order_count_;
  } else {
    insert_into_side(asks_, order);
    ++ask_order_count_;
  }
}

template <typename LevelMap> void OrderBook::insert_into_side(LevelMap& side, const Order& order) {
  const auto [level_it, level_created] =
      side.try_emplace(order.price(), order.price(), PoolAllocator<Order>{*pools_});
  PriceLevel& level = level_it->second;

  // Track whether append() succeeded so the catch block knows whether there is
  // a list node to roll back, in addition to a possibly-just-created level.
  std::optional<PriceLevel::iterator> appended_at;
  try {
    appended_at = level.append(order);
    locations_.emplace(
        order.id(),
        OrderLocation{.side = order.side(), .price = order.price(), .it = *appended_at});
  } catch (...) {
    if (appended_at.has_value()) {
      level.remove_at(*appended_at);
    }
    if (level_created) {
      side.erase(level_it);
    }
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

std::optional<std::pair<Price, const PriceLevel*>> OrderBook::best_bid_level() const noexcept {
  if (bids_.empty()) {
    return std::nullopt;
  }
  const auto it = bids_.begin();
  return std::make_pair(it->first, &it->second);
}

std::optional<std::pair<Price, const PriceLevel*>> OrderBook::best_ask_level() const noexcept {
  if (asks_.empty()) {
    return std::nullopt;
  }
  const auto it = asks_.begin();
  return std::make_pair(it->first, &it->second);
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
    locations_.erase(maker_id);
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
void OrderBook::remove_from_side(LevelMap& side, std::size_t& side_order_count,
                                 const OrderLocation& loc) {
  const auto level_it = side.find(loc.price);
  assert(level_it != side.end() && "remove_from_side: no level at the indexed price");
  PriceLevel& level = level_it->second;

  level.remove_at(loc.it);
  --side_order_count;
  if (level.empty()) {
    side.erase(level_it);
  }
}

PriceLevel* OrderBook::level_for(const OrderLocation& loc) noexcept {
  if (loc.side == Side::Buy) {
    const auto it = bids_.find(loc.price);
    return it == bids_.end() ? nullptr : &it->second;
  }
  const auto it = asks_.find(loc.price);
  return it == asks_.end() ? nullptr : &it->second;
}

std::optional<Order> OrderBook::find_resting(OrderId id) const noexcept {
  const auto it = locations_.find(id);
  if (it == locations_.end()) {
    return std::nullopt;
  }
  return *it->second.it;
}

std::optional<Order> OrderBook::remove_resting(OrderId id) noexcept {
  const auto loc_it = locations_.find(id);
  if (loc_it == locations_.end()) {
    return std::nullopt;
  }

  const OrderLocation loc = loc_it->second; // copy: erasing the map entry below
  const Order removed = *loc.it;            // must not dangle a reference into it

  if (loc.side == Side::Buy) {
    remove_from_side(bids_, bid_order_count_, loc);
  } else {
    remove_from_side(asks_, ask_order_count_, loc);
  }
  locations_.erase(loc_it);
  return removed;
}

void OrderBook::reduce_resting(OrderId id, Quantity::value_type new_quantity) {
  const auto loc_it = locations_.find(id);
  assert(loc_it != locations_.end() && "reduce_resting: id is not active");
  const OrderLocation& loc = loc_it->second;

  assert(level_for(loc) != nullptr && "reduce_resting: indexed price has no level");
  PriceLevel::reduce_at(loc.it, new_quantity);
}

} // namespace mercury
