#include "mercury/gateway/command_parser.hpp"

#include <cstdint>
#include <string>
#include <variant>

#include "mercury/gateway/command.hpp"
#include "mercury/types.hpp"

#include <gtest/gtest.h>

namespace {

using mercury::Side;
using mercury::gateway::CancelCommand;
using mercury::gateway::Command;
using mercury::gateway::NewCommand;
using mercury::gateway::parse_command;
using mercury::gateway::ParseErrorCode;
using mercury::gateway::ReplaceCommand;

template <typename T> const T& get_as(const Command& command) { return std::get<T>(command); }

// --- NEW --------------------------------------------------------------------

TEST(CommandParserTest, ParsesNewBuy) {
  const auto result = parse_command("NEW 1 BUY 10050 200");
  ASSERT_TRUE(result.ok());
  const auto& cmd = get_as<NewCommand>(result.command());
  EXPECT_EQ(cmd.order_id, 1U);
  EXPECT_EQ(cmd.side, Side::Buy);
  EXPECT_EQ(cmd.price, 10050);
  EXPECT_EQ(cmd.quantity, 200);
}

TEST(CommandParserTest, ParsesNewSell) {
  const auto result = parse_command("NEW 42 SELL 99 7");
  ASSERT_TRUE(result.ok());
  const auto& cmd = get_as<NewCommand>(result.command());
  EXPECT_EQ(cmd.order_id, 42U);
  EXPECT_EQ(cmd.side, Side::Sell);
  EXPECT_EQ(cmd.price, 99);
  EXPECT_EQ(cmd.quantity, 7);
}

TEST(CommandParserTest, ToleratesExtraInternalAndSurroundingSpaces) {
  const auto result = parse_command("  NEW   1    BUY   100   10   ");
  ASSERT_TRUE(result.ok());
  const auto& cmd = get_as<NewCommand>(result.command());
  EXPECT_EQ(cmd.order_id, 1U);
  EXPECT_EQ(cmd.price, 100);
  EXPECT_EQ(cmd.quantity, 10);
}

TEST(CommandParserTest, AcceptsZeroValuedFieldsSyntactically) {
  // Domain rejection of zero id / price / quantity is OrderEntryService's job.
  const auto result = parse_command("NEW 0 BUY 0 0");
  ASSERT_TRUE(result.ok());
  const auto& cmd = get_as<NewCommand>(result.command());
  EXPECT_EQ(cmd.order_id, 0U);
  EXPECT_EQ(cmd.price, 0);
  EXPECT_EQ(cmd.quantity, 0);
}

TEST(CommandParserTest, NewWrongArity) {
  EXPECT_EQ(parse_command("NEW 1 BUY 100").error().code, ParseErrorCode::WrongArity);
  EXPECT_EQ(parse_command("NEW 1 BUY 100 10 20").error().code, ParseErrorCode::WrongArity);
}

TEST(CommandParserTest, NewBadSide) {
  const auto result = parse_command("NEW 1 buy 100 10");
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.error().code, ParseErrorCode::BadSide);
  EXPECT_EQ(result.error().detail, "buy");
}

TEST(CommandParserTest, NewNonNumericField) {
  const auto result = parse_command("NEW x BUY 100 10");
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.error().code, ParseErrorCode::NotAnInteger);
  EXPECT_EQ(result.error().detail, "x");
}

TEST(CommandParserTest, NewRejectsSignedAndPlusPrefixedIntegers) {
  EXPECT_EQ(parse_command("NEW 1 BUY -100 10").error().code, ParseErrorCode::NotAnInteger);
  EXPECT_EQ(parse_command("NEW 1 BUY +100 10").error().code, ParseErrorCode::NotAnInteger);
  EXPECT_EQ(parse_command("NEW -1 BUY 100 10").error().code, ParseErrorCode::NotAnInteger);
}

