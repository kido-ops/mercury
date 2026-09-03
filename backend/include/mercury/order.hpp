#ifndef MERCURY_ORDER_HPP
#define MERCURY_ORDER_HPP

#include <stdexcept>
#include <type_traits>

#include "mercury/types.hpp"

namespace mercury {

/// A limit order reduced to exactly the fields the matching engine needs in
/// order to reason about price-time priority and fills:
///
///   * which order it is        (OrderId)
///   * what it trades           (InstrumentId)
///   * which way                (Side)
///   * its limit price          (Price)
///   * how much                 (Quantity)
///
/// An Order is an immutable value: once constructed, its fields never change.
/// It is deliberately minimal. Timestamps, client / account / session ids,
/// order types, time-in-force, status, market orders, and any wire or
/// persistence metadata are all out of scope for this phase, as are
/// cancellation and modification. Every field is a validated domain type, so a
/// constructed Order is always internally consistent - the constructor adds no
/// checks of its own.
///
/// The one transformation Order offers is with_reduced_quantity(): a copy with
/// a smaller quantity, for the partial-fill case. It returns a new value rather
/// than mutating, so Order stays immutable and there is no general quantity
/// setter.
class Order {
public:
  constexpr Order(OrderId id, InstrumentId instrument, Side side, Price price,
                  Quantity quantity) noexcept
      : id_{id}, price_{price}, quantity_{quantity}, instrument_{instrument}, side_{side} {}

  [[nodiscard]] constexpr OrderId id() const noexcept { return id_; }
  [[nodiscard]] constexpr InstrumentId instrument() const noexcept { return instrument_; }
  [[nodiscard]] constexpr Side side() const noexcept { return side_; }
  [[nodiscard]] constexpr Price price() const noexcept { return price_; }
  [[nodiscard]] constexpr Quantity quantity() const noexcept { return quantity_; }

  /// A copy of this order with its quantity reduced by `filled`. Used when a
  /// resting order is partially filled: the id, instrument, side and price are
  /// unchanged, so the copy can replace the original in place without losing
  /// its FIFO position. `filled` must be strictly between 0 and the current
  /// quantity - a zero reduction is a no-op and a full reduction is a removal,
  /// neither of which this expresses - otherwise std::invalid_argument is
  /// thrown.
  [[nodiscard]] constexpr Order with_reduced_quantity(Quantity::value_type filled) const {
    if (filled <= 0 || filled >= quantity_.value()) {
      throw std::invalid_argument{"Order::with_reduced_quantity: filled must be in (0, quantity)"};
    }
    return Order{id_, instrument_, side_, price_, Quantity{quantity_.value() - filled}};
  }

  [[nodiscard]] constexpr bool operator==(const Order&) const noexcept = default;

private:
  // Declared widest-first so the type packs into 32 bytes with no interior
  // padding: three 8-byte members, then the 4-byte id, then the 1-byte side.
  OrderId id_;
  Price price_;
  Quantity quantity_;
  InstrumentId instrument_;
  Side side_;
};

// ---------------------------------------------------------------------------
// Compile-time contracts. Order must stay a cheap, flat value with no implicit
// default state.
// ---------------------------------------------------------------------------
static_assert(std::is_trivially_copyable_v<Order>);
static_assert(!std::is_default_constructible_v<Order>);
static_assert(sizeof(Order) <= 32);

} // namespace mercury

#endif // MERCURY_ORDER_HPP
