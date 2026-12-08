// Phase 4 - agent-based simulator tests.
//
// The simulator is only useful if it is (a) deterministic, (b) a faithful
// client of the engine - it must never leave the book or its own ownership
// table inconsistent - and (c) an honest accountant: trading is zero-sum, so
// cash and inventory must net to exactly zero across all participants.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <set>
#include <vector>

#include <gtest/gtest.h>

#include "mercury/sim/rng.hpp"
#include "mercury/sim/simulator.hpp"
#include "mercury/sim/stylized.hpp"
#include "support/book_testing.hpp"

namespace mercury::sim {
namespace {

// Pinned outputs. If one of these changes, the tape is no longer reproducible
// against previously published runs (and against the browser build): treat it
// as a breaking change, not a test to update casually.
constexpr std::uint64_t kRngFirst =
    0x15780B2E0C2EC716ULL; // cross-checked against an independent Python xoshiro256**
constexpr std::uint64_t kGoldenHash = 0x97351FB8805C6E3EULL; // seed 42, 20'000 steps

void expect_zero_sum(const Simulator& sim) {
  std::int64_t cash = 0;
  std::int64_t inventory = 0;
  for (const auto& agent : sim.agents()) {
    cash += agent.cash;
    inventory += agent.inventory;
  }
  EXPECT_EQ(cash, 0);
  EXPECT_EQ(inventory, 0);
}

void expect_consistent(const Simulator& sim) {
  const auto& book = sim.engine().book();
  test_support::assert_index_consistent(book);
  EXPECT_EQ(sim.tracked_orders(), book.order_count());
  std::size_t resting = 0;
  for (const auto& agent : sim.agents()) {
    resting += agent.open_orders;
  }
  EXPECT_EQ(resting, book.order_count());
  const auto bid = book.best_bid();
  const auto ask = book.best_ask();
  if (bid && ask) {
    EXPECT_LT(bid->ticks(), ask->ticks()) << "book is crossed at step " << sim.step_count();
  }
}

TEST(Rng, IsPinnedAndPlatformIndependent) {
  Rng rng{42};
  EXPECT_EQ(rng.next(), kRngFirst);
}

TEST(Rng, NormalHasUnitVarianceAndZeroMean) {
  Rng rng{7};
  double sum = 0.0;
  double sq = 0.0;
  constexpr int n = 200'000;
  for (int i = 0; i < n; ++i) {
    const double x = rng.normal();
    sum += x;
    sq += x * x;
  }
  EXPECT_NEAR(sum / n, 0.0, 0.01);
  EXPECT_NEAR(sq / n, 1.0, 0.01);
}

TEST(Rng, BelowStaysInRange) {
  Rng rng{1};
  for (int i = 0; i < 10'000; ++i) {
    EXPECT_LT(rng.below(13), 13U);
  }
  EXPECT_EQ(rng.below(0), 0U);
}

TEST(Simulator, SameSeedProducesIdenticalTape) {
  Simulator a{Params{}};
  Simulator b{Params{}};
  a.run(20'000);
  b.run(20'000);
  EXPECT_EQ(a.tape_hash(), b.tape_hash());
  EXPECT_EQ(a.executions(), b.executions());
  EXPECT_EQ(a.orders_submitted(), b.orders_submitted());
  EXPECT_EQ(a.value(), b.value());
}

TEST(Simulator, MatchesGoldenTape) {
  Simulator sim{Params{}};
  sim.run(20'000);
  EXPECT_EQ(sim.tape_hash(), kGoldenHash) << std::hex << "actual 0x" << sim.tape_hash();
}

TEST(Simulator, DifferentSeedsDiverge) {
  Params p;
  p.seed = 43;
  Simulator a{Params{}};
  Simulator b{p};
  a.run(5'000);
  b.run(5'000);
  EXPECT_NE(a.tape_hash(), b.tape_hash());
}

TEST(Simulator, MarketActuallyTrades) {
  Simulator sim{Params{}};
  sim.run(20'000);
  EXPECT_GT(sim.executions(), 10'000U);
  EXPECT_GT(sim.engine().book().bid_level_count(), 0U);
  EXPECT_GT(sim.engine().book().ask_level_count(), 0U);
  // The market should track the latent value rather than wander off.
  EXPECT_NEAR(sim.reference_price(), sim.value(), 60.0);
}

TEST(Simulator, InvariantsHoldEveryStep) {
  Simulator sim{Params{}};
  for (int i = 0; i < 5'000; ++i) {
    sim.step();
    expect_consistent(sim);
    if (::testing::Test::HasFailure()) {
      FAIL() << "invariant broken at step " << sim.step_count();
    }
  }
  expect_zero_sum(sim);
}

TEST(Simulator, ZeroSumUnderStress) {
  Simulator sim{Params{}};
  sim.run(2'000);
  sim.start_liquidation(20'000, 300);
  sim.run(500);
  sim.pull_liquidity(200);
  sim.shock_value(-120.0);
  sim.run(2'000);
  sim.submit_limit(Side::Buy, 9'000, 100);
  sim.submit_market(Side::Sell, 250);
  sim.run(2'000);
  expect_zero_sum(sim);
  expect_consistent(sim);
}

TEST(Simulator, MarketOrdersNeverRest) {
  Simulator sim{Params{}};
  sim.run(1'000);
  const std::size_t before = sim.agents()[Simulator::kUser].open_orders;
  sim.submit_market(Side::Buy, 1'000'000); // far larger than the book
  EXPECT_EQ(sim.agents()[Simulator::kUser].open_orders, before);
  expect_consistent(sim);
}

TEST(Simulator, MarketOrdersRespectPriceBand) {
  Simulator sim{Params{}};
  sim.run(1'000);
  const double ref = sim.reference_price();
  sim.submit_market(Side::Buy, 1'000'000);
  for (const auto& trade : sim.recent_trades()) {
    if (trade.buyer == Simulator::kUser && trade.step == sim.step_count()) {
      EXPECT_LE(static_cast<double>(trade.price), ref + sim.params().price_band + 1);
    }
  }
}

TEST(Simulator, UserLimitOrderRestsAndCancels) {
  Simulator sim{Params{}};
  sim.run(500);
  const auto filled = sim.submit_limit(Side::Buy, 5'000, 10); // far below the market
  EXPECT_EQ(filled, 0);
  EXPECT_EQ(sim.agents()[Simulator::kUser].open_orders, 1U);
  sim.cancel_all_user();
  EXPECT_EQ(sim.agents()[Simulator::kUser].open_orders, 0U);
  expect_consistent(sim);
}

TEST(Simulator, SlowLiquidationIsAbsorbed) {
  // 200 lots/step is slower than the informed traders can absorb (~400/step):
  // the market stays near value.
  Simulator sim{Params{}};
  sim.run(2'000);
  sim.start_liquidation(40'000, 200);
  double worst = 0.0;
  for (int i = 0; i < 200; ++i) {
    sim.step();
    worst = std::max(worst, sim.value() - sim.reference_price());
  }
  EXPECT_LT(worst, 70.0); // observed 36-49 ticks across seeds 1-6
}

TEST(Simulator, FastLiquidationOutrunsArbitrageCapital) {
  // 1,500 lots/step outpaces them: price must fall well below value
  // ("slow-moving capital", Duffie 2010) and then recover.
  Simulator sim{Params{}};
  sim.run(2'000);
  sim.start_liquidation(150'000, 100);
  double worst = 0.0;
  for (int i = 0; i < 100; ++i) {
    sim.step();
    worst = std::max(worst, sim.value() - sim.reference_price());
  }
  EXPECT_GT(worst, 100.0); // observed 147-577 ticks across seeds 1-6
  sim.run(3'000);
  EXPECT_LT(std::fabs(sim.value() - sim.reference_price()), 25.0);
}

TEST(Simulator, PulledLiquidityEmptiesMarketMakerQuotes) {
  Simulator sim{Params{}};
  sim.run(1'000);
  sim.pull_liquidity(100);
  sim.run(10);
  for (const auto& agent : sim.agents()) {
    if (agent.kind == AgentKind::MarketMaker) {
      EXPECT_EQ(agent.open_orders, 0U) << agent.name;
    }
  }
  sim.run(200);
  std::size_t quoting = 0;
  for (const auto& agent : sim.agents()) {
    if (agent.kind == AgentKind::MarketMaker) {
      quoting += agent.open_orders;
    }
  }
  EXPECT_GT(quoting, 0U);
}

TEST(Simulator, InformedTraderProfitsOnAverage) {
  // Adverse selection: the agent that sees the latent value should end a
  // session ahead. Over shorter horizons it can still be carrying a large
  // position into a mispricing that has not closed yet, so measure a full
  // 6.5-hour session and require most seeds, not all, to be profitable.
  double informed = 0.0;
  int winners = 0;
  for (std::uint64_t seed = 1; seed <= 8; ++seed) {
    Params p;
    p.seed = seed;
    Simulator sim{p};
    sim.run(p.session_steps);
    double pnl = 0.0;
    for (const auto& agent : sim.agents()) {
      if (agent.kind == AgentKind::Informed) {
        pnl += static_cast<double>(agent.cash) + static_cast<double>(agent.inventory) * sim.value();
      }
    }
    informed += pnl;
    winners += pnl > 0.0 ? 1 : 0;
  }
  EXPECT_GT(informed, 0.0);
  EXPECT_GE(winners, 6);
}

// ---------------------------------------------------------------------------
// Stylized facts of real markets. None of these is an input to the model;
// each must *emerge* from the agents. Measured on three independent 5-session
// runs and tested on the median, because a single 32-hour sample can land in a
// calm regime. Thresholds are loose versions of the empirical values: the tests
// guard the qualitative property, not a lucky decimal.
// ---------------------------------------------------------------------------
class StylizedFactsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    runs_ = new std::vector<StylizedFacts>();
    for (std::uint64_t seed = 1; seed <= 3; ++seed) {
      Params p;
      p.seed = seed;
      runs_->push_back(measure_stylized_facts(p, 1'170'000));
    }
  }
  static void TearDownTestSuite() {
    delete runs_;
    runs_ = nullptr;
  }
  template <typename F> static double median(F f) {
    std::vector<double> v;
    for (const auto& r : *runs_)
      v.push_back(f(r));
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
  }
  static std::vector<StylizedFacts>* runs_;
};
std::vector<StylizedFacts>* StylizedFactsTest::runs_ = nullptr;

TEST_F(StylizedFactsTest, ReturnsAreFatTailed) {
  EXPECT_GT(median([](const auto& r) { return r.excess_kurtosis; }), 2.0);   // Gaussian: 0
  const double tail = median([](const auto& r) { return r.tail_exponent; }); // real: ~3
  EXPECT_GT(tail, 2.0);
  EXPECT_LT(tail, 6.0);
}

TEST_F(StylizedFactsTest, ReturnsAreLinearlyUnpredictable) {
  for (std::size_t i = 0; i < 5; ++i) {
    EXPECT_LT(std::fabs(median([i](const auto& r) { return r.return_acf[i]; })), 0.1)
        << "lag " << i + 1;
  }
}

TEST_F(StylizedFactsTest, VolatilityClusters) {
  // |returns| stay positively autocorrelated for half an hour of exchange time.
  const auto& lags = runs_->front().abs_acf_lags;
  EXPECT_GT(median([](const auto& r) { return r.abs_acf.front(); }), 0.15);
  for (std::size_t i = 0; i < lags.size(); ++i) {
    if (lags[i] <= 30) {
      EXPECT_GT(median([i](const auto& r) { return r.abs_acf[i]; }), 0.03) << "lag " << lags[i];
    }
  }
}

TEST_F(StylizedFactsTest, OrderFlowSignsHaveLongMemory) {
  // Power-law decay with gamma < 1: the autocorrelation is not summable.
  const double gamma = median([](const auto& r) { return r.sign_acf_gamma; });
  EXPECT_GT(gamma, 0.2);
  EXPECT_LT(gamma, 1.0);
  const auto& lags = runs_->front().sign_acf_lags;
  for (std::size_t i = 0; i < lags.size(); ++i) {
    if (lags[i] == 100) {
      EXPECT_GT(median([i](const auto& r) { return r.sign_acf[i]; }), 0.0);
    }
  }
}

TEST_F(StylizedFactsTest, OrderFlowSignsAreStronglyAutocorrelatedAtShortLags) {
  // Nasdaq ITCH, 8 stocks: lag-1 sign ACF 0.28-0.47 (ADR 0016). Retail
  // order slicing is what gets Mercury into that range (ADR 0017).
  EXPECT_GT(median([](const auto& r) { return r.sign_acf.front(); }), 0.2);
}

TEST_F(StylizedFactsTest, ActivityIsUShapedIntraday) {
  for (const auto& r : *runs_) {
    const auto& v = r.intraday_volume_share;
    ASSERT_EQ(v.size(), 13U);
    const double midday = (v[5] + v[6] + v[7]) / 3.0;
    EXPECT_GT(v.front(), midday * 1.4);
    EXPECT_GT(v.back(), midday * 1.3);
    EXPECT_GT(r.intraday_spread.front(), r.intraday_spread[6]); // widest at the open
  }
}

TEST(Simulator, RetuneKeepsStructuralFields) {
  Simulator sim{Params{}};
  Params p = sim.params();
  p.seed = 999;
  p.market_makers = 9;
  p.mm_half_spread = 8.0;
  sim.retune(p);
  EXPECT_EQ(sim.params().seed, 42U);
  EXPECT_EQ(sim.params().market_makers, 3);
  EXPECT_EQ(sim.params().mm_half_spread, 8.0);
  sim.run(1'000);
  expect_consistent(sim);
}

} // namespace
} // namespace mercury::sim
