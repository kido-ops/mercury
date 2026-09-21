#include "mercury/gateway/order_entry_service.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/order.hpp"
#include "mercury/types.hpp"

namespace mercury::gateway {

namespace {

std::vector<FillLine> to_fill_lines(const std::vector<Execution>& executions) {
  std::vector<FillLine> fills;
  fills.reserve(executions.size());
  for (const Execution& execution : executions) {
    fills.push_back(FillLine{.maker_id = execution.maker().value(),
                             .taker_id = execution.taker().value(),
                             .price = execution.price().ticks(),
                             .quantity = execution.quantity().value(),
                             .aggressor = execution.aggressor()});
  }
  return fills;
}

std::int64_t total_filled(const std::vector<Execution>& executions) {
  std::int64_t filled = 0;
  for (const Execution& execution : executions) {
    filled += execution.quantity().value();
  }
  return filled;
}

// Shared shape for "an order (or replacement) went through the matching path":
// the remainder that rests is exactly the ordered quantity minus what filled.
MatchOutcome classify(std::int64_t ordered_qty, std::int64_t filled_qty) {
  if (filled_qty == 0) {
    return MatchOutcome::Rested;
  }
  if (filled_qty >= ordered_qty) {
    return MatchOutcome::Filled;
  }
  return MatchOutcome::PartiallyFilled;
}

} // namespace

Response OrderEntryService::apply(const Command& command) {
  return std::visit([this](const auto& concrete) -> Response { return this->handle(concrete); },
                    command);
}

Response OrderEntryService::handle(const NewCommand& command) {
  std::optional<Order> order;
  try {
    order.emplace(OrderId{command.order_id}, engine_.instrument(), command.side,
                  Price{command.price}, Quantity{command.quantity});
  } catch (const std::invalid_argument& e) {
    return ErrorResponse{.reason = "invalid_order", .detail = e.what()};
  }

  // Pre-check the two conditions MatchingEngine::process rejects up front, so
  // the client gets a precise reason token rather than a generic one.
  if (engine_.book().contains(order->id())) {
    return ErrorResponse{.reason = "duplicate_id", .detail = std::to_string(command.order_id)};
  }

  std::vector<Execution> executions;
  try {
    executions = engine_.process(*order);
  } catch (const std::invalid_argument& e) {
    // process() only throws std::invalid_argument for wrong-instrument /
    // duplicate-id, both already excluded above. Treat a surprise here as a
    // reject, not a crash. std::bad_alloc is deliberately NOT caught: it
    // propagates as a fatal, unexpected failure.
    return ErrorResponse{.reason = "rejected", .detail = e.what()};
  }

  const std::int64_t ordered = command.quantity;
  const std::int64_t filled = total_filled(executions);
  const MatchOutcome outcome = classify(ordered, filled);
  return NewResponse{.order_id = command.order_id,
                     .fills = to_fill_lines(executions),
                     .outcome = outcome,
                     .filled_qty = filled,
                     .resting_qty = ordered - filled};
}

Response OrderEntryService::handle(const CancelCommand& command) {
  std::optional<OrderId> id;
  try {
    id.emplace(command.order_id);
  } catch (const std::invalid_argument& e) {
    return ErrorResponse{.reason = "invalid_order", .detail = e.what()};
  }
  const bool removed = engine_.cancel(*id);
  return CancelResponse{.order_id = command.order_id, .cancelled = removed};
}

Response OrderEntryService::handle(const ReplaceCommand& command) {
  std::optional<OrderId> id;
  std::optional<Price> price;
  std::optional<Quantity> quantity;
  try {
    id.emplace(command.order_id);
    price.emplace(command.price);
    quantity.emplace(command.quantity);
  } catch (const std::invalid_argument& e) {
    return ErrorResponse{.reason = "invalid_order", .detail = e.what()};
  }

  std::optional<std::vector<Execution>> result;
  try {
    result = engine_.replace(*id, *price, *quantity);
  } catch (const std::invalid_argument& e) {
    return ErrorResponse{.reason = "rejected", .detail = e.what()};
  }

  if (!result.has_value()) {
    return ReplaceResponse{.order_id = command.order_id,
                           /*replaced=*/.replaced = false,
                           .fills = {},
                           .outcome = std::nullopt,
                           .filled_qty = 0,
                           .resting_qty = 0};
  }

  const std::int64_t ordered = command.quantity;
  const std::int64_t filled = total_filled(*result);
  const MatchOutcome outcome = classify(ordered, filled);
  return ReplaceResponse{.order_id = command.order_id,
                         /*replaced=*/.replaced = true,
                         .fills = to_fill_lines(*result),
                         .outcome = outcome,
                         .filled_qty = filled,
                         .resting_qty = ordered - filled};
}

} // namespace mercury::gateway
