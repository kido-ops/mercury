#ifndef MERCURY_GATEWAY_RESPONSE_HPP
#define MERCURY_GATEWAY_RESPONSE_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

// Phase 3A response representation + text serializer. TEMPORARY - see
// docs/decisions/0010-tcp-order-entry-gateway.md.
//
// A Response is a STRUCTURED value, not preformatted bytes: Phase 3B adds a
// binary serializer over these same structs. serialize_response() renders the
// Phase-3A wire text. Every line ends with '\n'; FILL lines (if any) precede
// the OK line for that command.
//
//   FILL <maker-id> <taker-id> <price> <qty>
//   OK NEW     <id> RESTING <qty>
//   OK NEW     <id> FILLED  <qty>
//   OK NEW     <id> PARTIAL <filled> RESTING <rem>
//   OK CANCEL  <id> CANCELLED
//   OK CANCEL  <id> NOTFOUND
//   OK REPLACE <id> NOTFOUND
//   OK REPLACE <id> REPLACED RESTING <rem>
//   OK REPLACE <id> REPLACED FILLED  <filled>
//   OK REPLACE <id> REPLACED PARTIAL <filled> RESTING <rem>
//   ERR <reason> [detail]

namespace mercury::gateway {

struct FillLine {
  std::uint64_t maker_id;
  std::uint64_t taker_id;
  std::int64_t price;
  std::int64_t quantity;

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

[[nodiscard]] std::string serialize_response(const Response& response);

} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_RESPONSE_HPP
