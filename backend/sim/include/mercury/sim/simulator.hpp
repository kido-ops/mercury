#ifndef MERCURY_SIM_SIMULATOR_HPP
#define MERCURY_SIM_SIMULATOR_HPP

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/sim/rng.hpp"
#include "mercury/types.hpp"

namespace mercury::sim {

/// Every tunable knob of the simulated market. Prices and sizes are in integer
/// ticks / lots; rates are per simulation step.
struct Params {
  std::uint64_t seed = 42;

  // --- latent "true" value -------------------------------------------------
  Price::value_type initial_price = 10'000; ///< $100.00 at a 1-cent tick
  double fundamental_vol = 1.0;             ///< stdev of the per-step value move, ticks
  double jump_prob = 0.00003;               ///< per-step probability of a news jump (~1 per hour)
  double jump_size = 15.0; ///< jump magnitude: Pareto(alpha = 2) with this x_min, ticks
  double jump_cap = 400.0;

  // --- stochastic volatility ("news intensity") --------------------------
  // The latent value's volatility is multiplied by a mean-reverting factor
  // v_t with multiplicative noise:  v += kappa (1 - v) + xi v N(0,1).
  // Calm and turbulent regimes therefore persist, which is what produces
  // volatility clustering and fat-tailed returns. Activity of the uninformed
  // flow scales with sqrt(v), giving the volume-volatility correlation.
  double vol_kappa = 2.0e-5; ///< mean reversion per step: regimes last ~1.4 h of exchange time
  double vol_xi = 0.0035;    ///< volatility of volatility, per step
  double vol_floor = 0.25;
  double vol_cap = 6.0;

  // --- trading session -----------------------------------------------------
  // One step is 100 ms of exchange time; a 6.5 h session is 234,000 steps.
  // Activity follows the empirical intraday "U": busiest at the open and the
  // close, quietest at lunch. Spreads are widest just after the open.
  // Shape (t = session phase in [0,1)):
  //   1 + open * (1 - t/w)^4  [t < w]  +  close * (1 - (1-t)/w)^4  [1-t < w]
  // A polynomial bump, not exp(), so wasm and native stay bit-identical.
  // Calibrated on Nasdaq ITCH (ADR 0016): the first 30 minutes carry ~25% of
  // the day's volume, the last ~15%, a midday half hour ~4%. Mercury reaches
  // about half of that contrast (ADR 0017): market makers and arbitrageurs,
  // whose volume does not follow the clock, cap it.
  std::uint64_t session_steps = 234'000;
  double intraday_open = 20.0;   ///< extra activity at the open, relative to midday
  double intraday_close = 10.0;  ///< extra activity at the close
  double intraday_width = 0.2;   ///< bump width, fraction of the session
  double open_spread_mult = 0.3; ///< extra MM half-spread right after the open, fading out
  // --- uninformed flow: a self-exciting (Hawkes) arrival process ----------
  double noise_rate = 0.30;   ///< baseline intensity (mu), events per step
  double hawkes_alpha = 0.02; ///< intensity added by every marketable order that trades
  double hawkes_decay = 0.97; ///< per-step decay factor of the excitation
  double hawkes_cap = 2.0;    ///< hard cap on excitation (stability guard)
  // Branching ratio = alpha / (1 - decay) = 0.67 < 1, so the process is
  // stationary: each aggressive order triggers 0.67 follow-on events on average.
  double noise_market_share = 0.35; ///< share of noise events that take liquidity
  /// Mean number of child orders a retail market order is sliced into by the
  /// broker. Real aggressive flow is strongly autocorrelated at short lags
  /// (lag-1 sign ACF ~0.45 on Nasdaq, ADR 0016); slicing is the main reason.
  /// 1 sends every order whole.
  double noise_slices = 4.0;
  double noise_burst = 8.0;                    ///< mean child orders fired back to back per step
  double noise_min_size = 6.0;                 ///< Pareto(alpha = 2) order sizes: x_min
  Quantity::value_type noise_max_size = 2'000; ///< ...truncated here
  std::uint64_t noise_order_lifetime =
      400; ///< passive noise orders are cancelled after this many steps

