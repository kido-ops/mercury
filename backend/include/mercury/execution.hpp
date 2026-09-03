#ifndef MERCURY_EXECUTION_HPP
#define MERCURY_EXECUTION_HPP

#include <type_traits>

#include "mercury/types.hpp"

namespace mercury {

/// A single trade: one fill between a resting (maker) order and an incoming
/// (taker) order, produced by the MatchingEngine.
///
/// Fields, and why each is present:
///
///   * instrument - which book the trade happened in, so an Execution is
///     self-contained once it leaves the engine.
///   * maker      - the resting order that was hit. Its resting price is the
///     trade price (see MatchingEngine).
///   * taker      - the incoming aggressor order.
///   * aggressor  - the taker's Side. It cannot be recovered from the other
///     fields alone, and "who initiated" is genuinely useful downstream, so it
///     is stored rather than left implicit.
///   * price      - the trade price. Always the maker's resting price.
///   * quantity   - the matched size. Always > 0; a zero-size trade is never
///     generated.
///
/// Deliberately absent in Phase 1C: timestamps, execution ids, account /
/// client / session ids, fees, venue ids, liquidity flags, and any wire or
/// persistence metadata. Immutable and trivially copyable, like Order.
class Execution {
public:
  constexpr Execution(InstrumentId instrument, OrderId maker, OrderId taker, Side aggressor,
                      Price price, Quantity quantity) noexcept
      : maker_{maker}, taker_{taker}, price_{price}, quantity_{quantity}, instrument_{instrument},
        aggressor_{aggressor} {}

  [[nodiscard]] constexpr InstrumentId instrument() const noexcept { return instrument_; }
  [[nodiscard]] constexpr OrderId maker() const noexcept { return maker_; }
  [[nodiscard]] constexpr OrderId taker() const noexcept { return taker_; }
  [[nodiscard]] constexpr Side aggressor() const noexcept { return aggressor_; }
  [[nodiscard]] constexpr Price price() const noexcept { return price_; }
  [[nodiscard]] constexpr Quantity quantity() const noexcept { return quantity_; }

  [[nodiscard]] constexpr bool operator==(const Execution&) const noexcept = default;

private:
  // Widest-first so the value stays compact.
  OrderId maker_;
  OrderId taker_;
  Price price_;
  Quantity quantity_;
  InstrumentId instrument_;
  Side aggressor_;
};

static_assert(std::is_trivially_copyable_v<Execution>);
static_assert(!std::is_default_constructible_v<Execution>);
static_assert(sizeof(Execution) <= 40);

} // namespace mercury

#endif // MERCURY_EXECUTION_HPP
