#include "mercury/price_level.hpp"

#include <cstdint>
#include <iterator>
#include <type_traits>

#include "mercury/order.hpp"
#include "mercury/types.hpp"

#include <gtest/gtest.h>

namespace {

mercury::Order make_order(std::uint64_t id, std::int64_t price, std::int64_t quantity) {
  return mercury::Order{mercury::OrderId{id}, mercury::InstrumentId{1}, mercury::Side::Buy,
                        mercury::Price{price}, mercury::Quantity{quantity}};
}

TEST(PriceLevelTest, RemembersItsPriceAndStartsEmpty) {
  const mercury::PriceLevel level{mercury::Price{100}};

  EXPECT_EQ(level.price(), mercury::Price{100});
  EXPECT_TRUE(level.empty());
  EXPECT_EQ(level.order_count(), 0U);
  EXPECT_EQ(level.total_quantity(), 0);
}

TEST(PriceLevelTest, AppendRecordsTheOrder) {
  mercury::PriceLevel level{mercury::Price{100}};

  level.append(make_order(1, 100, 25));

  EXPECT_FALSE(level.empty());
  EXPECT_EQ(level.total_quantity(), 25);
  ASSERT_EQ(level.order_count(), 1U);
  EXPECT_EQ(level.begin()->id(), mercury::OrderId{1});
}

TEST(PriceLevelTest, AppendKeepsFifoOrder) {
  mercury::PriceLevel level{mercury::Price{100}};

  level.append(make_order(10, 100, 5));
  level.append(make_order(11, 100, 7));
  level.append(make_order(12, 100, 9));

  ASSERT_EQ(level.order_count(), 3U);
  const auto it = level.begin();
  EXPECT_EQ(it->id(), mercury::OrderId{10});
  EXPECT_EQ(std::next(it)->id(), mercury::OrderId{11});
  EXPECT_EQ(std::next(it, 2)->id(), mercury::OrderId{12});
  EXPECT_EQ(std::next(it, 3), level.end());
}

TEST(PriceLevelTest, TotalQuantitySumsEveryOrder) {
  mercury::PriceLevel level{mercury::Price{100}};

  level.append(make_order(1, 100, 50));
  level.append(make_order(2, 100, 30));
  level.append(make_order(3, 100, 20));

  EXPECT_EQ(level.total_quantity(), 100);
}

// A PriceLevel always belongs to a price; there is no zero-valued default.
static_assert(!std::is_default_constructible_v<mercury::PriceLevel>);
static_assert(std::is_move_constructible_v<mercury::PriceLevel>);

} // namespace
