# 0007 — Baseline benchmarks (Phase 2A)

- **Status:** accepted
- **Date:** 2026-09-04
- **Phase:** 2A

## Context

Phases 0–1E are committed and functionally stable (152 tests, ASan/UBSan
clean). Before Phase 2B (profiling) and Phase 2C (evidence-based
data-structure optimisation) can responsibly touch `OrderBook`'s containers or
the O(N) cancel/replace lookup, we need a trustworthy, reproducible
measurement of the *current* implementation — not a hypothesis about where it
is slow. Phase 2A is measurement only: no production code, matching semantics,
or container changed.

## Decisions

### Benchmarks drive `MatchingEngine` through its public API only

Every benchmark rests, matches, cancels, or replaces exactly as
`MatchingEngine::process`/`cancel`/`replace` are documented to behave — no
private access, no container assumptions. A new, benchmark-only,
header-only fixture layer (`backend/benchmarks/support/fixtures.hpp`)
provides deterministic book construction; it is deliberately independent of
`backend/tests/support/` (which links gtest and the Phase 1E differential
oracle), so `mercury_core_benchmarks` never gains a test dependency and no
oracle/invariant check ever runs inside a timed region.

### `state.PauseTiming()`/`ResumeTiming()` were tried, measured wrong, and are not used

The initial design (matching the brief's suggested tools) used
`state.PauseTiming()` to rebuild each operation's fixture — e.g. N resting
orders before timing one `cancel()` — then `state.ResumeTiming()` before the
timed call. This is Google Benchmark's textbook tool for "exclude expensive
setup," but cross-checking it against a plain `std::chrono` measurement taken
completely outside Google Benchmark (build the same fixture, time one call
directly) showed the Pause/Resume numbers were **wrong by one to two orders of
magnitude**, and — tellingly — scaled with the *rebuild* size rather than with
the operation:

| N (book depth) | `std::chrono` ground truth, `cancel()` unknown id | Pause/Resume-reported |
|---:|---:|---:|
| 10 | ~20 ns | ~300–800 ns |
| 10,000 | ~88 ns | ~140,000 ns |

An unknown-id cancel is an O(log N) `active_ids_` lookup with no scan at all —
it should be nearly flat across N, and the `std::chrono` numbers show exactly
that. The Pause/Resume numbers instead tracked the O(N) *rebuild* cost almost
exactly, for every operation regardless of its true complexity, which would
have made every operation in the suite look falsely O(N). This reproduced with
and without an explicit `->Iterations()` cap, so it is not specific to that
setting — it is a property of relying on `PauseTiming`/`ResumeTiming` at these
timescales in this environment.

**Fix:** every benchmark that must exclude setup now measures with plain
`std::chrono::steady_clock`, reports the result via
`state.SetIterationTime(seconds)`, and is registered with `->UseManualTime()`
(`fixtures.hpp`'s `time_manual()` helper). Re-run against the same fixtures,
this reproduced the `std::chrono` ground truth closely (e.g. unknown-id cancel:
~30 ns at N=10, ~77 ns at N=10,000). This is still a stock Google Benchmark
facility — no custom timing framework was written.

**Consequence for reading results:** with `UseManualTime()`, Google
Benchmark's **`Time` column is the value that was measured** (what
`SetIterationTime()` was given); its **`CPU` column reflects the whole loop
body, rebuild included**, and is expected to be much larger — that is
documented Google Benchmark behaviour, not a mistake, and it is **not** the
number this record or the Phase 2A report quotes.

### Rebuild-per-iteration benchmarks fix their iteration count

Independent of the Pause/Resume finding, any benchmark whose per-iteration
setup is O(book size) — cancel, replace, sweep, and "new price level" — would
otherwise force Google Benchmark's calibration (which targets accumulated
*timed* time) to run enormously many iterations, multiplying an O(N) rebuild
by potentially millions and turning a benchmark case into a multi-minute run.
These families fix a single, uniform iteration count
(`kRebuildIterations = 64`, `fixtures.hpp`) via `->Iterations(64)`, applied the
same way regardless of size for one easy-to-state policy. This trades sample
count (and therefore some smoothing — the reported RMS on these families runs
140–185%) for a bounded, predictable run time (the full suite, at
`--benchmark_min_time=0.01s`, runs in ~1.2 s). It is recorded here as a named
methodological limitation, not hidden; the Phase 2A report treats the resulting
numbers as indicative, not high-precision.

Benchmarks whose setup is O(1) (a fresh empty engine; one resting maker before
a match) need no cap — natural calibration stays fast. `BM_Process_Rest_SamePrice`
needs neither a cap nor manual timing: `PriceLevel::append` is O(1) regardless
of existing depth, so the benchmark seeds a *starting* depth once and lets it
grow for the run — the flat result across starting depth is the finding, not
an artifact of a held-fixed size. The mixed-workload benchmark inverts the
shape on purpose (O(1) setup, an intentionally large timed region replaying a
pre-generated script), so it needs no cap either.

### Deterministic construction; randomness only where it earns its keep

Every benchmark other than the mixed workload uses purely deterministic,
sequential construction (fixed ids, fixed prices, fixed quantities) — no
randomness at all. The mixed workload (Category F) uses a fixed-seed
`std::mt19937_64` (never `std::random_device`) to get a *shaped* but
deliberately synthetic realistic-looking mix; it is documented as such, not
claimed to be real exchange traffic. All prices/quantities stay small and
bounded (ids/quantities in the thousands, prices well under 10^6, or pinned
near `INT64_MAX` only in the dedicated Phase 1E-style edge tests, not here) —
no path is within orders of magnitude of `int64` overflow.

### Build type and environment

`RelWithDebInfo` (CMake's default for this project, matching CI's smoke job) —
`-O2 -g -DNDEBUG` on GCC/Clang, no project-specific optimisation flags, no
IPO/LTO configured anywhere. No IPO/LTO means benchmark-TU calls into
`mercury_core` (a separately compiled static library) cannot be inlined away —
good for measurement validity. Sanitizer builds are never used for timing.
Machine/toolchain details are recorded verbatim in the Phase 2A report, with
an explicit caveat that this is a shared/virtualised development machine
(WSL2), not an isolated benchmark host, and that absolute numbers should not
be compared across machines.

### What is deliberately not built

An alternative cancel-benchmark construction spreading N orders across N
single-order price levels (exercising the level-map scan rather than the
within-level deque scan) — documented as a Phase 2B follow-on, not built now,
to avoid doubling the benchmark count for a result of the same asymptotic
order. No location index, no container change, no allocator, no concurrency —
all explicitly out of scope for a measurement-only phase.

## Consequences

- The suite is the trustworthy baseline Phase 2B profiling and Phase 2C
  before/after comparisons build on.
- The Pause/Resume finding is itself a durable lesson for any future benchmark
  added to this codebase: prefer `SetIterationTime()`/`UseManualTime()` over
  `PauseTiming()`/`ResumeTiming()` whenever the excluded setup is not
  negligible next to the operation being timed.
- Reported numbers for the `Iterations(64)`-capped families carry real
  variance (RMS 140–185%) and should be read as order-of-magnitude evidence,
  not precise point estimates; Phase 2B's profiling is the next step for
  higher-confidence localisation.
