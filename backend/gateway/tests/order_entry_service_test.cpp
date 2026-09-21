#include "mercury/gateway/order_entry_service.hpp"

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "mercury/gateway/command.hpp"
#include "mercury/gateway/response.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/order.hpp"
#include "mercury/types.hpp"
#include "support/book_testing.hpp"

#include <gtest/gtest.h>

namespace {

using mercury::InstrumentId;
using mercury::MatchingEngine;
using mercury::OrderId;
using mercury::Price;
using mercury::Quantity;
using mercury::Side;
using mercury::gateway::CancelCommand;
using mercury::gateway::CancelResponse;
using mercury::gateway::Command;
using mercury::gateway::ErrorResponse;
using mercury::gateway::MatchOutcome;
using mercury::gateway::NewCommand;
using mercury::gateway::NewResponse;
using mercury::gateway::OrderEntryService;
using mercury::gateway::ReplaceCommand;
using mercury::gateway::ReplaceResponse;
using mercury::gateway::Response;
namespace ts = mercury::test_support;

constexpr std::uint32_t kInstrument = 1;

MatchingEngine fresh_engine() { return MatchingEngine{InstrumentId{kInstrument}}; }

// Returns by value: callers bind `const T&` to this prvalue, which is a real
// lifetime extension, unlike binding a reference into a temporary variant.
template <typename T> T as(const Response& response) { return std::get<T>(response); }

// --- NEW ------------------------------------------------------------------

TEST(OrderEntryServiceTest, NewRestsIntoEmptyBook) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};

  const Response response =
      service.apply(NewCommand{.order_id = 1, .side = Side::Buy, .price = 100, .quantity = 10});
  const NewResponse& ok = as<NewResponse>(response);
  EXPECT_EQ(ok.order_id, 1U);
  EXPECT_EQ(ok.outcome, MatchOutcome::Rested);
  EXPECT_EQ(ok.filled_qty, 0);
  EXPECT_EQ(ok.resting_qty, 10);
  EXPECT_TRUE(ok.fills.empty());
  EXPECT_TRUE(engine.book().contains(OrderId{1}));
  ts::ExpectBookInvariants(engine.book());
}

TEST(OrderEntryServiceTest, NewFullyCrossingReportsFilledWithFills) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  service.apply(NewCommand{.order_id = 1, .side = Side::Sell, .price = 100, .quantity = 10});

  const Response response =
      service.apply(NewCommand{.order_id = 2, .side = Side::Buy, .price = 100, .quantity = 10});
  const NewResponse& ok = as<NewResponse>(response);
  EXPECT_EQ(ok.outcome, MatchOutcome::Filled);
  EXPECT_EQ(ok.filled_qty, 10);
  EXPECT_EQ(ok.resting_qty, 0);
  ASSERT_EQ(ok.fills.size(), 1U);
  EXPECT_EQ(ok.fills[0].maker_id, 1U);
  EXPECT_EQ(ok.fills[0].taker_id, 2U);
  EXPECT_EQ(ok.fills[0].price, 100);
  EXPECT_EQ(ok.fills[0].quantity, 10);
  EXPECT_FALSE(engine.book().contains(OrderId{2}));
  ts::ExpectBookInvariants(engine.book());
}

TEST(OrderEntryServiceTest, NewPartiallyFilledRestsRemainder) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  service.apply(NewCommand{.order_id = 1, .side = Side::Sell, .price = 100, .quantity = 4});

  const Response response =
      service.apply(NewCommand{.order_id = 2, .side = Side::Buy, .price = 100, .quantity = 10});
  const NewResponse& ok = as<NewResponse>(response);
  EXPECT_EQ(ok.outcome, MatchOutcome::PartiallyFilled);
  EXPECT_EQ(ok.filled_qty, 4);
  EXPECT_EQ(ok.resting_qty, 6);
  EXPECT_EQ(ok.filled_qty + ok.resting_qty, 10);
  EXPECT_TRUE(engine.book().contains(OrderId{2}));
  ts::ExpectBookInvariants(engine.book());
}

