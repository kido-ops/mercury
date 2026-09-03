#include "mercury/order.hpp"

#include <stdexcept>
#include <type_traits>

#include "mercury/types.hpp"

#include <gtest/gtest.h>

namespace {

mercury::Order make_reference_order() {
  return mercury::Order{mercury::OrderId{1}, mercury::InstrumentId{2}, mercury::Side::Buy,
                        mercury::Price{100}, mercury::Quantity{10}};
}

TEST(OrderTest, PreservesEverySuppliedField) {
  const mercury::Order order = make_reference_order();

  EXPECT_EQ(order.id(), mercury::OrderId{1});
  EXPECT_EQ(order.instrument(), mercury::InstrumentId{2});
  EXPECT_EQ(order.side(), mercury::Side::Buy);
  EXPECT_EQ(order.price(), mercury::Price{100});
  EXPECT_EQ(order.quantity(), mercury::Quantity{10});
}

TEST(OrderTest, CopyPreservesValue) {
  const mercury::Order original = make_reference_order();

  mercury::Order clone = original;
  EXPECT_EQ(clone, original);

  clone = mercury::Order{mercury::OrderId{9}, mercury::InstrumentId{2}, mercury::Side::Sell,
                         mercury::Price{100}, mercury::Quantity{10}};
  EXPECT_NE(clone, original);
}

TEST(OrderTest, EqualityComparesAllFields) {
  const mercury::Order base = make_reference_order();

  EXPECT_EQ(base, make_reference_order());
  EXPECT_NE(base, (mercury::Order{mercury::OrderId{99}, mercury::InstrumentId{2},
                                  mercury::Side::Buy, mercury::Price{100}, mercury::Quantity{10}}));
  EXPECT_NE(base, (mercury::Order{mercury::OrderId{1}, mercury::InstrumentId{7}, mercury::Side::Buy,
                                  mercury::Price{100}, mercury::Quantity{10}}));
  EXPECT_NE(base,
            (mercury::Order{mercury::OrderId{1}, mercury::InstrumentId{2}, mercury::Side::Sell,
                            mercury::Price{100}, mercury::Quantity{10}}));
  EXPECT_NE(base, (mercury::Order{mercury::OrderId{1}, mercury::InstrumentId{2}, mercury::Side::Buy,
                                  mercury::Price{101}, mercury::Quantity{10}}));
  EXPECT_NE(base, (mercury::Order{mercury::OrderId{1}, mercury::InstrumentId{2}, mercury::Side::Buy,
                                  mercury::Price{100}, mercury::Quantity{11}}));
}

TEST(OrderTest, RejectsInvalidFieldsThroughTheirTypes) {
  EXPECT_THROW((void)mercury::Order(mercury::OrderId{0}, mercury::InstrumentId{2},
                                    mercury::Side::Buy, mercury::Price{100}, mercury::Quantity{10}),
               std::invalid_argument);
  EXPECT_THROW((void)mercury::Order(mercury::OrderId{1}, mercury::InstrumentId{0},
                                    mercury::Side::Buy, mercury::Price{100}, mercury::Quantity{10}),
               std::invalid_argument);
  EXPECT_THROW((void)mercury::Order(mercury::OrderId{1}, mercury::InstrumentId{2},
                                    mercury::Side::Buy, mercury::Price{0}, mercury::Quantity{10}),
               std::invalid_argument);
  EXPECT_THROW((void)mercury::Order(mercury::OrderId{1}, mercury::InstrumentId{2},
                                    mercury::Side::Buy, mercury::Price{100}, mercury::Quantity{0}),
               std::invalid_argument);
}

// ---------------------------------------------------------------------------
// Compile-time contracts
// ---------------------------------------------------------------------------

static_assert(std::is_trivially_copyable_v<mercury::Order>);
static_assert(!std::is_default_constructible_v<mercury::Order>);
static_assert(sizeof(mercury::Order) <= 32);

TEST(OrderTest, UsableInConstantExpressions) {
  constexpr mercury::Order order{mercury::OrderId{3}, mercury::InstrumentId{4}, mercury::Side::Sell,
                                 mercury::Price{500}, mercury::Quantity{25}};

  static_assert(order.id() == mercury::OrderId{3});
  static_assert(order.side() == mercury::Side::Sell);
  static_assert(order.price().ticks() == 500);
  static_assert(order.quantity().value() == 25);

  SUCCEED();
}

} // namespace