  // --- market makers (inventory-skewed quoting, Avellaneda-Stoikov flavour)
  int market_makers = 3;
  double mm_half_spread = 2.5; ///< base half-spread, ticks
  double mm_vol_mult = 1.5;    ///< extra half-spread per tick of realised volatility
  double mm_skew = 0.004;      ///< reservation price shift per lot of inventory
  double mm_flow_coef = 0.03;  ///< reservation price shift per lot of recent net taker flow
  double flow_decay = 0.95;    ///< per-step decay of the net taker flow EWMA
  Quantity::value_type mm_size = 150;
  int mm_levels = 3;
  Quantity::value_type mm_inventory_limit = 2'500;
  int mm_requote_every = 4;

  // --- momentum (trend-following) traders ---------------------------------
  int momentum_traders = 2;
  double momentum_threshold = 1.2; ///< |fast EMA - slow EMA| that triggers a trade, ticks
  Quantity::value_type momentum_size = 30;
  Quantity::value_type momentum_max_position = 900;

  // --- informed traders (observe the latent value) ------------------------
  // Fundamentalists in the Chiarella / Lux-Marchesi sense: their *target*
  // position is proportional to the mispricing, so they buy when the market
  // is cheap, sell when it is rich, and unwind as it converges. (A fixed
  // "buy until the cap" rule let inventories pin at the cap, after which
  // nothing anchored price to value and the market bubbled to 9x value.)
  int informed_traders = 2;
  double informed_rate = 0.8;      ///< probability of acting on a given step
  double informed_threshold = 3.0; ///< dead band around the value, ticks
  // Target position ~ aggression * excess^2 (signed). A *quadratic* demand
  // curve is a latent order book whose depth grows linearly away from the
  // price - the mechanism behind the square-root impact law (Toth et al. 2011).
  double informed_aggression = 2000.0; ///< target lots per tick^2 of mispricing beyond the band
  Quantity::value_type informed_size = 250; ///< max clip per action
  Quantity::value_type informed_max_position = 200'000;

  // --- institutions: large "metaorders" split into many child orders -------
  // Real large orders are worked over minutes or hours, not sent at once.
  // Metaorder sizes are Pareto(alpha = 1.5); Lillo & Farmer showed that this
  // is what makes the sign of market order flow a long-memory process.
  int institutions = 5;
  double meta_arrival = 0.0012; ///< per-step probability an idle institution starts a metaorder
  double meta_min_size = 400.0; ///< Pareto x_min, lots
  Quantity::value_type meta_max_size = 100'000;
  double meta_participation = 0.4; ///< probability of sending a child order on a given step
  Quantity::value_type meta_child_min = 8;
  Quantity::value_type meta_child_max = 40;
  /// Inventory at which a new metaorder is 90% likely to reduce the position.
  /// Without this, institutional inventory is a random walk with infinite-
  /// variance (Pareto 1.5) steps; it eventually outgrows every other
  /// participant's balance sheet and the price detaches from value.
  double meta_inventory_scale = 150'000.0;

