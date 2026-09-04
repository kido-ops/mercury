# 0006 — Invariant & correctness testing (Phase 1E)

- **Status:** accepted
- **Date:** 2026-09-04
- **Phase:** 1E

## Context

After Phase 1D the matching core can rest, match, cancel, and replace, with a
suite of isolated example tests. Phase 2 will benchmark and then replace the
baseline data structures (`std::map` price levels, `std::deque` FIFO queues,
`std::set` active ids, O(N) cancel lookup). Before that, Phase 1E builds a
**correctness oracle / regression safety net**: a small number of systematic
tests that pin down the engine's behavioural and structural invariants under
long, varied operation sequences, expressed against the *documented behaviour*
and the *public const API* — never the container internals Phase 2 will swap.

**No production code changed in Phase 1E.** One latent arithmetic concern is
documented (below) and deliberately left to a separate decision.

## Decisions

### Shared test-support layer

`backend/tests/support/` now holds the pieces the engine-level suites share:

- `book_testing.hpp` / `.cpp` — fixtures (`make`/`buy`/`sell`/`ex`, `describe`,
  `level_pairs`, `fresh`, …), the single out-of-line `PrintTo(const Execution&)`
  (previously duplicated / ODR-fragile), and the invariant helpers below.
- `reference_engine.hpp` / `.cpp` — the differential oracle.
- `sequence_harness.hpp` — the `Op` / `Script` / `apply_op` / `run` harness.

`matching_engine_test.cpp` and `cancel_replace_test.cpp` were migrated onto the
shared header; their test bodies are unchanged.

### Strengthened canonical `ExpectBookInvariants`

One helper, checked after every successful engine operation, all via the public
const API:

- every resting order carries the engine's instrument and its level's price, and
  sits on the correct side;
- every resting `OrderId` is unique across the book and the set of resting ids
  has size `order_count()` (so `active_ids_` has no stale or missing entry) and
  each is `contains()`-true;
- bid levels strictly descending, ask levels strictly ascending; no empty level;
- `PriceLevel::order_count()` and `total_quantity()` equal the actual orders and
  their quantity sum;
- `bid_level_count()` / `ask_level_count()` equal the number of levels visited by
  `for_each_*_level`;
- `best_bid()` / `best_ask()` equal the first visible level on that side and are
  present iff that side has levels;
- when both sides are non-empty, `best_bid() < best_ask()` (managed book never
  matchably crossed or locked).

This is purely additive over the Phase 1C/1D helper it replaces; every existing
call site still passes, which confirms the new clauses already held.

### `ExpectExecutionInvariants` claims only what it can observe

Given the returned executions, the submitted order, and the post-operation book,
it asserts: positive quantity; correct instrument; `maker != taker` and
`taker == incoming id`; aggressor is the incoming side; each fill is not worse
than the incoming limit; fill prices are monotone in the sweep direction;
executed total `<=` incoming quantity; and **conservation** — if the id is still
resting, its order is this op's remainder (same id/side/instrument/price) and
`executed + remainder == incoming`; otherwise `executed == incoming`.

It makes **no** claim that needs pre-operation maker state.

### `ExpectMakerTransitions` uses an explicit pre-op snapshot

`BookSnapshot` / `snapshot_book()` freeze the book (per-side FIFO lists of
`{id, price, quantity, side}`) through the public API before an operation.
`ExpectMakerTransitions(before, executions, book_after)` then checks the
properties that genuinely need that history:

- each fill price equals the maker's price in `before` (14b);
- at each price the makers touched, in first-appearance order, are a
  prefix of that level's `before` FIFO order — oldest first, none skipped (15b);
- a fully consumed maker is gone from `book_after`; a partially consumed maker is
  still the front of its (unchanged) level and reduced by *exactly* the fill (18).

The scripted / generated harness snapshots before every op and runs this helper
whenever the op matched.

### Reference oracle (`ReferenceEngine`) for differential testing

A deliberately naive, test-only re-implementation of the Phase 1C/1D semantics
(ADR 0004 + 0005) over flat `std::vector` sides with linear scans and an explicit
arrival-sequence counter for FIFO — the *opposite* data-structure choices to
production, so it cannot share a `std::map` / `std::deque` / `std::set`
bookkeeping bug. It mirrors `process` / `cancel` / `replace` and exposes the same
inspection surface plus a `describe()` string byte-identical to the one built
from `OrderBook`.

