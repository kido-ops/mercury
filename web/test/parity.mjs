// Cross-platform determinism check: the wasm32 build must reproduce the exact
// trade tape of the native build. Expected hashes come from mercury_sim_run /
// the native golden test (backend/sim/tests/simulator_test.cpp).
//
//   node web/test/parity.mjs
import createMercury from '../engine/mercury.mjs';

const cases = [
  { seed: 42, steps: 20_000, hash: '97351fb8805c6e3e' },   // native golden test
  { seed: 42, steps: 200_000, hash: '64706521ac5a97d3' },  // mercury_sim_run 200000 42
];

const M = await createMercury();
let failed = 0;
for (const c of cases) {
  if (!c.hash) continue;
  const market = new M.Market(c.seed);
  const t0 = performance.now();
  market.run(c.steps);
  const ms = performance.now() - t0;
  const got = market.tapeHash();
  const ok = got === c.hash;
  failed += ok ? 0 : 1;
  console.log(`${ok ? 'PASS' : 'FAIL'} seed=${c.seed} steps=${c.steps} wasm=${got} native=${c.hash} ` +
              `(${(market.orders() / ms / 1000).toFixed(2)} M orders/s in wasm)`);
  market.delete();
}
process.exit(failed ? 1 : 0);