  // --- exchange risk control ----------------------------------------------
  Price::value_type price_band =
      250; ///< marketable orders may not trade further than this from the reference price
};

enum class AgentKind : std::uint8_t {
  User,
  MarketMaker,
  Noise,
  Momentum,
  Informed,
  Institution,
  Liquidator
};

[[nodiscard]] const char* to_string(AgentKind kind) noexcept;

/// Public, read-only view of one participant's account.
struct AgentView {
  AgentKind kind;
  std::string name;
  std::int64_t cash;      ///< ticks x lots, signed
  std::int64_t inventory; ///< lots, signed
  std::int64_t volume;    ///< lots traded
  std::int64_t trades;    ///< fills participated in
  std::size_t open_orders;
};

/// One fill, as printed on the public tape.
struct Trade {
  std::uint64_t seq;
  std::uint64_t step;
  Price::value_type price;
  Quantity::value_type quantity;
  Side aggressor;
  std::uint32_t buyer;
  std::uint32_t seller;
  std::uint64_t taker_order; ///< id of the aggressive order (one sign per order)
};

/// A completed institutional metaorder: the raw material for measuring price
/// impact as a function of size (the "square-root law").
struct Metaorder {
  std::uint32_t agent;
  Side side;
  Quantity::value_type size; ///< lots actually executed
  std::uint64_t start_step;
  std::uint64_t end_step;
  double start_mid;   ///< reference price when the first child was sent
  double end_mid;     ///< reference price when the last child filled
  double start_value; ///< latent value at start / end, to net out
  double end_value;   ///< information-driven drift
};

/// A deterministic agent-based market built on top of mercury::MatchingEngine.
///
/// Time advances in discrete steps. On every step the latent value moves, the
/// Hawkes intensity decays, and every agent is given a turn in a freshly
/// shuffled order. All randomness flows from a single seeded Rng and the
/// simulator never reads a clock, so a (Params, input sequence) pair maps to
/// exactly one trade tape - on every platform (see rng.hpp). tape_hash()
/// fingerprints that tape.
///
/// The engine stays unaware of agents: ownership of resting orders and all
/// account bookkeeping live here, keyed by OrderId.
class Simulator {
public:
  static constexpr std::uint32_t kUser = 0;

  explicit Simulator(const Params& params);

  void step();
  void run(std::uint64_t steps);

  // --- manual participant (agent 0) ----------------------------------------
  /// Rest (or cross with) a limit order. Returns the number of lots filled.
  Quantity::value_type submit_limit(Side side, Price::value_type price, Quantity::value_type qty);
  /// Immediate-or-cancel order bounded by the price band. Returns lots filled.
  Quantity::value_type submit_market(Side side, Quantity::value_type qty);
  void cancel_all_user();

  // --- scenarios ------------------------------------------------------------
  /// Instantly moves the latent value (a "news" event).
  void shock_value(double ticks);
  /// A forced seller liquidates `qty` lots over `steps` steps, ignoring price.
  void start_liquidation(Quantity::value_type qty, std::uint64_t steps);
  /// Market makers withdraw all quotes for `steps` steps.
  void pull_liquidity(std::uint64_t steps);

  /// Live-tunable subset of the parameters (agent counts and the seed are fixed
  /// at construction).
  void retune(const Params& params);

