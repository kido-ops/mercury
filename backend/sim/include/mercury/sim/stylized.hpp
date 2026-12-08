#ifndef MERCURY_SIM_STYLIZED_HPP
#define MERCURY_SIM_STYLIZED_HPP

#include <cstdint>
#include <vector>

#include "mercury/sim/simulator.hpp"

namespace mercury::sim {

/// Empirical "stylized facts" of a simulated market, measured the way they are
/// measured on real exchange data. None of these are inputs to the simulator;
/// they are emergent properties of the agents' interaction, and the reference
/// values in the comments come from studies of real markets.
struct StylizedFacts {
  std::uint64_t steps = 0;
  std::uint64_t return_horizon = 0; ///< steps per return (600 = one minute)
  std::uint64_t returns = 0;

  // Fat tails (Cont 2001): excess kurtosis of 1-minute returns is large and
  // positive; Gaussian = 0.
  double excess_kurtosis = 0.0;
  // Hill estimate of the tail exponent of |r| over the top 2.5% of
  // observations. Real equities: ~3, the "inverse cubic law"
  // (Gopikrishnan et al. 1999). Gaussian: no power-law tail at all.
  double tail_exponent = 0.0;

  // Linear unpredictability: the autocorrelation of returns dies within a
  // lag or two...
  std::vector<std::uint64_t> return_acf_lags;
  std::vector<double> return_acf;
  // ...while |returns| stay autocorrelated for a long time (volatility
  // clustering, slow power-law-like decay).
  std::vector<std::uint64_t> abs_acf_lags;
  std::vector<double> abs_acf;

  // Order-flow sign memory (Lillo & Farmer 2004; Bouchaud et al. 2004): the
  // autocorrelation of market-order signs decays as a power law
  // C(l) ~ l^-gamma with gamma ~ 0.5 on real stocks.
  std::vector<std::uint64_t> sign_acf_lags;
  std::vector<double> sign_acf;
  double sign_acf_gamma = 0.0; ///< log-log slope fitted over lags 10..1000

  // Square-root impact law (Torre 1997; Toth et al. 2011): the price impact of
  // a metaorder of Q lots grows like Q^delta with delta ~ 0.5, not linearly.
  std::vector<double> impact_size;  ///< bin centre (geometric mean of Q)
  std::vector<double> impact_ticks; ///< mean signed impact, net of value drift
  std::vector<std::uint64_t> impact_count;
  double impact_delta = 0.0; ///< log-log slope
  std::uint64_t metaorders = 0;

  // Intraday seasonality: share of volume and mean spread per 1/13 of the
  // session (30-minute buckets of a 6.5 h day). Real markets: U-shaped volume,
  // spreads widest at the open.
  std::vector<double> intraday_volume_share;
  std::vector<double> intraday_spread;

  // Histogram of standardised 1-minute returns (for plotting against N(0,1)).
  std::vector<double> hist_edges;
  std::vector<double> hist_density;
};

/// Run `steps` steps of a market with `params` and measure everything above.
[[nodiscard]] StylizedFacts measure_stylized_facts(const Params& params, std::uint64_t steps,
                                                   std::uint64_t return_horizon = 600);

} // namespace mercury::sim

#endif // MERCURY_SIM_STYLIZED_HPP
