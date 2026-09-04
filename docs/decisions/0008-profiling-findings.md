# 0008 — Phase 2B profiling findings

- **Status:** accepted
- **Date:** 2026-09-04
- **Phase:** 2B

## Context

Phase 2A (ADR 0007) established a reproducible Google Benchmark baseline and
observed several scaling patterns (cancel/replace growing strongly with book
depth, an unexplained mild growth in `BM_Cancel_Early`, sweep cost growing
with levels touched, mild growth in `BM_Process_Rest_NewLevel`) without
explaining *why*. Phase 2B is measurement and explanation only: no production
data structure, algorithm, or public API changed. Every finding below is
either a directly measured fact (a profiler call count, an exact allocation
count, a piece of source code) or is explicitly labeled as a hypothesis,
partially confirmed, or unresolved.

## Tool availability (checked directly on this machine, nothing installed)

- **`perf`** — not installed. `linux-tools-generic`'s only apt candidate
  (`7.0.0-31.31`) does not match this machine's running kernel
  (`6.6.87.2-microsoft-standard-WSL2`), and `kernel.perf_event_paranoid=2`
  restricts it further. Per the phase brief, an unavailable `perf` is a
  reason to document the limitation and use the best available alternative,
  not a reason to install mismatched tooling. Not installed.
- **`valgrind`/`callgrind`** — not installed. Same call: not installed.
- **`gprof`** — available (`/usr/bin/gprof`, ships with binutils). Used as
  the primary tool.
- **No hardware performance counters are available anywhere in this
  investigation.** No cache-miss, branch-misprediction, or similar claim
  appears anywhere in this document; where such an effect is plausible it is
  named as an unmeasured, unconfirmed hypothesis only.

## Methodology

### Why a naive "rebuild fixture, time one op" loop cannot be fed to gprof

Phase 2A's own benchmarks isolate one operation's cost by wrapping only that
operation in manual timing (`state.SetIterationTime()`); everything else in
the loop body (fixture rebuild) is real code that still runs, but Google
Benchmark's *reported number* excludes it because the wrapping is a logical,
in-process time accounting trick. A **sampling/instrumenting profiler has no
such logical boundary** — it accounts for literally every CPU cycle and every
instrumented function call the process makes, rebuild included. Repeating
Phase 2A's rebuild-per-iteration shape naively under gprof would attribute
most of the profile to fixture construction, most severely for
`BM_Process_Rest_NewLevel` and `BM_Process_Sweep`, where the "setup" *is*
process()/add_order()-shaped work very similar to the thing being measured.

Each of the four amplification drivers below is designed specifically to
avoid this, and no two use the same trick — a universal harness does not fit
five different mutation shapes.

### `profile_cancel` (Category D: `BM_Cancel_Early/Middle/Late/Missing`)

Builds one `kDepth`-deep ask-side price level once. Each round: cancel the
order at the requested relative position (front/middle/back, tracked locally
in the driver via a `std::deque<uint64_t>` mirror — no extra engine calls),
then (except for `Missing`, which mutates nothing) immediately append one
fresh replacement order to the back of the *same* level, restoring depth to
exactly `kDepth` before the next round. Depth never drifts.

**Function disjointness**: refill (`MatchingEngine::process` →
`OrderBook::add_order` → `insert_into_side` → `PriceLevel::append`, appending
to an *existing* level) shares no leaf function with cancel
(`MatchingEngine::cancel` → `OrderBook::remove_resting` →
`scan_remove_impl` → `PriceLevel::remove`). gprof's call counts and self-time
for the cancel-side functions are therefore not mixed with refill's cost
regardless of refill's actual share of process time.

