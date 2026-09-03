#include "mercury/types.hpp"

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <type_traits>

#include <gtest/gtest.h>

namespace {

// ---------------------------------------------------------------------------
// OrderId
// ---------------------------------------------------------------------------

TEST(OrderIdTest, StoresTheSuppliedValue) {
  constexpr mercury::OrderId id{42};
  EXPECT_EQ(id.value(), 42U);
}

TEST(OrderIdTest, AcceptsTheLargestValue) {
  constexpr auto largest = std::numeric_limits<mercury::OrderId::value_type>::max();
  EXPECT_EQ(mercury::OrderId{largest}.value(), largest);
}

TEST(OrderIdTest, RejectsZero) { EXPECT_THROW((void)mercury::OrderId{0}, std::invalid_argument); }

TEST(OrderIdTest, EqualityComparesValues) {
  EXPECT_EQ(mercury::OrderId{7}, mercury::OrderId{7});
  EXPECT_NE(mercury::OrderId{7}, mercury::OrderId{8});
}

TEST(OrderIdTest, OrdersByValue) {
  EXPECT_LT(mercury::OrderId{1}, mercury::OrderId{2});
  EXPECT_GT(mercury::OrderId{2}, mercury::OrderId{1});
  EXPECT_LE(mercury::OrderId{2}, mercury::OrderId{2});
}

// ---------------------------------------------------------------------------
// InstrumentId
// ---------------------------------------------------------------------------

TEST(InstrumentIdTest, StoresTheSuppliedValue) { EXPECT_EQ(mercury::InstrumentId{5}.value(), 5U); }

TEST(InstrumentIdTest, RejectsZero) {
  EXPECT_THROW((void)mercury::InstrumentId{0}, std::invalid_argument);
}

TEST(InstrumentIdTest, EqualityAndOrdering) {
  EXPECT_EQ(mercury::InstrumentId{3}, mercury::InstrumentId{3});
  EXPECT_NE(mercury::InstrumentId{3}, mercury::InstrumentId{4});
  EXPECT_LT(mercury::InstrumentId{3}, mercury::InstrumentId{4});
}

// ---------------------------------------------------------------------------
// Price
// ---------------------------------------------------------------------------

TEST(PriceTest, StoresTheTickCount) {
  constexpr mercury::Price price{100};
  EXPECT_EQ(price.ticks(), 100);
}

TEST(PriceTest, RejectsZero) { EXPECT_THROW((void)mercury::Price{0}, std::invalid_argument); }

TEST(PriceTest, RejectsNegative) { EXPECT_THROW((void)mercury::Price{-1}, std::invalid_argument); }

TEST(PriceTest, OrdersByTickCount) {
  EXPECT_LT(mercury::Price{99}, mercury::Price{100});
  EXPECT_GT(mercury::Price{100}, mercury::Price{99});
  EXPECT_EQ(mercury::Price{100}, mercury::Price{100});
}

// ---------------------------------------------------------------------------
// Quantity
// ---------------------------------------------------------------------------

TEST(QuantityTest, StoresTheSuppliedValue) { EXPECT_EQ(mercury::Quantity{10}.value(), 10); }

TEST(QuantityTest, RejectsZero) { EXPECT_THROW((void)mercury::Quantity{0}, std::invalid_argument); }

TEST(QuantityTest, RejectsNegative) {
  EXPECT_THROW((void)mercury::Quantity{-5}, std::invalid_argument);
}

TEST(QuantityTest, OrdersByValue) {
  EXPECT_LT(mercury::Quantity{1}, mercury::Quantity{2});
  EXPECT_EQ(mercury::Quantity{2}, mercury::Quantity{2});
}

// ---------------------------------------------------------------------------
// Side
// ---------------------------------------------------------------------------

TEST(SideTest, OppositeFlipsTheSide) {
  EXPECT_EQ(mercury::opposite(mercury::Side::Buy), mercury::Side::Sell);
  EXPECT_EQ(mercury::opposite(mercury::Side::Sell), mercury::Side::Buy);
}

TEST(SideTest, OppositeIsItsOwnInverse) {
  EXPECT_EQ(mercury::opposite(mercury::opposite(mercury::Side::Buy)), mercury::Side::Buy);
  EXPECT_EQ(mercury::opposite(mercury::opposite(mercury::Side::Sell)), mercury::Side::Sell);
}

// ---------------------------------------------------------------------------
// Compile-time contracts
// ---------------------------------------------------------------------------

static_assert(std::is_trivially_copyable_v<mercury::OrderId>);
static_assert(std::is_trivially_copyable_v<mercury::InstrumentId>);
static_assert(std::is_trivially_copyable_v<mercury::Price>);
static_assert(std::is_trivially_copyable_v<mercury::Quantity>);
static_assert(std::is_trivially_copyable_v<mercury::Side>);

// Strong typing: no implicit traffic with raw integers, and no cross-talk
// between the two identifier types.
static_assert(!std::is_convertible_v<std::uint64_t, mercury::OrderId>);
static_assert(!std::is_convertible_v<mercury::OrderId, std::uint64_t>);
static_assert(!std::is_convertible_v<std::uint32_t, mercury::InstrumentId>);
static_assert(!std::is_convertible_v<mercury::OrderId, mercury::InstrumentId>);
static_assert(!std::is_constructible_v<mercury::InstrumentId, mercury::OrderId>);
static_assert(!std::is_convertible_v<mercury::Price, mercury::Quantity>);

// Explicit construction only - there is no zero-valued default state.
static_assert(!std::is_default_constructible_v<mercury::OrderId>);
static_assert(!std::is_default_constructible_v<mercury::InstrumentId>);
static_assert(!std::is_default_constructible_v<mercury::Price>);
static_assert(!std::is_default_constructible_v<mercury::Quantity>);

TEST(TypeContractsTest, UsableInConstantExpressions) {
  constexpr mercury::OrderId id{1};
  constexpr mercury::InstrumentId instrument{2};
  constexpr mercury::Price price{250};
  constexpr mercury::Quantity quantity{5};

  static_assert(id.value() == 1U);
  static_assert(instrument.value() == 2U);
  static_assert(price.ticks() == 250);
  static_assert(quantity.value() == 5);
  static_assert(mercury::opposite(mercury::Side::Buy) == mercury::Side::Sell);

  SUCCEED();
}

} // namespace
