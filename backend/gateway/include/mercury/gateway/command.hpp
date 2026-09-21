#ifndef MERCURY_GATEWAY_COMMAND_HPP
#define MERCURY_GATEWAY_COMMAND_HPP

#include <cstdint>
#include <variant>

#include "mercury/types.hpp"

// Order-entry commands: the decoded form of one client request.
//
// Wire-format-independent. The Phase 3B binary decoder (wire::decode_payload)
// produces these; OrderEntryService consumes them. They carry no protocol
// concerns and would be unchanged by another wire format. See
// docs/decisions/0011-binary-order-entry-protocol.md.
//
// The integer fields are raw wire values, NOT yet domain-validated. Turning
// them into OrderId / Price / Quantity (which reject zero / non-positive values
// by construction) is OrderEntryService's job - it is the "order ingestion
// boundary" that mercury/types.hpp anticipates.

namespace mercury::gateway {

struct NewCommand {
  std::uint64_t order_id = 0;
  Side side = Side::Buy;
  std::int64_t price = 0;
  std::int64_t quantity = 0;

  [[nodiscard]] bool operator==(const NewCommand&) const noexcept = default;
};

struct CancelCommand {
  std::uint64_t order_id = 0;

  [[nodiscard]] bool operator==(const CancelCommand&) const noexcept = default;
};

struct ReplaceCommand {
  std::uint64_t order_id = 0;
  std::int64_t price = 0;
  std::int64_t quantity = 0;

  [[nodiscard]] bool operator==(const ReplaceCommand&) const noexcept = default;
};

using Command = std::variant<NewCommand, CancelCommand, ReplaceCommand>;

} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_COMMAND_HPP
