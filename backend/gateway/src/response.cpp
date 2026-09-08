#include "mercury/gateway/response.hpp"

#include <string>
#include <variant>
#include <vector>

namespace mercury::gateway {

namespace {

void append_fills(std::string& out, const std::vector<FillLine>& fills) {
  for (const FillLine& fill : fills) {
    out += "FILL ";
    out += std::to_string(fill.maker_id);
    out += ' ';
    out += std::to_string(fill.taker_id);
    out += ' ';
    out += std::to_string(fill.price);
    out += ' ';
    out += std::to_string(fill.quantity);
    out += '\n';
  }
}

void append_match_tail(std::string& out, MatchOutcome outcome, std::int64_t filled_qty,
                       std::int64_t resting_qty) {
  switch (outcome) {
  case MatchOutcome::Rested:
    out += "RESTING ";
    out += std::to_string(resting_qty);
    break;
  case MatchOutcome::Filled:
    out += "FILLED ";
    out += std::to_string(filled_qty);
    break;
  case MatchOutcome::PartiallyFilled:
    out += "PARTIAL ";
    out += std::to_string(filled_qty);
    out += " RESTING ";
    out += std::to_string(resting_qty);
    break;
  }
  out += '\n';
}

struct Serializer {
  std::string operator()(const NewResponse& response) const {
    std::string out;
    append_fills(out, response.fills);
    out += "OK NEW ";
    out += std::to_string(response.order_id);
    out += ' ';
    append_match_tail(out, response.outcome, response.filled_qty, response.resting_qty);
    return out;
  }

  std::string operator()(const CancelResponse& response) const {
    std::string out = "OK CANCEL ";
    out += std::to_string(response.order_id);
    out += response.cancelled ? " CANCELLED\n" : " NOTFOUND\n";
    return out;
  }

  std::string operator()(const ReplaceResponse& response) const {
    std::string out;
    append_fills(out, response.fills);
    out += "OK REPLACE ";
    out += std::to_string(response.order_id);
    if (!response.replaced) {
      out += " NOTFOUND\n";
      return out;
    }
    out += " REPLACED ";
    if (response.outcome.has_value()) {
      append_match_tail(out, *response.outcome, response.filled_qty, response.resting_qty);
    } else {
      out += '\n';
    }
    return out;
  }

  std::string operator()(const ErrorResponse& response) const {
    std::string out = "ERR ";
    out += response.reason;
    if (!response.detail.empty()) {
      out += ' ';
      out += response.detail;
    }
    out += '\n';
    return out;
  }
};

} // namespace

std::string serialize_response(const Response& response) {
  return std::visit(Serializer{}, response);
}

} // namespace mercury::gateway
