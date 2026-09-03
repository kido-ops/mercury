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

**Phase 0 — infrastructure only.**

There is no trading functionality in the repository yet. The current code is a
project skeleton: build system, test harness, benchmark harness, formatting and
lint configuration, sanitizer wiring and CI. The only compiled code is a trivial
`mercury::version()` function that exists to prove the toolchain works.

Mercury does **not** currently support trading, order entry, matching, or market
data of any kind.

## Roadmap

| Phase | Scope |
| ----- | ----- |
| 0 | Project foundation and tooling *(current)* |
| 1 | Limit order book + matching engine |
| 2 | Benchmarking and profiling |
| 3 | Networking / binary protocol |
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
