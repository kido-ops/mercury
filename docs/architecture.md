# Mercury architecture

## Status

Phase 1C. This document records the *intended* long-term shape of Mercury.
Almost everything below is future work and is marked as such.

Implemented so far:

- Build/test/benchmark/tooling infrastructure and a trivial
  `mercury::version()` function.
- **Phase 1A** domain primitives in `backend/include/mercury/` — `OrderId`,
  `InstrumentId`, `Price` (integer ticks), `Quantity`, `Side`, and an immutable
  `Order` value (plus `Order::with_reduced_quantity`, a copy with a smaller
  quantity for partial fills). Pure value types with construction-time
  validation. See `docs/decisions/0002-domain-primitives.md`.
- **Phase 1B** baseline single-instrument limit order book — `PriceLevel` and
  `OrderBook`. Bid/ask sides kept in price priority, FIFO time priority within a
  level, insertion, duplicate-`OrderId` and wrong-instrument rejection, and
  read-only inspection. The internal containers (`std::map` of levels,
  `std::deque` within a level) are private and not part of the API. See
  `docs/decisions/0003-order-book-baseline.md`.
- **Phase 1C** price-time-priority matching — `Execution` (a minimal trade
  value: instrument, maker/taker `OrderId`, aggressor `Side`, price, quantity)
  and `MatchingEngine`, which owns an `OrderBook`.
  `MatchingEngine::process(order)` crosses an incoming limit order against
  resting liquidity — best opposite price first, oldest resting order first at
  each price, stopping when the order is filled, the opposite side is empty, or
  the best opposite price no longer crosses the limit — and rests any unfilled
  remainder on the incoming order's side at its original limit price. It
  returns the executions produced (`std::vector<Execution>`). **Every trade
  executes at the resting (maker) order's price**, not the incoming order's.
  Partial fills work on both sides: a partially filled resting order keeps its
  FIFO position; a partially filled incoming order rests its remainder. After a
  successful `process()` the managed book holds no matchable crossed
  liquidity (`best_bid < best_ask` whenever both sides are non-empty).
  `OrderBook` on its own is still a low-level structure that permits a crossed
  book — not crossing it is the engine's responsibility. See
  `docs/decisions/0004-matching-engine.md`.

There is still no cancellation, order modification, market orders, event
stream, or I/O.

## Intended long-term layering

```
        frontend / dashboard            (future — Phase 6)
                |
        API / gateway                   (future — Phase 3)
                |
        matching engine                 (future — Phase 1)
                |
        in-memory order books           (future — Phase 1)
                |
        events                          (future — Phase 1/5)
                |
    market data  /  persistence         (future — Phase 4 / Phase 5)
```

Dependencies point downward only. A lower layer never knows about a higher one.

### Layer notes (all future work)

- **frontend / dashboard** — observation and control surface. Consumes events
  and market data. No business logic.
- **API / gateway** — session handling, wire protocol encode/decode, admission
  control. Translates external messages into engine inputs and engine outputs
  into external messages.
- **matching engine** — the deterministic core. Consumes normalised commands,
  mutates order books, emits events. Pure computation over in-memory state.
- **in-memory order books** — the data structures the engine operates on.
- **events** — the ordered output stream describing every state change
  (accepts, cancels, trades, book deltas). The integration seam for market
  data, persistence and the frontend.
- **market data / persistence** — downstream consumers of the event stream.
  Persistence also feeds recovery on restart.

## Architectural rule

> **The matching engine must remain independent of networking, persistence, UI,
> and database concerns.**

The engine is a function of its inputs: given the same sequence of commands and
the same starting state it must produce the same sequence of events and the same
ending state, with no I/O, no clock reads, and no global mutable state. Every
other subsystem depends on the engine; the engine depends on none of them. This
is what keeps the core testable, deterministic, and benchmarkable in isolation.

## Cross-cutting conventions (planned)

- Prices are integer ticks. Floating point is never used for price or money.
- Ownership is explicit; resources are RAII-managed.
- No hidden global mutable state.
- Every matching behaviour gets a deterministic test.
