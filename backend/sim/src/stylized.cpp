#include "mercury/sim/stylized.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

#include "mercury/sim/simulator.hpp"

// Analysis code, not simulation code: it may use log/exp freely because it
// never feeds back into the market, so it cannot break tape determinism.

namespace mercury::sim {

namespace {

double mean_of(const std::vector<double>& v) {
  return v.empty() ? 0.0 : std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size());
}

double acf(const std::vector<double>& x, std::size_t lag) {
  if (lag >= x.size()) {
    return 0.0;
  }
  const double m = mean_of(x);
  double num = 0.0;
  double den = 0.0;
  for (std::size_t i = 0; i < x.size(); ++i) {
    const double d = x[i] - m;
    den += d * d;
    if (i + lag < x.size()) {
      num += d * (x[i + lag] - m);
    }
  }
  return den > 0.0 ? num / den : 0.0;
}

/// Least-squares slope of log(y) on log(x), over points with y > 0.
double loglog_slope(const std::vector<double>& x, const std::vector<double>& y) {
  std::vector<double> lx;
  std::vector<double> ly;
  for (std::size_t i = 0; i < x.size(); ++i) {
    if (x[i] > 0.0 && y[i] > 0.0) {
      lx.push_back(std::log(x[i]));
      ly.push_back(std::log(y[i]));
    }
  }
  if (lx.size() < 2) {
    return 0.0;
  }
  const double mx = mean_of(lx);
  const double my = mean_of(ly);
  double sxy = 0.0;
  double sxx = 0.0;
  for (std::size_t i = 0; i < lx.size(); ++i) {
    sxy += (lx[i] - mx) * (ly[i] - my);
    sxx += (lx[i] - mx) * (lx[i] - mx);
  }
  return sxx > 0.0 ? sxy / sxx : 0.0;
}

std::vector<std::uint64_t> log_lags(std::uint64_t lo, std::uint64_t hi, int per_decade) {
  std::vector<std::uint64_t> lags;
  const double step = std::pow(10.0, 1.0 / per_decade);
  for (double l = static_cast<double>(lo); l <= static_cast<double>(hi) * 1.0001; l *= step) {
    const auto lag = static_cast<std::uint64_t>(std::llround(l));
    if (lags.empty() || lags.back() != lag) {
      lags.push_back(lag);
    }
  }
  return lags;
}

} // namespace

