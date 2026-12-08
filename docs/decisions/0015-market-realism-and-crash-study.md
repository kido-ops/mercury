# 0015 — Market realism (stylized facts) and the crash-throughput study

- **Status:** accepted
- **Date:** 2026-12-06
- **Amends:** [ADR 0012](0012-agent-based-market-simulator.md) (agent population and defaults)
- **Amended by:** [ADR 0017](0017-order-slicing-and-intraday-calibration.md) (retail slicing, intraday shape; the tables below are v1)

## Context

The Phase 4 market (ADR 0012) traded convincingly on screen, but nothing tested
whether it *behaved* like a market. An agent-based model is only useful for
research if it reproduces the statistical regularities seen in every real
equity market (Cont 2001). Measured against those, the first version failed most
of them: Gaussian returns, no volatility clustering, no intraday pattern, and
short-memory order flow.

## Decision

Change the model until the stylized facts **emerge**, then pin them with tests.
None of them is an input. Each mechanism below is a standard explanation from the
literature, not a curve fit.

| Fact | Mechanism added |
|---|---|
| Fat tails, inverse cubic law | Stochastic volatility factor (mean-reverting, multiplicative noise) on the latent value; Pareto(2) news jumps; Pareto(2) retail order sizes |
| Volatility clustering | The same volatility factor also scales retail intensity (√vol); Hawkes self-excitation |
| Long memory of order signs | **Institutions** split Pareto(1.5)-sized metaorders into child orders (Lillo–Mike–Farmer: γ = α − 1 ≈ 0.5) |
| Prices stay anchored, no bubbles | Informed traders hold a **target position ∝ mispricing²** instead of trading per signal: a latent-order-book-style liquidity profile. Institutions lean against their own inventory, so their positions do not random-walk |
| Intraday U-shape | Activity and value volatility scale with `1 + u·x²` over the session; market makers widen at the open |
| No linear predictability | Emerges; market makers' flow learning is capped at ±12 ticks to stop feedback loops |

Determinism is preserved (ADR 0013). Pareto draws use `xmin/√U` and a fixed
8-iteration Newton cube root rather than `pow`, because `sqrt` is correctly
rounded on every IEEE platform and `pow` is not. The arm64 and wasm32 tapes stay
bit-identical, which `web/test/parity.mjs` checks.

### Tests

`StylizedFactsTest` runs three independent 5-session measurements (seeds 1–3,
1.17 M steps each) and asserts loose versions of the empirical values on the
**median**:

- excess kurtosis > 2;
- Hill tail exponent in (2, 6);
- |ACF(r)| < 0.1 for lags 1–5;
- |r| ACF > 0.15 at lag 1 and > 0.03 out to 30 min;
- sign-ACF decay exponent γ in (0.2, 1);
- U-shaped volume with the widest spread at the open, in every run.

A single seed was rejected: one 32-hour sample can land in a calm regime
(kurtosis 1.3 for seed 42). That is a property of fat-tailed processes, not a bug.

`InformedTraderProfitsOnAverage` moved from 20k steps to a full session. With a
target-position informed trader, 20k steps is too short for the mispricing it is
carrying to close; over a session, all 8 seeds profit.

### Results (8 seeds × 10 sessions, `web/research/data/`)

| Fact | Real markets | Mercury (median) |
|---|---|---|
| Excess kurtosis, 1-min | ≫ 0 | 4.1 |
| Tail exponent | ≈ 3 | 4.0 |
| Return ACF, lag 1 | ≈ 0 | −0.03 |
| \|r\| ACF lag 1 → 30 min | slow decay | 0.26 → 0.17 |
| Sign-ACF γ | ≈ 0.5 | 0.63 |
| Volume, open / close vs midday | U-shape | 1.26× / 1.40× |
| Square-root impact δ | ≈ 0.5 | **fails (≈ 0)** |

**Square-root impact is not reproduced.** Pooled over ~32k metaorders, impact is
flat at about 1.4 ticks across a 30× size range. Metaorders here reach at most
about 0.1% of daily volume. At that size, √Q impact is smaller than the
spread-crossing bounce that every metaorder pays. Raising the metaorder size
range (`meta_max_size` 2M) destabilised the market: kurtosis rose above 100 and
the tail exponent fell to about 1. So the limitation is documented rather than
tuned away.

## The crash-throughput study

`mercury_crash_experiment` (published as `web/research/`) uses the property
real data can never give: the true value is known and pinned, so every tick of a
crash is liquidity.

- **A:** size Q ∈ {25k … 200k} × duration T ∈ {2.5 s … 160 s}.
- **B:** arbitrage activity r ∈ {0.1 … 0.8} × T at Q = 150k.

Each of the 63 cells runs over 24 seeds; cells run in parallel in about 13 s.

Finding: drawdown is a **phase transition in realised selling rate ÷ arbitrage
throughput** (`informed_traders × informed_rate × informed_size`). All 63 cells
collapse onto that one variable:

- below about 0.6× throughput: 25–80 ticks, regardless of size;
- near 1×: hundreds to thousands of ticks.

The fastest sales are *shallower*, because the per-order price band cancels
what cannot fill: a 200k sale over 2.5 s fills only 9%. The worst case, for the
market and for the seller, is a sale paced just slowly enough to get filled.

## Consequences

- The simulator is now a research instrument, not only a demo; the research page
  is generated from committed JSON that the two programs reproduce exactly.
- The stylized-facts suite adds tens of seconds to `ctest` (it runs in parallel with
  everything else under `ctest -j`).
- Default parameters changed, so the golden tape hash changed
  (`0x9AC27F31B9579575`) and the parity test was updated.
- Open problem: √Q impact at realistic metaorder scale.
