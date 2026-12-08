// Embind bindings: exposes mercury::sim::Simulator to JavaScript as `Market`.
//
// Bulk data (order book depth, trade tape) crosses the boundary as
// zero-copy Float64Array views over buffers owned by the Market object, so a
// 60 fps UI never allocates JS objects per order or per level. The views are
// valid until the next call that refills the same buffer.
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "mercury/sim/param_names.hpp"
#include "mercury/sim/simulator.hpp"

namespace {

using mercury::Side;
using mercury::sim::Params;
using mercury::sim::Simulator;

class Market {
public:
  explicit Market(double seed) : sim_{make_params(seed)} {}

  /// Advance `steps` steps, folding every new fill into 1-minute OHLCV bars.
  /// Bars are built here rather than in JS so that no print is lost at high
  /// speed (the simulator's public tape keeps only the last 256 fills).
  void run(int steps) {
    for (int i = 0; i < steps; ++i) {
      sim_.step();
      absorb();
    }
  }

  /// Bars with index >= from, as rows of kBarFields doubles:
  /// (start_step, open, high, low, close, volume, buy_volume, vwap_session,
  ///  value_at_close, mid_at_close). The last row is the bar still forming.
  emscripten::val bars_since(double from) {
    bar_out_.clear();
    const auto start = static_cast<std::size_t>(from < 0 ? 0 : from);
    for (std::size_t i = start; i < bars_.size(); ++i) {
      const Bar& b = bars_[i];
      bar_out_.insert(bar_out_.end(), {static_cast<double>(b.start), b.open, b.high, b.low, b.close,
                                       b.volume, b.buy_volume, b.vwap, b.value, b.mid});
    }
    return emscripten::val(emscripten::typed_memory_view(bar_out_.size(), bar_out_.data()));
  }
  double bar_count() const { return static_cast<double>(bars_.size()); }

  /// Header (14 doubles) then `depth` bid levels and `depth` ask levels, each
  /// (price, quantity, orders). Missing levels are zero-filled.
  emscripten::val snapshot(int depth) {
    const auto& book = sim_.engine().book();
    const auto n = static_cast<std::size_t>(depth < 0 ? 0 : depth);
    snap_.assign(kHeader + 6 * n, 0.0);
    const auto bid = book.best_bid();
    const auto ask = book.best_ask();
    snap_[0] = static_cast<double>(sim_.step_count());
    snap_[1] = sim_.value();
    snap_[2] = sim_.reference_price();
    snap_[3] = bid ? static_cast<double>(bid->ticks()) : 0.0;
    snap_[4] = ask ? static_cast<double>(ask->ticks()) : 0.0;
    snap_[5] = sim_.last_trade() ? static_cast<double>(*sim_.last_trade()) : 0.0;
    snap_[6] = static_cast<double>(sim_.volume());
    snap_[7] = static_cast<double>(sim_.executions());
    snap_[8] = static_cast<double>(sim_.orders_submitted());
    snap_[9] = sim_.hawkes_excitation();
    snap_[10] = sim_.order_flow();
    snap_[11] = sim_.realised_vol();
    snap_[12] = sim_.vol_factor();
    snap_[13] = sim_.session_phase();
    std::size_t i = 0;
    book.for_each_bid_level([&](const mercury::PriceLevel& level) {
      if (i < n) {
        fill_level(kHeader + 3 * i, level);
      }
      ++i;
    });
    i = 0;
    book.for_each_ask_level([&](const mercury::PriceLevel& level) {
      if (i < n) {
        fill_level(kHeader + 3 * (n + i), level);
      }
      ++i;
    });
    return emscripten::val(emscripten::typed_memory_view(snap_.size(), snap_.data()));
  }

  /// Trades with seq > after, as rows of (seq, step, price, qty, aggressor +1/-1, buyer, seller).
  emscripten::val trades_since(double after) {
    trades_.clear();
    for (const auto& t : sim_.recent_trades()) {
      if (static_cast<double>(t.seq) > after) {
        trades_.insert(trades_.end(),
                       {static_cast<double>(t.seq), static_cast<double>(t.step),
                        static_cast<double>(t.price), static_cast<double>(t.quantity),
                        t.aggressor == Side::Buy ? 1.0 : -1.0, static_cast<double>(t.buyer),
                        static_cast<double>(t.seller)});
      }
    }
    return emscripten::val(emscripten::typed_memory_view(trades_.size(), trades_.data()));
  }

  emscripten::val agents() const {
    auto out = emscripten::val::array();
    const double mark = sim_.reference_price();
    for (const auto& a : sim_.agents()) {
      auto row = emscripten::val::object();
      row.set("name", a.name);
      row.set("kind", std::string{mercury::sim::to_string(a.kind)});
      row.set("cash", static_cast<double>(a.cash));
      row.set("inventory", static_cast<double>(a.inventory));
      row.set("volume", static_cast<double>(a.volume));
      row.set("trades", static_cast<double>(a.trades));
      row.set("open", static_cast<double>(a.open_orders));
      row.set("pnl", static_cast<double>(a.cash) + static_cast<double>(a.inventory) * mark);
      out.call<void>("push", row);
    }
    return out;
  }

