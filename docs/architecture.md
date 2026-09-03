# Mercury architecture

## Status

Phase 1B. This document records the *intended* long-term shape of Mercury.
Almost everything below is future work and is marked as such.

Implemented so far:

- Build/test/benchmark/tooling infrastructure and a trivial
  `mercury::version()` function.
- **Phase 1A** domain primitives in `backend/include/mercury/` — `OrderId`,
  `InstrumentId`, `Price` (integer ticks), `Quantity`, `Side`, and an immutable
  `Order` value. Pure value types with construction-time validation. See
  `docs/decisions/0002-domain-primitives.md`.
- **Phase 1B** baseline single-instrument limit order book — `PriceLevel` and
  `OrderBook`. Bid/ask sides kept in price priority, FIFO time priority within a
  level, insertion (`OrderBook::add_order`), duplicate-`OrderId` and
  wrong-instrument rejection, and read-only inspection (best bid/ask as
  `std::optional<Price>`, level and order counts, `bid_level(Price)` /
  `ask_level(Price)` lookups, and `const` level-visitor methods). The internal
  containers (`std::map` of levels, `std::deque` within a level) are private and
  not part of the API. **No matching yet**: a crossed book is an accepted
  transient state in Phase 1B and is not exchange behaviour — Phase 1C adds
  matching. See `docs/decisions/0003-order-book-baseline.md`.

There is still no matching, cancellation, event stream, or I/O.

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
