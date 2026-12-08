// crash_experiment - what makes a flash crash deep: how much is sold, or how fast?
//
//   mercury_crash_experiment > web/research/data/crash.json
//
// A forced seller dumps Q lots over T steps into a market whose latent value
// never moves, so every tick of the drop is pure liquidity and the correct
// price is known at every step - something no study of real crashes gets.
//
// Experiment A (size x speed): Q in {25k..200k} x T in {25..1600} steps.
//   If depth were about size, rows would differ and columns would not. The
//   slow-moving-capital view (Duffie 2010; Mitchell, Pedersen & Pulvino 2007)
//   predicts the opposite: depth is set by the selling *rate* relative to how
//   fast arbitrage capital can arrive.
// Experiment B (capital speed x sale speed): informed_rate in {0.1..0.8} x T,
//   for a fixed Q. informed_rate is how often arbitrageurs get to act - the
//   speed of capital, holding its size fixed.
//
// Every cell runs over kSeeds seeds, cells in parallel. Each run is
// deterministic, so the output is identical however many threads are used.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <future>
#include <string>
#include <vector>

#include "mercury/sim/simulator.hpp"

namespace {

using mercury::sim::AgentKind;
using mercury::sim::Params;
using mercury::sim::Simulator;

constexpr std::uint64_t kWarmup = 20'000; // past the wide-spread opening phase
constexpr std::uint64_t kHorizon = 9'000; // 15 minutes after the sale starts
constexpr std::uint64_t kPathEvery = 20;
constexpr int kSeeds = 24;
constexpr double kRecoveredTicks = 25.0; // |mid - value| back under 25 ticks

const std::vector<long long> kSizes = {25'000, 50'000, 100'000, 150'000, 200'000};
const std::vector<long long> kDurations = {25, 50, 100, 200, 400, 800, 1600};
const std::vector<double> kCapitalSpeed = {0.1, 0.2, 0.4, 0.8};
constexpr long long kFixedSize = 150'000;

struct Outcome {
  double drawdown; // worst (value - mid), ticks
  double recovery; // steps after the sale ends until back within the band (kHorizon if never)
  double cost;     // liquidator's shortfall vs. the true value, ticks per lot
  double informed; // arbitrageurs' P&L over the episode, $
  double mm;       // market makers' P&L over the episode, $
  double filled;   // fraction of the order the seller actually got done
  std::vector<double> path; // mid - value, ticks
};

double pnl(const Simulator& sim, AgentKind kind) {
  double total = 0.0;
  for (const auto& a : sim.agents()) {
    if (a.kind == kind) {
      total += static_cast<double>(a.cash) + static_cast<double>(a.inventory) * sim.value();
    }
  }
  return total;
}

Outcome run(const Params& p, long long lots, std::uint64_t steps) {
  Simulator sim{p};
  sim.run(kWarmup);
  const double inf0 = pnl(sim, AgentKind::Informed);
  const double mm0 = pnl(sim, AgentKind::MarketMaker);
  const double liq0 = pnl(sim, AgentKind::Liquidator);
  sim.start_liquidation(lots, steps);

  Outcome o{0.0, static_cast<double>(kHorizon), 0.0, 0.0, 0.0, 0.0, {}};
  for (std::uint64_t t = 1; t <= kHorizon; ++t) {
    sim.step();
    const double gap = sim.value() - sim.reference_price(); // > 0: price below value
    o.drawdown = std::max(o.drawdown, gap);
    if (t > steps && o.recovery == static_cast<double>(kHorizon) &&
        std::fabs(gap) < kRecoveredTicks) {
      o.recovery = static_cast<double>(t - steps);
    }
    if (t % kPathEvery == 0) {
      o.path.push_back(-gap);
    }
  }
  double sold = 0.0;
  for (const auto& a : sim.agents()) {
    if (a.kind == AgentKind::Liquidator) {
      sold += static_cast<double>(a.volume);
    }
  }
  o.filled = sold / static_cast<double>(lots);
  // Shortfall per lot actually sold: marketable remainders cancelled at the
  // price band never trade, so dividing by the request would flatter fast sales.
  o.cost = sold > 0.0 ? -(pnl(sim, AgentKind::Liquidator) - liq0) / sold : 0.0;
  o.informed = (pnl(sim, AgentKind::Informed) - inf0) / 100.0;
  o.mm = (pnl(sim, AgentKind::MarketMaker) - mm0) / 100.0;
  return o;
}

struct Cell {
  std::string exp; // which experiment
  double duration; // steps
  double y;        // size (lots) or capital speed
  std::vector<Outcome> runs;
};

double quantile(std::vector<double> v, double q) {
  std::sort(v.begin(), v.end());
  const double pos = q * static_cast<double>(v.size() - 1);
  const auto lo = static_cast<std::size_t>(std::floor(pos));
  const auto hi = static_cast<std::size_t>(std::ceil(pos));
  return v[lo] + (v[hi] - v[lo]) * (pos - static_cast<double>(lo));
}

template <typename F> void stats(const char* name, const Cell& c, F f) {
  std::vector<double> v;
  for (const auto& o : c.runs)
    v.push_back(f(o));
  double mean = 0.0;
  for (double x : v)
    mean += x / static_cast<double>(v.size());
  std::printf("\"%s\":{\"mean\":%.3f,\"p10\":%.3f,\"p50\":%.3f,\"p90\":%.3f},", name, mean,
              quantile(v, 0.1), quantile(v, 0.5), quantile(v, 0.9));
}

void print_cell(const Cell& c, bool first) {
  std::printf("%s{\"exp\":\"%s\",\"duration\":%.0f,\"%s\":%g,", first ? "" : ",\n", c.exp.c_str(),
              c.duration, c.exp == "size_speed" ? "size" : "capital_speed", c.y);
  stats("drawdown", c, [](const Outcome& o) { return o.drawdown; });
  stats("recovery", c, [](const Outcome& o) { return o.recovery; });
  stats("cost_per_lot", c, [](const Outcome& o) { return o.cost; });
  stats("informed_pnl", c, [](const Outcome& o) { return o.informed; });
  stats("mm_pnl", c, [](const Outcome& o) { return o.mm; });
  stats("filled", c, [](const Outcome& o) { return o.filled; });
  int never = 0;
  for (const auto& o : c.runs)
    never += o.recovery == static_cast<double>(kHorizon) ? 1 : 0;
  std::printf("\"never_recovered\":%d,\"mean_path\":[", never);
  const std::size_t n = c.runs.front().path.size();
  for (std::size_t i = 0; i < n; ++i) {
    double m = 0.0;
    for (const auto& o : c.runs)
      m += o.path[i] / static_cast<double>(c.runs.size());
    std::printf("%s%.1f", i ? "," : "", m);
  }
  std::printf("]}");
}

} // namespace

int main() {
  std::vector<Cell> cells;
  for (long long q : kSizes) {
    for (long long t : kDurations) {
      cells.push_back({"size_speed", static_cast<double>(t), static_cast<double>(q), {}});
    }
  }
  for (double r : kCapitalSpeed) {
    for (long long t : kDurations) {
      cells.push_back({"capital_speed", static_cast<double>(t), r, {}});
    }
  }

  std::vector<std::future<std::vector<Outcome>>> jobs;
  jobs.reserve(cells.size());
  for (const Cell& c : cells) {
    jobs.push_back(std::async(std::launch::async, [c] {
      std::vector<Outcome> runs;
      for (int s = 1; s <= kSeeds; ++s) {
        Params p;
        p.seed = static_cast<std::uint64_t>(s);
        auto lots = static_cast<long long>(c.y);
        if (c.exp == "capital_speed") {
          p.informed_rate = c.y;
          lots = kFixedSize;
        }
        runs.push_back(run(p, lots, static_cast<std::uint64_t>(c.duration)));
      }
      return runs;
    }));
  }
  for (std::size_t i = 0; i < cells.size(); ++i) {
    cells[i].runs = jobs[i].get();
    std::vector<double> dd;
    std::vector<double> rec;
    std::vector<double> fill;
    std::vector<double> cost;
    for (const auto& o : cells[i].runs) {
      dd.push_back(o.drawdown);
      rec.push_back(o.recovery);
      fill.push_back(o.filled);
      cost.push_back(o.cost);
    }
    std::fprintf(stderr,
                 "%-13s T=%-5.0f %s=%-7g drawdown p50 %6.1f  recovery %5.0f  filled %3.0f%%  "
                 "cost/lot %6.1f\n",
                 cells[i].exp.c_str(), cells[i].duration, cells[i].exp == "size_speed" ? "Q" : "r",
                 cells[i].y, quantile(dd, 0.5), quantile(rec, 0.5), 100 * quantile(fill, 0.5),
                 quantile(cost, 0.5));
  }

  std::printf("{\"config\":{\"warmup\":%llu,\"horizon\":%llu,\"path_every\":%llu,\"seeds\":%d,"
              "\"recovered_ticks\":%.1f,\"fixed_size\":%lld},\n\"cells\":[\n",
              static_cast<unsigned long long>(kWarmup), static_cast<unsigned long long>(kHorizon),
              static_cast<unsigned long long>(kPathEvery), kSeeds, kRecoveredTicks, kFixedSize);
  for (std::size_t i = 0; i < cells.size(); ++i) {
    print_cell(cells[i], i == 0);
  }
  std::printf("\n]}\n");
  return 0;
}
