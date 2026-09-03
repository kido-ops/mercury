#ifndef MERCURY_TYPES_HPP
#define MERCURY_TYPES_HPP

#include <compare>
#include <cstdint>
#include <stdexcept>
#include <type_traits>

// ---------------------------------------------------------------------------
// Phase 1A domain primitives.
//
// These are the fundamental value types the matching engine will reason about:
// identifiers, integer-tick prices, order sizes and book sides. They carry no
// networking, persistence, database or UI concerns.
//
// Validation strategy
// -------------------
// Each type enforces its invariants in its constructor and throws
// std::invalid_argument if they are violated. Consequences:
//
//   * A value that exists is always valid. Downstream code - the matching
//     engine above all - never has to re-check for zero ids, non-positive
//     prices or non-positive quantities.
//   * Validation is a construction-boundary concern. Accessors, comparisons
//     and copies are noexcept and never throw, so they stay usable on the hot
//     path.
//   * Order ingestion (a future gateway phase) is the natural place to catch
//     these exceptions; by the time a value reaches the engine it is proven.
//
// See docs/decisions/0002-domain-primitives.md for the rationale behind strong
// typing, integer-tick pricing and the signed Quantity backing type.
// ---------------------------------------------------------------------------

namespace mercury {

/// Identifier for a single order, unique within the exchange.
///
/// Strongly typed: it is not implicitly convertible to or from a raw integer
/// and is a distinct type from every other identifier. The value 0 is reserved
/// to mean "no order" and is rejected at construction.
class OrderId {
public:
  using value_type = std::uint64_t;

  constexpr explicit OrderId(value_type value) : value_{value} {
    if (value == 0) {
      throw std::invalid_argument{"OrderId must be non-zero"};
    }
  }

  [[nodiscard]] constexpr value_type value() const noexcept { return value_; }

  [[nodiscard]] constexpr bool operator==(const OrderId&) const noexcept = default;
  [[nodiscard]] constexpr std::strong_ordering operator<=>(const OrderId&) const noexcept = default;

private:
  value_type value_;
};

/// Identifier for a tradable instrument (a listed symbol).
///
/// Strongly typed in the same way as OrderId and distinct from it: an OrderId
/// and an InstrumentId can never be mixed up or compared. The value 0 is
/// rejected at construction.
class InstrumentId {
public:
  using value_type = std::uint32_t;

  constexpr explicit InstrumentId(value_type value) : value_{value} {
    if (value == 0) {
      throw std::invalid_argument{"InstrumentId must be non-zero"};
    }
  }

  [[nodiscard]] constexpr value_type value() const noexcept { return value_; }

  [[nodiscard]] constexpr bool operator==(const InstrumentId&) const noexcept = default;
  [[nodiscard]] constexpr std::strong_ordering
  operator<=>(const InstrumentId&) const noexcept = default;

private:
  value_type value_;
};

/// A price expressed as a whole number of ticks.
///
/// A tick is the smallest price increment the exchange recognises; every price
/// is an exact integer multiple of it. Prices are never floating point. There
/// is deliberately no decimal or floating-point conversion helper in this
/// phase - none is needed yet. Only strictly positive prices are valid for an
/// executable order, so zero and negative tick counts are rejected.
class Price {
public:
  using value_type = std::int64_t;

  constexpr explicit Price(value_type ticks) : ticks_{ticks} {
    if (ticks <= 0) {
      throw std::invalid_argument{"Price must be strictly positive"};
    }
  }

  [[nodiscard]] constexpr value_type ticks() const noexcept { return ticks_; }

  [[nodiscard]] constexpr bool operator==(const Price&) const noexcept = default;
  [[nodiscard]] constexpr std::strong_ordering operator<=>(const Price&) const noexcept = default;

private:
  value_type ticks_;
};

/// The size of an order, in whole instrument units.
///
/// Backed by a signed 64-bit integer on purpose (see ADR 0002): later phases
/// compute residual sizes such as `remaining = ordered - filled`, and signed
/// arithmetic lets UndefinedBehaviorSanitizer catch an accidental underflow
/// instead of it wrapping silently to a huge positive number. A Quantity is
/// always strictly positive; zero and negative values are rejected.
class Quantity {
public:
  using value_type = std::int64_t;

  constexpr explicit Quantity(value_type value) : value_{value} {
    if (value <= 0) {
      throw std::invalid_argument{"Quantity must be strictly positive"};
    }
  }

  [[nodiscard]] constexpr value_type value() const noexcept { return value_; }

  [[nodiscard]] constexpr bool operator==(const Quantity&) const noexcept = default;
  [[nodiscard]] constexpr std::strong_ordering
  operator<=>(const Quantity&) const noexcept = default;

private:
  value_type value_;
};

/// Which side of the book an order sits on.
enum class Side : std::uint8_t { Buy, Sell };

/// Returns the opposing side - the side an incoming order matches against.
[[nodiscard]] constexpr Side opposite(Side side) noexcept {
  return side == Side::Buy ? Side::Sell : Side::Buy;
}

// ---------------------------------------------------------------------------
// Compile-time contracts relied on by later phases. The domain primitives must
// stay small, trivially copyable, and free of implicit conversions.
// ---------------------------------------------------------------------------
static_assert(std::is_trivially_copyable_v<OrderId>);
static_assert(std::is_trivially_copyable_v<InstrumentId>);
static_assert(std::is_trivially_copyable_v<Price>);
static_assert(std::is_trivially_copyable_v<Quantity>);
static_assert(std::is_trivially_copyable_v<Side>);

static_assert(sizeof(OrderId) == sizeof(std::uint64_t));
static_assert(sizeof(InstrumentId) == sizeof(std::uint32_t));
static_assert(sizeof(Price) == sizeof(std::int64_t));
static_assert(sizeof(Quantity) == sizeof(std::int64_t));

static_assert(!std::is_convertible_v<OrderId::value_type, OrderId>);
static_assert(!std::is_convertible_v<OrderId, OrderId::value_type>);
static_assert(!std::is_convertible_v<InstrumentId::value_type, InstrumentId>);
static_assert(!std::is_convertible_v<OrderId, InstrumentId>);
static_assert(!std::is_constructible_v<OrderId, InstrumentId>);
static_assert(!std::is_convertible_v<Price, Quantity>);

} // namespace mercury

#endif // MERCURY_TYPES_HPP
