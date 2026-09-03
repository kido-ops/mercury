# 0001 — Project foundation

- **Status:** accepted
- **Date:** 2026-09-02
- **Phase:** 0

## Context

Mercury needs a foundation that makes correctness verifiable, behaviour
reproducible, and performance measurable before any trading logic is written.
This record captures the baseline choices.

## Decisions

### C++20

The domain (an exchange core) is latency-sensitive and benefits from manual
control over memory layout and allocation. C++20 is broadly available in current
toolchains and adds features that make correct code easier to write —
`concepts`, `<span>`, designated initialisers, `constexpr` improvements,
`[[likely]]`/`[[unlikely]]`, `<bit>`. We disable compiler extensions so the code
stays portable across GCC, Clang and MSVC. We do not require C++23 because
toolchain support is still uneven.

### CMake

CMake is the de facto standard for C++ and is what GoogleTest, Google Benchmark
and CI runners already expect. `FetchContent` pins exact dependency revisions in
tree, which serves reproducibility without a submodule or package-manager
dependency. `compile_commands.json` is exported so `clang-tidy` and editors work
with zero extra configuration.

### GoogleTest and Google Benchmark

GoogleTest integrates with CTest, supports fixtures and parameterised/typed
tests (needed later for deterministic matching tests), and is universally
understood. Google Benchmark handles the statistical mechanics of
microbenchmarking — warmup, iteration counts, noise reporting — so performance
claims can rest on a defensible measurement method rather than ad hoc timing.
Both are fetched at pinned tags.

### Correctness precedes optimisation

A fast wrong exchange is worthless. The engine will be built to a tested
specification first. Optimisation happens only after there is a correct
baseline, a benchmark that reproduces the cost, and a profile that localises it.
This ordering is a project rule, not a preference.

### Performance claims require reproducible benchmarks

Hosted CI runners and developer laptops are noisy; intuition about C++
performance is frequently wrong. Any statement about latency or throughput must
be backed by a committed benchmark, the command to run it, and the environment
it was measured on. CI runs benchmarks only as a build/run smoke test and
enforces no timing thresholds.

### The matching engine stays isolated from infrastructure

The engine must be a pure function of its inputs so it can be tested
exhaustively and deterministically, replayed for recovery, and benchmarked
without a network or disk in the loop. Networking, persistence, databases and UI
depend on the engine through an event stream; the engine depends on none of
them. Allowing infrastructure concerns to leak inward would forfeit
determinism and testability — the two properties everything else is built on.

## Consequences

- Contributors need a C++20 compiler and CMake 3.24+.
- First configure downloads GoogleTest and Google Benchmark (network required).
- Dependency direction is enforced by review and by keeping the engine free of
  I/O, clocks and globals.
