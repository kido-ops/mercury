# Mercury architecture

## Status

Phase 3B. This document records the *intended* long-term shape of Mercury.
Almost everything below is future work and is marked as such.

Implemented so far:

- Build/test/benchmark/tooling infrastructure and a trivial
  `mercury::version()` function.
- **Phase 1A** domain primitives in `backend/include/mercury/` — `OrderId`,
  `InstrumentId`, `Price` (integer ticks), `Quantity`, `Side`, and an immutable
  `Order` value (plus `Order::with_reduced_quantity`, a copy with a smaller
  quantity for partial fills). Pure value types with construction-time
  validation. See `docs/decisions/0002-domain-primitives.md`.
- **Phase 1B** baseline single-instrument limit order book — `PriceLevel` and
  `OrderBook`. Bid/ask sides kept in price priority, FIFO time priority within a
  level, insertion, duplicate-`OrderId` and wrong-instrument rejection, and
  read-only inspection. The internal containers (`std::map` of levels,
  `std::deque` within a level) are private and not part of the API. See
  `docs/decisions/0003-order-book-baseline.md`.
- **Phase 1C** price-time-priority matching — `Execution` (a minimal trade
  value: instrument, maker/taker `OrderId`, aggressor `Side`, price, quantity)
  and `MatchingEngine`, which owns an `OrderBook`.
  `MatchingEngine::process(order)` crosses an incoming limit order against
  resting liquidity — best opposite price first, oldest resting order first at
  each price, stopping when the order is filled, the opposite side is empty, or
  the best opposite price no longer crosses the limit — and rests any unfilled
  remainder on the incoming order's side at its original limit price. It
  returns the executions produced (`std::vector<Execution>`). **Every trade
  executes at the resting (maker) order's price**, not the incoming order's.
  Partial fills work on both sides: a partially filled resting order keeps its
  FIFO position; a partially filled incoming order rests its remainder. After a
  successful `process()` the managed book holds no matchable crossed
  liquidity (`best_bid < best_ask` whenever both sides are non-empty).
  `OrderBook` on its own is still a low-level structure that permits a crossed
  book — not crossing it is the engine's responsibility. See
  `docs/decisions/0004-matching-engine.md`.
- **Phase 1D** cancellation and modify/replace of resting orders.
  `MatchingEngine::cancel(id)` removes a resting order by `OrderId` (returns
  `false` if it is not resting — a normal outcome, not an error).
  `MatchingEngine::replace(id, price, quantity)` amends one, keeping its
  `OrderId`: a same-price size *decrease* keeps the order's FIFO position (it is
  shrunk in place); a same-price *increase*, and any *price change*, send it to
  the back of its price level. A price change is executed as "remove the old
  order, then run the replacement through the same matching path as
  `process()`", so `replace` adds no new matching logic and never leaves the
  managed book crossed. `replace` takes no `Side` or `InstrumentId`, so a side
  or instrument change is not expressible — do `cancel` + `process`. Both
  operations locate the order by a linear scan of the book (`active_ids_` gives
  an O(log N) fast negative); this is the honest baseline, and Phase 2 may add a
  location index if a benchmark justifies it. `OrderBook` gained private
  `find_resting` / `remove_resting` / `reduce_resting` primitives, reachable
  only by `MatchingEngine` (like `consume_front`); its public surface is
  unchanged. See `docs/decisions/0005-cancel-replace.md`.
- **Phase 1E** the correctness / regression safety net for the matching core,
  ahead of Phase 2 optimisation. No production code changed. A shared
  `backend/tests/support/` layer holds a strengthened canonical
  `ExpectBookInvariants` (instrument, level-price, unique resting ids ⇔
  `order_count`, `best_bid`/`best_ask` ⇔ first visible level, level-count and
  level-total agreement, uncrossed), a self-contained `ExpectExecutionInvariants`
  (only what the returned executions + submitted order + post-op book can
  establish) and an `ExpectMakerTransitions` that checks maker fill price, FIFO
  victim order and exact partial-fill reduction against an explicit pre-operation
  `BookSnapshot`. A deliberately naive vector-based `ReferenceEngine` re-derives
  the same documented semantics with the opposite data-structure choices and is
  used as a differential oracle: scripted scenarios and fixed-seed
  `std::mt19937_64` generated sequences (5 seeds × ~1000 ops) run through both
  the engine and the oracle in lockstep, checking every invariant after every
  operation and replaying the recorded script for determinism. All behaviour is
  asserted through the public const API — never container internals — so it
  stays valid when Phase 2 replaces `std::map` / `std::deque` / `std::set` or the
  O(N) cancel lookup. `PriceLevel::total_quantity()` sums `int64` with no cap;
  this is documented as a known unbounded-accumulation point and tests keep
  magnitudes far below the ceiling. See `docs/decisions/0006-invariant-testing.md`.
