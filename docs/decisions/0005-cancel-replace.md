# 0005 — Cancellation and modify/replace (Phase 1D)

- **Status:** accepted (Phase 1D baseline); the O(N) linear-scan lookup this
  record designs was replaced by **ADR 0009**'s order-location index
  (Phase 2C, 2026-09-05)
- **Date:** 2026-09-04
- **Phase:** 1D

> **Phase 2C note.** The "Locate by linear scan; no location index" decision
> below was the deliberate Phase 1D baseline, explicitly deferred pending a
> benchmark (see "Alternatives weighed and deferred"). ADR 0009 is that
> benchmark: it replaces `active_ids_` with an `OrderId -> {Side, Price,
> iterator}` map, giving O(log N) lookup with no scan. Where this document
> says lookup is "O(N) with an O(log N) fast negative," current behavior is
> O(log N) with no scan in any case.

## Context

After Phase 1C an order can be rested and matched, but never removed or amended.
Phase 1D adds cancellation of a resting order by `OrderId` and a single
modify/replace operation, with correct active-id / level / count bookkeeping and
well-defined FIFO consequences. No performance work: Phase 2 owns benchmarking
and any data-structure change.

The obstacle is lookup. `OrderBook` tracks `std::set<OrderId> active_ids_` for
*membership only* (duplicate rejection). It cannot locate an order, and both
cancel and replace need "given an `OrderId`, find and remove the resting order."

## Decisions

### Locate by linear scan; no location index

`OrderBook` gained three private primitives — `find_resting(id)`,
`remove_resting(id)`, `reduce_resting(id, qty)` — plus per-side scan helpers
(`scan_remove_impl` / `scan_reduce_impl`, mirroring `consume_front_impl`). They
walk the side maps and, within the level that holds the id, act on the
`std::deque` directly. `active_ids_.contains(id)` is checked first, turning "id
was never / is no longer resting" into an O(log N) answer; a hit then costs an
O(N) scan plus an O(K) deque erase (K = orders at that price).

`active_ids_` stays a `std::set<OrderId>` membership set. No `OrderId → location`
map, no iterator map, no container change.

Alternatives weighed and deferred:

- **`OrderId → {Side, Price}` locator map.** O(K) instead of O(N) per hit, ~4
  in-sync sites, and safe from invalidation because a `{Side, Price}` pair is a
  *logical* address of stable value types — not a `std::deque` iterator and not
  a `PriceLevel*`. Still a speculative index; deferred to Phase 2, to be added
  only with a benchmark.
- **`active_ids_` becomes `std::map<OrderId, Side>`.** Scans one side instead of
  two — a ~2× constant, for the same "grow the membership set into an index"
  cost. Not worth it now.
- **`unordered_map<OrderId, std::deque<Order>::iterator>`. Rejected.** A
  `std::deque` middle `erase` invalidates every iterator *and reference* for
  that deque, and `push_back` / `push_front` invalidate every iterator. Keeping
  such a map correct means O(K) iterator rewrites on every append and every
  non-front cancel — the classic cancel-index bug class.

The chosen design persists **no** handle into a level: every operation recomputes
the location by a fresh scan and acts immediately, so deque and map invalidation
rules never come into play. This matches the project ladder — correctness →
determinism → testability → architecture → *measurement* → optimisation. Phase 1D
delivers the first four; Phase 2 does the last two with numbers.

### One public surface: `MatchingEngine`

The only public order-management operations are on `MatchingEngine`:

```
process(const Order&)              -> std::vector<Execution>
cancel(OrderId)                    -> bool                              [noexcept]
replace(OrderId, Price, Quantity)  -> std::optional<std::vector<Execution>>
```

`OrderBook::add_order` stays public as the Phase 1B low-level resting primitive
and is unchanged. The new `OrderBook` primitives are private and reachable only
through the `friend class MatchingEngine` that already exists for
`consume_front`. There is no public `OrderBook::cancel`. `PriceLevel` gained
private `remove(OrderId)` / `reduce(OrderId, qty)` (friend `OrderBook`), peers of
`remove_front` / `reduce_front`.

### `cancel` returns `bool`

"Not found" — already filled, already cancelled, never seen — is a normal
outcome, not an exception and not a result struct. `cancel` is `noexcept` and
atomic: `map::erase`, `deque::erase` (moving trivially-copyable `Order`s, no
allocation), `set::erase`, a counter decrement — none throw. It removes the order
and returns `true`, or changes nothing and returns `false`. It never matches and
produces no executions, so `MatchingEngine::cancel` is exactly
`book_.remove_resting(id).has_value()`.

### `replace` is "remove old, then re-match", with a same-price fast path