TEST(OrderEntryServiceTest, NewMakerPriceExecutionThroughAdapter) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  service.apply(NewCommand{
      .order_id = 1, .side = Side::Sell, .price = 100, .quantity = 10}); // resting ask @ 100

  // Aggressive buy @ 105 must trade at the maker's 100, not its own limit.
  const NewResponse& ok = as<NewResponse>(
      service.apply(NewCommand{.order_id = 2, .side = Side::Buy, .price = 105, .quantity = 10}));
  ASSERT_EQ(ok.fills.size(), 1U);
  EXPECT_EQ(ok.fills[0].price, 100);
}

TEST(OrderEntryServiceTest, DuplicateRestingIdRejected) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  service.apply(NewCommand{.order_id = 1, .side = Side::Buy, .price = 100, .quantity = 10});

  const ErrorResponse& err = as<ErrorResponse>(
      service.apply(NewCommand{.order_id = 1, .side = Side::Buy, .price = 101, .quantity = 5}));
  EXPECT_EQ(err.reason, "duplicate_id");
  // The original order is untouched.
  EXPECT_EQ(engine.book().best_bid(), std::optional<Price>{Price{100}});
  ts::ExpectBookInvariants(engine.book());
}

TEST(OrderEntryServiceTest, ZeroIdPriceQuantityRejectedAsInvalidOrder) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  EXPECT_EQ(as<ErrorResponse>(service.apply(NewCommand{0, Side::Buy, 100, 10})).reason,
            "invalid_order");
  EXPECT_EQ(as<ErrorResponse>(service.apply(NewCommand{1, Side::Buy, 0, 10})).reason,
            "invalid_order");
  EXPECT_EQ(as<ErrorResponse>(service.apply(NewCommand{1, Side::Buy, 100, 0})).reason,
            "invalid_order");
  EXPECT_TRUE(engine.book().empty());
}

TEST(OrderEntryServiceTest, AdapterStampsTheConfiguredInstrument) {
  MatchingEngine engine{InstrumentId{7}};
  OrderEntryService service{engine};
  EXPECT_EQ(service.instrument(), InstrumentId{7});

  service.apply(NewCommand{.order_id = 1, .side = Side::Buy, .price = 100, .quantity = 10});
  // The resting order carries instrument 7: the wire grammar cannot express a
  // foreign instrument, so wrong-instrument is structurally unreachable in 3A.
  const mercury::PriceLevel* level = engine.book().bid_level(Price{100});
  ASSERT_NE(level, nullptr);
  EXPECT_EQ(level->front().instrument(), InstrumentId{7});
}

// --- CANCEL --------------------------------------------------------------

TEST(OrderEntryServiceTest, CancelRestingOrder) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  service.apply(NewCommand{.order_id = 1, .side = Side::Buy, .price = 100, .quantity = 10});

  const CancelResponse& ok = as<CancelResponse>(service.apply(CancelCommand{1}));
  EXPECT_TRUE(ok.cancelled);
  EXPECT_TRUE(engine.book().empty());
  ts::ExpectBookInvariants(engine.book());
}

TEST(OrderEntryServiceTest, CancelUnknownIdIsNotFoundNotError) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  const CancelResponse& ok = as<CancelResponse>(service.apply(CancelCommand{999}));
  EXPECT_FALSE(ok.cancelled);
}

TEST(OrderEntryServiceTest, CancelZeroIdRejected) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  EXPECT_EQ(as<ErrorResponse>(service.apply(CancelCommand{0})).reason, "invalid_order");
}

// --- REPLACE -----------------------------------------------------------

TEST(OrderEntryServiceTest, ReplaceSamePriceDownsizeKeepsResting) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  service.apply(NewCommand{.order_id = 1, .side = Side::Buy, .price = 100, .quantity = 10});

  const ReplaceResponse& ok = as<ReplaceResponse>(
      service.apply(ReplaceCommand{.order_id = 1, .price = 100, .quantity = 4}));
  EXPECT_TRUE(ok.replaced);
  EXPECT_TRUE(ok.fills.empty());
  EXPECT_EQ(ok.outcome, MatchOutcome::Rested);
  EXPECT_EQ(ok.resting_qty, 4);
  ts::ExpectBookInvariants(engine.book());
}

