#ifndef MERCURY_GATEWAY_RESPONSE_HPP
#define MERCURY_GATEWAY_RESPONSE_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "mercury/types.hpp"

// Order-entry responses: a STRUCTURED value, not preformatted bytes.
//
// Wire-format-independent. OrderEntryService produces these; the Phase 3B
// binary encoder (wire::encode_response) turns one into its frames -
// zero or more EXECUTION frames then a terminal ACK, or a single business
// REJECT for an ErrorResponse. See
// docs/decisions/0011-binary-order-entry-protocol.md.

namespace mercury::gateway {

// One fill produced by the matching engine. `aggressor` is the taker's side; it
// is a domain value carried through unchanged, and the binary EXECUTION frame
// puts it on the wire.
struct FillLine {
  std::uint64_t maker_id;
  std::uint64_t taker_id;
  std::int64_t price;
  std::int64_t quantity;
  Side aggressor = Side::Buy;

  [[nodiscard]] bool operator==(const FillLine&) const noexcept = default;
};

// What happened to an order that went through the matching path: a NEW, or a
// REPLACE that re-entered matching (or a same-price re-rest, which reports
// Rested with the full quantity).
enum class MatchOutcome : std::uint8_t { Rested, Filled, PartiallyFilled };

struct NewResponse {
  std::uint64_t order_id;
  std::vector<FillLine> fills;
  MatchOutcome outcome;
  std::int64_t filled_qty;  // summed executions
  std::int64_t resting_qty; // remainder that rested (0 when Filled)

  [[nodiscard]] bool operator==(const NewResponse&) const noexcept = default;
};

struct CancelResponse {
  std::uint64_t order_id;
  bool cancelled; // false => was not resting

  [[nodiscard]] bool operator==(const CancelResponse&) const noexcept = default;
};

struct ReplaceResponse {
  std::uint64_t order_id;
  bool replaced; // false => was not resting
  std::vector<FillLine> fills;
  std::optional<MatchOutcome> outcome; // engaged iff replaced
  std::int64_t filled_qty;
  std::int64_t resting_qty;

  [[nodiscard]] bool operator==(const ReplaceResponse&) const noexcept = default;
};

struct ErrorResponse {
  std::string reason; // stable token
  std::string detail; // may be empty

  [[nodiscard]] bool operator==(const ErrorResponse&) const noexcept = default;
};

using Response = std::variant<NewResponse, CancelResponse, ReplaceResponse, ErrorResponse>;

} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_RESPONSE_HPP
