# 0004 — Matching engine (Phase 1C)

- **Status:** accepted
- **Date:** 2026-09-03
- **Phase:** 1C

## Context

Phase 1C makes incoming orders behave like real exchange orders: they cross
against resting liquidity, generate trades, and rest only what is left. This
record captures the decisions that shape that behaviour and are expensive to
revisit later.

## Decisions

### `MatchingEngine` owns the `OrderBook`; the book gains matching primitives

Matching lives in a new `MatchingEngine`, not in `OrderBook`:

```
MatchingEngine   -- matching policy: crossing, sweeping, remainder
      |
      v
   OrderBook     -- resting liquidity: levels, FIFO, id tracking, counts
```

The engine owns its book by value and exposes it read-only via `book()`. Tests
build state by feeding orders through `process()`, i.e. the same path callers
use, rather than mutating the book directly.

`OrderBook` grew exactly one new operation, `consume_front(side, price, qty)`,
plus the `PriceLevel` pieces it needs (`front()`, and the mutators
`remove_front()` / `reduce_front()`). `consume_front` is written in matching
terms — "take this much from the top of that level" — and internally does the
bookkeeping a leak of raw container ops would have pushed onto the engine: on a
full fill it drops the maker's `OrderId` from active tracking, decrements the
side's order count, and erases the level once empty; on a partial fill it
reduces the front order in place. The concrete containers stay private,
consistent with Phase 1B.

These matching mutators are not public. `OrderBook::consume_front` is `private`
and `MatchingEngine` is a `friend`; `PriceLevel::remove_front` /
`reduce_front` are `private` and `OrderBook` is a `friend`. So the only way an
outside consumer changes book state is `add_order` (public, low-level resting,
as in Phase 1B) or `MatchingEngine::process`. `PriceLevel`'s const inspection
and `append` stay public; `append` alone cannot desynchronise the book's
active-id set or counts. Friendship was chosen over an interface or capability
object because two `friend` lines express exactly the constraint with no new
type.

This is not a general cancellation API. `consume_front` only removes/reduces the
*front* of a level, which is all matching needs. Arbitrary removal is a later
phase.

### Execution price is the resting (maker) order's price

Every trade prints at the price of the order that was already resting, never the
incoming order's limit. An incoming `BUY @ 105` that lifts a resting `ASK @ 100`
trades at 100. The incoming order is the aggressor/taker; its limit only decides
*whether* a trade may happen (`best_ask <= limit` for a buy, `best_bid >= limit`
for a sell — equality crosses). This is standard price-time-priority exchange
behaviour and the reason `Execution` stores a single `price`.

### `Execution` fields

`instrument`, `maker` (`OrderId`), `taker` (`OrderId`), `aggressor` (`Side`),
`price`, `quantity`.

- `instrument` keeps an `Execution` self-describing once it leaves the engine.
- `maker` / `taker` identify the two orders. Naming them by role (not "buy
  order / sell order") states which side was passive.
- `aggressor` is the taker's side. It is *not* recoverable from the other
  fields, and "buyer- or seller-initiated" is genuinely useful to downstream
  consumers, so it is stored rather than left implicit. One byte, keeps the
  type trivially copyable.
- `quantity` is always `> 0`; a zero-size trade is never generated, so
  `Quantity`'s "strictly positive" invariant is never in the way.

Deliberately absent: timestamps, execution ids, account/client/session ids,
fees, venue ids, liquidity flags, and any wire/persistence metadata. `Execution`
is an immutable, trivially copyable value like `Order`. `process()` returns
`std::vector<Execution>` — no result object, callback, or event-sink
abstraction, because nothing in this phase needs one.

### Remaining quantity is a plain integer during matching

`Quantity` stays strictly positive. The matching loop instead tracks the
incoming order's residual as a `Quantity::value_type` (`std::int64_t`), which may
legitimately reach 0 (fully filled). A `Quantity` is only reconstructed when
something actually rests: `Quantity{remaining}` for the incoming remainder (only
when `remaining > 0`), and inside `PriceLevel::reduce_front` for a partially
filled maker.

The maker reduction uses `Order::with_reduced_quantity(filled)` — a narrowly
named method returning a *copy* with a smaller quantity, which `PriceLevel`
assigns back over the front element in place, so the order keeps its FIFO
position. `Order` stays immutable; there is no general `set_quantity`. `filled`
must be strictly inside `(0, quantity)` — a zero reduction is a no-op and a full
reduction is a removal (`remove_front`), and neither is that method's job.

### Active-id lifetime

An incoming `OrderId` may not duplicate an order **currently resting** in the
book; `process()` rejects that up front, before any matching or mutation. Once a
resting order is fully filled and removed, its id leaves `active_ids_` and is
free to reuse. An incoming order that fully executes never rests and its id is
never added to the book at all. There is no permanent historical-id uniqueness
in this phase.

### Exception safety — a deliberately narrow guarantee

`process()` gives the **strong guarantee only for its up-front rejections**:
wrong instrument and duplicate active id are checked before the result vector is
touched and before any book mutation, so the engine is unchanged when they
throw.

Once matching has started, the guarantee is weaker, and this is intentional
(the phase brief allows it): the only remaining failure mode is `std::bad_alloc`
from growing the `std::vector<Execution>` or from `add_order` resting the
remainder. `OrderBook::consume_front` itself does not allocate or throw under
its precondition. If an allocation does fail mid-sequence, the book keeps the
fills already applied and the taker's remainder is not rested; the partially
built result is lost with the exception. Mercury does **not** roll this back —
there is no transactional matching engine and no rollback framework in Phase 1C.
Callers that must survive allocation failure here would need to treat the book
as being in an unknown-but-consistent state (all invariants below still hold)
and reconcile from the executions they did receive — which, in this phase, they
do not, so in practice an OOM here is fatal.

## Invariants after a successful `process()`

- Every resting order has positive `Quantity`.
- Every `PriceLevel` is non-empty; empty levels are erased.
- Every resting `OrderId` appears exactly once, and `active_ids_` membership is
  exactly the set of resting orders.
- `bid_order_count()` / `ask_order_count()` equal the real per-side counts and
  sum to `order_count()`.
- FIFO order within each level is preserved, including across a partial fill of
  the front order.
- Bid prices descend, ask prices ascend.
- The book is not matchably crossed: if both sides are non-empty then
  `best_bid < best_ask`, and it is never left locked (`best_bid == best_ask`).

## Consequences

- `OrderBook` now has a mutation path beyond `add_order`; its "resting
  liquidity only, never matches" description is unchanged, but the engine is now
  the thing that keeps a managed book uncrossed.
- `Order` has one transformation method. It remains immutable and trivially
  copyable.
- The exception-safety story is explicitly partial. Tightening it (or deciding
  it never needs tightening) is future work, not silently assumed.