TEST(OrderEntryServiceTest, ReplacePriceMoveThatCrossesProducesFills) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  service.apply(NewCommand{
      .order_id = 1, .side = Side::Sell, .price = 100, .quantity = 10}); // resting ask @ 100
  service.apply(NewCommand{
      .order_id = 2, .side = Side::Buy, .price = 90, .quantity = 10}); // resting bid @ 90

  // Move the bid up to 100: it now crosses the resting ask.
  const ReplaceResponse& ok = as<ReplaceResponse>(
      service.apply(ReplaceCommand{.order_id = 2, .price = 100, .quantity = 10}));
  EXPECT_TRUE(ok.replaced);
  EXPECT_EQ(ok.outcome, MatchOutcome::Filled);
  ASSERT_EQ(ok.fills.size(), 1U);
  EXPECT_EQ(ok.fills[0].maker_id, 1U);
  EXPECT_EQ(ok.fills[0].taker_id, 2U);
  EXPECT_EQ(ok.fills[0].price, 100);
  ts::ExpectBookInvariants(engine.book());
}

TEST(OrderEntryServiceTest, ReplaceUnknownIdIsNotFound) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  const ReplaceResponse& ok = as<ReplaceResponse>(
      service.apply(ReplaceCommand{.order_id = 42, .price = 100, .quantity = 10}));
  EXPECT_FALSE(ok.replaced);
  EXPECT_FALSE(ok.outcome.has_value());
}

TEST(OrderEntryServiceTest, ReplaceZeroPriceRejected) {
  MatchingEngine engine = fresh_engine();
  OrderEntryService service{engine};
  service.apply(NewCommand{.order_id = 1, .side = Side::Buy, .price = 100, .quantity = 10});
  EXPECT_EQ(as<ErrorResponse>(service.apply(ReplaceCommand{1, 0, 10})).reason, "invalid_order");
}

// --- determinism + differential ------------------------------------------

std::vector<Command> script() {
  return {
      NewCommand{.order_id = 1, .side = Side::Buy, .price = 100, .quantity = 10},
      NewCommand{.order_id = 2, .side = Side::Buy, .price = 101, .quantity = 5},
      NewCommand{.order_id = 3, .side = Side::Sell, .price = 105, .quantity = 8},
      NewCommand{.order_id = 4, .side = Side::Sell, .price = 101, .quantity = 12},
      CancelCommand{1},
      ReplaceCommand{.order_id = 3, .price = 100, .quantity = 8},
      NewCommand{.order_id = 5, .side = Side::Buy, .price = 102, .quantity = 20},
      ReplaceCommand{.order_id = 2, .price = 101, .quantity = 9},
      CancelCommand{999},
      NewCommand{.order_id = 6, .side = Side::Sell, .price = 99, .quantity = 4},
  };
}

TEST(OrderEntryServiceTest, SameScriptProducesIdenticalResponses) {
  MatchingEngine engine_a = fresh_engine();
  MatchingEngine engine_b = fresh_engine();
  OrderEntryService service_a{engine_a};
  OrderEntryService service_b{engine_b};

  for (const Command& command : script()) {
    const Response a = service_a.apply(command);
    const Response b = service_b.apply(command);
    EXPECT_TRUE(a == b); // Response's variant members are all == comparable
  }
  EXPECT_EQ(ts::describe(engine_a.book()), ts::describe(engine_b.book()));
}

TEST(OrderEntryServiceTest, DifferentialAgainstRawEngine) {
  MatchingEngine via_service = fresh_engine();
  MatchingEngine direct = fresh_engine();
  OrderEntryService service{via_service};

  for (const Command& command : script()) {
    service.apply(command);
    std::visit(
        [&direct](const auto& c) {
          using T = std::decay_t<decltype(c)>;
          if constexpr (std::is_same_v<T, NewCommand>) {
            (void)direct.process(mercury::Order{OrderId{c.order_id}, InstrumentId{kInstrument},
                                                c.side, Price{c.price}, Quantity{c.quantity}});
          } else if constexpr (std::is_same_v<T, CancelCommand>) {
            (void)direct.cancel(OrderId{c.order_id});
          } else {
            (void)direct.replace(OrderId{c.order_id}, Price{c.price}, Quantity{c.quantity});
          }
        },
        command);
    ts::ExpectBookInvariants(via_service.book());
    EXPECT_EQ(ts::describe(via_service.book()), ts::describe(direct.book()));
  }
}

} // namespace
