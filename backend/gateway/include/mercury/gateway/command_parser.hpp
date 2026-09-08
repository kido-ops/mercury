#ifndef MERCURY_GATEWAY_COMMAND_PARSER_HPP
#define MERCURY_GATEWAY_COMMAND_PARSER_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include "mercury/gateway/command.hpp"

// Phase 3A text-protocol parser. TEMPORARY - see
// docs/decisions/0010-tcp-order-entry-gateway.md.
//
// One command per line. The framing layer has already removed the trailing
// "\r?\n". Tokens are separated by one or more ASCII spaces:
//
//   NEW     <order-id> <BUY|SELL> <price> <quantity>
//   CANCEL  <order-id>
//   REPLACE <order-id> <price> <quantity>
//
// order-id / price / quantity are base-10 integers, no sign, no leading '+'.
// Their DOMAIN validity (non-zero id, strictly positive price and quantity) is
// deliberately NOT checked here - the parser rejects only what is not
// syntactically a command. OrderEntryService constructs the domain types and
// surfaces their construction-time rejections.
//
// parse_command never throws.

namespace mercury::gateway {

enum class ParseErrorCode : std::uint8_t {
  EmptyLine,         // no tokens at all
  UnknownVerb,       // first token is not NEW / CANCEL / REPLACE
  WrongArity,        // wrong token count for the verb
  NotAnInteger,      // a numeric field is not a base-10 unsigned integer
  IntegerOutOfRange, // a numeric field does not fit its target type
  BadSide,           // the side token is not exactly BUY or SELL
};

struct ParseError {
  ParseErrorCode code;
  std::string detail; // offending token or short context; may be empty
};

// Discriminated result: exactly one of command() / error() is valid.
class ParseResult {
public:
  [[nodiscard]] static ParseResult success(const Command& command);
  [[nodiscard]] static ParseResult failure(ParseError error);

  [[nodiscard]] bool ok() const noexcept { return ok_; }
  [[nodiscard]] const Command& command() const { return command_; } // precondition: ok()
  [[nodiscard]] const ParseError& error() const { return error_; }  // precondition: !ok()

private:
  ParseResult() = default;

  bool ok_ = false;
  Command command_; // meaningful only when ok_; default-constructed otherwise
  ParseError error_{};
};

[[nodiscard]] ParseResult parse_command(std::string_view line);

// The stable token rendered on the wire as `ERR <token> [detail]`.
[[nodiscard]] std::string_view parse_error_token(ParseErrorCode code) noexcept;

} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_COMMAND_PARSER_HPP
