# 0017 — Closing the real-data gaps: retail order slicing and a sharper intraday U

- **Status:** accepted
- **Date:** 2026-12-07
- **Builds on:** [ADR 0016](0016-real-market-comparison.md)
- **Amends:** [ADR 0015](0015-market-realism-and-crash-study.md) (defaults, intraday shape)

## Context

ADR 0016 ran the simulator's estimators on one Nasdaq ITCH day. Two gaps stood
out:

- **Short-lag sign memory.** Real lag-1 sign ACF is ~0.45; Mercury's was 0.06.
  Retail market orders had i.i.d. signs and made up ~30% of aggressive orders.
- **Intraday U.** The opening half hour carries 16–37% of a stock's volume on
  Nasdaq (median ~22%); Mercury's carried ~9%.

## Decision

1. **Broker slicing of retail market orders** (`noise_slices = 4`,
   `noise_burst = 8`). Each retail market order becomes a geometric number of
   child IOC orders, mean 4, fired in bursts of mean 8 back to back. That means
   most orders go out in one burst and a few spill over to the next step. The
   total quantity is unchanged, so net retail flow, and with it the market's
   stability, are unchanged.
2. **Sharper intraday U.** Activity is now
   `1 + 20·(1 − t/0.2)^4` near the open and `+ 10·(1 − (1−t)/0.2)^4` near the
   close. It is a polynomial, not `exp()`, so wasm stays bit-identical. The
   latent value's volatility follows the **fourth** root of activity rather than
   the square root: the bell is ~20× busier but only ~2× more volatile.
3. **One sign per order, measured by order id.** `Trade` now carries the
   aggressive order's id (`taker_order`). The stylized-facts estimator counts one
   sign per id, rather than per (step, taker, side). The old key merged distinct
   retail orders sent in the same step, because all retail flow is one agent.

### Rejected: herding on the tape

The first attempt made retail market orders copy the side of the last print
with probability 0.7. It reached lag-1 ≈ 0.3, but it amplified institutional
selling. In 2 of 8 long seeds the arbitrageurs hit their 200k position cap,
nothing anchored the price any more, and it detached from value (kurtosis 146
and 726). Slicing gets the memory without adding net flow.

## Result

Medians of 8 seeds × 10 sessions, against the Nasdaq day:

| Statistic | v1 | v2 | Nasdaq |
|---|---|---|---|
| Excess kurtosis | 4.1 | 7.3 | 5.8 |
| Tail exponent α | 4.0 | 3.5 | 3.2 |
| \|Return\| ACF, lag 1 | 0.26 | 0.34 | 0.40 |
| Sign ACF, lag 1 | 0.06 | 0.35 | 0.45 |
| Sign ACF, lag 100 | 0.028 | 0.011 | 0.018 |
| Sign memory exponent γ | 0.63 | 0.67 | 0.37 |
| Volume share, first 30 min | ~9% | 15% | 22% |

Five statistics moved closer to the real market, kurtosis overshot by about as
much as it used to undershoot, and γ moved slightly further. All 8 long seeds
are stable (kurtosis 3.5–11). The crash study was re-run on v2. The phase
transition, the ~500 lots/step diagonal and the price-band circuit breaker all
hold. The one hard-coded figure that moved: a 200k sale over 40 s now costs
~940 ticks per lot (was ~1,100).

The intraday contrast is still about half the real one. Market makers and
arbitrageurs supply much of the volume, and their trading does not follow the
clock.

## Consequences

- New golden tape hash `0x97351FB8805C6E3E`, re-verified in wasm.
- `StylizedFactsTest` adds lag-1 sign ACF > 0.2 and tightens the U-shape check
  (open > 1.4× midday, close > 1.3×).
- The terminal exposes `noise_slices` as "Retail order slicing".