One operation, no separate `modify()`. `replace(id, new_price, new_quantity)`
takes **no** `Side` or `InstrumentId`: both are read from the existing order.
That makes a side change and an instrument change *unrepresentable* — the
cleanest enforcement of "do `cancel` + `process` yourself" — and leaves nothing
to restate incorrectly. Both new fields are already-validated domain types, so
the replacement `Order` is always constructible.

Return type is `std::optional<std::vector<Execution>>`:

- `std::nullopt` — `id` is not a resting order; nothing changed (mirrors
  `cancel` returning `false`).
- a vector (possibly empty) — replace applied; these are the trades it caused.

Cases:

| case | rule | mechanism |
|---|---|---|
| same price, quantity **decrease** | **keep** FIFO slot | `reduce_resting` → `PriceLevel::reduce`: shrink the order in its slot via `Order::with_reduced_quantity`, no erase/append |
| same price, same quantity | no-op | early return, zero mutation |
| same price, quantity **increase** | **lose** priority (back of level) | general path: `remove_resting`, then re-rest → `append` → `push_back` |
| **price change** | **lose** priority at the new price, re-matched first | general path: `remove_resting`, then the Phase 1C matching loop; any remainder rests at the new price |
| side change | not expressible | `replace` has no `Side` parameter |
| instrument change | not expressible | replacement uses the engine's instrument |

Reducing size only *releases* queue claim, so keeping the slot cannot
disadvantage anyone behind; increasing it ahead of already-queued orders would,
so it goes to the back; a price change means leaving one queue for another, with
no position to inherit. This is standard continuous-auction behaviour.

### `replace` shares the matching path with `process`

The body of `process` — the crossing/sweeping loop plus the remainder rest,
*without* the instrument/duplicate-id throws — moved into a private
`match_and_rest(const Order&)`. `process` is now those two throws then
`match_and_rest`; a pure, behaviour-preserving refactor (the Phase 1C tests pass
unmodified). `replace`'s general path is `remove_resting(id)` then
`match_and_rest(replacement)`. So a price-changing `replace` is exactly a
`cancel` + `process` of an order that kept its id, cannot introduce new matching
behaviour, and cannot leave a managed book crossed. The duplicate-id check is
unnecessary on that path because the id was just freed, and side/instrument are
correct by construction.

The same-price fast path never calls `match_and_rest`: a smaller resting order at
an unchanged price cannot cross anything.

### `OrderId` lifecycle

`replace` keeps the same `OrderId`. The general path removes the id from
`active_ids_` before the replacement is matched, so `match_and_rest` treats it as
fresh; the fast path never removes it. A replacement that fully executes leaves
the id inactive (like a `process` order that fully fills); one that rests, whole
or as a remainder, makes the id active again with the new terms. The only
pre-mutation rejection is "id not resting", detected before any change →
`std::nullopt`. No permanent historical-id registry: a freed id is immediately
reusable, as in Phase 1C.

### Exception safety

- `cancel`, and the `replace` same-price fast path (`nullopt` check, in-slot
  `with_reduced_quantity`, no allocation), are strong / `noexcept`.
- `replace` general path: `remove_resting` is strong and `noexcept`; the
  following `match_and_rest` inherits Phase 1C's **narrow** guarantee — a
  `std::bad_alloc` while growing the executions vector or resting the remainder
  can leave some fills applied and the remainder un-rested, and the old order is
  **already gone** and is not restored. Identical to a `process` that OOMs
  mid-sequence. No rollback, no transactional framework (consistent with ADR
  0004). All book invariants below still hold in that state.

## Invariants after a successful `cancel` or `replace`

- Every resting order has positive `Quantity`; every `PriceLevel` is non-empty
  (emptied levels are erased).
- `active_ids_` membership is exactly the set of resting orders; every resting
  `OrderId` appears once.
- `bid_order_count()` / `ask_order_count()` equal the real per-side counts and
  sum to `order_count()`.
- FIFO order within each level is preserved for every order that was not
  deliberately re-queued (cancel closes the gap; a same-price downsize keeps its
  slot).
- Bid prices descend, ask prices ascend.
- The book is not matchably crossed: if both sides are non-empty then
  `best_bid < best_ask`.

## Consequences

- `OrderBook` now has by-id mutation, still private and engine-only. Its "resting
  liquidity, never matches" character is unchanged; the engine remains the thing
  that keeps a managed book uncrossed.
- `PriceLevel` has two more OrderBook-only mutators; its const inspection API is
  untouched.
- `process` is a thin wrapper over `match_and_rest`; no behaviour change.
- Lookup is O(N) with an O(log N) fast negative. Phase 2 measures it and may add
  an `OrderId → {Side, Price}` index; nothing here has to be unwound first.
