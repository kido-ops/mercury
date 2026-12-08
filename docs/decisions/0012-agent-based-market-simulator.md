# 0012 — Deterministic agent-based market simulator (Phase 4)

- **Status:** accepted, amended by [ADR 0015](0015-market-realism-and-crash-study.md) (agent population, defaults, tests)
- **Date:** 2026-12-06
- **Phase:** 4

## Context

Through Phase 3B Mercury had a correct, benchmarked matching core and a TCP
gateway, but nothing ever *traded*: every order in the repository came from a
test, a benchmark fixture or a hand-driven client. Phase 4 ("market data +
simulator") adds a population of trading agents so the engine runs under a
realistic, self-sustaining order flow — and so its behaviour can be shown, not
just asserted.

## Decision

A new library, `mercury_sim` (`backend/sim/`), depending on `mercury_core`
only. The engine is unchanged and remains unaware of agents, accounts or time.

### Market model

Time advances in discrete steps. Each step:

1. A latent "true value" moves: Gaussian random walk plus rare news jumps.
2. A Hawkes excitation term decays geometrically.
3. Passive noise orders older than `noise_order_lifetime` are cancelled.
4. Every agent acts once, in an order re-shuffled each step (Fisher–Yates), so
   no participant is structurally first in the queue.

| Agent | Sees | Behaviour |
|---|---|---|
| Market makers (×3, heterogeneous) | public book + tape | Post-only ladders around a reservation price that leans against inventory (Avellaneda–Stoikov flavour) and drifts with net taker flow (Kyle / Glosten–Milgrom intuition: net buying is evidence of information). Spreads widen with realised volatility. |
| Noise flow | public book | Hawkes arrivals: baseline μ plus α per aggressive order, decay 0.97 per step. Branching ratio α/(1−decay) = 0.67 < 1, so the process is stationary. Mix of IOC market orders and passive limits at geometric distances. |
| Trend followers (×2) | public book | EMA crossovers at two horizons; scale out when the trend fades. |
| Informed traders (×2) | **the latent value** | Trade when the book is mispriced by more than a threshold; clip size grows with the mispricing; unwind when price converges. They are what anchors price to value. |
| Liquidator | — | Scenario only: a price-insensitive forced seller. |

The exchange enforces a **price band** on marketable orders (IOC limit =
reference ± band), which is what stops a single order from sweeping an empty
side of the book to one tick.

### Calibration findings (kept here because they shaped the design)

- *Explosive Hawkes.* Exciting on every **fill** made one sweep through five
  levels count as five events; the branching ratio exceeded 1 and intensity sat
  at its cap. Excitation is now added once per aggressive **order**.
- *Flow feedback loop.* Once market makers learned from flow, a quote that
  crossed the spread became a taker, its own fill fed the flow signal, and price
  ran away (to $55 from $100 in one run). Quotes are now post-only (clamped one
  tick behind the touch) and the flow shift is capped at ±12 ticks.
- *Limits to arbitrage.* With one informed trader capped at 1,500 lots, price
  drifted 15% from value. Two informed traders with a 20,000-lot cap and
  conviction-scaled clips keep |mid − value| within a few ticks over 200k steps.

### Accounting

Ownership of resting orders (`OrderId → agent`) and all cash / inventory live in
the simulator, updated from the engine's `Execution`s. Cash is integer
ticks × lots: no floating point touches money.

### Determinism, across platforms

A (Params, input sequence) pair maps to exactly one trade tape, and
`tape_hash()` (FNV-1a over every fill) fingerprints it. That holds **across
platforms**, not just across runs:

- `<random>` distributions are implementation-defined (libstdc++, libc++ and
  Emscripten disagree), so the simulator ships its own `Rng`: xoshiro256**
  seeded by splitmix64, cross-checked against an independent Python
  implementation.
- Normals use Irwin–Hall (sum of 12 uniforms − 6) instead of Box–Muller: no
  `log` / `cos` / `sqrt`, whose last-ulp results differ between libms.
- `mercury_sim` is compiled with `-ffp-contract=off`: an FMA rounds once where
  `a*b+c` rounds twice, so fused (arm64) and unfused builds would drift.
- The simulator never reads a clock and never iterates an unordered container.

What remains is integer arithmetic and correctly-rounded IEEE-754 basic
operations, which are identical everywhere. `web/test/parity.mjs` checks that
the wasm32 build reproduces the native arm64 tape hash exactly.

## Testing

`backend/sim/tests/simulator_test.cpp` (16 tests):

- pinned RNG output and golden tape hash (seed 42, 20k steps);
- same seed ⇒ identical tape; different seed ⇒ different tape;
- **every step** for 5,000 steps: book index consistent
  (`test_support::assert_index_consistent`), book never crossed, ownership
  table size == book order count == Σ agents' resting orders;
- zero-sum accounting (Σ cash = 0, Σ inventory = 0) under liquidation,
  liquidity withdrawal, value shocks and manual orders;
- IOC orders never rest; marketable orders respect the price band;
- scenario effects (liquidation moves price, withdrawn MMs quote nothing);
- informed traders profit on average across 8 seeds (adverse selection).

## Known limitations

- Single instrument, discrete time; agents act once per step.
- Market makers do not model queue position or latency.
- Throughput is dominated by allocation in the `std::map` / `std::list` book
  (≈25% of samples in `malloc`/`free` on macOS) — see Future work.

## Future work

- Pool-allocated price levels and order nodes (profile evidence above).
- Phase 3C: a lock-free SPSC pipeline between gateway and engine.
