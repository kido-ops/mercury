# 0002 — Domain primitives (Phase 1A)

- **Status:** accepted
- **Date:** 2026-09-03
- **Phase:** 1A

## Context

Before an order book or matching engine can exist, the engine needs a small
vocabulary of value types: an order identifier, an instrument identifier, a
price, a size, and a side, plus a minimal order record built from them. These
types are touched by every later phase, so a few choices about them are worth
recording.

## Decisions

### Strong value types, not integer aliases

`OrderId`, `InstrumentId`, `Price` and `Quantity` are distinct class types, not
`using` aliases for integers. Each wraps a single fixed-width integer, has an
`explicit` constructor, and exposes its value through a named accessor. They are
not implicitly convertible to or from their backing integer, nor to each other.

This costs a little typing at call sites and buys compile-time protection
against the mistakes that are easy to make and expensive to debug in a matching
engine: passing an order id where an instrument id is expected, comparing a
price to a quantity, doing bare arithmetic on a raw handle. The types are
trivially copyable and the accessors are `constexpr`/`noexcept`, so there is no
runtime cost.

### Prices are integer ticks

`Price` is backed by `std::int64_t` and represents a whole number of ticks — the
smallest increment the exchange recognises. There is no floating-point or
decimal representation anywhere, and deliberately no conversion helper in this
phase. Floating point cannot represent decimal price grids exactly, and rounding
differences in a matching engine are correctness bugs, not cosmetic ones. A
signed backing type (rather than unsigned) is used so that price *differences*
in later phases — spreads, depth deltas — do not silently wrap; non-positive
prices are rejected at construction, so the sign bit is never a valid state.

### Quantity is signed

`Quantity` is backed by `std::int64_t`, not an unsigned type. Later phases will
compute residual sizes such as `remaining = ordered - filled`. With a signed
type, an accidental underflow is undefined behaviour that
UndefinedBehaviorSanitizer flags immediately; with an unsigned type it would
wrap to a huge positive value and flow on as a plausible-looking size. A
`Quantity` is always strictly positive (zero and negative are rejected), so the
extra sign bit is spent purely on making bugs loud. This also keeps `Quantity`
and `Price` arithmetic-compatible without sign-conversion noise.

### Validation by exception at construction

Every primitive checks its invariant in its constructor and throws
`std::invalid_argument` on violation:

| Type           | Rejected            |
| -------------- | ------------------- |
| `OrderId`      | `0`                 |
| `InstrumentId` | `0`                 |
| `Price`        | `<= 0`              |
| `Quantity`     | `<= 0`              |

The alternative — factory functions returning `std::optional` / `std::expected`
— was rejected as premature for five tiny types. Exceptions keep construction a
plain expression, and they push the single failure mode to one obvious place.
The trade-off is a deliberate rule: **validation happens only at construction
boundaries.** Accessors, comparisons, copies and `Order`'s own constructor are
`noexcept` and never throw. A constructed value is therefore always valid, and
the matching engine — which builds no domain objects from untrusted input — pays
nothing. Order ingestion at a future gateway is where these exceptions are meant
to be caught.

### `Order` is a minimal immutable aggregate

`Order` holds exactly `OrderId`, `InstrumentId`, `Side`, `Price`, `Quantity` and
nothing else — no timestamps, account/session ids, order types, time-in-force,
status, or wire/persistence metadata, and no market orders. Its fields are
`const`-accessible only and never mutate after construction. Because every field
is an already-validated type, `Order`'s constructor adds no checks and is
`noexcept`. Members are declared widest-first so the type is a flat 32 bytes
with no interior padding.

## Consequences

- Call sites must construct primitives explicitly (`Price{100}`, not `100`).
- Invalid ids/prices/quantities cannot be represented; code downstream of
  construction does not defend against them.
- Callers that construct primitives from external/untrusted input must be
  prepared for `std::invalid_argument`. Hot-path engine code does not.
- `Order` gains no new fields without a follow-up decision; later phases layer
  book-side state around it rather than widening it.
