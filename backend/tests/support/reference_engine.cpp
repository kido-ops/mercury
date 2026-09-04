#include "support/reference_engine.hpp"

#include <algorithm>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace mercury::test_support {

namespace {

// Does the best opposite price cross an incoming order's limit? (Mirrors the
// file-local helper in matching_engine.cpp.)
[[nodiscard]] bool crosses(Side taker_side, Price limit, Price opposite_best) noexcept {
  return taker_side == Side::Buy ? opposite_best <= limit : opposite_best >= limit;
}

} // namespace

std::size_t ReferenceEngine::level_count(const std::vector<Resting>& side) noexcept {
  std::size_t count = 0;
  std::optional<std::int64_t> current;
  for (const Resting& resting : side) {
    if (!current.has_value() || *current != resting.price.ticks()) {
      ++count;
      current = resting.price.ticks();
    }
  }
  return count;
}

bool ReferenceEngine::contains(OrderId id) const noexcept {
  const auto by_id = [id](const Resting& resting) { return resting.id == id; };
  return std::ranges::any_of(bids_, by_id) || std::ranges::any_of(asks_, by_id);
}

std::optional<Price> ReferenceEngine::best_bid() const noexcept {
  if (bids_.empty()) {
    return std::nullopt;
  }
  return bids_.front().price;
}

std::optional<Price> ReferenceEngine::best_ask() const noexcept {
  if (asks_.empty()) {
    return std::nullopt;
  }
  return asks_.front().price;
}

void ReferenceEngine::rest(const Order& order) {
  if (order.side() == Side::Buy) {
    bids_.push_back(Resting{.id = order.id(),
                            .price = order.price(),
                            .quantity = order.quantity(),
                            .seq = next_seq_++});
    std::ranges::sort(bids_, [](const Resting& a, const Resting& b) {
      return a.price != b.price ? a.price > b.price : a.seq < b.seq;
    });
  } else {
    asks_.push_back(Resting{.id = order.id(),
                            .price = order.price(),
                            .quantity = order.quantity(),
                            .seq = next_seq_++});
    std::ranges::sort(asks_, [](const Resting& a, const Resting& b) {
      return a.price != b.price ? a.price < b.price : a.seq < b.seq;
    });
  }
}

std::vector<Execution> ReferenceEngine::process(const Order& incoming) {
  if (incoming.instrument() != instrument_) {
    throw std::invalid_argument{"ReferenceEngine::process: order is for a different instrument"};
  }
  if (contains(incoming.id())) {
    throw std::invalid_argument{"ReferenceEngine::process: OrderId is already active"};
  }
  return match_and_rest(incoming);
}

std::vector<Execution> ReferenceEngine::match_and_rest(const Order& incoming) {
  const Side taker_side = incoming.side();
  const Price limit = incoming.price();
  const Quantity::value_type original = incoming.quantity().value();
  Quantity::value_type remaining = original;

  std::vector<Resting>& makers = opposite(taker_side) == Side::Buy ? bids_ : asks_;
  std::vector<Execution> executions;

  while (remaining > 0 && !makers.empty()) {
    const Price maker_price = makers.front().price; // best price: the vector is sorted
    if (!crosses(taker_side, limit, maker_price)) {
      break;
    }

    Resting& front = makers.front(); // oldest at the best price
    const Quantity::value_type fill = std::min(remaining, front.quantity.value());
    executions.emplace_back(instrument_, front.id, incoming.id(), taker_side, maker_price,
                            Quantity{fill});
    remaining -= fill;
    if (fill == front.quantity.value()) {
      makers.erase(makers.begin());
    } else {
      front.quantity = Quantity{front.quantity.value() - fill};
    }
  }

  if (remaining == original) {
    rest(incoming);
  } else if (remaining > 0) {
    rest(Order{incoming.id(), incoming.instrument(), incoming.side(), incoming.price(),
               Quantity{remaining}});
  }
  return executions;
}

bool ReferenceEngine::cancel(OrderId id) noexcept {
  const auto by_id = [id](const Resting& resting) { return resting.id == id; };
  if (const auto it = std::ranges::find_if(bids_, by_id); it != bids_.end()) {
    bids_.erase(it);
    return true;
  }
  if (const auto it = std::ranges::find_if(asks_, by_id); it != asks_.end()) {
    asks_.erase(it);
    return true;
  }
  return false;
}

std::optional<std::vector<Execution>> ReferenceEngine::replace(OrderId id, Price new_price,
                                                               Quantity new_quantity) {
  Resting* found = nullptr;
  Side side = Side::Buy;
  for (Resting& resting : bids_) {
    if (resting.id == id) {
      found = &resting;
      side = Side::Buy;
      break;
    }
  }
  if (found == nullptr) {
    for (Resting& resting : asks_) {
      if (resting.id == id) {
        found = &resting;
        side = Side::Sell;
        break;
      }
    }
  }
  if (found == nullptr) {
    return std::nullopt;
  }

  const Quantity::value_type old_quantity = found->quantity.value();
  const Quantity::value_type wanted = new_quantity.value();

  if (new_price == found->price) {
    if (wanted == old_quantity) {
      return std::vector<Execution>{};
    }
    if (wanted < old_quantity) {
      found->quantity = Quantity{wanted}; // in-slot downsize: seq / position kept
      return std::vector<Execution>{};
    }
    // wanted > old_quantity: same-price size increase loses priority -> general path.
  }

  cancel(id); // frees the id (invalidates `found`)
  return match_and_rest(Order{id, instrument_, side, new_price, new_quantity});
}

std::string ReferenceEngine::describe() const {
  std::ostringstream out;
  out << "n=" << order_count() << " nb=" << bid_order_count() << " na=" << ask_order_count()
      << " lb=" << bid_level_count() << " la=" << ask_level_count();

  out << " bb=";
  if (const std::optional<Price> best = best_bid(); best.has_value()) {
    out << best->ticks();
  } else {
    out << '-';
  }
  out << " ba=";
  if (const std::optional<Price> best = best_ask(); best.has_value()) {
    out << best->ticks();
  } else {
    out << '-';
  }

  const auto dump = [&out](char tag, const std::vector<Resting>& side) {
    std::optional<std::int64_t> current;
    for (const Resting& resting : side) {
      if (!current.has_value() || *current != resting.price.ticks()) {
        if (current.has_value()) {
          out << ')';
        }
        out << ' ' << tag << resting.price.ticks() << '(';
        current = resting.price.ticks();
      }
      out << resting.id.value() << ':' << resting.quantity.value() << ',';
    }
    if (current.has_value()) {
      out << ')';
    }
  };
  dump('B', bids_);
  dump('A', asks_);
  return out.str();
}

} // namespace mercury::test_support
