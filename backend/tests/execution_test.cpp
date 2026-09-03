#include "mercury/execution.hpp"

#include <type_traits>

#include "mercury/types.hpp"

#include <gtest/gtest.h>

namespace {

mercury::Execution sample() {
  return mercury::Execution{mercury::InstrumentId{1}, mercury::OrderId{10}, mercury::OrderId{20},
                            mercury::Side::Buy,       mercury::Price{100},  mercury::Quantity{5}};
}

TEST(ExecutionTest, PreservesEverySuppliedField) {
  const mercury::Execution exec = sample();

  EXPECT_EQ(exec.instrument(), mercury::InstrumentId{1});
  EXPECT_EQ(exec.maker(), mercury::OrderId{10});
  EXPECT_EQ(exec.taker(), mercury::OrderId{20});
  EXPECT_EQ(exec.aggressor(), mercury::Side::Buy);
  EXPECT_EQ(exec.price(), mercury::Price{100});
  EXPECT_EQ(exec.quantity(), mercury::Quantity{5});
}

TEST(ExecutionTest, EqualityComparesAllFields) {
  const mercury::Execution base = sample();

  EXPECT_EQ(base, sample());
  EXPECT_NE(base, (mercury::Execution{mercury::InstrumentId{2}, mercury::OrderId{10},
                                      mercury::OrderId{20}, mercury::Side::Buy, mercury::Price{100},
                                      mercury::Quantity{5}}));
  EXPECT_NE(base, (mercury::Execution{mercury::InstrumentId{1}, mercury::OrderId{11},
                                      mercury::OrderId{20}, mercury::Side::Buy, mercury::Price{100},
                                      mercury::Quantity{5}}));
  EXPECT_NE(base, (mercury::Execution{mercury::InstrumentId{1}, mercury::OrderId{10},
                                      mercury::OrderId{21}, mercury::Side::Buy, mercury::Price{100},
                                      mercury::Quantity{5}}));
  EXPECT_NE(base, (mercury::Execution{mercury::InstrumentId{1}, mercury::OrderId{10},
                                      mercury::OrderId{20}, mercury::Side::Sell,
                                      mercury::Price{100}, mercury::Quantity{5}}));
  EXPECT_NE(base, (mercury::Execution{mercury::InstrumentId{1}, mercury::OrderId{10},
                                      mercury::OrderId{20}, mercury::Side::Buy, mercury::Price{101},
                                      mercury::Quantity{5}}));
  EXPECT_NE(base, (mercury::Execution{mercury::InstrumentId{1}, mercury::OrderId{10},
                                      mercury::OrderId{20}, mercury::Side::Buy, mercury::Price{100},
                                      mercury::Quantity{6}}));
}

TEST(ExecutionTest, UsableInConstantExpressions) {
  constexpr mercury::Execution exec{mercury::InstrumentId{3}, mercury::OrderId{1},
                                    mercury::OrderId{2},      mercury::Side::Sell,
                                    mercury::Price{7},        mercury::Quantity{9}};

  static_assert(exec.price().ticks() == 7);
  static_assert(exec.quantity().value() == 9);
  static_assert(exec.aggressor() == mercury::Side::Sell);
  SUCCEED();
}

static_assert(std::is_trivially_copyable_v<mercury::Execution>);
static_assert(!std::is_default_constructible_v<mercury::Execution>);

} // namespace
