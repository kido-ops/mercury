# Mercury

[![CI](https://github.com/kido-ops/mercury/actions/workflows/ci.yml/badge.svg)](https://github.com/kido-ops/mercury/actions/workflows/ci.yml)

**A stock exchange that does not exist, checked against one that does.** A C++20
matching engine and an agent-based market run in the browser via WebAssembly.
The market is used to study why flash crashes happen, and its statistics are
compared with a full day of raw Nasdaq order data and live Bitcoin trades.

**[Live terminal](https://mercury-exchange.vercel.app)** ·
**[Research note](https://mercury-exchange.vercel.app/research/)** ·
[How it was calibrated](docs/decisions/0017-order-slicing-and-intraday-calibration.md)

![A forced seller dumps 100,000 lots in 20 seconds; the price falls about 12% and recovers as arbitrage capital returns](docs/img/crash.gif)

*A forced seller dumps 100,000 lots in 20 s. Market makers hit their limits, the
price falls ~12% below value and recovers as arbitrage capital arrives. This
pace is the worst case in the [crash study](web/research/): selling faster trips
the price band, selling slower gets absorbed.*

Mercury is an educational electronic trading system written in modern C++. It is
built as a study of how a real exchange core is engineered: a limit order book
and matching engine at the centre, with networking, market data, persistence and
a dashboard layered around it over time. The project treats the exercise as a
systems-engineering problem first and a trading problem second.

Mercury is an educational electronic trading system focused on:

- **Correctness** — behaviour is specified and tested before it is trusted.
- **Modern C++** — C++20, RAII, explicit ownership, no hidden global state.
- **Systems engineering** — clear layering, clean dependency direction,
  reproducible builds.
- **Measurable performance** — performance work is driven by benchmarks and
  profiles, never by intuition.

## Live market, in your browser

Phases 4–6 put Mercury under load. A deterministic **agent-based market** trades
against the C++ engine and is compiled to **WebAssembly**. The browser draws it as
a trading terminal: candles, depth ladder, time & sales and a live return
distribution.

```bash
python3 -m http.server 5199 --directory web   # then open http://localhost:5199
```

- **It behaves like a market.** Fat tails (tail exponent ≈ 3.5), volatility
  clustering, uncorrelated returns, long-memory order flow (γ ≈ 0.65) and an
  intraday U-shape all *emerge* from the agents. A test suite pins them over three
  independent five-day runs. Square-root impact does not, and the reason is
  documented. See [ADR 0015](docs/decisions/0015-market-realism-and-crash-study.md).
- **Agents.**
  - Market makers quote post-only, skew for inventory and learn from flow.
  - Arbitrageurs see the latent value and hold positions ∝ mispricing².
  - Institutions split Pareto-sized metaorders into child orders.
  - Trend followers.
  - Retail flow arrives as a Hawkes process (branching ratio 0.67), and brokers
    slice each market order into bursts of child orders.
- **Same code, every platform.** The browser runs the exact `mercury_core` +
  `mercury_sim` sources, and the trade tape is **bit-identical** on native arm64
  and wasm32. That takes a portable xoshiro256** RNG, Irwin–Hall normals,
  Pareto draws from `sqrt` plus a fixed Newton cube root (never `pow`/`log`),
  `-ffp-contract=off` and no clocks. `node web/test/parity.mjs` checks it, and the
  hash is shown live.
- **Scenarios.** News shocks, a forced seller, a market-maker liquidity pull.
  You can also trade against the agents through the same matching engine.

### Research: a flash crash is a throughput problem

[`web/research/`](web/research/) is a study run on this market, where the true
price is known and never moves. Across 1,512 forced-seller runs, crash depth is a
**phase transition** in the selling *rate* relative to arbitrage throughput.
Below the threshold, size barely matters; above it, the price falls 30–60×
further. The threshold comes from the agents' parameters, not a fit. The price
band acts as a circuit breaker, so the most damaging sale is one paced *just*
slowly enough to fill. The data comes from `mercury_crash_experiment` and
`mercury_stylized_facts`; every figure is computed from that JSON in the page.

### Checked against real markets

The same estimators run on real data. **Nasdaq:** one full day of raw
TotalView-ITCH; the order books are rebuilt message by message and the 3.5 GB
feed is streamed through `tools/itch/`, never stored. **BTC-USD:** every
Coinbase trade, streamed live into the terminal over the public WebSocket.
The first comparison exposed two gaps: almost no short-lag order-flow memory
(lag-1 sign ACF 0.06 vs 0.45) and a shallow intraday U
([ADR 0016](docs/decisions/0016-real-market-comparison.md)). Model v2 adds broker
slicing of retail orders and a sharper opening bell, and nothing else. Lag-1
memory rose to 0.35, the tail exponent moved from 4.0 to 3.5 (Nasdaq 3.2), and
the opening half hour went from 9% to 15% of volume (Nasdaq 22%). A first
attempt, retail herding on the tape, was rejected because it destabilised the
market ([ADR 0017](docs/decisions/0017-order-slicing-and-intraday-calibration.md)).

### Core change: pooled node allocator

The order book's containers (`std::map` levels, per-level `std::list` FIFOs, the
order-location index) now allocate from per-book fixed-size free-list pools
instead of `operator new`
([ADR 0014](docs/decisions/0014-node-pool-allocator.md)). End to end, the
simulator runs 26% faster with an identical tape hash; cancel paths improve the
most.

Design and calibration notes:
[ADR 0012](docs/decisions/0012-agent-based-market-simulator.md) ·
[ADR 0013](docs/decisions/0013-webassembly-build.md) ·
[ADR 0014](docs/decisions/0014-node-pool-allocator.md) ·
[ADR 0015](docs/decisions/0015-market-realism-and-crash-study.md) ·
[ADR 0016](docs/decisions/0016-real-market-comparison.md) ·
[ADR 0017](docs/decisions/0017-order-slicing-and-intraday-calibration.md).

> Phases 0–3B (matching core, benchmarks, gateway, binary protocol) are the
> original work of the Mercury project ([ko-mode/mercury-exchange-simulator](https://github.com/ko-mode/mercury-exchange-simulator), MIT).
> Phases 4–6 (simulator, WebAssembly build, browser terminal), the pooled
> allocator, the stylized-facts work and the crash study were added in this fork.

## Engineering highlights

- Deterministic price-time-priority matching engine — a pure function of its
  inputs, no I/O, no clock reads, no global mutable state.
- Integer-tick pricing throughout; floating point is never used for price or
  quantity.
- FIFO price levels with partial fills and multi-level sweeps.
- Cancellation and replace semantics, including a same-price fast path that
  preserves FIFO position and price-change replace that re-enters the
  matching path.
- Invariant and differential testing against an independent, deliberately
  differently-implemented `ReferenceEngine`, plus fixed-seed randomized
  operation sequences.
- Reproducible Google Benchmark workloads with a documented measurement
  methodology (manual timing, not `PauseTiming`/`ResumeTiming` — see
  [ADR 0007](docs/decisions/0007-baseline-benchmarks.md)).
- Profiling-guided optimization: gprof findings (ADR 0008) identified the
  cancel/replace scan as the dominant cost, motivating ADR 0009.
- An `OrderId -> {Side, Price, iterator}` location index replacing an O(N)
  linear scan, giving O(log N) cancel/replace lookup with no scan in any
  case.
- Measured **20.9x–72.9x** lower latency on six selected 10,000-depth
  cancel/replace benchmarks — a documented trade-off, not a free win (see
  [Benchmarks](#benchmarks) below).
- A single-threaded Asio TCP order-entry gateway, with the protocol/adapter
  layer kept free of any networking dependency.
- A compact, explicitly versioned binary wire protocol (12-byte header,
  big-endian, correlation-id tagged).
- An independent Python reference client that re-implements the wire format
  from scratch — a successful round trip is a genuine cross-implementation
  check, not a tautology.
- ASan/UBSan validation and a two-compiler (GCC 13 / Clang 18) build matrix
  in CI.

## Status

**Phase 3B — compact binary order-entry protocol.** Phase 7 (documentation
and presentation polish, this pass) is in progress; it changes no
production code, tests, benchmark sources, protocol semantics, or CI
configuration.

The matching core (`mercury_core`) is complete through Phase 2C: a
price-time-priority limit order book and matching engine with cancellation,
modify/replace, an order-location index, an invariant/differential test suite,
and a benchmark/profiling harness. It is a pure function of its inputs — no
I/O, no clock, no global state.

Phase 3A put a **single-threaded TCP order-entry gateway** in front of it
(`mercury_gateway` / `mercury_server`); Phase 3B replaced the temporary text
command format with an explicit **length-prefixed binary protocol, version 1**
(12-byte frame header, big-endian, `NEW` / `CANCEL` / `REPLACE` in,
`EXECUTION` / `ACK` / `REJECT` out) and deleted the text codec. The
protocol/adapter layer (`mercury_order_entry`) still has no networking
dependency and the engine is unchanged. See
[`backend/gateway/README.md`](backend/gateway/README.md),
[`docs/decisions/0011-binary-order-entry-protocol.md`](docs/decisions/0011-binary-order-entry-protocol.md)
and [`docs/decisions/0010-tcp-order-entry-gateway.md`](docs/decisions/0010-tcp-order-entry-gateway.md).

This completes the functional MVP. Still absent: concurrency (Phase 3C),
market data, persistence, and any UI.

## Roadmap

| Phase | Scope |
| ----- | ----- |
| 0 | Project foundation and tooling |
| 1 | Limit order book + matching engine |
| 2 | Benchmarking and profiling |
| 3 | Networking / binary protocol *(current: 3B binary protocol; 3A TCP gateway done)* |
| 4 | Market data + simulator *(simulator done: ADR 0012)* |
| 5 | Persistence / recovery |
| 6 | Frontend / dashboard *(done: WebAssembly + browser UI, ADR 0013)* |
| 7 | Documentation / presentation polish *(this pass — no functional change)* |

Each phase is additive and must not compromise the isolation of the matching
engine (see `docs/architecture.md`).

## Architecture

```mermaid
flowchart TD
    client["Python client\n(tools/mercury_client.py)"]
    gateway["Asio TCP gateway\n(mercury_gateway / mercury_server)"]
    codec["Binary codec / framing\n(mercury::gateway::wire)"]
    service["OrderEntryService\n(mercury_order_entry)"]
    engine["MatchingEngine\n(mercury_core)"]
    book["OrderBook"]

    client -- "binary TCP" --> gateway
    gateway --> codec
    codec --> service
    service --> engine
    engine --> book
```

Four layers, dependency direction downward only:

- **Transport** (`mercury_gateway`) — `TcpServer` / `Session`, Asio-based,
  single-threaded `io_context` so matching stays serialized. Depends on the
  protocol layer and Asio.
- **Protocol** (`mercury::gateway::wire`, inside `mercury_order_entry`) —
  the binary codec: frame extraction, payload decode, response encode. No
  Asio dependency; testable without a socket.
- **Application/service** (`OrderEntryService`, inside `mercury_order_entry`)
  — the sole caller of `MatchingEngine`; translates decoded commands into
  engine calls and engine results into responses. Depends on `mercury_core`
  only.
- **Matching/domain core** (`mercury_core`) — `MatchingEngine` and
  `OrderBook`. No networking, persistence, database, or UI dependency of any
  kind (see [Architectural rule](docs/architecture.md#architectural-rule)).

Full layering rationale, including planned future layers (market data,
persistence, frontend): [`docs/architecture.md`](docs/architecture.md).

## Matching semantics

Every trade executes at the resting (**maker**) order's price, not the
incoming (**taker**) order's. An incoming order sweeps best-price-first,
oldest-order-first within a price level, stopping when it is filled, the
opposite side is empty, or the best opposite price no longer crosses its
limit; any unfilled remainder rests at the incoming order's own limit price.
A partially-filled resting order keeps its FIFO position. `cancel(id)` and
`replace(id, price, qty)` locate a resting order via the `OrderId ->
{Side, Price, iterator}` location index (O(log N), no scan); `replace`
either shrinks an order in place (same price, smaller quantity — FIFO
position kept) or removes-and-re-matches it (any price change, or a
same-price increase — FIFO position lost). Full rules and edge cases:
[ADR 0004](docs/decisions/0004-matching-engine.md) and
[ADR 0005](docs/decisions/0005-cancel-replace.md).

Concretely, a resting BUY crossed by an incoming SELL:

```mermaid
sequenceDiagram
    participant C as Client
    participant G as Gateway
    participant E as MatchingEngine

    Note over E: resting BUY 100 @ 10050
    C->>G: NEW SELL 40 @ 10050
    G->>E: process(order)
    E-->>G: EXECUTION (maker=BUY, taker=SELL, qty=40)
    G-->>C: EXECUTION
    G-->>C: ACK FILLED
```

The incoming SELL (40) is fully filled by this one execution, so its
terminal `ACK` is `FILLED` — `ACK.status` describes the submitted order, not
the resting maker. The 60 remaining on the resting BUY is untouched by this
exchange; it is still resting and would show up in a subsequent `CANCEL` (see
the [demo](#demo) below, where exactly this happens).

## Binary protocol (summary)

Full byte-level spec, including every payload's byte layout:
[`docs/decisions/0011-binary-order-entry-protocol.md`](docs/decisions/0011-binary-order-entry-protocol.md).
Complete field tables and framing bounds:
[`backend/gateway/README.md`](backend/gateway/README.md).

Every frame is a fixed 12-byte header (all multi-byte fields big-endian)
plus a fixed-size payload:

| Field | Size | Meaning |
|---|---:|---|
| `version` | 1 byte | protocol version, currently `0x01` |
| `msg_type` | 1 byte | see below |
| `flags` | 2 bytes | reserved, `0x0000` |
| `payload_len` | 4 bytes | payload byte count |
| `correlation_id` | 4 bytes | opaque client tag, echoed on every response |

**Inbound** (client → server): `NEW`, `CANCEL`, `REPLACE`.
**Outbound** (server → client): `EXECUTION`, `ACK`, `REJECT`.

- Per request the server emits zero or more `EXECUTION` frames followed by
  exactly one terminal `ACK` (or one `REJECT` instead), all carrying the
  request's `correlation_id` — so a client can pipeline multiple in-flight
  requests and still tell which response answers which request.
- `REJECT.category` distinguishes a **business** reject (invalid order,
  duplicate id, engine rejection — connection stays open) from a
  **protocol** reject (unsupported version, unknown message type,
  malformed frame — the connection closes after the reject frame flushes).
- The `version` byte makes the protocol explicitly versioned; a client
  speaking a version the server doesn't support gets a protocol `REJECT`
  and the connection closes.

## Prerequisites

- A C++20 compiler (GCC 12+ or Clang 15+ recommended)
- CMake 3.24 or newer
- Git (used by CMake `FetchContent` to fetch GoogleTest and Google Benchmark)
- Optional: `clang-format` and `clang-tidy` (version 16+ recommended) for
  formatting and lint
- Optional: Ninja

Linux is the primary supported development environment.

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
```

Useful options (all shown with their defaults):

| Option | Default | Effect |
| ------ | ------- | ------ |
| `MERCURY_BUILD_TESTS` | `ON` | Build unit tests |
| `MERCURY_BUILD_BENCHMARKS` | `ON` | Build benchmarks |
| `MERCURY_BUILD_GATEWAY` | `ON` | Build the TCP gateway (and fetch Asio) |
| `MERCURY_ENABLE_ASAN` | `OFF` | Build with AddressSanitizer |
| `MERCURY_ENABLE_UBSAN` | `OFF` | Build with UndefinedBehaviorSanitizer |

## Test

```sh
cmake -S . -B build -DMERCURY_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

## Sanitizers

AddressSanitizer and UndefinedBehaviorSanitizer are off by default. When enabled
the flags are applied to every compile and link step in the build, so use a
dedicated build directory. Sanitizer builds are intended for tests, not
benchmarks.

```sh
cmake -S . -B build-san -DCMAKE_BUILD_TYPE=Debug \
  -DMERCURY_BUILD_TESTS=ON -DMERCURY_BUILD_BENCHMARKS=OFF \
  -DMERCURY_ENABLE_ASAN=ON -DMERCURY_ENABLE_UBSAN=ON
cmake --build build-san
ctest --test-dir build-san --output-on-failure
```

`scripts/sanitize.sh` runs exactly this sequence. CI runs this same build on
Clang 18 on every push (see [`.github/workflows/ci.yml`](.github/workflows/ci.yml)).

## Benchmarks

```sh
cmake -S . -B build -DMERCURY_BUILD_BENCHMARKS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/backend/benchmarks/mercury_core_benchmarks
```

CI only runs a `--benchmark_min_time=0.01s` smoke pass (proves the binary
builds and runs); its numbers are not meaningful and must not be quoted. For
a statistically stable local run, see
[`backend/benchmarks/README.md`](backend/benchmarks/README.md).

### Results: order-location index (Phase 2C)

ADR 0009 replaced `OrderBook`'s O(N) by-id lookup with an `OrderId ->
{Side, Price, iterator}` index, which required changing `PriceLevel`'s FIFO
storage from `std::deque<Order>` to `std::list<Order>`. The following table
is the direct 10,000-depth cancel/replace target of that change, independently
recomputed from the committed raw JSON below — not copied from any prior
write-up:

| Benchmark (10,000-order price level) | Before (ns, mean) | After (ns, mean) | Speedup |
|---|---:|---:|---:|
| Cancel_Middle | 29,555.65 | 1,254.28 | ~23.6x |
| Cancel_Late | 24,737.07 | 1,182.48 | ~20.9x |
| Replace_Downsize | 26,127.38 | 358.52 | ~72.9x |
| Replace_Upsize | 42,984.04 | 1,378.82 | ~31.2x |
| Replace_MoveNonCrossing | 41,565.25 | 1,800.02 | ~23.1x |
| Replace_MoveCrossing | 45,365.86 | 2,066.19 | ~22.0x |

Source: [`bench-results/before.json`](bench-results/before.json) /
[`after.json`](bench-results/after.json) (Google Benchmark JSON, manual
timing, mean of 5 repetitions), same machine, same command, back to back.
Full 19-benchmark before/after table and design rationale:
[ADR 0009](docs/decisions/0009-order-location-index.md).

**Caveats:**

- These are **latency** measurements (Google Benchmark manual timing of a
  single cancel/replace operation), not throughput.
- Measured on one shared/virtualized WSL2 development machine, back to back,
  same session — not an isolated benchmark host. No CPU model string was
  captured, only core count/frequency/cache topology
  (`cpu_scaling_enabled: false`, 16 cores, 2304 MHz per the committed JSON
  context). Do not compare these absolute nanosecond figures across
  machines.
- **This is a trade-off, not a strict win.** In the same before/after run,
  `Rest_SamePrice` regresses ~34%, `Sweep` regresses ~34–51% depending on
  depth, and `PartialMaker` regresses ~22% — these regressions are
  **measured**, not estimated. Larger mixed workloads improve overall
  (~15–18% at depth 2,000–5,000) because realistic traffic is
  cancel/replace-heavy relative to the adversarial all-singleton-price-level
  `Sweep` fixture.
- The indexed design trades some performance in insertion- and
  traversal-heavy workloads for substantially faster cancellation and
  replacement. Moving price levels from `std::deque` to `std::list`
  introduces per-node allocation and different locality characteristics
  that may contribute to these regressions; hardware-counter/cache effects
  were not measured.
- No claim of general system speedup, no throughput claim, no
  production/HFT latency claim, and no measured cache/hardware-effect claim
  beyond what's stated above.

## Demo

```sh
# terminal 1
cmake --build build --target mercury_server
./build/backend/gateway/mercury_server --port 9001 --instrument 1
```

In another shell, drive it with the standard-library-only reference client
(which encodes/decodes the v1 binary protocol independently of the C++ codec):

```sh
python3 tools/mercury_client.py --port 9001 \
    new 1 buy 10050 100  new 2 sell 10050 40  cancel 1
```

```
-> NEW      cid=1 (25 payload bytes)
   <- ACK       cid=1 order=1 RESTED filled=0 resting=100
-> NEW      cid=2 (25 payload bytes)
   <- EXECUTION cid=2 maker=1 taker=2 price=10050 qty=40 aggressor=SELL
   <- ACK       cid=2 order=2 FILLED filled=40 resting=0
-> CANCEL   cid=3 (8 payload bytes)
   <- ACK       cid=3 order=1 CANCELLED filled=0 resting=0
```

Walking through it: order 1 (BUY 100 @ 10050) rests in full (`RESTED`).
Order 2 (SELL 40 @ 10050) crosses it — one `EXECUTION` for the 40 that
traded, then order 2's own terminal `ACK FILLED` (it was fully filled, see
[Matching semantics](#matching-semantics) above). Order 1 still has 60
resting; `CANCEL 1` removes that remainder (`ACK CANCELLED`).

`SIGINT` / `SIGTERM` shuts the server down cleanly. The gateway is built by
default; pass `-DMERCURY_BUILD_GATEWAY=OFF` to skip it (and its Asio fetch).

## Testing strategy

Mercury tests in layers, not just by count — run `ctest --test-dir build -N`
for the current total, since this grows with every additive phase:

- **Unit tests** — domain primitives, `Order`, `PriceLevel`, `OrderBook`,
  and the order-location index individually
  (`backend/tests/types_test.cpp`, `order_test.cpp`, `price_level_test.cpp`,
  `order_book_test.cpp`, `order_location_index_test.cpp`).
- **Matching/cancel/replace behavior tests** — `matching_engine_test.cpp`,
  `cancel_replace_test.cpp`, `execution_test.cpp`, `sequence_test.cpp`.
- **Invariant tests** — `invariant_test.cpp` checks book-structure
  invariants (uncrossed, FIFO-preserving, count-consistent) entirely
  through the public API, never container internals, so they stay valid
  across a representation change.
- **Differential tests** — `generated_test.cpp` replays scripted and
  fixed-seed `std::mt19937_64`-generated operation sequences through both
  `MatchingEngine` and a deliberately independent, differently-implemented
  `ReferenceEngine`, checking agreement after every operation.
- **Binary codec tests** — `backend/gateway/tests/wire_test.cpp`: byte-exact
  encode/decode/framing, with every expected byte sequence hand-written from
  the ADR 0011 spec, never produced by the encoder under test.
- **Service tests** — `order_entry_service_test.cpp`: the adapter layer
  against a real `MatchingEngine`, including its own differential check.
- **TCP integration tests** — `server_loopback_test.cpp`: the real server
  over an ephemeral loopback port — every request type, fragmentation
  (byte-at-a-time, split header, split payload), batching, protocol and
  business rejects, reconnect, multiple clients, clean shutdown,
  backpressure.
- **Sanitizers** — the full suite runs under AddressSanitizer and
  UndefinedBehaviorSanitizer in CI; `scripts/sanitize.sh` runs the same
  build locally.

As of this writing (Phase 3B/7): 163 core-library tests, 74 gateway tests
(237 total). Treat this as a snapshot, not a guaranteed current figure.

## Repository structure

```
backend/
  include/mercury/     domain types, order book, matching engine (public headers)
  src/                  mercury_core implementation
  tests/                unit, invariant, and differential tests (mercury_core_tests)
  benchmarks/           Google Benchmark workloads + gprof profiling drivers
  gateway/
    include/, src/      wire codec, OrderEntryService, TcpServer, Session
    app/                mercury_server executable entry point
    tests/               codec, service, and TCP loopback tests
docs/
  architecture.md       intended long-term shape, phase-by-phase log
  decisions/             ADRs 0001-0011
bench-results/          committed before/after Google Benchmark JSON (Phase 2C)
tools/                  mercury_client.py — independent binary-protocol reference client
scripts/                format.sh, lint.sh, sanitize.sh
.github/workflows/      CI: build+test matrix, ASan/UBSan, clang-format
```

## Design decisions

Full records in [`docs/decisions/`](docs/decisions/); superseded decisions
are annotated in place rather than rewritten.

| ADR | Decision |
|---|---|
| [0001](docs/decisions/0001-project-foundation.md) | Project foundation: C++20, CMake `FetchContent`, GoogleTest/Benchmark, engine isolation rule |
| [0002](docs/decisions/0002-domain-primitives.md) | Domain primitives: strong value types, integer-tick `Price`, validate-by-exception |
| [0003](docs/decisions/0003-order-book-baseline.md) | Baseline order book: `std::map` price levels, `std::deque` FIFO *(superseded in part — see ADR 0009)* |
| [0004](docs/decisions/0004-matching-engine.md) | Matching engine: maker-price execution, sweep/rest semantics |
| [0005](docs/decisions/0005-cancel-replace.md) | Cancel/replace: linear-scan lookup baseline *(superseded — see ADR 0009)* |
| [0006](docs/decisions/0006-invariant-testing.md) | Invariant testing: differential oracle, generated sequences |
| [0007](docs/decisions/0007-baseline-benchmarks.md) | Baseline benchmarks: manual-timing methodology, Phase 2A findings |
| [0008](docs/decisions/0008-profiling-findings.md) | Profiling findings: gprof analysis of cancel/replace cost |
| [0009](docs/decisions/0009-order-location-index.md) | Order-location index: O(log N) lookup, `std::list` swap, measured trade-offs |
| [0010](docs/decisions/0010-tcp-order-entry-gateway.md) | TCP gateway: Asio architecture *(text protocol superseded — see ADR 0011)* |
| [0011](docs/decisions/0011-binary-order-entry-protocol.md) | Binary protocol v1: byte-level wire specification |
| [0012](docs/decisions/0012-agent-based-market-simulator.md) | Deterministic agent-based market simulator *(amended by ADR 0015)* |
| [0013](docs/decisions/0013-webassembly-build.md) | WebAssembly build, bit-identical tape across platforms |
| [0014](docs/decisions/0014-node-pool-allocator.md) | Pooled node allocator for the order book |
| [0015](docs/decisions/0015-market-realism-and-crash-study.md) | Stylized facts, and the crash-throughput study *(amended by ADR 0017)* |
| [0016](docs/decisions/0016-real-market-comparison.md) | Comparison with real markets: Nasdaq ITCH and live Coinbase |
| [0017](docs/decisions/0017-order-slicing-and-intraday-calibration.md) | Closing the gaps: retail order slicing and a sharper intraday U |

## Limitations and future work

Explicitly out of scope for the current phase (Phase 7 is documentation
only and adds none of this):

- **Phase 3C concurrency** — worker pools, sharded books, lock-free queues.
- Market orders, time-in-force, an event stream, market data broadcasting.
- Persistence, write-ahead logging, snapshots, replay/recovery.
- Authentication, TLS, multi-instrument routing, protocol checksums or
  sequence numbers, heartbeats, a protocol v2.
- A REST API or WebSocket interface (the browser terminal runs the engine in-process via WebAssembly).
- Square-root metaorder impact at realistic scale (ADR 0015).

## Formatting and lint

Formatting is defined by `.clang-format` (LLVM style, 100-column limit).

```sh
# check only (used by CI)
scripts/format.sh

# reformat in place
scripts/format.sh --fix
```

`clang-tidy` is configured by `.clang-tidy` and runs against the compilation
database. It is developer-run, not currently enforced by CI (only
`clang-format` is a CI job):

```sh
scripts/lint.sh          # configures ./build if needed, then runs clang-tidy
```

## License

MIT. See [LICENSE](LICENSE).
