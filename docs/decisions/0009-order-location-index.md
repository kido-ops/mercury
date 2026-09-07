# 0009 — Order location index (Phase 2C)

- **Status:** accepted
- **Date:** 2026-09-05
- **Phase:** 2C

## Context

Phase 1D (`docs/decisions/0005-cancel-replace.md`) deliberately shipped
cancel/replace with no location index: `OrderBook` locates an order by a
linear scan across price levels and, within a level, a linear scan of its
`std::deque<Order>`, with `active_ids_` (a `std::set<OrderId>`) giving only an
O(log N) fast negative. That ADR named this "the honest baseline" and left a
location index to Phase 2, "to be justified by a benchmark rather than
assumed."

Phase 2A (`docs/decisions/0007-baseline-benchmarks.md`) built the benchmark
suite; Phase 2B (`docs/decisions/0008-profiling-findings.md`) profiled it with
gprof (no `perf`/`valgrind` available) and confirmed, by exact call count, two
redundancies on top of the expected O(N) scan:

- **H1**: `replace()` always calls `find_resting` to read the order, then —
  for every case but a true no-op — a second function does its *own*
  independent scan to mutate (`Downsize`: 2 scans; `Upsize`/
  `MoveNonCrossing`/`MoveCrossing`: 3 scan-equivalent passes).
- **H2**: `remove_resting`'s `scan_remove_impl` does a found-check loop, then
  `PriceLevel::remove` re-scans the same level from scratch via its own
  `find_if` — a literal double scan.
- **H3** (smaller, secondary): the sweep loop calls `best_ask()`/`best_bid()`
  (`std::map::begin()`) then immediately `ask_level()`/`bid_level()`
  (`std::map::find()`) for the same key — a redundant second lookup. Measured
  as a small effect (0.04–0.07s of sampled time vs. 0.14s for the refill step
  at L=256), not the primary target.

ADR 0008 ranked a location index as the leading Phase 2C candidate, "supported
by exact call-count evidence (H1, H2) rather than assumed."

## A load-bearing detail of the evidence itself

`cancel_benchmark.cpp` and `replace_benchmark.cpp` construct **one single
price level holding all `depth` orders** (`seed_flat_level`) and target a
specific position within that one level (`Cancel_Early/Middle/Late`,
`Replace_*`'s "last-inserted, worst-case lookup position"). There is exactly
one price level in these fixtures. This collapses the usual
across-levels/within-a-level distinction: in this construction, the number of
orders in the one level (K) equals the book depth (N). Any design that only
speeds up *finding the level* and still linearly scans *within* it inherits
the full O(N) cost on exactly the benchmarks that constitute the documented
evidence. This fact drove the design comparison below and is why a
`{Side, Price}`-only locator was rejected (see "Rejected alternatives").

## Decisions

### Location index: `OrderId -> {Side, Price, iterator}`

`OrderBook` gained a private nested type and member:

```cpp
struct OrderLocation {
  Side side;
  Price price;
  PriceLevel::iterator it; // std::list<Order>::iterator
};
std::map<OrderId, OrderLocation> locations_;
```

`locations_` replaces `active_ids_` (`std::set<OrderId>`) outright — one
structure is both the duplicate-id/`contains()` membership check and the
location index, rather than two structures kept in sync. `find_resting`,
`remove_resting`, and `reduce_resting` now do one `locations_.find(id)`
(O(log N)) and act directly through the stored iterator — no scan, in any
case, ever.

### `PriceLevel`'s storage: `std::deque<Order>` → `std::list<Order>`

This is the part of the design that isn't free, and is discussed in detail
below. `PriceLevel::append()` now returns the iterator to the new node; the
by-id `remove(OrderId)`/`reduce(OrderId, qty)` methods (which did their own
linear scan) are retired and replaced by iterator-taking
`remove_at(iterator)`/`reduce_at(iterator, quantity)`, which OrderBook calls
with the handle already in hand from `locations_`.

### Iterator/reference validity reasoning

ADR 0005 already rejected `unordered_map<OrderId, std::deque<Order>::iterator>`
on record: *"A `std::deque` middle `erase` invalidates every iterator and
reference for that deque, and `push_back`/`push_front` invalidate every
iterator."* This is confirmed by the standard's own guarantees, not just
prose: `std::deque::erase` "invalidates iterators and references at or after
the point of the erase," so cancelling one order in the middle of a FIFO
level would invalidate every survivor's iterator *and* pointer/reference in
that same level — there is no way to keep a long-lived per-order handle into
a `std::deque` across an interior cancel. `std::list`, by contrast,
guarantees `erase(it)` invalidates only `it` itself; every other iterator and
reference into the list — including into any other price level entirely —
is untouched. This is the one property this design needs and the reason the
container had to change:

| Event | `std::list<Order>::iterator` handle |
|---|---|
| `append()` to the same level | Unaffected: `push_back` invalidates no existing iterator/reference |
| `erase()` elsewhere in the same level | Unaffected: only the erased node's own iterator dies |
| Insertion/removal of a *different* price level | Unaffected: an unrelated `std::map<Price, PriceLevel>` entry; `std::map` never invalidates iterators/references to elements it doesn't erase |
| Matching consuming the front (`pop_front`) | Unaffected for every other order; only the popped order's own iterator dies (it's being removed anyway) |