  // --- observation ------------------------------------------------------------
  [[nodiscard]] const MatchingEngine& engine() const noexcept { return engine_; }
  [[nodiscard]] const Params& params() const noexcept { return params_; }
  [[nodiscard]] std::uint64_t step_count() const noexcept { return step_; }
  [[nodiscard]] double value() const noexcept { return value_; }
  /// Mid price if both sides are quoted, else the last trade, else the initial price.
  [[nodiscard]] double reference_price() const noexcept;
  [[nodiscard]] double realised_vol() const noexcept { return realised_vol_; }
  /// Current stochastic-volatility factor (1 = normal conditions).
  [[nodiscard]] double vol_factor() const noexcept { return vol_factor_; }
  /// Position in the trading session, in [0, 1).
  [[nodiscard]] double session_phase() const noexcept;
  /// Intraday activity multiplier (U-shaped in session_phase()).
  [[nodiscard]] double activity() const noexcept;
  /// Completed metaorders, oldest first (bounded; see kMetaKeep).
  [[nodiscard]] const std::deque<Metaorder>& metaorders() const noexcept { return metaorders_; }
  [[nodiscard]] double hawkes_excitation() const noexcept { return excitation_; }
  /// Exponentially weighted net aggressor volume (buys positive), in lots.
  [[nodiscard]] double order_flow() const noexcept { return flow_; }
  [[nodiscard]] std::optional<Price::value_type> last_trade() const noexcept { return last_trade_; }
  [[nodiscard]] std::vector<AgentView> agents() const;
  [[nodiscard]] const std::deque<Trade>& recent_trades() const noexcept { return tape_; }
  [[nodiscard]] std::uint64_t tape_hash() const noexcept { return hash_; }
  [[nodiscard]] std::uint64_t orders_submitted() const noexcept { return orders_; }
  [[nodiscard]] std::uint64_t cancels() const noexcept { return cancels_; }
  [[nodiscard]] std::uint64_t executions() const noexcept { return executions_; }
  [[nodiscard]] std::int64_t volume() const noexcept { return volume_; }
  /// Number of resting orders the simulator tracks an owner for. Equal to the
  /// book's order count by construction (asserted by the test suite).
  [[nodiscard]] std::size_t tracked_orders() const noexcept { return owners_.size(); }

private:
  struct Agent {
    AgentKind kind;
    std::string name;
    std::int64_t cash = 0;
    std::int64_t inventory = 0;
    std::int64_t volume = 0;
    std::int64_t trades = 0;
    std::size_t resting = 0;         ///< live resting orders owned by this agent
    std::vector<std::uint64_t> open; ///< OrderIds to cancel on requote (may hold filled ids)
    // per-kind state
    double half_spread = 0.0;
    double skew = 0.0;
    double ema_fast = 0.0;
    double ema_slow = 0.0;
    double fast_alpha = 0.0;
    double slow_alpha = 0.0;
    std::uint64_t phase = 0;
    // institution: the metaorder being worked
    Side meta_side = Side::Buy;
    Quantity::value_type meta_left = 0;
    Quantity::value_type meta_done = 0;
    std::uint64_t meta_start = 0;
    double meta_start_mid = 0.0;
    double meta_start_value = 0.0;
  };

  struct RetailParent {
    Side side;
    Quantity::value_type left;
    Quantity::value_type child;
  };

  struct Expiry {
    std::uint64_t id;
    std::uint64_t at_step;
  };

  std::uint32_t add_agent(AgentKind kind, std::string name);

  Quantity::value_type place(std::uint32_t agent, Side side, Price::value_type price,
                             Quantity::value_type qty, bool immediate_or_cancel);
  Quantity::value_type settle(std::uint32_t taker, const std::vector<Execution>& fills);
  void cancel_all(std::uint32_t agent);
  void release(std::uint64_t id) noexcept;
  [[nodiscard]] Price::value_type band_limit(Side side, Price::value_type band) const noexcept;

  void act(std::uint32_t agent);
  void act_market_maker(std::uint32_t agent);
  void act_noise(std::uint32_t agent);
  void act_momentum(std::uint32_t agent);
  void act_informed(std::uint32_t agent);
  void act_institution(std::uint32_t agent);
  void act_liquidator(std::uint32_t agent);

  Params params_;
  Rng rng_;
  MatchingEngine engine_;
  std::vector<Agent> agents_;
  std::vector<std::uint32_t> turn_order_;
  std::unordered_map<std::uint64_t, std::uint32_t> owners_;
  std::deque<Expiry> expiries_;
  std::vector<RetailParent> retail_algo_;
  std::deque<Trade> tape_;
  std::deque<Metaorder> metaorders_;

  std::uint64_t step_ = 0;
  std::uint64_t next_order_id_ = 1;
  double value_;
  double excitation_ = 0.0;
  double realised_vol_ = 0.0;
  double flow_ = 0.0;
  double vol_factor_ = 1.0;
  double prev_reference_;
  std::optional<Price::value_type> last_trade_;

  std::uint32_t liquidator_ = 0;
  Quantity::value_type liquidation_left_ = 0;
  Quantity::value_type liquidation_chunk_ = 0;
  std::uint64_t mm_pulled_until_ = 0;

  std::uint64_t hash_ = 0xCBF29CE484222325ULL; // FNV-1a offset basis
  std::uint64_t orders_ = 0;
  std::uint64_t cancels_ = 0;
  std::uint64_t executions_ = 0;
  std::int64_t volume_ = 0;
};

} // namespace mercury::sim

#endif // MERCURY_SIM_SIMULATOR_HPP