- **Phase 2A** a Google Benchmark baseline for the current implementation,
  ahead of Phase 2B profiling and Phase 2C data-structure optimisation. No
  production code changed. `backend/benchmarks/` gained a benchmark-only
  fixture layer (`support/fixtures.hpp`, independent of the Phase 1E test
  oracle) and files covering resting insertion, one-level matching, multi-level
  sweeps, cancellation scaling, all five `replace()` cases, and a small
  deterministic mixed workload — all driven through `MatchingEngine`'s public
  API. Every timed benchmark uses `state.SetIterationTime()` +
  `->UseManualTime()`, not `state.PauseTiming()`/`ResumeTiming()`: the latter
  was tried first and, cross-checked against a plain `std::chrono` measurement,
  found to misreport by one to two orders of magnitude when per-iteration setup
  is non-trivial. Benchmarks whose fixture rebuild scales with book size fix a
  uniform iteration count to bound run time, trading some statistical
  smoothing for feasibility. See `backend/benchmarks/README.md` for how to run
  them and `docs/decisions/0007-baseline-benchmarks.md` for the full
  methodology and the Pause/Resume finding.
- **Phase 2B** profiling and latency investigation, ahead of Phase 2C
  data-structure optimisation. No production code changed. Since `perf` and
  `valgrind` are unavailable in this environment, `gprof` is the primary
  tool, fed by a new `backend/benchmarks/profiling/` directory of
  target-specific gprof amplification drivers (plain executables, no Google
  Benchmark, no gtest, off by default) plus a small set of Google-Benchmark
  decomposition primitives (`profiling_decomposition_benchmark.cpp`) and an
  exact allocation counter used only by the drivers. A new, off-by-default
  `MERCURY_ENABLE_PROFILING` CMake option adds `-pg` globally (verified to
  reach `mercury_core`'s own object files, not just the drivers) for a
  separate build tree used only to generate gprof data; no Phase 2A number
  is affected. Findings confirmed the documented O(N) cancel/replace scan
  runs one to three times per mutating operation (not merely once, per two
  source-level redundancies identified and confirmed by exact call count),
  and produced exact allocation evidence for `Sweep` and `Replace_MoveCrossing`.
  `Cancel_Early`'s cause remains open. See
  `docs/decisions/0008-profiling-findings.md` for the full methodology,
  per-target findings, and ranked Phase 2C candidates.
- **Phase 2C** replaced `OrderBook`'s O(N) by-id lookup with an
  `OrderId -> {Side, Price, iterator}` location index (`locations_`, which
  also absorbed Phase 1D's `active_ids_`), and changed `PriceLevel`'s FIFO
  storage from `std::deque<Order>` to `std::list<Order>` — the property this
  phase needed was a per-order handle that survives an interior cancel
  anywhere else in the same level, which `std::deque` cannot offer (an
  interior `erase` invalidates every other iterator and reference in that
  deque) but `std::list` does (`erase(it)` invalidates only `it`).
  `find_resting`/`remove_resting`/`reduce_resting` are now O(log N) with no
  linear scan in any case, down from up to three scan-equivalent passes
  (Phase 2B's H1/H2). This is a measured, explicit trade-off, not an
  across-the-board win: cancel/replace at depth 10,000 improved 20.9x–72.9x,
  while `Rest_SamePrice` and `Sweep` regressed materially (34–51%) from
  `std::list`'s per-node allocation replacing `std::deque`'s amortized
  chunked storage, and the larger `MixedWorkload` cases improved overall
  (cancel/replace-heavy relative to the adversarial all-singleton-levels
  sweep). Public API of `OrderBook`/`MatchingEngine`/`Execution` is
  unchanged. See `docs/decisions/0009-order-location-index.md` for the full
  design comparison (including why a `{Side, Price}`-only index was
  rejected: the Phase 2A/2B cancel/replace fixtures use one single deep
  price level, so that design would retain the O(K) within-level scan and
  not address the measured bottleneck), the complete before/after benchmark
  table, and known limitations.

- **Phase 3A** the TCP order-entry gateway: Mercury is now a network-accessible
  service. Two new libraries sit above the engine, with the boundary enforced
  by what each links, not by convention:
  `mercury_order_entry` (`Command` / `Response` value types, the order-entry
  codec, and `OrderEntryService` — the only caller of `MatchingEngine`) depends
  on `mercury::core` **only** and has no Asio/socket dependency;
  `mercury_gateway` (`TcpServer` acceptor + per-connection `Session`) adds
  standalone Asio (pinned `asio-1-38-2`, fetched like GoogleTest/Benchmark,
  attached only to the networking targets — **not** Boost.Asio, see ADR 0010).
  `mercury_server` wires one `MatchingEngine` to one `TcpServer` on a
  **single-threaded `io_context`**, so matching stays serialized across all
  clients. A `Session` is `shared_ptr`-owned by its own outstanding async
  handlers; `TcpServer` keeps `weak_ptr`s and prunes them, so the registry
  cannot grow without bound. Per-connection inbound framing and per-connection
  queued-response memory are both bounded, and the write path keeps at most one
  `async_write` outstanding per socket so responses cannot interleave. Expected
  domain-invalid input becomes a rejection with the connection left open;
  `std::bad_alloc` and other unexpected failures are not turned into client
  errors — they close that one connection. `mercury_core` is unchanged. See
  `docs/decisions/0010-tcp-order-entry-gateway.md` and
  `backend/gateway/README.md`.

- **Phase 3B** the compact binary order-entry protocol: the throwaway Phase 3A
  line-oriented text codec was replaced by an explicit length-prefixed **binary
  protocol, version 1** and deleted (parser, newline framing, text serializer,
  their tests, the `--max-line` knob). A frame is a fixed 12-byte header
  (`version`, `msg_type`, `flags`, `payload_len`, `correlation_id`; all
  multi-byte fields big-endian) plus a fixed payload; `NEW` / `CANCEL` /
  `REPLACE` in, `EXECUTION` / `ACK` / `REJECT` out, `EXECUTION`* before the
  terminal `ACK`, `correlation_id` echoed on every response frame. Signed `i64`
  fields use a big-endian two's-complement pattern decoded by portable
  arithmetic — no struct serialization, no `reinterpret_cast`/`memcpy` of
  aggregates, no host-endianness or `sizeof(enum)` dependence. The whole codec
  is `mercury/gateway/wire.{hpp,cpp}` in `mercury_order_entry`, standard-library
  only, still no Asio: three socket-free steps (`extract_frames`,
  `decode_payload`, `encode_response`) so it is fully testable without a socket.
  `Session` swapped its newline accumulator for these; `TcpServer`, the
  ownership model, the write queue, `OrderEntryService` logic and `mercury_core`
  are untouched (`FillLine` gained one domain field, `aggressor`, that the text
  `FILL` line had dropped). As predicted by ADR 0010 the change was two free
  functions plus one call site. See
  `docs/decisions/0011-binary-order-entry-protocol.md`,
  `backend/gateway/README.md` and `tools/mercury_client.py` (a
  standard-library-only reference client, an independent implementation of the
  wire format). This completes the functional MVP.

There is still no market orders, time-in-force, event stream, market data, or
persistence. Concurrency (worker pools, sharded books) is Phase 3C.

- **Phase 7** is a documentation/presentation polish pass over the Phase 3B
  MVP: README restructuring, architecture/sequence diagrams, ADR
  cross-linking, and verifying every benchmark and CLI claim against
  committed artifacts and current code. No architecture, matching, protocol,
  or CI change. See the root `README.md`.

## Intended long-term layering

```
        frontend / dashboard            (future — Phase 6)
                |
        API / gateway                   (Phase 3A — TCP order-entry gateway;
                |                         Phase 3B — v1 binary protocol)
        matching engine                 (future — Phase 1)
                |
        in-memory order books           (future — Phase 1)
                |
        events                          (future — Phase 1/5)
                |
    market data  /  persistence         (future — Phase 4 / Phase 5)
```

```mermaid
flowchart TD
    frontend["frontend / dashboard<br/>(future — Phase 6)"]
    gateway["API / gateway<br/>(Phase 3A TCP gateway; Phase 3B binary protocol)"]
    engine["matching engine<br/>(implemented — Phase 1)"]
    books["in-memory order books<br/>(implemented — Phase 1)"]
    events["events<br/>(future — Phase 1/5)"]
    downstream["market data / persistence<br/>(future — Phase 4 / Phase 5)"]

    frontend --> gateway --> engine --> books --> events --> downstream
```

Dependencies point downward only. A lower layer never knows about a higher one.

### Layer notes (all future work)

- **frontend / dashboard** — observation and control surface. Consumes events
  and market data. No business logic.
- **API / gateway** — session handling, wire protocol encode/decode, admission
  control. Translates external messages into engine inputs and engine outputs
  into external messages. *Partially implemented (Phase 3A/3B):* a
  single-threaded TCP order-entry gateway (`mercury_gateway`) over the v1
  compact binary protocol, with the protocol/adapter layer
  (`mercury_order_entry`) kept free of any networking dependency. Concurrency is
  Phase 3C.
- **matching engine** — the deterministic core. Consumes normalised commands,
  mutates order books, emits events. Pure computation over in-memory state.
- **in-memory order books** — the data structures the engine operates on.
- **events** — the ordered output stream describing every state change
  (accepts, cancels, trades, book deltas). The integration seam for market
  data, persistence and the frontend.
- **market data / persistence** — downstream consumers of the event stream.
  Persistence also feeds recovery on restart.

## Architectural rule

> **The matching engine must remain independent of networking, persistence, UI,
> and database concerns.**

The engine is a function of its inputs: given the same sequence of commands and
the same starting state it must produce the same sequence of events and the same
ending state, with no I/O, no clock reads, and no global mutable state. Every
other subsystem depends on the engine; the engine depends on none of them. This
is what keeps the core testable, deterministic, and benchmarkable in isolation.

## Cross-cutting conventions (planned)

- Prices are integer ticks. Floating point is never used for price or money.
- Ownership is explicit; resources are RAII-managed.
- No hidden global mutable state.
- Every matching behaviour gets a deterministic test.
