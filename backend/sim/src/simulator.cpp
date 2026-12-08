#include "mercury/sim/simulator.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/order.hpp"
#include "mercury/types.hpp"

namespace mercury::sim {

namespace {

constexpr InstrumentId kInstrument{1};
constexpr Price::value_type kMaxPrice = 1'000'000'000;
constexpr std::size_t kTapeKeep = 256;
constexpr std::size_t kMetaKeep = 4'096;
constexpr double kMaxFlowShift = 12.0; ///< cap on how far order flow can move a quote, ticks

[[nodiscard]] Price::value_type clamp_price(Price::value_type ticks) noexcept {
  return std::clamp<Price::value_type>(ticks, 1, kMaxPrice);
}

// floor/ceil are exact IEEE operations, so these conversions are bit-identical
// on every platform (unlike, say, a hand-rolled rounding through log10).
[[nodiscard]] Price::value_type floor_ticks(double x) noexcept {
  return clamp_price(static_cast<Price::value_type>(std::floor(x)));
}
[[nodiscard]] Price::value_type ceil_ticks(double x) noexcept {
  return clamp_price(static_cast<Price::value_type>(std::ceil(x)));
}

/// FNV-1a over the little-endian bytes of `v`.
void mix(std::uint64_t& hash, std::uint64_t v) noexcept {
  for (int i = 0; i < 8; ++i) {
    hash ^= (v >> (i * 8)) & 0xFFU;
    hash *= 0x100000001B3ULL;
  }
}

} // namespace

const char* to_string(AgentKind kind) noexcept {
  switch (kind) {
  case AgentKind::User:
    return "user";
  case AgentKind::MarketMaker:
    return "market-maker";
  case AgentKind::Noise:
    return "noise";
  case AgentKind::Momentum:
    return "momentum";
  case AgentKind::Informed:
    return "informed";
  case AgentKind::Institution:
    return "institution";
  case AgentKind::Liquidator:
    return "liquidator";
  }
  return "unknown";
}

Simulator::Simulator(const Params& params)
    : params_{params}, rng_{params.seed}, engine_{kInstrument},
      value_{static_cast<double>(params.initial_price)}, prev_reference_{value_} {
  add_agent(AgentKind::User, "you");
  for (int i = 0; i < params_.market_makers; ++i) {
    const std::uint32_t id = add_agent(AgentKind::MarketMaker, "mm-" + std::to_string(i + 1));
    agents_[id].phase = static_cast<std::uint64_t>(i);
  }
  add_agent(AgentKind::Noise, "noise-flow");
  for (int i = 0; i < params_.momentum_traders; ++i) {
    const std::uint32_t id = add_agent(AgentKind::Momentum, "trend-" + std::to_string(i + 1));
    // Each trend follower watches a different horizon: (10, 60), (25, 150), ...
    const double fast = 10.0 + 15.0 * i;
    const double slow = 60.0 + 90.0 * i;
    agents_[id].fast_alpha = 2.0 / (fast + 1.0);
    agents_[id].slow_alpha = 2.0 / (slow + 1.0);
    agents_[id].ema_fast = value_;
    agents_[id].ema_slow = value_;
  }
  for (int i = 0; i < params_.informed_traders; ++i) {
    add_agent(AgentKind::Informed, "informed-" + std::to_string(i + 1));
  }
  for (int i = 0; i < params_.institutions; ++i) {
    add_agent(AgentKind::Institution, "inst-" + std::to_string(i + 1));
  }
  liquidator_ = add_agent(AgentKind::Liquidator, "liquidator");

  retune(params_);

  for (std::uint32_t id = 1; id < agents_.size(); ++id) {
    turn_order_.push_back(id);
  }
}

std::uint32_t Simulator::add_agent(AgentKind kind, std::string name) {
  Agent agent{};
  agent.kind = kind;
  agent.name = std::move(name);
  agents_.push_back(std::move(agent));
  return static_cast<std::uint32_t>(agents_.size() - 1);
}

void Simulator::retune(const Params& params) {
  // Structural fields (seed, agent counts, initial price) are fixed for the
  // lifetime of a run; everything else may be changed between steps.
  Params next = params;
  next.seed = params_.seed;
  next.initial_price = params_.initial_price;
  next.market_makers = params_.market_makers;
  next.momentum_traders = params_.momentum_traders;
  next.informed_traders = params_.informed_traders;
  next.institutions = params_.institutions;
  next.session_steps = std::max<std::uint64_t>(1, params_.session_steps);
  next.mm_requote_every = std::max(1, next.mm_requote_every);
  next.mm_levels = std::clamp(next.mm_levels, 1, 10);
  params_ = next;

  // Market makers are heterogeneous: each successive one quotes wider and
  // leans harder against its inventory.
  int index = 0;
  for (auto& agent : agents_) {
    if (agent.kind == AgentKind::MarketMaker) {
      agent.half_spread = params_.mm_half_spread * (1.0 + 0.35 * index);
      agent.skew = params_.mm_skew * (1.0 + 0.5 * index);
      ++index;
    }
  }
}

double Simulator::reference_price() const noexcept {
  const auto bid = engine_.book().best_bid();
  const auto ask = engine_.book().best_ask();
  if (bid && ask) {
    return static_cast<double>(bid->ticks() + ask->ticks()) / 2.0;
  }
  if (last_trade_) {
    return static_cast<double>(*last_trade_);
  }
  return static_cast<double>(params_.initial_price);
}

double Simulator::session_phase() const noexcept {
  return static_cast<double>(step_ % params_.session_steps) /
         static_cast<double>(params_.session_steps);
}

double Simulator::activity() const noexcept {
  // 1 at midday; polynomial bumps at the open and the close (see Params).
  const double t = session_phase();
  const double w = params_.intraday_width;
  const auto bump = [w](double d) {
    if (d >= w) {
      return 0.0;
    }
    const double y = 1.0 - d / w;
    const double y2 = y * y;
    return y2 * y2;
  };
  return 1.0 + params_.intraday_open * bump(t) + params_.intraday_close * bump(1.0 - t);
}

void Simulator::run(std::uint64_t steps) {
  for (std::uint64_t i = 0; i < steps; ++i) {
    step();
  }
}

void Simulator::step() {
  ++step_;

  // 1. The latent value: a random walk whose volatility follows a
  //    mean-reverting stochastic factor, plus rare news jumps.
  vol_factor_ +=
      params_.vol_kappa * (1.0 - vol_factor_) + params_.vol_xi * vol_factor_ * rng_.normal();
  vol_factor_ = std::clamp(vol_factor_, params_.vol_floor, params_.vol_cap);
  // Intraday volatility is U-shaped too (news and price discovery cluster at
  // the open and the close), so the value's variance scales with activity().
  // Fourth root, not square root: activity is ~40x midday at the bell (that is
  // what volume does), but realised volatility at the open is only ~2.5x.
  value_ +=
      params_.fundamental_vol * vol_factor_ * std::sqrt(std::sqrt(activity())) * rng_.normal();
  if (rng_.chance(params_.jump_prob)) {
    const double size = std::min(params_.jump_cap, rng_.pareto2(params_.jump_size));
    value_ += rng_.chance(0.5) ? size : -size;
  }
  value_ = std::max(value_, 10.0);

  // 2. Hawkes excitation decays geometrically between trades.
  excitation_ *= params_.hawkes_decay;
  flow_ *= params_.flow_decay;

  // 3. Expire stale passive noise orders. Lifetimes are constant, so the queue
  //    is already ordered by expiry step.
  while (!expiries_.empty() && expiries_.front().at_step <= step_) {
    const std::uint64_t id = expiries_.front().id;
    expiries_.pop_front();
    if (engine_.book().contains(OrderId{id})) {
      [[maybe_unused]] const bool cancelled = engine_.cancel(OrderId{id});
      assert(cancelled);
      ++cancels_;
      release(id);
    }
  }

  // 4. Every agent acts once, in a freshly shuffled order (Fisher-Yates), so no
  //    participant systematically trades first.
  for (std::size_t i = turn_order_.size(); i > 1; --i) {
    const auto j = static_cast<std::size_t>(rng_.below(i));
    std::swap(turn_order_[i - 1], turn_order_[j]);
  }
  for (const std::uint32_t agent : turn_order_) {
    act(agent);
  }

  // 5. Realised volatility: EWMA of absolute reference-price changes.
  const double ref = reference_price();
  realised_vol_ = 0.98 * realised_vol_ + 0.02 * std::fabs(ref - prev_reference_);
  prev_reference_ = ref;
}

void Simulator::act(std::uint32_t agent) {
  switch (agents_[agent].kind) {
  case AgentKind::MarketMaker:
    act_market_maker(agent);
    break;
  case AgentKind::Noise:
    act_noise(agent);
    break;
  case AgentKind::Momentum:
    act_momentum(agent);
    break;
  case AgentKind::Informed:
    act_informed(agent);
    break;
  case AgentKind::Institution:
    act_institution(agent);
    break;
  case AgentKind::Liquidator:
    act_liquidator(agent);
    break;
  case AgentKind::User:
    break;
  }
}

// ---------------------------------------------------------------------------
// Order plumbing
// ---------------------------------------------------------------------------

Price::value_type Simulator::band_limit(Side side, Price::value_type band) const noexcept {
  const double ref = reference_price();
  return side == Side::Buy ? floor_ticks(ref) + band : clamp_price(ceil_ticks(ref) - band);
}

Quantity::value_type Simulator::place(std::uint32_t agent, Side side, Price::value_type price,
                                      Quantity::value_type qty, bool immediate_or_cancel) {
  if (qty <= 0) {
    return 0;
  }
  const OrderId id{next_order_id_++};
  ++orders_;
  const auto fills =
      engine_.process(Order{id, kInstrument, side, Price{clamp_price(price)}, Quantity{qty}});
  const Quantity::value_type filled = settle(agent, fills);
  if (filled > 0) {
    // Self-excitation is driven by aggressive orders, not by fills: one sweep
    // through five levels is one event, not five.
    excitation_ = std::min(params_.hawkes_cap, excitation_ + params_.hawkes_alpha);
    flow_ += side == Side::Buy ? static_cast<double>(filled) : -static_cast<double>(filled);
  }

  if (engine_.book().contains(id)) {
    if (immediate_or_cancel) {
      [[maybe_unused]] const bool cancelled = engine_.cancel(id);
      assert(cancelled);
      ++cancels_;
    } else {
      owners_.emplace(id.value(), agent);
      ++agents_[agent].resting;
      if (agents_[agent].kind != AgentKind::Noise) {
        agents_[agent].open.push_back(id.value());
      }
    }
  }
  return filled;
}

Quantity::value_type Simulator::settle(std::uint32_t taker, const std::vector<Execution>& fills) {
  Quantity::value_type filled = 0;
  for (const Execution& fill : fills) {
    const std::uint64_t maker_id = fill.maker().value();
    const auto owner = owners_.find(maker_id);
    assert(owner != owners_.end());
    const std::uint32_t maker = owner->second;

    const Price::value_type price = fill.price().ticks();
    const Quantity::value_type qty = fill.quantity().value();
    const std::int64_t notional = price * qty;
    const bool taker_buys = fill.aggressor() == Side::Buy;
    const std::uint32_t buyer = taker_buys ? taker : maker;
    const std::uint32_t seller = taker_buys ? maker : taker;

    agents_[buyer].cash -= notional;
    agents_[buyer].inventory += qty;
    agents_[seller].cash += notional;
    agents_[seller].inventory -= qty;
    for (const std::uint32_t side_agent : {buyer, seller}) {
      agents_[side_agent].volume += qty;
      agents_[side_agent].trades += 1;
    }

    filled += qty;
    volume_ += qty;
    ++executions_;
    last_trade_ = price;

    mix(hash_, step_);
    mix(hash_, static_cast<std::uint64_t>(price));
    mix(hash_, static_cast<std::uint64_t>(qty));
    mix(hash_, maker_id);
    mix(hash_, fill.taker().value());
    mix(hash_, taker_buys ? 1U : 2U);

    tape_.push_back(Trade{executions_, step_, price, qty, fill.aggressor(), buyer, seller,
                          fill.taker().value()});
    if (tape_.size() > kTapeKeep) {
      tape_.pop_front();
    }

    if (!engine_.book().contains(fill.maker())) {
      release(maker_id);
    }
  }
  return filled;
}

void Simulator::release(std::uint64_t id) noexcept {
  const auto it = owners_.find(id);
  if (it != owners_.end()) {
    --agents_[it->second].resting;
    owners_.erase(it);
  }
}

void Simulator::cancel_all(std::uint32_t agent) {
  for (const std::uint64_t id : agents_[agent].open) {
    if (engine_.book().contains(OrderId{id})) {
      [[maybe_unused]] const bool cancelled = engine_.cancel(OrderId{id});
      assert(cancelled);
      ++cancels_;
      release(id);
    }
  }
  agents_[agent].open.clear();
}

// ---------------------------------------------------------------------------
// Agent behaviour
// ---------------------------------------------------------------------------

void Simulator::act_market_maker(std::uint32_t id) {
  Agent& mm = agents_[id];
  const auto every = static_cast<std::uint64_t>(params_.mm_requote_every);
  if ((step_ + mm.phase) % every != 0) {
    return;
  }
  cancel_all(id);
  if (step_ < mm_pulled_until_) {
    return; // liquidity withdrawn
  }

  // Market makers never see the latent value - only the public book and tape.
  // They learn from order flow instead (Kyle / Glosten-Milgrom intuition: net
  // buying is evidence that someone knows the asset is cheap), lean against
  // their own inventory, and widen the spread when realised volatility rises.
  const double flow_shift = std::clamp(params_.mm_flow_coef * flow_, -kMaxFlowShift, kMaxFlowShift);
  const double reservation =
      reference_price() + flow_shift - mm.skew * static_cast<double>(mm.inventory);
  // Quotes are post-only: a market maker that crossed the spread would become
  // a taker, its own fills would feed back into the flow signal, and the
  // feedback loop would run the price away. Clamp one tick behind the touch.
  const auto best_bid = engine_.book().best_bid();
  const auto best_ask = engine_.book().best_ask();
  const double since_open = 1.0 - session_phase();
  const double open_widening =
      1.0 + params_.open_spread_mult * since_open * since_open * since_open * since_open;
  const double half = mm.half_spread * open_widening + params_.mm_vol_mult * realised_vol_;
  const Quantity::value_type limit = params_.mm_inventory_limit;

  for (int level = 0; level < params_.mm_levels; ++level) {
    const double offset = half + level * (1.0 + 0.5 * half);
    Price::value_type bid = floor_ticks(reservation - offset);
    Price::value_type ask = ceil_ticks(reservation + offset);
    if (best_ask) {
      bid = std::min(bid, best_ask->ticks() - 1);
    }
    if (best_bid) {
      ask = std::max(ask, best_bid->ticks() + 1);
    }
    ask = std::max(ask, bid + 1);
    const Quantity::value_type size = params_.mm_size * (level + 1);
    if (mm.inventory < limit) {
      place(id, Side::Buy, bid, size, false);
    }
    if (mm.inventory > -limit) {
      place(id, Side::Sell, ask, size, false);
    }
  }
}

void Simulator::act_noise(std::uint32_t id) {
  // Work the sliced retail orders first. Each live parent fires a burst of
  // child IOC orders back to back (geometric, mean noise_burst), as a broker
  // algorithm sweeping several levels does, then waits for the next step.
  std::size_t keep = 0;
  const double again = 1.0 - 1.0 / std::max(1.0, params_.noise_burst);
  for (std::size_t i = 0; i < retail_algo_.size(); ++i) {
    RetailParent parent = retail_algo_[i];
    do {
      const Quantity::value_type q = std::min(parent.child, parent.left);
      place(id, parent.side, band_limit(parent.side, params_.price_band), q, true);
      parent.left -= q;
    } while (parent.left > 0 && rng_.chance(again));
    if (parent.left > 0) {
      retail_algo_[keep++] = parent;
    }
  }
  retail_algo_.resize(keep);

  // Number of events this step: Bernoulli trials whose total mean equals the
  // Hawkes intensity mu + excitation.
  // Baseline intensity scales with the intraday U and with sqrt(volatility):
  // busy markets are volatile markets.
  double intensity = params_.noise_rate * activity() * std::sqrt(vol_factor_) + excitation_;
  while (intensity > 0.0) {
    const double p = std::min(intensity, 1.0);
    intensity -= 1.0;
    if (!rng_.chance(p)) {
      continue;
    }
    const Side side = rng_.chance(0.5) ? Side::Buy : Side::Sell;
    // Heavy-tailed order sizes: most orders are small, a few are very large.
    const auto qty = std::clamp<Quantity::value_type>(
        static_cast<Quantity::value_type>(rng_.pareto2(params_.noise_min_size)), 1,
        params_.noise_max_size);
    if (rng_.chance(params_.noise_market_share)) {
      // Broker slicing: a retail market order is worked as a geometric number
      // of child orders (mean noise_slices) on the following steps. Same total
      // quantity, so net flow is unchanged and the market stays as stable as
      // before; but consecutive aggressive orders now often share a sign,
      // which is the strong short-lag sign memory seen on Nasdaq (ADR 0017).
      // (Copying the last print on the tape produced the memory too, but it
      // amplified institutional selling until the arbitrageurs hit their
      // position cap and the price detached from value.)
      Quantity::value_type slices = 1;
      const double more = 1.0 - 1.0 / std::max(1.0, params_.noise_slices);
      while (slices < 64 && rng_.chance(more)) {
        ++slices;
      }
      const Quantity::value_type child =
          std::max<Quantity::value_type>(1, (qty + slices - 1) / slices);
      place(id, side, band_limit(side, params_.price_band), std::min(child, qty), true);
      if (qty > child) {
        retail_algo_.push_back(RetailParent{side, qty - child, child});
      }
      continue;
    }
    // Passive order a geometric number of ticks away from the reference.
    double distance = 1.0;
    while (distance < 30.0 && rng_.chance(0.7)) {
      distance += 1.0;
    }
    const double ref = reference_price();
    const Price::value_type price =
        side == Side::Buy ? floor_ticks(ref - distance) : ceil_ticks(ref + distance);
    const std::uint64_t order_id = next_order_id_;
    place(id, side, price, qty, false);
    if (engine_.book().contains(OrderId{order_id})) {
      expiries_.push_back(Expiry{order_id, step_ + params_.noise_order_lifetime});
    }
  }
}

void Simulator::act_momentum(std::uint32_t id) {
  Agent& trend = agents_[id];
  const double ref = reference_price();
  trend.ema_fast += trend.fast_alpha * (ref - trend.ema_fast);
  trend.ema_slow += trend.slow_alpha * (ref - trend.ema_slow);
  if (!rng_.chance(0.3)) {
    return;
  }
  const double signal = trend.ema_fast - trend.ema_slow;
  const double threshold = params_.momentum_threshold;
  const Quantity::value_type cap = params_.momentum_max_position;
  if (signal > threshold && trend.inventory < cap) {
    place(id, Side::Buy, band_limit(Side::Buy, params_.price_band),
          std::min(params_.momentum_size, cap - trend.inventory), true);
  } else if (signal < -threshold && trend.inventory > -cap) {
    place(id, Side::Sell, band_limit(Side::Sell, params_.price_band),
          std::min(params_.momentum_size, cap + trend.inventory), true);
  } else if (std::fabs(signal) < 0.25 * threshold && trend.inventory != 0) {
    // Trend has faded: scale out.
    const Side side = trend.inventory > 0 ? Side::Sell : Side::Buy;
    const Quantity::value_type qty =
        std::min(params_.momentum_size, trend.inventory > 0 ? trend.inventory : -trend.inventory);
    place(id, side, band_limit(side, params_.price_band), qty, true);
  }
}

void Simulator::act_informed(std::uint32_t id) {
  if (!rng_.chance(params_.informed_rate)) {
    return;
  }
  Agent& informed = agents_[id];
  const double gap = value_ - reference_price(); // > 0: market is cheap
  const double band = params_.informed_threshold;
  const auto cap = static_cast<double>(params_.informed_max_position);
  double target = 0.0;
  if (gap > band) {
    const double excess = gap - band;
    target = std::min(cap, params_.informed_aggression * excess * excess);
  } else if (gap < -band) {
    const double excess = -gap - band;
    target = std::max(-cap, -params_.informed_aggression * excess * excess);
  }
  const double delta = target - static_cast<double>(informed.inventory);
  if (std::fabs(delta) < 1.0) {
    return;
  }
  const auto qty =
      std::min(params_.informed_size, static_cast<Quantity::value_type>(std::fabs(delta)));
  // Never pay through half the band beyond value: every fill is at a price the
  // informed trader considers fair or better.
  if (delta > 0.0) {
    place(id, Side::Buy, floor_ticks(value_ - 0.5 * band), qty, true);
  } else {
    place(id, Side::Sell, ceil_ticks(value_ + 0.5 * band), qty, true);
  }
}

void Simulator::act_institution(std::uint32_t id) {
  Agent& inst = agents_[id];
  if (inst.meta_left <= 0) {
    if (!rng_.chance(params_.meta_arrival * activity())) {
      return;
    }
    // Start a new metaorder. Institutions are uninformed - any price move they
    // cause is pure impact - and they rebalance: the larger the position, the
    // likelier the next metaorder reduces it (0.5 when flat, 0.9 at the scale).
    const double lean =
        std::clamp(static_cast<double>(inst.inventory) / params_.meta_inventory_scale, -1.0, 1.0);
    inst.meta_side = rng_.chance(0.5 - 0.4 * lean) ? Side::Buy : Side::Sell;
    inst.meta_left = std::clamp<Quantity::value_type>(
        static_cast<Quantity::value_type>(rng_.pareto15(params_.meta_min_size)), 1,
        params_.meta_max_size);
    inst.meta_done = 0;
    inst.meta_start = step_;
    inst.meta_start_mid = reference_price();
    inst.meta_start_value = value_;
    return;
  }
  if (!rng_.chance(params_.meta_participation * activity())) {
    return;
  }
  const auto span = static_cast<std::uint64_t>(params_.meta_child_max - params_.meta_child_min + 1);
  const Quantity::value_type child = std::min(
      inst.meta_left, params_.meta_child_min + static_cast<Quantity::value_type>(rng_.below(span)));
  const Quantity::value_type filled =
      place(id, inst.meta_side, band_limit(inst.meta_side, params_.price_band), child, true);
  // Count the attempt, not just fills, so a metaorder always terminates even
  // if the band leaves part of a child unfilled.
  inst.meta_left -= child;
  inst.meta_done += filled;
  if (inst.meta_left <= 0 && inst.meta_done > 0) {
    metaorders_.push_back(Metaorder{id, inst.meta_side, inst.meta_done, inst.meta_start, step_,
                                    inst.meta_start_mid, reference_price(), inst.meta_start_value,
                                    value_});
    if (metaorders_.size() > kMetaKeep) {
      metaorders_.pop_front();
    }
  }
}

void Simulator::act_liquidator(std::uint32_t id) {
  if (liquidation_left_ <= 0) {
    return;
  }
  const Quantity::value_type qty = std::min(liquidation_chunk_, liquidation_left_);
  liquidation_left_ -= qty;
  // A forced seller: four times the normal band, price-insensitive.
  place(id, Side::Sell, band_limit(Side::Sell, 4 * params_.price_band), qty, true);
}

// ---------------------------------------------------------------------------
// Manual participant and scenarios
// ---------------------------------------------------------------------------

Quantity::value_type Simulator::submit_limit(Side side, Price::value_type price,
                                             Quantity::value_type qty) {
  return place(kUser, side, price, qty, false);
}

Quantity::value_type Simulator::submit_market(Side side, Quantity::value_type qty) {
  return place(kUser, side, band_limit(side, params_.price_band), qty, true);
}

void Simulator::cancel_all_user() { cancel_all(kUser); }

void Simulator::shock_value(double ticks) { value_ = std::max(value_ + ticks, 10.0); }

void Simulator::start_liquidation(Quantity::value_type qty, std::uint64_t steps) {
  if (qty <= 0 || steps == 0) {
    return;
  }
  liquidation_left_ += qty;
  liquidation_chunk_ = std::max<Quantity::value_type>(
      1, liquidation_left_ / static_cast<Quantity::value_type>(steps));
}

void Simulator::pull_liquidity(std::uint64_t steps) {
  mm_pulled_until_ = std::max(mm_pulled_until_, step_ + steps);
  for (std::uint32_t id = 0; id < agents_.size(); ++id) {
    if (agents_[id].kind == AgentKind::MarketMaker) {
      cancel_all(id);
    }
  }
}

std::vector<AgentView> Simulator::agents() const {
  std::vector<AgentView> views;
  views.reserve(agents_.size());
  for (const Agent& agent : agents_) {
    views.push_back(AgentView{agent.kind, agent.name, agent.cash, agent.inventory, agent.volume,
                              agent.trades, agent.resting});
  }
  return views;
}

} // namespace mercury::sim