StylizedFacts measure_stylized_facts(const Params& params, std::uint64_t steps,
                                     std::uint64_t return_horizon) {
  Simulator sim{params};
  sim.run(2'000); // let the book form

  StylizedFacts out;
  out.steps = steps;
  out.return_horizon = return_horizon;

  constexpr std::size_t kBuckets = 13;
  std::vector<double> bucket_volume(kBuckets, 0.0);
  std::vector<double> bucket_spread(kBuckets, 0.0);
  std::vector<double> bucket_samples(kBuckets, 0.0);

  std::vector<double> mids;
  mids.reserve(steps / return_horizon + 1);
  std::vector<double> signs; // one entry per market order (not per fill)
  std::uint64_t last_seq = sim.executions();
  std::uint64_t last_taker_order = 0;

  for (std::uint64_t t = 0; t < steps; ++t) {
    sim.step();
    if (t % return_horizon == 0) {
      mids.push_back(sim.reference_price());
    }

    const auto bucket = std::min<std::size_t>(
        kBuckets - 1,
        static_cast<std::size_t>(sim.session_phase() * static_cast<double>(kBuckets)));
    const auto& book = sim.engine().book();
    if (const auto bid = book.best_bid(), ask = book.best_ask(); bid && ask && t % 10 == 0) {
      bucket_spread[bucket] += static_cast<double>(ask->ticks() - bid->ticks());
      bucket_samples[bucket] += 1.0;
    }

    for (const Trade& trade : sim.recent_trades()) {
      if (trade.seq <= last_seq) {
        continue;
      }
      last_seq = trade.seq;
      bucket_volume[bucket] += static_cast<double>(trade.quantity);
      // A market order that sweeps k resting orders prints k fills with the
      // same taker order id: count it once.
      if (trade.taker_order != last_taker_order) {
        signs.push_back(trade.aggressor == Side::Buy ? 1.0 : -1.0);
      }
      last_taker_order = trade.taker_order;
    }
  }

  // --- returns ----------------------------------------------------------------
  std::vector<double> r;
  for (std::size_t i = 1; i < mids.size(); ++i) {
    r.push_back(std::log(mids[i] / mids[i - 1]));
  }
  out.returns = r.size();
  const double m = mean_of(r);
  double m2 = 0.0;
  double m4 = 0.0;
  for (double x : r) {
    const double d = x - m;
    m2 += d * d;
    m4 += d * d * d * d;
  }
  m2 /= static_cast<double>(r.size());
  m4 /= static_cast<double>(r.size());
  out.excess_kurtosis = m2 > 0.0 ? m4 / (m2 * m2) - 3.0 : 0.0;

  std::vector<double> absr(r.size());
  std::transform(r.begin(), r.end(), absr.begin(), [](double x) { return std::fabs(x); });
  {
    std::vector<double> sorted = absr;
    std::sort(sorted.begin(), sorted.end(), std::greater<>());
    const std::size_t k = std::max<std::size_t>(10, sorted.size() / 40);
    double hill = 0.0;
    for (std::size_t i = 0; i < k; ++i) {
      hill += std::log(sorted[i] / sorted[k]);
    }
    out.tail_exponent = hill > 0.0 ? static_cast<double>(k) / hill : 0.0;
  }

  for (std::uint64_t lag = 1; lag <= 20; ++lag) {
    out.return_acf_lags.push_back(lag);
    out.return_acf.push_back(acf(r, lag));
  }
  for (const std::uint64_t lag : log_lags(1, 300, 8)) {
    out.abs_acf_lags.push_back(lag);
    out.abs_acf.push_back(acf(absr, lag));
  }

  // histogram of standardised returns
  {
    const double sd = std::sqrt(m2);
    constexpr int kBins = 41;
    constexpr double kLo = -8.0;
    constexpr double kHi = 8.0;
    const double width = (kHi - kLo) / kBins;
    std::vector<double> counts(kBins, 0.0);
    for (double x : r) {
      const double z = (x - m) / sd;
      const auto b = static_cast<int>(std::floor((z - kLo) / width));
      if (b >= 0 && b < kBins) {
        counts[static_cast<std::size_t>(b)] += 1.0;
      }
    }
    for (int b = 0; b <= kBins; ++b) {
      out.hist_edges.push_back(kLo + width * b);
    }
    for (double c : counts) {
      out.hist_density.push_back(c / (static_cast<double>(r.size()) * width));
    }
  }

  // --- order-sign memory --------------------------------------------------------
  for (const std::uint64_t lag : log_lags(1, 3'000, 8)) {
    out.sign_acf_lags.push_back(lag);
    out.sign_acf.push_back(acf(signs, lag));
  }
  {
    std::vector<double> lx;
    std::vector<double> ly;
    for (std::size_t i = 0; i < out.sign_acf_lags.size(); ++i) {
      if (out.sign_acf_lags[i] >= 10 && out.sign_acf_lags[i] <= 1'000) {
        lx.push_back(static_cast<double>(out.sign_acf_lags[i]));
        ly.push_back(out.sign_acf[i]);
      }
    }
    out.sign_acf_gamma = -loglog_slope(lx, ly);
  }

  // --- square-root impact ---------------------------------------------------------
  const auto& metas = sim.metaorders();
  out.metaorders = metas.size();
  {
    std::vector<double> edges;
    for (double e = 400.0; e <= 26'000.0; e *= 1.6) {
      edges.push_back(e);
    }
    for (std::size_t b = 0; b + 1 < edges.size(); ++b) {
      double sum = 0.0;
      double logq = 0.0;
      std::uint64_t n = 0;
      for (const Metaorder& mo : metas) {
        const auto q = static_cast<double>(mo.size);
        if (q >= edges[b] && q < edges[b + 1]) {
          const double s = mo.side == Side::Buy ? 1.0 : -1.0;
          // Net out the latent value's own drift over the metaorder's life.
          sum += s * ((mo.end_mid - mo.start_mid) - (mo.end_value - mo.start_value));
          logq += std::log(q);
          ++n;
        }
      }
      if (n >= 8) {
        out.impact_size.push_back(std::exp(logq / static_cast<double>(n)));
        out.impact_ticks.push_back(sum / static_cast<double>(n));
        out.impact_count.push_back(n);
      }
    }
    out.impact_delta = loglog_slope(out.impact_size, out.impact_ticks);
  }

  // --- intraday -----------------------------------------------------------------
  const double total_volume = std::accumulate(bucket_volume.begin(), bucket_volume.end(), 0.0);
  for (std::size_t b = 0; b < kBuckets; ++b) {
    out.intraday_volume_share.push_back(total_volume > 0.0 ? bucket_volume[b] / total_volume : 0.0);
    out.intraday_spread.push_back(bucket_samples[b] > 0.0 ? bucket_spread[b] / bucket_samples[b]
                                                          : 0.0);
  }
  return out;
}

} // namespace mercury::sim
