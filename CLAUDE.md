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

Phase 0 is complete: build system, GoogleTest + Google Benchmark harnesses
(via CMake `FetchContent`), `.clang-format`, `.clang-tidy`, sanitizer wiring,
and GitHub Actions CI. The only compiled code is `mercury::version()` in
`backend/`, which exists solely to exercise the toolchain. No trading-domain
types exist yet. See `docs/architecture.md` and `docs/decisions/`.
