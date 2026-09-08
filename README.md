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

**Phase 3A — TCP order-entry gateway.**

The matching core (`mercury_core`) is complete through Phase 2C: a
price-time-priority limit order book and matching engine with cancellation,
modify/replace, an order-location index, an invariant/differential test suite,
and a benchmark/profiling harness. It is a pure function of its inputs — no
I/O, no clock, no global state.

Phase 3A puts a **single-threaded TCP order-entry gateway** in front of it
(`mercury_gateway` / `mercury_server`), over a deliberately small, temporary
line-oriented text protocol. The protocol/adapter layer (`mercury_order_entry`)
has no networking dependency; the engine is unchanged. See
[`backend/gateway/README.md`](backend/gateway/README.md) and
[`docs/decisions/0010-tcp-order-entry-gateway.md`](docs/decisions/0010-tcp-order-entry-gateway.md).

Still absent: the compact binary protocol (Phase 3B), concurrency (Phase 3C),
market data, persistence, and any UI.

## Roadmap

| Phase | Scope |
| ----- | ----- |
| 0 | Project foundation and tooling |
| 1 | Limit order book + matching engine |
| 2 | Benchmarking and profiling |
| 3 | Networking / binary protocol *(current: 3A TCP gateway)* |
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

## Run the server (Phase 3A)

```sh
cmake --build build --target mercury_server
./build/backend/gateway/mercury_server --port 9001 --instrument 1
```

In another shell, speak the temporary line protocol (one command per line):

```sh
printf 'NEW 1 BUY 10050 100\nNEW 2 SELL 10050 40\nCANCEL 1\n' | nc 127.0.0.1 9001
```

```
OK NEW 1 RESTING 100
FILL 1 2 10050 40
OK NEW 2 FILLED 40
OK CANCEL 1 NOTFOUND
```

`SIGINT` / `SIGTERM` shuts the server down cleanly. Flags and the full protocol
are in [`backend/gateway/README.md`](backend/gateway/README.md). The gateway is
built by default; pass `-DMERCURY_BUILD_GATEWAY=OFF` to skip it (and its Asio
fetch).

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
backend/     mercury_core library, its tests and benchmarks
docs/        architecture notes and decision records
scripts/     developer convenience scripts
.github/     CI workflows
```

## License

MIT. See [LICENSE](LICENSE).
