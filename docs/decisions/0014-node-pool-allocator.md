# 0014 — Pooled node allocator for the order book

- **Status:** accepted
- **Date:** 2026-12-06
- **Follows up:** [ADR 0009](0009-order-location-index.md) ("Custom allocator / memory pool: out of scope")

## Context

ADR 0009 replaced each level's `std::deque` with a `std::list` to get stable
iterators for the order-location index. It measured the cost honestly:

- `Rest_SamePrice` and `Sweep` regressed 34–51%;
- `Sweep` variance rose 3–5×;
- the single documented cause was one heap allocation and free per list node.

A custom allocator was ruled out of scope for that phase.

Every resting order costs at least three node-based allocations: its list node,
its location-index node and, for a new price, a level-map node. The agent-based
market (ADR 0012) inserts and cancels millions of orders per simulated session,
so the allocator sits on the hottest path in the repository.

## Decision

`NodePool` (`backend/include/mercury/node_pool.hpp`) is a fixed-size block
allocator:

- blocks are bump-allocated from chunks that grow geometrically (64 blocks,
  doubling, capped at 8,192);
- freed blocks go on an intrusive LIFO free list, so a recently freed (cache-hot)
  node is the next one reused;
- memory returns to the system only when the pool is destroyed;
- no locks or atomics, because the core is single-threaded (ADR 0010).

`NodePools` holds one pool per distinct (size, alignment); a book needs three.
`PoolAllocator<T>` is a stateful standard allocator over a `NodePools`. Each
container resolves its pool once, when it rebinds to its node type, never per
allocation. A default-constructed `PoolAllocator` falls back to `std::allocator`,
so a `PriceLevel` built without a book still works.

Each `OrderBook` owns its pools through `std::unique_ptr<NodePools>`, declared
before every container so it is built first and destroyed last. Consequences
for the type:

- **move construction** stays (`noexcept`): the heap pools do not move, so moved
  containers keep valid allocators;
- **move assignment is deleted**: the defaulted version would free this book's
  pools while its old nodes are still alive;
- **copying is deleted**: two books must not share one pool.

No engine behaviour changes. The full test suite passes unchanged, plus 9 new
`NodePool` tests (reuse order, growth, alignment, leak accounting, a book that
returns to zero live nodes when emptied), and the simulator's golden tape hash is
identical before and after.

### A bug found on the way

The first version allocated chunks with `std::make_unique<std::byte[]>(n)`.
That *value-initialises*: it memsets up to 384 KiB of zeros per chunk. It showed
up as a 4.6× regression on `Process_Rest_Empty` and was fixed with
`std::unique_ptr<std::byte[]>(new std::byte[n])`. The bytes are uninitialised,
and that is correct, since every block is constructed by the container before
use.

## Benchmarks

**Method.** Two Release binaries, built from the same tree with and without the
pool, run **interleaved** (before, after, before, after, …) three times each on
an otherwise idle Apple M4 with `--benchmark_min_time=0.2s`. The table shows
medians. `noise` is (max − min) / median across the three runs. The
`BM_Primitive_*` benchmarks never touch the order book. They serve as a control
for machine drift, and they land at 0.97–1.02×.

Raw data: [`bench-results/pool-before.json`](../../bench-results/pool-before.json),
[`pool-after.json`](../../bench-results/pool-after.json),
[`pool-summary.json`](../../bench-results/pool-summary.json).

| Benchmark | Before (ns) | After (ns) | Speed-up |
|---|---:|---:|---:|
| `MixedWorkload/500` | 30,290 | 18,731 | **1.62×** |
| `MixedWorkload/5000` | 478,895 | 266,690 | **1.80×** |
| `Process_Sweep/16` | 1,360 | 494 | **2.76×** |
| `Process_Sweep/64` | 5,555 | 1,893 | **2.93×** |
| `Process_Sweep_StackedMakers` | 4,148 | 1,445 | **2.87×** |
| `Process_ExactMatch` | 83.9 | 51.2 | 1.64× |
| `Process_Rest_NewLevel/100` | 74.8 | 47.6 | 1.57× |
| `Replace_MoveCrossing/100` | 183.5 | 103.5 | 1.77× |
| `Cancel_Middle/100` | 55.9 | 43.6 | 1.28× |
| `Process_PartialMaker` | 33.3 | 44.9 | **0.74×** |
| `Process_Rest_Empty` | 46.5 | 129.6 | **0.36×** |
| `Process_Rest_SamePrice/*` | ≈179 | ≈405 | **0.44×** |
| *control:* `Primitive_MapFind/1000` | 7.2 | 7.2 | 0.99× |

**End to end.** `mercury_sim_run` (seed 42, 200k steps, pre-ADR-0015 defaults)
took a median of 0.341 s before and 0.253 s after, **26% faster**. The tape
hash was identical (`4da962bbdee60962`).

### What regressed, and why

- **`Rest_Empty` (cold start).** The timed operation is the first insert into a
  brand-new book, so it pays for creating three pools and their first 64-block
  chunks, where `operator new` would allocate one node. Exchanges create books
  once at start-up. The fix, pre-warming the pools in the `OrderBook`
  constructor, was deliberately *not* applied: it would move the cost outside the
  benchmark's timed region and flatter the table.
- **`Rest_SamePrice` (unbounded growth).** This benchmark appends to one level
  for millions of iterations and never cancels. The effect depends on run length:
  at 1,000 iterations the pool is faster (63.6 vs 71.9 ns), at 100k it is slower
  (237 vs 132), and at 3M slower still (458 vs 187). A `sample` profile puts the
  time in the location-index tree descent and in `add_order`/`process` self time
  (memory stalls), not in `NodePool` itself. The likely cause is the different
  memory layout once multi-million-node trees outgrow the cache, with nodes in
  separate pool chunks rather than interleaved by malloc. That has not been
  proven: no hardware counters are available (as in ADR 0008). Real books are
  bounded by cancels; the cancel-heavy `MixedWorkload` and the simulator both
  improve.
- **`PartialMaker`** (+12 ns): a partial fill that allocates nothing. The
  slowdown is real (2% noise) and not yet explained. A candidate is the extra
  indirection through the stateful allocator when the level is touched.

## Consequences

- The book's hot paths no longer call the system allocator in steady state.
  Sweeps, the case ADR 0009 flagged, are now 2.6–2.9× faster than the post-0009
  baseline.
- Memory is never returned to the OS while a book lives: its high-water mark is
  permanent. That is acceptable for a long-lived exchange book and is documented
  on the class.
- `OrderBook` is no longer copyable or move-assignable. No caller relied on
  either.
- Open: the `Rest_SamePrice` growth regression needs hardware counters to
  diagnose properly.
