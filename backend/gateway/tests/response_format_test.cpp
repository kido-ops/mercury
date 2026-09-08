#include "mercury/gateway/response.hpp"

#include <string>

#include <gtest/gtest.h>

namespace {

using mercury::gateway::CancelResponse;
using mercury::gateway::ErrorResponse;
using mercury::gateway::FillLine;
using mercury::gateway::MatchOutcome;
using mercury::gateway::NewResponse;
using mercury::gateway::ReplaceResponse;
using mercury::gateway::Response;
using mercury::gateway::serialize_response;

std::string render(const Response& response) { return serialize_response(response); }

TEST(ResponseFormatTest, NewRested) {
  EXPECT_EQ(render(NewResponse{1, {}, MatchOutcome::Rested, 0, 10}), "OK NEW 1 RESTING 10\n");
}

TEST(ResponseFormatTest, NewFilledEmitsFillLinesFirst) {
  const NewResponse response{
      .order_id = 2,
      .fills = {FillLine{.maker_id = 5, .taker_id = 2, .price = 100, .quantity = 4},
                FillLine{.maker_id = 6, .taker_id = 2, .price = 101, .quantity = 6}},
      .outcome = MatchOutcome::Filled,
      .filled_qty = 10,
      .resting_qty = 0};
  EXPECT_EQ(render(response), "FILL 5 2 100 4\n"
                              "FILL 6 2 101 6\n"
                              "OK NEW 2 FILLED 10\n");
}

TEST(ResponseFormatTest, NewPartiallyFilled) {
  const NewResponse response{
      .order_id = 3,
      .fills = {FillLine{.maker_id = 9, .taker_id = 3, .price = 100, .quantity = 4}},
      .outcome = MatchOutcome::PartiallyFilled,
      .filled_qty = 4,
      .resting_qty = 6};
  EXPECT_EQ(render(response), "FILL 9 3 100 4\n"
                              "OK NEW 3 PARTIAL 4 RESTING 6\n");
}

TEST(ResponseFormatTest, CancelCancelledAndNotFound) {
  EXPECT_EQ(render(CancelResponse{1, true}), "OK CANCEL 1 CANCELLED\n");
  EXPECT_EQ(render(CancelResponse{1, false}), "OK CANCEL 1 NOTFOUND\n");
}

TEST(ResponseFormatTest, ReplaceNotFound) {
  EXPECT_EQ(render(ReplaceResponse{4, false, {}, std::nullopt, 0, 0}), "OK REPLACE 4 NOTFOUND\n");
}

TEST(ResponseFormatTest, ReplaceRestedFilledPartial) {
  EXPECT_EQ(render(ReplaceResponse{4, true, {}, MatchOutcome::Rested, 0, 50}),
            "OK REPLACE 4 REPLACED RESTING 50\n");
  EXPECT_EQ(
      render(ReplaceResponse{4, true, {FillLine{8, 4, 100, 50}}, MatchOutcome::Filled, 50, 0}),
      "FILL 8 4 100 50\n"
      "OK REPLACE 4 REPLACED FILLED 50\n");
  EXPECT_EQ(render(ReplaceResponse{
                4, true, {FillLine{8, 4, 100, 20}}, MatchOutcome::PartiallyFilled, 20, 30}),
            "FILL 8 4 100 20\n"
            "OK REPLACE 4 REPLACED PARTIAL 20 RESTING 30\n");
}

TEST(ResponseFormatTest, ErrorWithAndWithoutDetail) {
  EXPECT_EQ(render(ErrorResponse{"line_too_long", ""}), "ERR line_too_long\n");
  EXPECT_EQ(render(ErrorResponse{"bad_side", "buy"}), "ERR bad_side buy\n");
}

} // namespace