**Guard against "the oracle reproduces the same bug":** `sequence_test.cpp`
begins with seven anchor scenarios whose executions and final book are
hand-written (several lifted from `matching_engine_test.cpp`). The oracle must
reproduce those exactly before it is trusted as a comparator anywhere else. Its
maintenance cost is one edit per future *semantic* change; container swaps do not
touch it.

### Scripted scenarios and fixed-seed generated differential testing

`sequence_harness.hpp` runs an `Op` script through the engine and the oracle in
lockstep; after every op it checks execution equality, `ExpectBookInvariants`,
`expect_engines_agree`, and (when the op matched) `ExpectExecutionInvariants` +
`ExpectMakerTransitions`.

- `sequence_test.cpp`: the seven anchors, eight longer hand-written scenarios
  (deep multi-level sweep, cancellation storms, replace storms, price-move /
  crossing replaces, id reuse, alternating aggressors, one-sided churn, all-one-
  price), and a canonical reusable replay test.
- `generated_test.cpp`: a deterministic generator (`std::mt19937_64`, seeds
  `{1, 2, 42, 1337, 2024}`, ~1000 ops each; seed 2024 pins prices near
  `INT64_MAX`). Process ops always use a fresh id; cancels/replaces target an
  observed resting id (sometimes a deliberate miss); replace covers all five
  sub-cases. Invariants + oracle agreement are checked after every generated op,
  then the recorded script is replayed into a fresh pair and compared. No new
  dependency; no fuzzing framework.

Initial workload is intentionally modest. Measured runtime (release build) is
~0.01 s per seed; there is ample headroom to raise the op count in a later
change if wanted — routine CI usability and coverage rank above a large count.

### Arithmetic — one flagged, unfixed concern

`Price` is only ever compared, never combined, so no price overflow is possible.
The matching residual (`remaining -= fill`) decreases monotonically to exactly 0;
`Order::with_reduced_quantity` re-validates its argument; a `Quantity{0}` is
never constructed. All safe.

**`PriceLevel::total_quantity()` sums `int64` order quantities with no cap.** With
`k` orders of magnitude `m` it overflows once `k·m > INT64_MAX (~9.2e18)` —
reachable only by stacking many very large orders at one price via `add_order`,
and not a violation of any documented contract (`Quantity` may be up to
`INT64_MAX`; a level's order count is unbounded). Fixing it (a documented cap, a
checked/saturating sum, or a wider accumulator) is a production design change and
is **out of scope for Phase 1E**. Phase 1E instead: records this here; keeps every
test magnitude many orders of magnitude below the ceiling; and adds one explicit
"large but safe" test (`10 × 1e14 == 1e15`) that runs under UBSan. If a future
change makes the UBSan signed-overflow trap fire here, that is the signal to have
the cap conversation.

### Sanitizers — no new configuration

The existing ASan + UBSan CI job (Debug, `-fno-sanitize-recover=all`,
`detect_leaks=1`) already covers the test binary. The Phase 1E long and generated
sequences are ordinary `mercury_core_tests` cases, so they run under it
automatically — that added state coverage *is* the improvement. No new build
option, no new sanitizer flag, and no production assertion hook: the strengthened
`ExpectBookInvariants` verifies the same properties from outside via the public
API.

## How this protects Phase 2

| Phase 2 change | Caught by |
|---|---|
| `std::map` levels → array / hash+heap / B-tree | level ordering, `best_*` ⇔ first level, level-count agreement after every op; multi-level sweep scenarios; oracle `describe()` equality over generated sequences |
| `std::deque` FIFO → ring buffer / list / vector | `ExpectMakerTransitions` (maker fill price, FIFO victim order vs snapshot, partial maker stays at front reduced exactly); FIFO scenarios; oracle FIFO comparison per op |
| `std::set` active ids → hash set / bitset / intrusive | unique-resting-id ⇔ `order_count` and `contains` agreement after every op; id-reuse scenarios; generated cancel hit/miss mix |
| O(N) cancel lookup → location index | per-op oracle cross-check of the exact resting state after cancels and price-move replaces through deep books; generated replace storm; count/level drift caught on the offending op |

Every assertion targets documented behaviour through the public const API, so the
suite specifies *behaviour*, not the current container implementation.

## Consequences

- Test count rose from 113 to 152 (7 anchors, ~14 invariant/edge, 10 scenarios +
  2 replay, 5 generated). All 113 pre-existing tests are behaviourally unchanged.
- There is now a second, independent implementation of the matching semantics to
  keep in step on any future *semantic* change (rare; noted above).
- `total_quantity()`'s unbounded accumulation is on record; deciding whether it
  needs a bound is deferred, not forgotten.
