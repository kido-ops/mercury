# Mercury benchmarks

Phase 2A baseline suite for the matching core. **Measurement only** — nothing
here changes production behaviour. See
`docs/decisions/0007-baseline-benchmarks.md` for the full methodology,
including why every timed benchmark uses manual timing
(`state.SetIterationTime()` + `->UseManualTime()`) rather than
`state.PauseTiming()`/`ResumeTiming()`.

Phase 2B added `profiling_decomposition_benchmark.cpp` (still Google
Benchmark, still in this binary — see below) and a separate directory,
`profiling/`, of gprof amplification drivers that are **not** Google
Benchmark and are off by default. See
`docs/decisions/0008-profiling-findings.md` for the full profiling
methodology and findings.

## Configure and build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DMERCURY_BUILD_TESTS=ON -DMERCURY_BUILD_BENCHMARKS=ON
cmake --build build
```

Use `RelWithDebInfo` (or `Release`) for any number you intend to quote.
**Never use a sanitizer build (`-DMERCURY_ENABLE_ASAN`/`UBSAN`) for timing** —
those are for correctness only and are dramatically slower.

## Run everything

```sh
./build/backend/benchmarks/mercury_core_benchmarks
```

For a fast local pass while iterating (seconds, not the full statistical run):

```sh
./build/backend/benchmarks/mercury_core_benchmarks --benchmark_min_time=0.01s
```

## Run a subset

Google Benchmark filters by regex against the benchmark name:

```sh
./build/backend/benchmarks/mercury_core_benchmarks --benchmark_filter=BM_Cancel_
./build/backend/benchmarks/mercury_core_benchmarks --benchmark_filter='BM_Replace_.*/10000'
./build/backend/benchmarks/mercury_core_benchmarks --benchmark_list_tests   # see exact names first
```

## A stable baseline run (repetitions + aggregates)

```sh
./build/backend/benchmarks/mercury_core_benchmarks \
  --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
```

## Reading the output

- With `->UseManualTime()` (most benchmarks here), the **`Time` column is the
  number that matters** — it is exactly what was measured around the operation
  under test. The **`CPU` column includes untimed per-iteration fixture
  rebuild** and will look much larger for some benchmarks; that is expected,
  not a bug (see the ADR).
- `->Iterations(64)` appears on benchmarks whose fixture rebuild scales with
  book size (cancel, replace, sweep, new-price-level insertion). This bounds
  run time but means those numbers carry more sample-to-sample variance
  (reported `RMS`) than the uncapped benchmarks — read them as
  order-of-magnitude evidence.
- `->Complexity()` output (`_BigO`, `_RMS` rows) is included but should be
  treated with caution here: only 4–5 size points and RMS of 140%+ make the
  automatic curve fit unreliable. Prefer reading the raw per-size numbers.

## What each file measures

| File | Category | Measures |
|---|---|---|
| `insertion_benchmark.cpp` | A | Resting a non-crossing order: empty book, an existing price level (starting depth), a brand-new price level (existing level count) |
| `matching_benchmark.cpp` | B, C | One-level exact/partial-maker/partial-taker fills; a multi-level sweep (levels touched, and a fixed-depth stacked-maker variant) |
| `cancel_benchmark.cpp` | D | `cancel()` at the front/middle/back of a one-price FIFO queue, and for an unknown id, across book depth 10–10,000 |
| `replace_benchmark.cpp` | E | `replace()`'s five documented cases (no-op, downsize, upsize, non-crossing move, crossing move), same depths |
| `mixed_workload_benchmark.cpp` | F | A small deterministic (fixed-seed) mixed process/cancel/replace script replayed end to end, at three sizes |
| `support/fixtures.hpp` | — | Shared deterministic book builders, the mixed-workload generator, and `time_manual()` |
| `version_benchmark.cpp` | — | Phase 0 harness canary (`BM_Version`) — meaningless number, proves the binary compiles/links/runs |
| `profiling_decomposition_benchmark.cpp` | Phase 2B | `BM_Primitive_*`: bare `std::set<OrderId>`/`std::deque<Order>`/`std::map<Price,PriceLevel>` operations, at the same sizes as the benchmarks above — supporting evidence only, see ADR 0008 |

## Phase 2B profiling drivers (`profiling/`)

Off by default (`-DMERCURY_BUILD_PROFILING_DRIVERS=ON` to build them). Plain
executables — no Google Benchmark, no gtest — that repeat one target
operation many times so a sampling/instrumenting profiler (gprof) has enough
signal to attribute cost to specific functions. **Not benchmarks**: never
read their printed latency numbers as Phase 2A results, and never quote
timing from a `-DMERCURY_ENABLE_PROFILING=ON` (`-pg`) build at all. See
`docs/decisions/0008-profiling-findings.md` for the full methodology,
per-target amplification design, gprof commands, and findings.

| Driver | Covers |
|---|---|
| `profile_cancel <early\|middle\|late\|missing> [iterations]` | `BM_Cancel_*` |
| `profile_replace <noop\|downsize\|upsize\|movenoncrossing\|movecrossing> [iterations]` | `BM_Replace_*` |
| `profile_sweep <levels> [iterations]` | `BM_Process_Sweep` |
| `profile_rest_newlevel [iterations]` | `BM_Process_Rest_NewLevel` |

## Phase 2C before/after targets

These are the benchmarks Phase 2C's data-structure changes are expected to
move, and that should be re-run (same machine, same command) as the before/after
evidence for any such change:

- `BM_Cancel_Middle`, `BM_Cancel_Late` — the direct evidence for the O(N)
  cancel scan; a location index (or similar) should flatten these.
- `BM_Replace_Upsize`, `BM_Replace_MoveNonCrossing`, `BM_Replace_MoveCrossing`
  — inherit the same O(N) lookup.
- `BM_Process_Rest_NewLevel` — if the price-level map is replaced, this is
  where a shape change would show.
- `BM_Process_Sweep` — sensitive to the FIFO container choice at scale.
- `BM_MixedWorkload` — the closest thing here to an end-to-end throughput
  number; a regression here despite improvements elsewhere is a signal worth
  investigating before calling a Phase 2C change a net win.

## Caveats

- Numbers are specific to the machine and toolchain they were measured on
  (recorded in the Phase 2A report). Do not compare absolute numbers across
  machines; comparisons across a code change should be made on the same
  machine, same build type, same command.
- `BM_Cancel_*`/`BM_Replace_*` all use a single price level as the fixture
  (see the ADR for why); a construction spreading orders across many
  single-order levels would exercise a different code path of the same
  asymptotic order and is left to Phase 2B if it turns out to matter.
