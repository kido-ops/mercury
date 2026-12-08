#ifndef MERCURY_SIM_PARAM_NAMES_HPP
#define MERCURY_SIM_PARAM_NAMES_HPP

#include <string_view>

#include "mercury/sim/simulator.hpp"

namespace mercury::sim {

/// Set a parameter by name (for CLI overrides like `vol_xi=0.004`). Returns
/// false for an unknown name.
inline bool set_param(Params& p, std::string_view name, double v) {
#define MERCURY_P(field)                                                                           \
  if (name == #field) {                                                                            \
    p.field = static_cast<decltype(p.field)>(v);                                                   \
    return true;                                                                                   \
  }
  // clang-format off
  MERCURY_P(fundamental_vol) MERCURY_P(jump_prob) MERCURY_P(jump_size) MERCURY_P(jump_cap)
  MERCURY_P(vol_kappa) MERCURY_P(vol_xi) MERCURY_P(vol_floor) MERCURY_P(vol_cap)
  MERCURY_P(intraday_open) MERCURY_P(intraday_close) MERCURY_P(intraday_width)
  MERCURY_P(open_spread_mult) MERCURY_P(noise_rate) MERCURY_P(hawkes_alpha)
  MERCURY_P(hawkes_decay) MERCURY_P(noise_market_share) MERCURY_P(noise_slices)
  MERCURY_P(noise_burst) MERCURY_P(noise_min_size) MERCURY_P(noise_max_size)
  MERCURY_P(mm_half_spread) MERCURY_P(mm_vol_mult) MERCURY_P(mm_skew) MERCURY_P(mm_flow_coef)
  MERCURY_P(flow_decay) MERCURY_P(mm_size) MERCURY_P(mm_levels) MERCURY_P(market_makers)
  MERCURY_P(momentum_traders) MERCURY_P(momentum_threshold) MERCURY_P(momentum_size)
  MERCURY_P(momentum_max_position) MERCURY_P(informed_traders) MERCURY_P(informed_rate)
  MERCURY_P(informed_threshold) MERCURY_P(informed_aggression) MERCURY_P(informed_size)
  MERCURY_P(informed_max_position) MERCURY_P(institutions) MERCURY_P(meta_arrival)
  MERCURY_P(meta_min_size) MERCURY_P(meta_max_size) MERCURY_P(meta_participation)
  MERCURY_P(meta_child_min) MERCURY_P(meta_child_max) MERCURY_P(meta_inventory_scale)
  MERCURY_P(price_band)
#undef MERCURY_P
  return false;
  // clang-format on
}

} // namespace mercury::sim

#endif // MERCURY_SIM_PARAM_NAMES_HPP
