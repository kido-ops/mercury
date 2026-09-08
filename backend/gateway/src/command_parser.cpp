#include "mercury/gateway/command_parser.hpp"

#include <charconv>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "mercury/types.hpp"

namespace mercury::gateway {

namespace {

std::vector<std::string_view> tokenize(std::string_view line) {
  std::vector<std::string_view> tokens;
  std::size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && line[i] == ' ') {
      ++i;
    }
    if (i >= line.size()) {
      break;
    }
    const std::size_t start = i;
    while (i < line.size() && line[i] != ' ') {
      ++i;
    }
    tokens.push_back(line.substr(start, i - start));
  }
  return tokens;
}

// A base-10 unsigned integer: at least one digit, digits only (no sign, no
// '+', no spaces, no radix prefix). On overflow of T, reports IntegerOutOfRange.
template <typename T> bool parse_uint(std::string_view token, T& out, ParseErrorCode& error_code) {
  if (token.empty()) {
    error_code = ParseErrorCode::NotAnInteger;
    return false;
  }
  for (const char c : token) {
    if (c < '0' || c > '9') {
      error_code = ParseErrorCode::NotAnInteger;
      return false;
    }
  }
  T value = 0;
  const char* const first = token.data();
  const char* const last = token.data() + token.size();
  const std::from_chars_result result = std::from_chars(first, last, value);
  if (result.ec == std::errc::result_out_of_range) {
    error_code = ParseErrorCode::IntegerOutOfRange;
    return false;
  }
  if (result.ec != std::errc{} || result.ptr != last) {
    error_code = ParseErrorCode::NotAnInteger;
    return false;
  }
  out = value;
  return true;
}

ParseResult fail(ParseErrorCode code, std::string_view detail) {
  return ParseResult::failure(ParseError{.code = code, .detail = std::string{detail}});
}

} // namespace

ParseResult ParseResult::success(const Command& command) {
  ParseResult result;
  result.ok_ = true;
  result.command_ = command; // Command is a trivially-copyable variant of PODs
  return result;
}

ParseResult ParseResult::failure(ParseError error) {
  ParseResult result;
  result.error_ = std::move(error);
  return result;
}

std::string_view parse_error_token(ParseErrorCode code) noexcept {
  switch (code) {
  case ParseErrorCode::EmptyLine:
    return "empty_line";
  case ParseErrorCode::UnknownVerb:
    return "unknown_verb";
  case ParseErrorCode::WrongArity:
    return "wrong_arity";
  case ParseErrorCode::NotAnInteger:
    return "not_an_integer";
  case ParseErrorCode::IntegerOutOfRange:
    return "integer_out_of_range";
  case ParseErrorCode::BadSide:
    return "bad_side";
  }
  return "parse_error";
}

ParseResult parse_command(std::string_view line) {
  const std::vector<std::string_view> tokens = tokenize(line);
  if (tokens.empty()) {
    return fail(ParseErrorCode::EmptyLine, {});
  }

  const std::string_view verb = tokens.front();
  ParseErrorCode error_code = ParseErrorCode::NotAnInteger;

  if (verb == "NEW") {
    if (tokens.size() != 5) {
      return fail(ParseErrorCode::WrongArity, "NEW");
    }
    std::uint64_t id = 0;
    if (!parse_uint(tokens[1], id, error_code)) {
      return fail(error_code, tokens[1]);
    }
    Side side{};
    if (tokens[2] == "BUY") {
      side = Side::Buy;
    } else if (tokens[2] == "SELL") {
      side = Side::Sell;
    } else {
      return fail(ParseErrorCode::BadSide, tokens[2]);
    }
    std::int64_t price = 0;
    if (!parse_uint(tokens[3], price, error_code)) {
      return fail(error_code, tokens[3]);
    }
    std::int64_t quantity = 0;
    if (!parse_uint(tokens[4], quantity, error_code)) {
      return fail(error_code, tokens[4]);
    }
    return ParseResult::success(
        NewCommand{.order_id = id, .side = side, .price = price, .quantity = quantity});
  }

  if (verb == "CANCEL") {
    if (tokens.size() != 2) {
      return fail(ParseErrorCode::WrongArity, "CANCEL");
    }
    std::uint64_t id = 0;
    if (!parse_uint(tokens[1], id, error_code)) {
      return fail(error_code, tokens[1]);
    }
    return ParseResult::success(CancelCommand{id});
  }

  if (verb == "REPLACE") {
    if (tokens.size() != 4) {
      return fail(ParseErrorCode::WrongArity, "REPLACE");
    }
    std::uint64_t id = 0;
    if (!parse_uint(tokens[1], id, error_code)) {
      return fail(error_code, tokens[1]);
    }
    std::int64_t price = 0;
    if (!parse_uint(tokens[2], price, error_code)) {
      return fail(error_code, tokens[2]);
    }
    std::int64_t quantity = 0;
    if (!parse_uint(tokens[3], quantity, error_code)) {
      return fail(error_code, tokens[3]);
    }
    return ParseResult::success(
        ReplaceCommand{.order_id = id, .price = price, .quantity = quantity});
  }

  return fail(ParseErrorCode::UnknownVerb, verb);
}

} // namespace mercury::gateway
