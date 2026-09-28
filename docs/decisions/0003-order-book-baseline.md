# 0003 — Baseline order book representation (Phase 1B)

- **Status:** accepted (Phase 1B baseline); the `std::deque<Order>` FIFO
  container this record chooses was replaced by `std::list<Order>` in
  **ADR 0009** (Phase 2C, 2026-09-05)
- **Date:** 2026-09-03
- **Phase:** 1B

> **Phase 2C note.** The "`std::deque<Order>` for the FIFO queue at each
> price" decision below was correct for Phase 1B, which had no by-id
> removal. ADR 0009 needed a per-order handle that survives an interior
> cancel elsewhere in the same level — `std::deque`'s interior `erase`
> invalidates every other iterator/reference in that deque, which is exactly
> the "only worth it with a measured need for iterator-stable mid-queue
> erase" condition this document names for `std::list` (see "The
> alternatives were considered and rejected" below). That condition was
> later met, and the container was swapped; `PriceLevel`'s public API did
> not change.

## Context

Phase 1B introduces the first stateful structure in Mercury: a single-instrument
limit order book that rests orders in price-time priority and exposes the book
for inspection. It does **not** match. The goal is a representation that is
obviously correct and easy to test, and that Phase 2 can benchmark against
alternatives. These notes record the container choices and the failure model.

## Decisions

### Two ordered maps of price levels, best price first

`OrderBook` holds bids and asks as `std::map<Price, PriceLevel, std::greater<>>`
and `std::map<Price, PriceLevel, std::less<>>` respectively, as **private
members**. The comparator puts the best price at `begin()`, so `best_bid()` /
`best_ask()` are `begin()->first` and a priority-order walk needs no extra
bookkeeping.

`std::map` is the least surprising container that gives ordered keys, stable
references to the mapped `PriceLevel`, and logarithmic insert/find/erase. It is
the honest baseline. Faster structures exist — a dense array indexed by tick, a
hash map of levels plus a price heap, a B-tree — and each trades memory,
price-range assumptions, or code for speed. Phase 1B deliberately picks none of
them: with no benchmark there is nothing to justify the complexity, and the
`std::map` version is the reference the alternatives will be measured against.

The container type is **not** part of the public API. Inspection goes through
representation-independent members only: `best_bid()` / `best_ask()`,
`bid_level(Price)` / `ask_level(Price)` (returning `const PriceLevel*`), the
level counts, and `for_each_bid_level` / `for_each_ask_level` — small `const`
visitor templates that call `f(const PriceLevel&)` in priority order. None of
these name a container, so Phase 2 can replace the representation without an API
break. (An earlier draft exposed `const BidLevels& bid_levels()`; that was
withdrawn in Phase 1B review for exactly this coupling.)

### `std::deque<Order>` for the FIFO queue at each price

A `PriceLevel` stores its resting orders in a `std::deque<Order>`. A level is
conceptually a queue: append at the back on insert, and — from Phase 1C —
consume from the front as orders match. `std::deque` is the standard container
whose complexity guarantees match that pattern: amortised O(1) `push_back` and
O(1) `pop_front`.

The alternatives were considered and rejected for the baseline:

- `std::vector<Order>` — contiguous and cache-friendly to scan, but Phase 1C
  front-removal is O(n) and a churning level reallocates repeatedly.
- `std::list<Order>` — O(1) splice/erase anywhere, but a node allocation per
  order and poor locality; only worth it with a measured need for
  iterator-stable mid-queue erase.
- Intrusive lists, ring buffers, object pools — explicitly out of scope until
  benchmarking demonstrates a need (project rule).

`Order` is a 32-byte trivially copyable value, so storing it by value in the
deque (rather than a pointer/handle) keeps the structure simple with no
ownership questions. This is not a performance claim; Phase 2 will measure it.

### `total_quantity()` is computed, not cached

`PriceLevel::total_quantity()` sums the contained orders on each call. No cached
running total, because there is no benchmark showing the sum matters and a cache
is one more invariant to keep correct across every future mutation
(fills, cancels). Adding one is a Phase 2+ change to be justified by a profile.

### Active-OrderId set for duplicate rejection

`OrderBook` keeps a `std::set<OrderId>` of the ids currently resting in the
book, checked on every insert. `std::set` reuses the total ordering `OrderId`
already defines (Phase 1A), so it needs no `std::hash<OrderId>` specialisation;
`std::unordered_set` would. For the baseline, log-time membership is fine.

Crucially this set stores **ids only, not locations**. It is not an order index
and must not become one “for free”: cancellation and modification are out of
scope for Phase 1B, and building a price/level/iterator index now would be
speculative structure for a phase that does not exist yet. Phase 1C+ will decide
how to locate an order when it actually needs to.

### Validation and failure state

`add_order` follows the Phase 1A rule — validate at the ingestion boundary,
throw `std::invalid_argument`, keep every accessor non-throwing. It rejects:

| Condition                              | Result                       |
| -------------------------------------- | ---------------------------- |
| `order.instrument() != book instrument`| `throw std::invalid_argument`|
| `order.id()` already active            | `throw std::invalid_argument`|

Rejection leaves the book **exactly** as it was (strong exception guarantee).
The ordering of side effects makes this cheap:

1. Both validation checks run first and touch nothing.
2. The id is reserved in the `std::set` (strong guarantee: a throw here changes
   nothing).
3. The order is appended to its level, creating the level if new. If the append
   throws (only `std::bad_alloc` is possible), a level that was created solely
   for this order is erased again, then the id reservation is undone, then the
   exception propagates.

No transaction abstraction — just an ordering that fails safe plus a two-line
rollback for the one observable intermediate state (a freshly created empty
level).

## Phase 1B non-behaviour: crossed books

Because Phase 1B does not match, a buy limit above a resting ask (or vice versa)
simply rests: both orders stay in the book and the book is crossed
(`best_bid() > best_ask()`). This is a scaffold state, **not** exchange
behaviour. Phase 1C replaces `add_order`'s "always rest" with matching, after
which a crossed resting book is impossible. Tests assert the crossed state
explicitly so the intent is unmistakable.

## Consequences

- Book operations are O(log L) in the number of price levels plus O(1) amortised
  for the FIFO append; acceptable for a correctness baseline, revisited in
  Phase 2.
- The price-level container is private, so Phase 2 can benchmark and swap it
  with no change to any caller or test.
- Whole-book traversal is only available as a `const` visitor
  (`for_each_*_level`); callers that want random access use `bid_level(Price)` /
  `ask_level(Price)`. There is no level iterator type to keep stable.
- No way to remove or find-and-mutate an order yet; that is Phase 1C's problem
  and will likely add an index the active-id set does not provide.