TEST(CommandParserTest, NewIntegerOutOfRange) {
  // > UINT64_MAX
  const auto id_ovf = parse_command("NEW 99999999999999999999 BUY 100 10");
  ASSERT_FALSE(id_ovf.ok());
  EXPECT_EQ(id_ovf.error().code, ParseErrorCode::IntegerOutOfRange);
  // > INT64_MAX for a price field
  const auto price_ovf = parse_command("NEW 1 BUY 9223372036854775808 10");
  ASSERT_FALSE(price_ovf.ok());
  EXPECT_EQ(price_ovf.error().code, ParseErrorCode::IntegerOutOfRange);
}

TEST(CommandParserTest, NewLargeButInRangeValues) {
  const auto result = parse_command("NEW 18446744073709551615 BUY 9223372036854775807 1");
  ASSERT_TRUE(result.ok());
  const auto& cmd = get_as<NewCommand>(result.command());
  EXPECT_EQ(cmd.order_id, UINT64_MAX);
  EXPECT_EQ(cmd.price, INT64_MAX);
}

// --- CANCEL ---------------------------------------------------------------

TEST(CommandParserTest, ParsesCancel) {
  const auto result = parse_command("CANCEL 7");
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(get_as<CancelCommand>(result.command()).order_id, 7U);
}

TEST(CommandParserTest, CancelWrongArity) {
  EXPECT_EQ(parse_command("CANCEL").error().code, ParseErrorCode::WrongArity);
  EXPECT_EQ(parse_command("CANCEL 1 2").error().code, ParseErrorCode::WrongArity);
}

// --- REPLACE ------------------------------------------------------------

TEST(CommandParserTest, ParsesReplace) {
  const auto result = parse_command("REPLACE 7 10075 150");
  ASSERT_TRUE(result.ok());
  const auto& cmd = get_as<ReplaceCommand>(result.command());
  EXPECT_EQ(cmd.order_id, 7U);
  EXPECT_EQ(cmd.price, 10075);
  EXPECT_EQ(cmd.quantity, 150);
}

TEST(CommandParserTest, ReplaceWrongArity) {
  EXPECT_EQ(parse_command("REPLACE 7 100").error().code, ParseErrorCode::WrongArity);
  EXPECT_EQ(parse_command("REPLACE 7 100 10 1").error().code, ParseErrorCode::WrongArity);
}

// --- generic ----------------------------------------------------------

TEST(CommandParserTest, EmptyLine) {
  EXPECT_EQ(parse_command("").error().code, ParseErrorCode::EmptyLine);
  EXPECT_EQ(parse_command("    ").error().code, ParseErrorCode::EmptyLine);
}

TEST(CommandParserTest, UnknownVerb) {
  const auto result = parse_command("FROB 1 2 3");
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.error().code, ParseErrorCode::UnknownVerb);
  EXPECT_EQ(result.error().detail, "FROB");
}

TEST(CommandParserTest, VerbIsCaseSensitive) {
  EXPECT_EQ(parse_command("new 1 BUY 100 10").error().code, ParseErrorCode::UnknownVerb);
}

TEST(CommandParserTest, ErrorTokensAreStable) {
  EXPECT_EQ(mercury::gateway::parse_error_token(ParseErrorCode::EmptyLine), "empty_line");
  EXPECT_EQ(mercury::gateway::parse_error_token(ParseErrorCode::UnknownVerb), "unknown_verb");
  EXPECT_EQ(mercury::gateway::parse_error_token(ParseErrorCode::WrongArity), "wrong_arity");
  EXPECT_EQ(mercury::gateway::parse_error_token(ParseErrorCode::NotAnInteger), "not_an_integer");
  EXPECT_EQ(mercury::gateway::parse_error_token(ParseErrorCode::IntegerOutOfRange),
            "integer_out_of_range");
  EXPECT_EQ(mercury::gateway::parse_error_token(ParseErrorCode::BadSide), "bad_side");
}

} // namespace
