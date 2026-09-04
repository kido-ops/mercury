#include "mercury/matching_engine.hpp"

#include <algorithm>
#include <cassert>
#include <optional>
#include <stdexcept>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/order.hpp"
#include "mercury/order_book.hpp"
#include "mercury/price_level.hpp"
#include "mercury/types.hpp"

namespace mercury {

namespace {

/// Does the best opposite price cross an incoming order's limit?
///   an incoming BUY  crosses asks priced <= its limit
///   an incoming SELL crosses bids priced >= its limit
[[nodiscard]] bool crosses(Side taker_side, Price limit, Price opposite_best) noexcept {
  return taker_side == Side::Buy ? opposite_best <= limit : opposite_best >= limit;
}

} // namespace

std::vector<Execution> MatchingEngine::process(const Order& incoming) {
  if (incoming.instrument() != book_.instrument()) {
    throw std::invalid_argument{"MatchingEngine::process: order is for a different instrument"};
  }
  if (book_.contains(incoming.id())) {
    throw std::invalid_argument{"MatchingEngine::process: OrderId is already active in the book"};
  }
  return match_and_rest(incoming);
}

std::vector<Execution> MatchingEngine::match_and_rest(const Order& incoming) {
  const Side taker_side = incoming.side();
  const Side maker_side = opposite(taker_side);
  const Price limit = incoming.price();
  const Quantity::value_type original = incoming.quantity().value();
  Quantity::value_type remaining = original;

  std::vector<Execution> executions;

  while (remaining > 0) {
    const std::optional<Price> best =
        maker_side == Side::Sell ? book_.best_ask() : book_.best_bid();
    if (!best.has_value()) {
      break; // no opposite liquidity left
    }
    const Price maker_price = *best;
    if (!crosses(taker_side, limit, maker_price)) {
      break; // best opposite price no longer crosses the incoming limit
    }

    const PriceLevel* level =
        maker_side == Side::Sell ? book_.ask_level(maker_price) : book_.bid_level(maker_price);
    // Book invariant: a reported best price always has a non-empty level.
    assert(level != nullptr && !level->empty());

    const Order& maker = level->front();
    const Quantity::value_type fill = std::min(remaining, maker.quantity().value());

    executions.emplace_back(book_.instrument(), maker.id(), incoming.id(), taker_side, maker_price,
                            Quantity{fill});
    remaining -= fill;
    book_.consume_front(maker_side, maker_price, fill);
  }

  if (remaining == original) {
    book_.add_order(incoming); // nothing crossed: rest the order unchanged
  } else if (remaining > 0) {
    book_.add_order(incoming.with_reduced_quantity(original - remaining));
  }

  return executions;
}

bool MatchingEngine::cancel(OrderId id) noexcept { return book_.remove_resting(id).has_value(); }

std::optional<std::vector<Execution>> MatchingEngine::replace(OrderId id, Price new_price,
                                                              Quantity new_quantity) {
  const std::optional<Order> existing = book_.find_resting(id);
  if (!existing.has_value()) {
    return std::nullopt; // not resting: nothing to replace, nothing changed
  }

  const Order current = *existing;
  const Quantity::value_type old_quantity = current.quantity().value();
  const Quantity::value_type wanted = new_quantity.value();

  if (new_price == current.price()) {
    if (wanted == old_quantity) {
      return std::vector<Execution>{}; // no-op: same price, same size
    }
    if (wanted < old_quantity) {
      book_.reduce_resting(id, wanted); // downsize in slot: FIFO position kept
      return std::vector<Execution>{};
    }
    // wanted > old_quantity: a same-price size increase loses priority; it is
    // handled by the general path below (remove, then re-rest at the back).
  }

  // General path: drop the old order, then run the replacement through the same
  // matching path process() uses. Same OrderId, Side and InstrumentId; only
  // price and quantity change. Freeing the id first is what lets match_and_rest
  // treat the replacement as a fresh order.
  [[maybe_unused]] const std::optional<Order> removed = book_.remove_resting(id);
  assert(removed.has_value() && "replace: find_resting and remove_resting disagree");

  return match_and_rest(Order{id, book_.instrument(), current.side(), new_price, new_quantity});
}

} // namespace mercury