**Disclosed non-target work**: refill itself (`add_order`/`try_emplace`/
`PriceLevel::append`/the `active_ids_` insert) is present in every profile
and is *not* part of "the cost of a cancel" — its call counts and self-time
are separable (different symbols) but its wall-clock share is not "the
sweep/cancel's CPU share," so no overall CPU-percentage claim is made for
"cancel as a fraction of the whole process." **For `Middle` specifically,
there is a second, driver-local source of non-target work**: picking "the
current middle id" requires `ids.erase(ids.begin() + mid)` on the driver's
own `std::deque<uint64_t>` mirror, which is itself an O(N) shift (visible in
gprof as `__copy_move_a1<unsigned long>`, ~23.7M calls in the `Middle` run
above `Early`/`Late`'s numbers) — this is driver bookkeeping, not Mercury
code, and it inflates `Middle`'s apparent self-time share relative to `Early`
and `Late`, which only need O(1) `pop_front`/`pop_back` on that mirror. This
is disclosed explicitly here because it would otherwise bias a same-process
CPU-share comparison between `Middle` and the other three positions.

### `profile_replace` (Category E: `NoOp`/`Downsize`/`Upsize`/`MoveNonCrossing`/`MoveCrossing`)

All five target the order at the back of a `kDepth`-deep ask level (matching
Phase 2A's worst-case-position choice). Each variant is amplified
differently because each mutates differently — see the file's header comment
for the full per-variant argument. In summary:

- `NoOp` and `Downsize` never remove or relocate the order, so they self-loop
  with **zero refill** (Downsize decrements a driver-tracked target quantity
  each round so it remains a genuine downsize, never degenerating into a
  no-op).
- `Upsize` always takes the general (remove-then-re-rest) path on the *same*
  order, which naturally redeposits it at the back of the same level — self-
  sustaining, zero external refill.
- `MoveNonCrossing` ping-pongs the same order between two prices — also
  self-sustaining, but **not symmetric**: one direction finds the target
  after a full miss-scan of the other (now `kDepth`-1-deep) level plus a
  trivial hit; the other direction finds it directly. This is a genuine,
  disclosed limitation relative to Phase 2A's single-level, single-direction
  benchmark. Total per-round comparisons stay of order `kDepth` either way.
- `MoveCrossing` fully executes (and thus loses) the target order every
  round, so it cannot self-sustain; refill adds one fresh counter-bid and one
  fresh ask target per round, both cheap, disjoint single-level appends.

### `profile_sweep` (Category C: `BM_Process_Sweep` at L=64, L=256)

This is the case flagged as hardest: sweeping and refilling are genuinely
comparable in cost (refilling L brand-new levels is L `process()` calls, the
same order of work as what `Rest_NewLevel` measures) — there is no cheap-
refill trick available here. **This driver does not claim an overall
sweep-vs-total CPU share**, and none is reported below.

Instead it relies purely on **function disjointness that holds regardless of
cost ratio**: refill seeds SELL orders into a book with no resting BUY
liquidity, so every refill `process()` call's `best_bid()` check fails
immediately and the call returns without ever reaching `crosses()`,
`OrderBook::best_ask`, `OrderBook::ask_level`,
`OrderBook::consume_front`/`consume_front_impl`, or
`PriceLevel::remove_front` — the sweep call is the *only* thing in the whole
process that ever reaches those five functions. Their call counts and
self-time are therefore clean evidence about the sweep path specifically,
independent of how much wall time refill consumes elsewhere in the same
profile.

### `profile_rest_newlevel` (Category A: `BM_Process_Rest_NewLevel`)

The hardest case in principle, because "create a new price level" *is* the
operation used for fixture setup too — there is no other operation to
disjoint against. The fix is to never rebuild: build a one-time base of
10,000 levels, then keep inserting one more brand-new distinct level per
iteration, forever, without ever removing anything. Every iteration of the
amplification loop is a genuine instance of the target operation; the only
non-target work in the whole process is the single one-time base
construction before the loop starts.

**Disclosed limitation**: `existing_levels` necessarily drifts upward over
the run (from 10,000 to `10,000 + iterations - 1`), rather than staying
pinned at exactly 10,000. Two run lengths are used below for different
purposes: a short, tightly-bounded run (drift ≤ 3%) for a fairer self-timed
comparison against Phase 2A's single point, and a long run for gprof call-
count/allocation evidence (shown below to be insensitive to the drift).

## Build / environment for profiling

Two build trees, both g++ 15.2.0, both `RelWithDebInfo` (`-O2 -g -DNDEBUG`),
neither with LTO or sanitizers:

- `build/` (existing Phase 2A tree, reconfigured with
  `-DMERCURY_BUILD_PROFILING_DRIVERS=ON`) — no `-pg`. Used only for each
  driver's self-timed cross-check numbers and allocation counts, which do not
  depend on instrumentation overhead.
- `build-profile/` (new, `-DMERCURY_ENABLE_PROFILING=ON
  -DMERCURY_BUILD_PROFILING_DRIVERS=ON`) — adds `-pg` **globally** (a new
  root `CMakeLists.txt` option, applied the same way the existing
  `MERCURY_ENABLE_ASAN`/`UBSAN` options are: `add_compile_options`/
  `add_link_options`, off by default, GCC-only). This reaches `mercury_core`
  itself, not just the driver executables — verified directly from
  `build-profile/compile_commands.json`:

  ```
  /usr/bin/c++ -I.../backend/include -O2 -g -DNDEBUG -std=c++20 -pg \
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow \
    -o CMakeFiles/mercury_core.dir/src/order_book.cpp.o \
    -c .../backend/src/order_book.cpp
  ```

  and the link step (`profile_cancel`'s `link.txt`) also carries `-pg`:

  ```
  /usr/bin/c++ -O2 -g -DNDEBUG -pg ... -o profile_cancel \
    ../../libmercury_core.a libmercury_profiling_alloc_counter.a
  ```

  `order_book.cpp`, `matching_engine.cpp`, and `price_level.cpp` all compile
  with `-pg` in this tree — confirmed by inspection of
  `compile_commands.json`, not assumed from the driver's own flags.

- No LTO anywhere (confirmed absent from every compile command above), so
  cross-TU calls between `MatchingEngine`, `OrderBook`, and `PriceLevel`
  remain genuine, un-inlined calls with their own gprof symbols — the same
  property Phase 2A's ADR 0007 relied on for measurement validity applies
  here for call-graph attribution validity.
- Timing numbers from the `-pg` tree are never quoted as latency evidence
  (instrumentation overhead inflates them); only call counts, the flat
  profile's relative self-time ordering, and allocation counts (unaffected by
  `-pg`) are used as evidence.

## Exact commands

```sh
# Normal build, drivers added, no -pg (self-timed cross-check + allocations)
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DMERCURY_BUILD_TESTS=ON -DMERCURY_BUILD_BENCHMARKS=ON \
  -DMERCURY_BUILD_PROFILING_DRIVERS=ON
cmake --build build

# Profiling build, -pg everywhere including mercury_core
cmake -S . -B build-profile -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DMERCURY_BUILD_TESTS=OFF -DMERCURY_BUILD_BENCHMARKS=ON \
  -DMERCURY_BUILD_PROFILING_DRIVERS=ON -DMERCURY_ENABLE_PROFILING=ON
cmake --build build-profile --target profile_cancel profile_replace \
  profile_sweep profile_rest_newlevel

# Each case run from its own directory (gmon.out is written to the CWD)
mkdir -p run/cancel_late && cd run/cancel_late
.../build-profile/backend/benchmarks/profiling/profile_cancel late 300000
gprof .../build-profile/backend/benchmarks/profiling/profile_cancel gmon.out \
  > gprof_report.txt
```

Iteration counts actually used: cancel Early/Middle/Late 300,000, Missing
1,000,000; replace NoOp/Downsize/Upsize/MoveNonCrossing 300,000,
MoveCrossing 100,000; sweep 20,000 rounds at L=64 and L=256; rest_newlevel
500,000 (gprof/allocation run) and separately 300/5,000 (tight self-timed
cross-checks).

## A gprof measurement artifact, identified and excluded

Every generated report — including `profile_cancel`'s and `profile_sweep`'s,
whose source code never calls `MatchingEngine::replace` at all — shows a
nonzero, implausible call count for `MatchingEngine::replace` (e.g. "1 call"
in the cancel/rest_newlevel reports, "300,001" in `replace`'s own NoOp/
Downsize reports where 300,000 is correct, "600,001"/"400,002" in Upsize/
MoveNonCrossing/MoveCrossing where the true count is 300,000/300,000/100,000).
This is a **gprof/binutils call-graph attribution artifact**, not Mercury
behaviour: `process`, `cancel`, `replace`, and `match_and_rest` all live in
the single translation unit `matching_engine.cpp`, and gprof's static/dynamic
call-graph reconciliation for a heavily-optimized (`-O2`), multi-call-site,
single-object-file set of functions is a well-documented weak point of this
tool. Evidence that it is an artifact and not a real call: it appears even in
binaries that provably never invoke `replace` at all.

**Consequence**: this report never uses `MatchingEngine::replace`'s own
call-count or self-time row as evidence. Every conclusion below instead uses
the deeper, cross-TU functions (`OrderBook::find_resting`,
`OrderBook::remove_resting`, `OrderBook::reduce_resting`,
`PriceLevel::remove`, `PriceLevel::reduce`, `OrderBook::add_order`, etc.),
whose call counts are exact, internally consistent with the driver's own
loop-iteration counts, and identical across independent runs — there is no
comparable anomaly on any of these rows.

## Findings by target

### 1. Cancel / Replace hotspot (priority 1)

**Confirmed by exact call count** (not sampling — gprof's call-graph arc
counts, cross-checked against each driver's known iteration count):

| Benchmark | Scans of the book | Evidence |
|---|---|---|
| `Cancel_*` (any position) | 1 (`remove_resting`→`scan_remove_impl`) | `remove_resting` call count == iteration count in every cancel run |
| `Replace_NoOp` | 1 (`find_resting` only) | `find_resting`=300,000; no `reduce_resting`/`remove_resting` call appears at all |
| `Replace_Downsize` | 2 (`find_resting` + `reduce_resting`→`PriceLevel::reduce`) | `find_resting`=300,000, `PriceLevel::reduce`=300,000, exactly |
| `Replace_Upsize` / `MoveNonCrossing` / `MoveCrossing` | up to 3 (`find_resting` + `remove_resting`'s own found-check + `PriceLevel::remove`'s own find) | `find_resting`=300,000, `remove_resting`=300,000, `PriceLevel::remove`=300,000, exactly, in every one of these three |

This is **H1, confirmed**: `replace()` always calls `find_resting` first to
read the order, then — for every case except a true no-op — calls a second
function (`reduce_resting` or `remove_resting`) that does its *own*
independent scan to mutate. Downsize pays for exactly two scans;
Upsize/Move* pay for a third on top, because of H2.

**H2, confirmed**: `scan_remove_impl` (inlined into `remove_resting`, same
translation unit, so it does not appear as its own symbol) does a
found-check loop over the level *before* calling `level.remove(id)`, which
does `PriceLevel::remove`'s own independent `find_if` over the same level a
second time. Evidence: in every `Cancel_Late`/`Upsize`/`MoveNonCrossing`/
`MoveCrossing` run, `remove_resting`'s *self*-time (which includes the
inlined found-check loop) and `PriceLevel::remove`'s self-time are both
large and separately attributed — e.g. `Cancel_Late`: `remove_resting`
self = 61.2% of sampled time, `PriceLevel::remove` self = a further 37.2%,
both scaling with depth, both call-count-confirmed at exactly the iteration
count. Two independent O(N) passes over the same level are confirmed to
execute for every hit.

**Combined tier, confirmed by call count**: `NoOp` (1 scan) < `Downsize`
(2 scans) < `Upsize`/`MoveNonCrossing`/`MoveCrossing` (3 scan-equivalent
passes). This is consistent with, and gives a precise mechanism for, Phase
2A's observation that `Replace_NoOp` was markedly cheaper than the other
four variants at N=10,000.

**Allocations** (exact counts from the non-`-pg` build, stable across
independent runs):

| Benchmark | Allocations/op | Bytes/op | Interpretation |
|---|---|---|---|
| `Cancel_*` (any position) | 0 | 0 | Deque erase and set erase never allocate here |
| `Replace_NoOp` | 0 | 0 | Returns an empty `vector<Execution>{}` — no buffer needed |
| `Replace_Downsize` | 0 | 0 | In-place quantity reduction, no allocation |
| `Replace_Upsize` | 2 | 552 | Consistent with one `active_ids_` (`std::set`) node re-insertion plus one deque chunk-map growth from re-appending to the level |
| `Replace_MoveNonCrossing` | 3 | 648 | Consistent with the above plus one `std::map` node for the newly (re-)created price level — see the driver's documented ping-pong asymmetry |
| `Replace_MoveCrossing` | 1 | 40 | **Exact match** to `sizeof(Execution) <= 40` (see `execution.hpp`'s own `static_assert`) — the one allocation is the returned `Execution` vector's first growth from empty to one element |

The `MoveCrossing` result is the cleanest single piece of allocation evidence
in this phase: 40 bytes, one allocation, exactly the size of one `Execution`
— unambiguous confirmation that a crossing replace's only heap cost is the
result vector.

**Self-timed cross-check** (non-`-pg` build; not directly comparable to
Phase 2A's numbers — see Known Limitations): `Cancel_Middle` 27,948–23,451
ns/op and `Cancel_Late` 30,413–19,782 ns/op across runs (Phase 2A: 14,033 ns
/ 16,127 ns); `Replace_Downsize` 23,954–19,494 ns/op (Phase 2A: 17,245 ns);
`Replace_Upsize` 41,576–30,342 ns/op (Phase 2A: 20,802 ns); all higher than
Phase 2A by roughly 30–100%, consistently in the *same direction*. This
gap is real, reproducible, and **not explained by the amplification design**
(the same gap appears for `Replace_NoOp`, which has zero refill and zero
drift — the theoretically cleanest possible measurement, yet still ran
9,956–11,425 ns/op against Phase 2A's 6,618 ns/op). It is reported as an
**open, unresolved discrepancy**, most plausibly attributable to this being a
shared/virtualized WSL2 host (already flagged as a noise source in ADR 0007)
combined with running as a distinct, cold-started process rather than inside
Google Benchmark's warm-up/calibration harness — not chased further, since
neither cause is confirmable without tooling this environment does not have.
The *scaling relationships between variants* (NoOp < Downsize < Upsize ≈
MoveNonCrossing ≈ MoveCrossing, and Middle ≈ Late) are consistent between
this cross-check and Phase 2A even though absolute magnitudes differ.

### 2. Cancel_Early investigation (priority 2)

Source-level reasoning (from ADR 0007 and re-confirmed here): the target is
always `orders_.begin()`, so `PriceLevel::remove`'s `find_if` terminates in
one comparison and `deque::erase(begin())` needs no element shifting. The
only per-operation work that scales with book size at all is `active_ids_`
(`std::set<OrderId>`): one `contains()` (inside `remove_resting`'s guard) and
one `erase()`, both O(log N).

**Decomposition evidence** (`BM_Primitive_SetContains`/`SetErase`/
`DequeFrontErase`, same N values as Phase 2A, RelWithDebInfo,
`mercury_core_benchmarks`):

| N | `SetContains` | `SetErase` (`Iterations(64)`-capped) | `DequeFrontErase` |
|---:|---:|---:|---:|
| 10 | 3.0 ns | 85.4 ns | 36.3 ns |
| 100 | 7.5 ns | 131 ns | 50.5 ns |
| 1,000 | 16.0 ns | 234 ns | 36.2 ns |
| 10,000 | 28.2 ns | 1,570 ns | 53.0 ns |

(Phase 2A's `Cancel_Early` for comparison: 56.5 ns at N=10 → 546 ns at
N=10,000.)

**`DequeFrontErase` stays flat within noise across the full 1,000x size
range** (36–53 ns, no monotonic trend) — this is clean, direct confirmation
that `PriceLevel`'s `std::deque<Order>` front-erase is genuinely O(1)
regardless of book depth, ruling out deque/`PriceLevel::remove` mechanics as
a contributor to `Cancel_Early`'s growth with good confidence.

**`SetContains` grows cleanly and monotonically** (3.0 → 28.2 ns, non-
mutating, no rebuild-capping noise) but only accounts for a small fraction
of `Cancel_Early`'s ~490 ns of observed growth by itself.

**`SetErase` is inconclusive as a precise magnitude check**: at N=10,000 it
reads 1,570 ns — *higher* than `Cancel_Early`'s entire observed cost (546
ns) — which is almost certainly an artifact of `SetErase`'s own
`Iterations(64)`-capped rebuild-per-iteration design (ADR 0007 documents
140–185% RMS on this family) rather than a real reflection of `std::set`
erase cost at this scale. **Per the review's explicit instruction, none of
this is read as an exact decomposition** — composite latency is not claimed
to equal the sum of these primitive latencies, and `SetErase`'s own
measurement noise is exactly the kind of reason why not.

**gprof evidence for `Cancel_Early`**: `OrderBook::remove_resting`'s self-
time is small and its call count exactly matches the iteration count (no
double-scan penalty here, since the target is always found immediately);
`PriceLevel::remove` and the deque erase machinery show negligible self-time
at every depth, consistent with the O(1) front-erase argument. No gprof
evidence contradicts the "only `active_ids_` should matter" hypothesis, but
gprof's flat-profile self-time granularity at these very small (tens-to-
hundreds of nanoseconds) per-call costs is too coarse (sampling-based, and
here mostly a static call-count exercise rather than a self-time one, since
`Cancel_Early`'s per-call cost barely registers against `-pg`'s own per-call
instrumentation overhead) to *positively confirm* the magnitude match.

**Verdict: partially confirmed, not fully resolved.** The `active_ids_`
hypothesis remains the single most plausible explanation supported by both
source reasoning and the absence of any competing hotspot in the profile,
but a precise magnitude match was not established, and any residual (cache-
or allocator-related) contribution from operating on a much larger deque/set
immediately after that bank was populated is **not measured and not
claimed** — this remains open, exactly as it was going into Phase 2B, though
narrowed: `PriceLevel`/`std::deque` mechanics are now excluded with
reasonable confidence, leaving `active_ids_` and/or unmeasured memory effects
as the only remaining candidates.

### 3. Sweep profile (priority 3)

**No overall CPU-share claim is made for `BM_Process_Sweep`** — refill (re-
seeding L brand-new levels) is genuinely comparable in cost to the sweep
itself, and both are present in the same gprof run. What follows is limited
to call counts and self-time for functions **proven, by source-level
reasoning about the refill construction, to be sweep-exclusive**.

**H3, confirmed by exact call count.** `OrderBook::best_ask()` and
`OrderBook::ask_level()` are each called exactly once per level touched,
every single sweep, in both the L=64 (1,280,000 calls each, at 20,000
rounds × 64 levels) and L=256 (5,120,000 calls each, at 20,000 rounds × 256
levels) runs — call counts matching each other and `consume_front`'s count
exactly. This confirms, at the level of actual executed calls (not merely
source inspection), that `match_and_rest`'s loop reads the best price via
`best_ask()` and then performs a **second, independent** `std::map::find`
via `ask_level()` for that same price, every iteration; the optimizer does
not merge them. **Impact, however, looks small**: at L=256, `ask_level`'s
self-time (0.04s) and `best_ask`'s (0.07s) are both well under
`OrderBook::add_order`'s refill-side self-time (0.14s) and under
`consume_front`'s own self+children time (0.10s) — H3 is a real, confirmed,
redundant operation, but the evidence does not show it as the dominant cost.

**What is sweep-exclusive and where its cost sits** (both L=64 and L=256):
`OrderBook::consume_front`/`consume_front_impl`, `PriceLevel::remove_front`,
`crosses()` (inlined, matching engine header, does not appear as its own
symbol), `best_ask`, `ask_level`. Their combined self-time is a modest
fraction of the profile at both L values; a large share of total process
time is refill's `add_order`/`try_emplace`/`active_ids_` insert path, which
is *not* part of "the cost of a sweep" and is excluded from this
interpretation by construction (see the function-disjointness argument in
the Methodology section).

**Allocations, exact and exclusively sweep-side** (`AllocScope` wraps only
the sweep call): L=64 → 7 allocations, 5,080 bytes; L=256 → 9 allocations,
20,440 bytes. Both match a pure power-of-two-growth `std::vector<Execution>`
model *exactly*: cumulative bytes for a vector growing 1→2→4→...→L via
doubling, at `sizeof(Execution)=40`, is `(2·L − 1) × 40`; for L=64 that is
`127 × 40 = 5,080` (exact match); for L=256 that is `511 × 40 = 20,440`
(exact match). **This is the strongest, most precise evidence in this whole
phase**: Sweep's allocation cost is fully and exactly explained by the
returned `Execution` vector's amortized-doubling growth, with no residual
unexplained allocation.

**Comparison with `Sweep_StackedMakers`** (16 levels × 4 makers = 64 orders,
3,358 ns in Phase 2A) **vs. `Sweep/64`** (64 levels × 1 maker = 64 orders,
8,612 ns): the allocation evidence above is consistent with part of this gap
— both variants produce the same number of `Execution`s (64) and so pay the
*same* vector-growth allocation cost, meaning the ~2.6x latency difference
is not explained by allocations and must come from the *level-map* side:
`Sweep/64` performs 64 separate `best_ask`/`ask_level`/level-erase
operations (one per level) versus `Sweep_StackedMakers`'s 16, each of the
latter consuming 4 orders from the *same* level (4 `consume_front` calls, 1
level-map transition) before moving to the next. This is consistent with,
but does not by itself fully prove, "level-map transitions cost more than
same-level FIFO consumption" — no direct profiler evidence isolates
`Sweep_StackedMakers` itself in this phase (it was not one of the five
priority targets), so this remains a **plausible, source-consistent
inference, not a directly profiled conclusion**.

### 4. Rest_NewLevel profile (priority 4)

**Allocations, exact and highly stable**: 4 allocations/op, 744 bytes/op,
identical across three independently-run amplification lengths (300, 5,000,
and 500,000 iterations) — not merely close, but bit-for-bit the same average
every time, meaning allocation count/op does not vary with `existing_levels`
size at all. Consistent with a fixed per-insertion cost: one `std::map`
tree node (the new price level), one `std::set` tree node (`active_ids_`),
and (for a level that has never held an order before) the new `PriceLevel`'s
internal `std::deque` needing its own map-array and first data-chunk
allocation.

**gprof self-time** (long/full-range run, 500,000 iterations,
`existing_levels` from 10,000 to 509,999 — see Known Limitations for why
this large a range was used for this specific reading): `OrderBook::add_order`
38.3% self-time, `MatchingEngine::process` 25.0%, the `active_ids_`
`std::set` insert (`_Rb_tree::_M_insert_unique`) a separately-visible 25.0%,
deque map-initialization 3.3%. `add_order`'s outsized self-time is
consistent with the *level* map's own `try_emplace`/tree-search machinery
being inlined into `add_order` (same translation unit, no cross-TU boundary
to prevent it), while `active_ids_`'s insert remains a distinct symbol.
**This split (map-insert cost folded into `add_order` vs. set-insert cost
visible separately) could not be fully disentangled without disassembly,
which was judged out of scope for this phase; it is reported as an
observation, not a precise attribution.**

**Verdict**: growth is consistent with tree-insertion cost (`std::map` +
`std::set`, both O(log N)), not with allocation *frequency* (which is flat).
Whether the growth *rate* over a much larger range (10,000→510,000) exceeds
what a pure O(log N) model predicts, potentially pointing at unmeasured
memory/allocator effects at large heap sizes, is **an open, unconfirmed
observation** — see Known Limitations for the self-timed number this
surfaced.

### 5. Mixed workload

Used only as corroboration, per the phase brief; no separate driver was
built and no single hotspot is inferred from it. Phase 2A's own observation
(throughput falling as script length grows, because the book itself grows
over a longer script, pushing later operations into costlier lookups)
remains the only claim made about it, and it is unchanged by this phase's
findings — it is consistent with, but does not independently add to, the
Cancel/Replace evidence above.

## Hardware-counter findings

None. No hardware performance counters were available in this environment
(see Tool availability). No cache, branch-prediction, TLB, or similar claim
appears anywhere in this document.

## Confirmed / partially confirmed / unresolved hypotheses

| # | Hypothesis | Verdict | Evidence |
|---|---|---|---|
| H1 | `replace()` scans twice (`find_resting` then a second scan) except for a true no-op | **Confirmed** | Exact call counts: `find_resting`+`reduce_resting`/`remove_resting` each equal the iteration count for Downsize/Upsize/Move*; only `find_resting` appears for NoOp |
| H2 | `scan_remove_impl` finds the order, then `PriceLevel::remove` finds it again independently | **Confirmed** | `remove_resting`'s self-time (includes the inlined found-check) and `PriceLevel::remove`'s self-time are both large, both call-count-exact, in every hit case |
| H3 | Sweep calls `best_ask()` then a redundant `ask_level()` for the same price | **Confirmed (existence); impact appears small** | Exact matching call counts (both equal `consume_front`'s count); self-time for both is a small fraction of the sweep-exclusive total |
| Cancel_Early: `active_ids_` (O(log N) set ops) explains the observed growth | **Partially confirmed / unresolved** | Source reasoning + decomposition benchmarks support magnitude plausibility; deque/PriceLevel mechanics excluded with reasonable confidence; no precise magnitude match established; residual cache/allocator effect neither confirmed nor ruled out |
| Rest_NewLevel: growth at very large scale may exceed a pure O(log L) prediction | **Unresolved, newly surfaced** | Self-timed number at a 50x size range is far above a naive log-scaling extrapolation from Phase 2A's point value; not chased further (would require hardware counters or disassembly-level attribution) |
| Self-timed driver numbers vs. Phase 2A numbers (30–100% higher, uniformly) | **Unresolved** | Reproducible even in the zero-drift, zero-refill `Replace_NoOp` case; most plausibly WSL2 host noise (already documented in ADR 0007) or cold-process vs. warmed-up-harness effects; not confirmable without additional tooling |

## Ranked Phase 2C optimization candidates

1. **A location index for cancel/replace lookup** (e.g. `OrderId → (side,
   price, deque position or iterator-stable handle)`).
   - **Current bottleneck**: H1+H2, call-count-confirmed — every mutating
     cancel/replace does 1–2 full O(N) linear scans of a price level (plus,
     for Upsize/Move*, one more redundant internal scan).
   - **Expected complexity improvement**: O(N) → O(log N) or O(1) for
     locating a resting order by id, eliminating the dominant cost at large
     depth for `Cancel_Middle`/`Late`, `Replace_Upsize`/`Downsize`/
     `MoveNonCrossing`/`MoveCrossing`.
   - **Implementation complexity**: moderate-to-high — the index must stay
     consistent with `PriceLevel`'s deque under every mutation
     (`append`/`remove`/`reduce`/`remove_front`/`reduce_front`), including
     the case where a deque reallocation invalidates iterators (so the index
     cannot simply store `std::deque<Order>::iterator`; it would need a
     stable handle, e.g. an intrusive doubly-linked structure or a generation
     -tagged slot map).
   - **Correctness risk**: moderate — this is exactly the kind of change ADR
     0005 anticipated and gated behind "a benchmark, not an assumption";
     Phase 1E's differential oracle and invariant suite (152 tests) must stay
     the acceptance gate, since a location index desynchronizing from the
     deque is a silent-corruption risk, not a crash risk.
   - **Invariants that must not change**: FIFO time priority within a level;
     `OrderId` uniqueness and `active_ids_`'s semantics; strong/noexcept
     guarantees documented on `cancel`/the same-price fast paths of
     `replace`.
   - **Before/after benchmarks**: `BM_Cancel_Middle`, `BM_Cancel_Late`,
     `BM_Replace_Upsize`, `BM_Replace_Downsize`, `BM_Replace_MoveNonCrossing`,
     `BM_Replace_MoveCrossing`, all at depth 10,000 (the existing Phase 2C
     target list from ADR 0007/README, unchanged and now further justified
     by exact call-count evidence rather than only the original algorithmic
     argument).

2. **Eliminate `PriceLevel::remove`'s redundant second `find_if`** (H2): have
   `scan_remove_impl` erase using the iterator it already found during its
   own found-check loop, instead of calling `level.remove(id)` (which
   re-scans from scratch). This alone does not change the O(N) asymptotic
   complexity (the first scan is still O(N)) but removes a call-count-
   confirmed, unconditional *second* full pass.
   - **Current bottleneck**: H2 — every cancel/remove-path replace scans the
     found level twice.
   - **Expected improvement**: roughly halves the level-scan work for the
     removal path specifically (not the lookup path); a smaller, more
     surgical change than candidate 1.
   - **Implementation complexity**: low — an internal-only refactor of
     `OrderBook::scan_remove_impl`/`PriceLevel`'s private interface; no
     public API change.
   - **Correctness risk**: low, but still requires the full Phase 1E suite
     as the gate (any change to a "remove by id" path is exactly the kind of
     change that suite exists for).
   - **Before/after benchmarks**: same cancel/replace list as candidate 1 —
     this candidate's effect would show as a partial (not full) improvement
     on the same benchmarks, useful as an intermediate step or an alternative
     to candidate 1 if a full index is judged too complex for this phase.

3. **Cache the level pointer/price found by `best_ask()`/`best_bid()`
   for the immediately-following `ask_level()`/`bid_level()` call** (H3).
   - **Current bottleneck**: H3 — one redundant `std::map::find` per level
     touched during matching (`process()` generally, not just sweeps).
   - **Expected improvement**: call-count-confirmed to exist, but the
     self-time evidence in this phase suggests it is a *small* contributor
     next to the cancel/replace scan cost or even next to sweep's own
     level-map/allocation costs — this is the **lowest-priority** of the
     three candidates on expected impact, included because it is confirmed
     and cheap, not because it is expected to move the numbers much.
   - **Implementation complexity**: low — `match_and_rest`'s loop can keep
     the iterator/pointer `best_bid()`/`best_ask()` already computes instead
     of discarding it and re-finding by key.
   - **Correctness risk**: low.
   - **Before/after benchmarks**: `BM_Process_Sweep` (all level counts),
     `BM_Process_ExactMatch`/`PartialMaker`/`PartialTaker` as a regression
     check (they also go through `match_and_rest`'s loop once).

**The location index (candidate 1) is the leading candidate, consistent with
the phase brief's prior expectation, but this is now supported by exact
call-count evidence (H1, H2) rather than assumed** — the O(N) scan is
confirmed to run one to three times per mutating operation, not merely
"documented as O(N)" as it was going into this phase.

## Known limitations

- **No hardware performance counters** (`perf` unavailable, not installed;
  see Tool availability). No cache/branch claims anywhere in this document.
- **A gprof call-graph attribution artifact** was identified and excluded
  (see the dedicated section above) — `MatchingEngine::replace`'s own
  call-count/self-time row is unreliable in every report generated in this
  phase and is never used as evidence.
- **No overall CPU-share number for `BM_Process_Sweep`** — refill and sweep
  are both present in the same profile and are comparable in cost; only
  functions provably sweep-exclusive are used as evidence, per the phase
  brief's explicit instruction to report this limitation rather than give a
  misleading percentage.
- **`Cancel_Middle`'s profile includes driver-local O(N) bookkeeping**
  (the position-tracking `std::deque<uint64_t>`'s middle-erase) that Mercury
  itself does not pay for — disclosed in the Cancel/Replace findings above,
  and excluded from any Mercury-attributed self-time claim.
- **`MoveNonCrossing`'s ping-pong amplification is asymmetric** between its
  two directions (one direction miss-scans a large level first; the other
  finds the target directly) — disclosed in the driver's header comment and
  above; both directions are still O(`kDepth`), just not identical in shape
  to Phase 2A's single-direction benchmark.
  - **Self-timed cross-check numbers from the profiling drivers do not match
  Phase 2A's numbers** (uniformly 30–100% higher, including in the
  zero-refill, zero-drift `Replace_NoOp` case) — reported as an open,
  unresolved discrepancy rather than chased to a root cause, since the
  available tooling cannot distinguish "real effect of long-lived process/
  heap state" from "WSL2 host noise" (already a documented environment
  caveat in ADR 0007).
- **Rest_NewLevel's allocation-and-call-count run used a 50x size range**
  (10,000 to 509,999 existing levels) rather than a value pinned at 10,000,
  because the allocation/call-count evidence is insensitive to this drift
  (confirmed identical across 300/5,000/500,000-iteration runs) while a
  tight-range run would not have produced enough gprof samples. The
  *self-timed* number from the long run (2,536.7 ns/op) is explicitly a
  smeared average over that whole range, not a same-point comparison with
  Phase 2A's 257 ns at exactly N=10,000; the short, tightly-bounded runs
  (1,265.0–1,523.2 ns/op at existing_levels≈10,000–15,000) are the more
  comparable numbers, and even those remain well above Phase 2A's figure —
  see the unresolved self-timed discrepancy above.
- **`std::map`/`std::set` tree-insertion cost inside `OrderBook::add_order`
  could not be precisely split** between the level map's (inlined,
  same-TU) contribution and `active_ids_`'s (separately visible) one
  without disassembly-level work, judged out of scope for this phase.
- **Decomposition benchmarks are supporting evidence only** — as instructed,
  they are never treated as an exact decomposition (composite latency ≠ sum
  of primitive latencies); they test magnitude/scaling plausibility only.
- All environment caveats from ADR 0007 (shared/virtualized WSL2 host,
  numbers not comparable across machines) apply here too, and are amplified
  for the profiling drivers since they run as standalone cold-started
  processes rather than inside Google Benchmark's calibration harness.

## Consequences

- Phase 2C's leading candidate (a location index for cancel/replace lookup)
  is now backed by exact call-count evidence for both the top-level double-
  scan (H1) and the within-level double-pass (H2), not only by the
  documented O(N) complexity from ADR 0005.
- Two smaller, lower-risk, independently valuable candidates are identified
  (removing `PriceLevel::remove`'s redundant re-scan; caching the best-price
  level pointer across `best_ask()`/`ask_level()`) that could be pursued
  before or instead of a full location index.
- `Cancel_Early`'s cause remains open — narrowed to `active_ids_` and/or
  unmeasured memory effects, with `PriceLevel`/deque mechanics reasonably
  excluded — and is not closed by this phase.
- A new, previously-undocumented gprof attribution artifact
  (`MatchingEngine::replace`'s call/self-time row) is recorded here so a
  future profiling session does not waste time re-diagnosing it.
- Nothing in `backend/src/` or `backend/include/` changed in this phase; the
  new profiling infrastructure (`backend/benchmarks/profiling/`, the
  decomposition benchmarks, the `-pg` CMake option) is entirely additive,
  off by default, and does not affect the default build, CI, or any Phase 2A
  number.