`PriceLevel::iterator` is a `private` type alias (declared ahead of the
public section specifically so `append()`'s return type can name it — a
member function's return type is resolved at the point it's parsed, not
deferred to a complete-class context). Only `OrderBook` (`friend`) may hold
one; it never appears in any public signature.

### Complexity (before -> after)

| Operation | Before | After |
|---|---|---|
| Rest (new/existing level) | O(log #levels) | O(log #levels) + O(log N) for the index insert — same class, one more log-N map op |
| Cancel | O(N) (up to 1 full linear scan) | O(log N), zero scans |
| Replace (all five cases) | O(N) (1–3 scan-equivalent passes, H1/H2) | O(log N), zero scans |
| Sweep (matching loop) | O(#levels touched) with one redundant `std::map::find` per level (H3) | Same complexity class; H3's redundant lookup removed via `best_bid_level()`/`best_ask_level()`, which return `{price, level}` from a single `begin()` |

"O(N) global scan removed from cancellation/replacement lookup" is the
complexity claim actually implied by the code; nothing stronger is claimed.

### Memory / allocation

`std::list<Order>` costs one heap allocation per node (~`sizeof(Order)` (32B)
+ 2 pointers ≈ 48B, allocated/freed individually) versus `std::deque`'s
chunked, amortized storage. `locations_` (a `std::map<OrderId, OrderLocation>`)
is modestly larger per entry than the old `active_ids_` (`std::set<OrderId>`)
it replaces — it carries `Side` + `Price` + one iterator per node instead of
just the `OrderId` key — at the same O(log N) tree depth.

### Exception safety

`add_order`'s per-side helper (`insert_into_side`) tracks whether `append()`
succeeded (via `std::optional<PriceLevel::iterator>`) before attempting
`locations_.emplace()`; if the index insert throws, the just-appended list
node is rolled back (`level.remove_at`), and a newly-created, now-empty price
level is erased — the same rollback discipline the Phase 1B code already
used for level creation, extended one step to cover the index. `cancel()` and
the same-price fast paths remain `noexcept`.

### Correctness risk / new invariant

A location index can silently desynchronize from the book it indexes — wrong
side, wrong price, or a handle pointing at a different node than the one it
claims to. None of the existing invariant checks (`ExpectBookInvariants` and
friends, all expressed through `OrderBook`'s public API) could see
`locations_` at all. A new check, `test_support::assert_index_consistent(book)`,
was added as a `friend` of `OrderBook` (forward-declared in `order_book.hpp`,
`namespace mercury::test_support`) specifically so this seam doesn't require
exposing index internals publicly. It checks both directions: every
`locations_` entry names a real level whose indexed node really is that id at
that side/price, and every order actually resting in a level (found by
walking levels, not the index) has a matching `locations_` entry whose
iterator is pointer-identical to the node just visited, with a total-count
check that catches a stale extra entry either direction alone would miss. It
lives in `backend/tests/support/book_testing.hpp` and is called from
`ExpectBookInvariants`, so every existing call site across the whole test
suite checks index consistency for free; eleven targeted tests in
`backend/tests/order_location_index_test.cpp` additionally call it directly
after each mutation for a tighter failure signal.

## Rejected alternatives

### `OrderId -> {Side, Price}` only (deque unchanged)

This is ADR 0005's own previously-deferred "alternative 1," revisited with
Phase 2B's evidence in hand. It would find the correct level in O(log
#levels), then still linearly scan that level's `std::deque<Order>` by id —
O(K). Per the "load-bearing detail" above, K=N on the exact fixtures behind
the 20–73x number this phase reports, so **this design retains
approximately the current O(N) cost on `Cancel_Middle`, `Cancel_Late`, and
all four mutating `Replace_*` benchmarks** — it does not address the measured
bottleneck (H1, H2 were themselves measured on this same one-level fixture,
so the evidence is within-level-scan evidence, not across-level). It would
help a different, currently unmeasured workload shape (many distinct shallow
levels) and would fully avoid this phase's `Rest_SamePrice`/`Sweep`
regression (unaffected `PriceLevel` storage), at zero iterator-safety cost
(plain values, nothing to invalidate) and lower implementation complexity.
Rejected because it does not solve the documented problem, not because it is
unsafe or complex.

### `unordered_map<OrderId, std::deque<Order>::iterator>`

Rejected on record already in ADR 0005 and reconfirmed here: `std::deque`
cannot give a handle that survives an interior `erase`, which is exactly
cancel's use case.

### Slot map / intrusive free-list index over a contiguous array

Would give an O(1) handle without `std::list`'s per-node allocation
(elements in one amortized-growth array; erase unlinks via intrusive
`next`/`prev` indices onto a free list). Explicitly out of scope for this
phase: it requires a custom iteration type (the public `begin()`/`end()`
currently just forward to the underlying container's iterators), materially
more implementation surface, and was excluded by the phase brief unless a
simpler alternative is clearly insufficient. The `{Side, Price}`-only design
*is* clearly insufficient (previous section) — but rather than reach for a
slot map, this phase accepts the measured `std::list` trade-off, which is
simple and already fully verified.

### Tombstoning (lazy delete) over `std::deque`

Considered during discussion: mark-cancelled-in-place and only ever
physically `pop_front` (the one `std::deque` operation that invalidates only
the popped element's own iterator), which would give a stable handle without
list's per-node allocation. Rejected: it needs a live-vs-raw order count, a
filtering iterator or a public API change to skip tombstones, and — the
disqualifying issue — periodic compaction once tombstones accumulate, and
compaction rebuilds the deque, invalidating every stored handle at once and
reintroducing the reindexing problem this phase exists to remove, just
deferred. This is materially more machinery than a slot map, not less; it
does not clear the "simple alternative" bar either.

### Custom allocator / memory pool / lock-free structure

Out of scope per the phase brief regardless of evidence.

## Benchmark results

Methodology matches Phase 2A exactly (RelWithDebInfo, `UseManualTime()`,
`--benchmark_repetitions=5 --benchmark_report_aggregates_only=true`,
`Iterations(64)` where the fixture rebuild scales with book size). Both runs
were taken on this same machine, back to back, via `git stash`/`stash pop`
around the production diff — before = the pre-Phase-2C committed code,
after = this ADR's design. **The Phase 2A numbers recorded in ADR 0007/0008
remain the historical baseline and are not overwritten here**; a fresh
before-run was taken for this exact comparison because of the WSL2 shared-host
noise both of those ADRs already document, so this table is the primary A/B
evidence, reported separately from (and consistent in spirit with) the
original Phase 2A figures.

| Benchmark | Before (mean) | After (mean) | Δ | Clearly beyond run noise? |
|---|---:|---:|---:|---|
| `Cancel_Middle` @10,000 | 29,556 ns | 1,254 ns | **−95.8%** | Yes, by a wide margin |
| `Cancel_Late` @10,000 | 24,737 ns | 1,182 ns | **−95.2%** | Yes, by a wide margin |
| `Replace_Downsize` @10,000 | 26,127 ns | 359 ns | **−98.6%** | Yes, by a wide margin |
| `Replace_Upsize` @10,000 | 42,984 ns | 1,379 ns | **−96.8%** | Yes, by a wide margin |
| `Replace_MoveNonCrossing` @10,000 | 41,565 ns | 1,800 ns | **−95.7%** | Yes, by a wide margin |
| `Replace_MoveCrossing` @10,000 | 45,366 ns | 2,066 ns | **−95.4%** | Yes, by a wide margin |
| `Cancel_Early` @10,000 | 1,419 ns | 1,386 ns | −2.3% | No — within noise |
| `Cancel_Missing` @10,000 | 150 ns | 193 ns | +28.7% | Small absolute (43 ns); larger `locations_` node than the old bare-`OrderId` set, same O(log N) depth |
| `Rest_Empty` | 95.5 ns | 93.8 ns | −1.8% | No — within noise |
| `Rest_SamePrice` @10,000 | 601 ns | 806 ns | **+34.1%** | Yes (~1.4x combined stddev) — real |
| `Rest_NewLevel` @10,000 | 845 ns | 417 ns | −50.7% | **No** — before's own CV is 88%; not a confirmed improvement either way |
| `ExactMatch` | 110 ns | 114 ns | +3.6% | No — within noise |
| `PartialMaker` | 68.3 ns | 83.4 ns | **+22.1%** | Yes (~2.2x combined stddev) despite small absolute size (15 ns) |
| `PartialTaker` | 174 ns | 183 ns | +5.2% | No — within noise |
| `Sweep` @64 | 7,125 ns | 9,531 ns | +33.8% | Marginal alone; consistent direction/magnitude at L=4, 64, 256 |
| `Sweep` @256 | 30,942 ns | 46,675 ns | **+50.9%** | Marginal alone; same cross-size pattern |
| `MixedWorkload` @500 | 46,638 ns | 46,769 ns | +0.3% | No — flat |
| `MixedWorkload` @2000 | 421,226 ns | 343,164 ns | **−18.5%** | Yes (~1.4x combined stddev) |
| `MixedWorkload` @5000 | 1,184,643 ns | 1,003,634 ns | **−15.3%** | Yes (~1.6x combined stddev) |

Full aggregated Google Benchmark JSON for both runs is preserved at
`bench-results/before.json` and `bench-results/after.json`.

### Reading the trade-off honestly

This is **not** an across-the-board improvement:

- **Cancel/replace at depth 10,000 improve dramatically** — 20.9x to 72.8x,
  exactly the target of this phase, and the complexity-class argument (O(N)
  scan removed) is directly supported by the measurement.
- **`Rest_SamePrice` and `Sweep` regress materially** (34% and 34–51%
  respectively) — the mechanism is `std::list`'s per-node heap
  allocation/deallocation on every `push_back`/`pop_front`, replacing
  `std::deque`'s amortized chunked storage. This is the single documented
  cause; **no cache-locality, branch-prediction, or other hardware-level
  claim is made**, since no hardware performance counters are available in
  this environment (consistent with ADR 0008).
- At `Sweep`@64/256 the *after* run's CV (28–32%) is also several times
  higher than *before*'s (6–10%) — allocator-driven variance, not just a
  slower mean. Worth flagging against CLAUDE.md's priority #2
  (Determinism), separate from the mean-latency regression.
- **`PartialMaker` also shows a measurable regression** (+22.1%, small in
  absolute terms at 15 ns but larger than its combined run-to-run noise);
  `ExactMatch` and `PartialTaker` show similar small increases that are
  *not* distinguishable from run-to-run noise on this shared/virtualized
  host (a caveat ADR 0007/0008 already document).
- **Larger `MixedWorkload` cases improve overall** (−15.3% to −18.5% at 2,000
  and 5,000 ops) — a realistic mixed script is cancel/replace-heavy relative
  to the adversarial all-singleton-levels sweep, so the net effect on the one
  composite, closest-to-realistic benchmark here is positive.

The regression was measured, not hidden, and was the deciding factor in an
explicit design review before this ADR was written: `deque + {Side,Price}`
was evaluated as a way to avoid it and rejected because it does not solve the
documented problem (see "Rejected alternatives").

## Known limitations

- `PriceLevel::total_quantity()`'s documented unbounded-`int64`-accumulation
  caveat (ADR 0006) is unchanged by this phase.
- No hardware performance counters were available to attribute the
  `Rest_SamePrice`/`Sweep` regression beyond the allocation-pattern argument
  made above; that argument is mechanistic (deque vs. list container
  semantics), not a profiled cache/branch measurement.

## Consequences

- `OrderBook::find_resting`/`remove_resting`/`reduce_resting` are O(log N)
  with zero linear scans, for every case.
- `PriceLevel`'s FIFO storage is `std::list<Order>`, not `std::deque<Order>`;
  `PriceLevel::const_iterator` is now `std::list<Order>::const_iterator`
  (still an opaque alias to callers — no caller spells the concrete type).
  This is a container choice future phases should not casually change back
  without re-running this same benchmark set, since it is now load-bearing
  for cancel/replace performance.
- `active_ids_` no longer exists; `OrderBook::contains()` is backed by
  `locations_`.
- Public API of `OrderBook`, `MatchingEngine`, and `Execution` is unchanged.
- All FIFO/priority semantics, matching order, replace fast/general path
  split, and OrderId-reuse-after-full-removal are behaviorally identical to
  Phase 1D/1E — verified by the full pre-existing 152-test suite passing
  unmodified, plus 11 new targeted index-invariant tests, under normal,
  ASan, and UBSan builds.
- `Rest_SamePrice` and `Sweep` are measurably, materially slower at scale,
  and this is an accepted, evidence-based trade-off for this phase, not an
  oversight.
