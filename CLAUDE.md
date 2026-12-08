# CLAUDE.md — instructions for future Claude Code sessions

Mercury is an educational, performance-oriented electronic exchange written
primarily in modern C++.

## Priorities (in order)

1. Correctness
2. Determinism
3. Testability
4. Clear architecture
5. Measurable performance
6. Optimisation

## Rules

- Do not optimise without benchmark evidence.
- Do not introduce abstractions unless the current phase requires them.
- Do not add dependencies without justification.
- The matching engine must remain independent of networking, persistence,
  databases, and UI concerns.
- All prices will use integer ticks, never floating point.
- Every matching behaviour must eventually have deterministic tests.
- Never claim latency or throughput improvements without reproducible benchmark
  results.
- Preserve a clean dependency direction.
- Avoid hidden global mutable state.
- Prefer explicit ownership and RAII.
- Treat compiler warnings seriously.
- Keep changes tightly scoped to the requested phase.
- Never silently expand scope.
- Never commit unless explicitly asked.

## End-of-phase report

End every implementation phase with a structured report containing:

- Phase completed
- Files added
- Files modified
- Tests run
- Sanitizer results
- Build results
- Design decisions
- Known limitations
- Deliberately not implemented
- Whether anything was committed

## Current state

Phases 4-6 (this fork): `backend/sim/` is a deterministic agent-based market
on top of the engine (ADR 0012), `backend/wasm/` compiles it to WebAssembly,
and `web/` is the browser UI (ADR 0013). The sim's tape must stay
bit-identical between native and wasm: no <random> distributions, no
transcendental math, no clocks, keep -ffp-contract=off. If agent logic or
defaults change, update the golden hash in simulator_test.cpp and run
`node web/test/parity.mjs`. Build wasm with `source scripts/wasm-env.sh`
then `emcmake cmake -S . -B build-wasm ...` (see backend/wasm/CMakeLists.txt).

The order book allocates its container nodes from per-book `NodePools`
(`node_pool.hpp`, ADR 0014); `OrderBook` is move-constructible but not
copyable or move-assignable. Market realism is pinned by `StylizedFactsTest`
(median of 3 seeds; ADR 0015). Never judge a stylized fact on one seed. Use
`scripts/calibrate.sh [steps] k=v ...` (8 seeds in parallel). In zsh, a
`$cfg` holding several overrides must be expanded as `${=cfg}`, otherwise they
silently arrive as one argument. The research page (`web/research/`) reads
`web/research/data/*.json`; regenerate it with `mercury_crash_experiment` and
`mercury_stylized_facts 2340000 <seed>` for seeds 1-8 whenever defaults change.
Real-market data (ADR 0016): `tools/itch/` streams a public Nasdaq ITCH day
through `itch_stats` into `web/research/data/nasdaq.json` (aggregates only, never
commit raw ITCH). `web/real.js` reads Coinbase's public WebSocket/REST live in
the browser. Retail market orders are sliced into child-order bursts
(`noise_slices`, ADR 0017); `Trade::taker_order` gives one sign per order.

### Original state (Phases 0-3B)

Phase 3B is complete: a deterministic price-time-priority matching engine
with integer-tick pricing, cancellation and replace, an order-location index
(`docs/decisions/0009-order-location-index.md`) replacing the earlier O(N)
scan, an invariant/differential test suite, a benchmark and profiling
harness with committed before/after evidence, a single-threaded Asio TCP
order-entry gateway, and a compact versioned binary wire protocol
(`docs/decisions/0011-binary-order-entry-protocol.md`). This is the
functional MVP; Phase 3C (concurrency) has not started.

Phase 7 is a documentation/presentation polish pass — no production code,
tests, benchmark sources, protocol semantics, or CI configuration change.
See `README.md`, `docs/architecture.md`, and `docs/decisions/` for the full
phase-by-phase record.
