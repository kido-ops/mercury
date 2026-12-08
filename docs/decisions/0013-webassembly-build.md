# 0013 — WebAssembly build and browser front end (Phase 5/6)

- **Status:** accepted
- **Date:** 2026-12-06
- **Phase:** 5 (wasm), 6 (frontend)

## Decision

The **same** `mercury_core` and `mercury_sim` sources are compiled to wasm32
with Emscripten. Only `backend/wasm/bindings.cpp` is browser-specific: an
Embind class `Market` wrapping `Simulator`.

- Bulk data (book depth, trade tape) crosses the boundary as zero-copy
  `Float64Array` views over buffers owned by `Market`; a 60 fps UI never builds a
  JS object per order or per level. Views are valid until the next call that
  refills the buffer, so the UI copies them immediately.
- Output is an ES module (`web/engine/mercury.mjs` + `mercury.wasm`, ≈58 KB)
  usable from both the browser and Node (for the parity test).
- The front end (`web/`) is dependency-free HTML/CSS/JS with canvas charts, so
  it deploys as static files with no build step.

## Verification

```
node web/test/parity.mjs   # wasm tape hash == native tape hash
```

| seed | steps | native arm64 | wasm32 (Node) |
|---|---:|---|---|
| 42 | 20,000 | `8fbf89ace9d74c8b` | `8fbf89ace9d74c8b` |
| 42 | 200,000 | `4da962bbdee60962` | `4da962bbdee60962` |

## Consequences

- Any change to agent logic, `Rng` or parameter defaults changes the golden
  hash; the native test and the parity script must be updated together.
- Exceptions are not enabled in the wasm build: an engine precondition failure
  aborts the module rather than throwing into JS. The simulator never violates
  engine preconditions (covered by the invariant tests).