  double submit_limit(int side, double price, double qty) {
    return static_cast<double>(sim_.submit_limit(to_side(side), static_cast<std::int64_t>(price),
                                                 static_cast<std::int64_t>(qty)));
  }
  double submit_market(int side, double qty) {
    return static_cast<double>(sim_.submit_market(to_side(side), static_cast<std::int64_t>(qty)));
  }
  void cancel_all() { sim_.cancel_all_user(); }
  void shock_value(double ticks) { sim_.shock_value(ticks); }
  void liquidate(double qty, double steps) {
    sim_.start_liquidation(static_cast<std::int64_t>(qty), static_cast<std::uint64_t>(steps));
  }
  void pull_liquidity(double steps) { sim_.pull_liquidity(static_cast<std::uint64_t>(steps)); }

  /// Live-tune one named parameter. Returns false for an unknown name.
  bool set_param(const std::string& name, double v) {
    Params p = sim_.params();
    if (!mercury::sim::set_param(p, name, v)) {
      return false;
    }
    sim_.retune(p);
    return true;
  }

  std::string tape_hash() const {
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(sim_.tape_hash()));
    return buf;
  }
  double step_count() const { return static_cast<double>(sim_.step_count()); }
  double orders() const { return static_cast<double>(sim_.orders_submitted()); }
  double cancels() const { return static_cast<double>(sim_.cancels()); }
  double executions() const { return static_cast<double>(sim_.executions()); }
  double resting() const { return static_cast<double>(sim_.engine().book().order_count()); }

private:
  static constexpr std::size_t kHeader = 14;
  static constexpr std::uint64_t kBarSteps = 600; // one minute at 100 ms per step

  struct Bar {
    std::uint64_t start;
    double open, high, low, close;
    double volume, buy_volume;
    double vwap, value, mid;
  };

  void absorb() {
    const std::uint64_t step = sim_.step_count();
    const double mid = sim_.reference_price();
    const std::uint64_t session = step / sim_.params().session_steps;
    if (session != session_) { // new trading day: reset the session VWAP
      session_ = session;
      pv_ = 0.0;
      vv_ = 0.0;
    }
    const std::uint64_t start = step / kBarSteps * kBarSteps;
    if (bars_.empty() || bars_.back().start != start) {
      const double open = bars_.empty() ? mid : bars_.back().close;
      bars_.push_back(
          Bar{start, open, open, open, open, 0, 0, vv_ > 0 ? pv_ / vv_ : mid, sim_.value(), mid});
      if (bars_.size() > kMaxBars) { // keep memory bounded; JS only reads the tail
        bars_.erase(bars_.begin(),
                    bars_.begin() + static_cast<std::ptrdiff_t>(bars_.size() - kMaxBars));
      }
    }
    Bar& bar = bars_.back();
    for (const auto& t : sim_.recent_trades()) {
      if (t.seq <= last_seq_) {
        continue;
      }
      last_seq_ = t.seq;
      const auto px = static_cast<double>(t.price);
      const auto q = static_cast<double>(t.quantity);
      bar.high = std::max(bar.high, px);
      bar.low = std::min(bar.low, px);
      bar.close = px;
      bar.volume += q;
      if (t.aggressor == Side::Buy) {
        bar.buy_volume += q;
      }
      pv_ += px * q;
      vv_ += q;
    }
    bar.vwap = vv_ > 0 ? pv_ / vv_ : mid;
    bar.value = sim_.value();
    bar.mid = mid;
  }

  static constexpr std::size_t kMaxBars = 4'000;

  static Params make_params(double seed) {
    Params p;
    p.seed = static_cast<std::uint64_t>(seed);
    return p;
  }
  static Side to_side(int side) { return side >= 0 ? Side::Buy : Side::Sell; }

  void fill_level(std::size_t at, const mercury::PriceLevel& level) {
    snap_[at] = static_cast<double>(level.price().ticks());
    snap_[at + 1] = static_cast<double>(level.total_quantity());
    snap_[at + 2] = static_cast<double>(level.order_count());
  }

  Simulator sim_;
  std::vector<double> snap_;
  std::vector<double> trades_;
  std::vector<Bar> bars_;
  std::vector<double> bar_out_;
  std::uint64_t last_seq_ = 0;
  std::uint64_t session_ = 0;
  double pv_ = 0.0;
  double vv_ = 0.0;
};

} // namespace

EMSCRIPTEN_BINDINGS(mercury) {
  emscripten::class_<Market>("Market")
      .constructor<double>()
      .function("run", &Market::run)
      .function("snapshot", &Market::snapshot)
      .function("tradesSince", &Market::trades_since)
      .function("barsSince", &Market::bars_since)
      .function("barCount", &Market::bar_count)
      .function("agents", &Market::agents)
      .function("submitLimit", &Market::submit_limit)
      .function("submitMarket", &Market::submit_market)
      .function("cancelAll", &Market::cancel_all)
      .function("shockValue", &Market::shock_value)
      .function("liquidate", &Market::liquidate)
      .function("pullLiquidity", &Market::pull_liquidity)
      .function("setParam", &Market::set_param)
      .function("tapeHash", &Market::tape_hash)
      .function("stepCount", &Market::step_count)
      .function("orders", &Market::orders)
      .function("cancels", &Market::cancels)
      .function("executions", &Market::executions)
      .function("resting", &Market::resting);
}
