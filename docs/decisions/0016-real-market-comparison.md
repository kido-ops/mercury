# 0016 — Comparing the simulator with real markets

- **Status:** accepted
- **Date:** 2026-12-06
- **Builds on:** [ADR 0015](0015-market-realism-and-crash-study.md)

## Context

ADR 0015 checked the simulator against stylized facts as reported in the
literature. That is a weak test: published values come from different markets,
years and estimators. A stronger one runs **the same estimators** on real data.

## Decision

Two real sources, both measured without storing raw data:

### Nasdaq TotalView-ITCH 5.0 (`tools/itch/`)

- `itch_stats.cpp` reads the binary ITCH feed from stdin. It rebuilds full
  depth-of-book for selected symbols from add (`A`/`F`), execute (`E`/`C`),
  cancel (`X`), delete (`D`) and replace (`U`) messages, plus hidden executions
  (`P`). It writes the same statistics as `mercury_stylized_facts`:
  - 1-minute mid returns;
  - one order sign per aggressive order: fills of one sweep share a timestamp
    and an aggressor side, so they collapse to one sign, mirroring the simulator;
  - intraday volume and spread profiles.
- `stream.py` fetches the public sample file (`12302019.NASDAQ_ITCH50.gz`,
  3.5 GB) with parallel HTTP range requests. It writes chunks to stdout strictly
  in order, so `stream.py | gunzip | itch_stats` processes the whole day without
  ever writing it to disk. Only aggregated statistics are committed
  (`web/research/data/nasdaq.json`); no Nasdaq data is redistributed.
- Metaorder impact cannot be measured: ITCH is anonymous, so one institution's
  child orders cannot be linked.

### Coinbase BTC-USD, live (`web/real.js`)

- The terminal subscribes to Coinbase's public `matches` WebSocket. Each match's
  `side` is the maker's side, so the aggressor is the opposite. Fills sharing a
  `taker_order_id` collapse to one sign. The sign ACF and its exponent are
  re-estimated every second as orders arrive.
- The last 7 days of 1-minute candles (public REST API, 300 per request, paced
  under the rate limit) give the return statistics.
- Nothing is proxied or stored. Both endpoints are public, keyless and allow
  CORS, so the comparison runs entirely in the visitor's browser.

## What the comparison shows

The research page (section 07) and the terminal panel compute the verdicts from
the data. The Nasdaq run (30 Dec 2019, 268.7M messages, 8 symbols: AAPL MSFT
AMZN TSLA NVDA INTC SPY QQQ, 3,120 pooled 1-minute returns) gives:

| 1-minute statistic | Mercury | Nasdaq |
|---|---|---|
| Excess kurtosis (pooled) | 4.1 | 5.8 |
| Tail exponent α | 4.0 | 3.2 |
| \|Return\| ACF, lag 1 | 0.26 | 0.40 |
| Sign ACF, lag 1 | 0.06 | 0.45 |
| Sign ACF, lag 100 | 0.028 | 0.018 |
| Sign memory exponent γ | 0.63 | 0.37 |
| Volume share, first 30 min | ~9% | 16–37% |

- **Real return tails are fatter than Mercury's.** Nasdaq's α = 3.2 is the
  "inverse cubic law"; BTC-USD over 7 days is fatter still (kurtosis around 25,
  α around 2.7). Mercury reproduces fat tails *qualitatively* but is closer to
  Gaussian than a real market.
- **Long-lag sign memory matches; short-lag memory does not.** At lag 100 the
  two curves meet. At lag 1 real flow is about 0.45 on Nasdaq (0.2–0.6 on
  Coinbase), against 0.06 in Mercury.
- **The real intraday U is much deeper.** The opening half hour carries 16–37%
  of the day's volume per stock against about 9% in Mercury.
  Mercury's retail flow has i.i.d. signs and dominates the order count, which
  dilutes the persistence created by metaorder splitting. Real flow also carries
  order splitting by algorithms and herding at very short horizons, which
  Mercury does not model.

The Mercury column is model v1. [ADR 0017](0017-order-slicing-and-intraday-calibration.md)
closes most of both gaps with retail order slicing and a sharper intraday U, and
re-runs the crash study.

## Consequences

- The research page states, for every fact, whether Mercury matches real data
  rather than only the literature.
- The terminal shows the comparison live, so the claim can be checked by anyone
  who opens the page.
- The Nasdaq run is reproducible but slow: the public server delivers well under
  1 MB/s per connection; the full 8.25 GB day took about three hours with six
  parallel connections, and nothing was written to disk.
