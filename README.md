# Mercury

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

## Status

**Phase 3B — compact binary order-entry protocol.**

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
| 4 | Market data + simulator |
| 5 | Persistence / recovery |
| 6 | Frontend / dashboard |

Each phase is additive and must not compromise the isolation of the matching
engine (see `docs/architecture.md`).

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

`scripts/sanitize.sh` runs exactly this sequence.

## Benchmarks

```sh
cmake -S . -B build -DMERCURY_BUILD_BENCHMARKS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/backend/benchmarks/mercury_core_benchmarks
```

The Phase 0 benchmark is a wiring smoke test only. Its numbers are not
meaningful and must not be quoted.

## Run the server

```sh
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

`SIGINT` / `SIGTERM` shuts the server down cleanly. Flags and the full
byte-level protocol are in
[`backend/gateway/README.md`](backend/gateway/README.md) and
[`docs/decisions/0011-binary-order-entry-protocol.md`](docs/decisions/0011-binary-order-entry-protocol.md).
The gateway is built by default; pass `-DMERCURY_BUILD_GATEWAY=OFF` to skip it
(and its Asio fetch).

## Formatting and lint

Formatting is defined by `.clang-format` (LLVM style, 100-column limit).

```sh
# check only (used by CI)
scripts/format.sh

# reformat in place
scripts/format.sh --fix
```

`clang-tidy` is configured by `.clang-tidy` and runs against the compilation
database:

```sh
scripts/lint.sh          # configures ./build if needed, then runs clang-tidy
```

## Layout

```
backend/     mercury_core library, the gateway, tests and benchmarks
docs/        architecture notes and decision records
scripts/     developer convenience scripts
tools/       standalone dev utilities (binary-protocol reference client)
.github/     CI workflows
```

## License

MIT. See [LICENSE](LICENSE).
