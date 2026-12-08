// Mercury terminal. Every order, fill and price here comes from the WebAssembly
// build of the C++ matching engine and agent simulator - the same code as the
// native binary, producing the same tape hash. This file only keeps the clock,
// reads zero-copy snapshots and draws.
import createMercury from './engine/mercury.mjs?v=2';

const $ = (id) => document.getElementById(id);
const DEPTH = 20;            // book levels read per side
const LADDER = 10;           // levels shown per side
const STEP_S = 0.1;          // one simulator step = 100 ms of exchange time
const SESSION = 234_000;     // 6.5 h
const BAR = 600;             // 1-minute bars
const BARS = 120;            // bars on screen
const BLOCK = 500;           // prints at or above this size are highlighted
const SPEEDS = [1, 10, 30, 60, 300, 1200, 3600]; // multiples of real time

// Live-tunable parameters: key, label, min, max, step, formatter.
const PARAMS = [
  ['fundamental_vol', 'Value volatility', 0, 3, 0.05, (v) => v.toFixed(2)],
  ['vol_xi', 'Vol of vol', 0, 0.01, 0.0005, (v) => v.toFixed(4)],
  ['noise_rate', 'Retail flow μ', 0, 1, 0.02, (v) => v.toFixed(2)],
  ['hawkes_alpha', 'Self-excitation', 0, 0.029, 0.001, (v) => `n=${(v / 0.03).toFixed(2)}`],
  ['noise_market_share', 'Retail mkt share', 0, 1, 0.05, (v) => `${Math.round(v * 100)}%`],
  ['noise_slices', 'Retail order slicing', 1, 12, 0.5, (v) => `${v.toFixed(1)}×`],
  ['mm_half_spread', 'MM half-spread', 0.5, 10, 0.5, (v) => `${v.toFixed(1)}t`],
  ['mm_skew', 'MM inv. skew', 0, 0.02, 0.001, (v) => v.toFixed(3)],
  ['mm_flow_coef', 'MM flow learning', 0, 0.1, 0.005, (v) => v.toFixed(3)],
  ['informed_rate', 'Arb activity', 0, 1, 0.05, (v) => `${Math.round(v * 100)}%`],
  ['informed_aggression', 'Arb capital', 0, 6000, 100, (v) => Math.round(v).toString()],
  ['meta_arrival', 'Metaorder rate', 0, 0.005, 0.0001, (v) => v.toFixed(4)],
  ['momentum_threshold', 'Trend trigger', 0.2, 5, 0.1, (v) => `${v.toFixed(1)}t`],
  ['price_band', 'Price band', 20, 1000, 10, (v) => `±${Math.round(v)}t`],
];
const DEFAULTS = {
  fundamental_vol: 1.0, vol_xi: 0.0035, noise_rate: 0.30, hawkes_alpha: 0.02, noise_market_share: 0.35, noise_slices: 4,
  mm_half_spread: 2.5, mm_skew: 0.004, mm_flow_coef: 0.03, informed_rate: 0.8, informed_aggression: 2000,
  meta_arrival: 0.0012, momentum_threshold: 1.2, price_band: 250,
};

// ---------------------------------------------------------------- format
const px = (t) => (t / 100).toFixed(2);
const int = (n) => Math.round(n).toLocaleString('en-US');
const compact = (n) => {
  const a = Math.abs(n);
  if (a >= 1e9) return (n / 1e9).toFixed(2) + 'B';
  if (a >= 1e6) return (n / 1e6).toFixed(2) + 'M';
  if (a >= 1e4) return (n / 1e3).toFixed(1) + 'K';
  return int(n);
};
const money = (ticks) => {
  const d = ticks / 100;
  return `${d < 0 ? '−' : d > 0 ? '+' : ''}${compact(Math.abs(d))}`;
};
const signed = (n, f = (x) => x.toFixed(2)) => `${n > 0 ? '+' : n < 0 ? '−' : ''}${f(Math.abs(n))}`;
function clock(step, tenths = true) {
  const s = (step % SESSION) * STEP_S + 9.5 * 3600;
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
  const hh = String(h).padStart(2, '0'), mm = String(m).padStart(2, '0');
  return tenths ? `${hh}:${mm}:${sec.toFixed(1).padStart(4, '0')}` : `${hh}:${mm}:${String(Math.floor(sec)).padStart(2, '0')}`;
}

// ---------------------------------------------------------------- state
const M = await createMercury({ locateFile: (f) => new URL(`engine/${f}?v=2`, import.meta.url).href });
const st = {
  market: null,
  paused: false,
  speed: 60,
  carry: 0,
  snap: null,
  bars: [],
  tape: [],
  lastSeq: 0,
  events: [],
  params: { ...DEFAULTS },
  perf: { ms: 0, orders: 0, since: 0, ns: 0, ops: 0 },
  lastDom: 0,
  lastHist: 0,
  hist: null,
  prevMid: 0,
  renderedSeq: 0,
  ref: null, // long-run native histogram, if available
};

// ---------------------------------------------------------------- market
async function boot(seed) {
  st.market?.delete();
  st.market = new M.Market(seed);
  for (const [k, v] of Object.entries(st.params)) st.market.setParam(k, v);
  st.tape = []; st.events = []; st.lastSeq = 0; st.hist = null;
  // Replay the prior session plus the first ten minutes of today, in chunks
  // so the boot screen can show progress. Nothing is precomputed.
  const target = SESSION + 6000;
  const el = $('boot');
  el.classList.remove('gone');
  while (st.market.stepCount() < target) {
    st.market.run(Math.min(document.hidden ? 60_000 : 20_000, target - st.market.stepCount()));
    const pct = Math.round((st.market.stepCount() / target) * 100);
    el.innerHTML = `<div><b>PRE-MARKET</b><span>replaying prior session · ${int(st.market.orders())} orders</span><i style="--p:${pct}%"></i><em>${pct}%</em></div>`;
    await new Promise((r) => setTimeout(r, 0)); // not rAF: it stalls in background tabs
  }
  st.lastSeq = st.market.executions();
  read();
  el.classList.add('gone');
}

function read() {
  const v = Array.from(st.market.snapshot(DEPTH)); // copy: the view is reused by the next call
  const s = {
    step: v[0], value: v[1], mid: v[2], bid: v[3], ask: v[4], last: v[5], volume: v[6], fills: v[7],
    orders: v[8], hawkes: v[9], flow: v[10], rvol: v[11], volf: v[12], phase: v[13], bids: [], asks: [],
  };
  for (let i = 0; i < DEPTH; i++) {
    const b = 14 + 3 * i, a = 14 + 3 * (DEPTH + i);
    if (v[b]) s.bids.push([v[b], v[b + 1], v[b + 2]]);
    if (v[a]) s.asks.push([v[a], v[a + 1], v[a + 2]]);
  }
  st.snap = s;

  const n = st.market.barCount();
  const raw = st.market.barsSince(Math.max(0, n - 600));
  const bars = [];
  for (let i = 0; i < raw.length; i += 10) {
    bars.push({ start: raw[i], o: raw[i + 1], h: raw[i + 2], l: raw[i + 3], c: raw[i + 4], vol: raw[i + 5],
      buy: raw[i + 6], vwap: raw[i + 7], value: raw[i + 8], mid: raw[i + 9] });
  }
  st.bars = bars;

  // Time & sales: collapse the fills of one sweeping order (same step, same
  // aggressor, same taker, same price) into one print, as a consolidated tape would.
  const t = st.market.tradesSince(st.lastSeq);
  const fresh = [];
  for (let i = 0; i < t.length; i += 7) {
    const tr = { seq: t[i], step: t[i + 1], price: t[i + 2], qty: t[i + 3], side: t[i + 4] };
    const taker = tr.side > 0 ? t[i + 5] : t[i + 6];
    st.lastSeq = tr.seq;
    const prev = fresh[fresh.length - 1];
    if (prev && prev.step === tr.step && prev.side === tr.side && prev.taker === taker && prev.price === tr.price) {
      prev.qty += tr.qty;
    } else {
      fresh.push({ ...tr, taker });
    }
  }
  st.tape = fresh.reverse().concat(st.tape).slice(0, 60);
}

// ---------------------------------------------------------------- canvas
const css = getComputedStyle(document.documentElement);
const C = (name) => css.getPropertyValue(name).trim();
const FONT = (size, weight = 400) => `${weight} ${size}px ${C('--f')}`;

function fit(canvas) {
  const dpr = window.devicePixelRatio || 1;
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
  }
  const ctx = canvas.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  return [ctx, w, h];
}

function niceStep(raw) {
  const pow = 10 ** Math.floor(Math.log10(Math.max(raw, 1e-9)));
  const n = raw / pow;
  return (n < 1.5 ? 1 : n < 3.5 ? 2 : n < 7.5 ? 5 : 10) * pow;
}

const crisp = (x) => Math.round(x) + 0.5;

function drawCandles() {
  const [ctx, w, h] = fit($('candles'));
  const bars = st.bars.slice(-BARS);
  if (bars.length < 2) return;
  const showValue = $('show-value').checked;
  const padR = 64, padT = 10, padB = 18;
  let lo = Infinity, hi = -Infinity;
  for (const b of bars) {
    lo = Math.min(lo, b.l, b.vwap); hi = Math.max(hi, b.h, b.vwap);
    if (showValue) { lo = Math.min(lo, b.value); hi = Math.max(hi, b.value); }
  }
  const pad = Math.max(3, (hi - lo) * 0.06);
  lo -= pad; hi += pad;
  const cw = (w - padR) / BARS;
  const X = (i) => (BARS - bars.length + i) * cw + cw / 2;
  const Y = (p) => padT + (1 - (p - lo) / (hi - lo)) * (h - padT - padB);

  // grid, price axis
  ctx.font = FONT(10);
  ctx.textBaseline = 'middle';
  ctx.lineWidth = 1;
  const step = niceStep((hi - lo) / 7);
  for (let p = Math.ceil(lo / step) * step; p <= hi; p += step) {
    const y = crisp(Y(p));
    ctx.strokeStyle = C('--rule');
    ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(w - padR, y); ctx.stroke();
    ctx.fillStyle = C('--faint');
    ctx.fillText(px(p), w - padR + 8, y);
  }
  // time axis + session boundary
  ctx.textBaseline = 'alphabetic';
  bars.forEach((b, i) => {
    const x = crisp(X(i));
    if (b.start % SESSION === 0) {
      ctx.strokeStyle = C('--rule2'); ctx.setLineDash([2, 3]);
      ctx.beginPath(); ctx.moveTo(x - cw / 2, padT); ctx.lineTo(x - cw / 2, h - padB); ctx.stroke();
      ctx.setLineDash([]);
      ctx.fillStyle = C('--amb'); ctx.fillText('OPEN', x - cw / 2 + 4, padT + 10);
    }
    if ((b.start % SESSION) % (BAR * 30) === 0) {
      ctx.fillStyle = C('--faint'); ctx.fillText(clock(b.start).slice(0, 5), x - 14, h - 4);
    }
  });

  // events
  for (const e of st.events) {
    const i = bars.findIndex((b) => e.step >= b.start && e.step < b.start + BAR);
    if (i < 0) continue;
    const x = crisp(X(i));
    ctx.strokeStyle = C('--amb'); ctx.globalAlpha = 0.6;
    ctx.beginPath(); ctx.moveTo(x, padT); ctx.lineTo(x, h - padB); ctx.stroke();
    ctx.globalAlpha = 1;
    ctx.fillStyle = C('--amb'); ctx.font = FONT(9, 600);
    ctx.fillText(e.label, Math.min(x + 4, w - padR - 60), padT + 22);
    ctx.font = FONT(10);
  }

  // session VWAP (reset at each open, so skip the join across the boundary)
  ctx.strokeStyle = '#b48cff'; ctx.lineWidth = 1;
  ctx.beginPath();
  bars.forEach((b, i) => {
    const x = X(i), y = Y(b.vwap);
    i && b.start % SESSION !== 0 ? ctx.lineTo(x, y) : ctx.moveTo(x, y);
  });
  ctx.stroke();

  if (showValue) {
    ctx.strokeStyle = C('--val'); ctx.setLineDash([3, 3]);
    ctx.beginPath();
    bars.forEach((b, i) => (i ? ctx.lineTo(X(i), Y(b.value)) : ctx.moveTo(X(i), Y(b.value))));
    ctx.stroke(); ctx.setLineDash([]);
  }

  // candles: hollow up, filled down
  const bw = Math.max(1, Math.floor(cw * 0.62));
  bars.forEach((b, i) => {
    const up = b.c >= b.o;
    const col = up ? C('--up') : C('--dn');
    const x = Math.round(X(i));
    ctx.strokeStyle = col; ctx.fillStyle = col;
    ctx.beginPath(); ctx.moveTo(x + 0.5, Y(b.h)); ctx.lineTo(x + 0.5, Y(b.l)); ctx.stroke();
    const y0 = Math.round(Y(Math.max(b.o, b.c))), y1 = Math.round(Y(Math.min(b.o, b.c)));
    const bh = Math.max(1, y1 - y0);
    if (up) {
      ctx.fillStyle = C('--p');
      ctx.fillRect(x - (bw >> 1), y0, bw, bh);
      ctx.strokeRect(x - (bw >> 1) + 0.5, y0 + 0.5, bw - 1, Math.max(0, bh - 1));
    } else {
      ctx.fillRect(x - (bw >> 1), y0, bw, bh);
    }
  });

  // last price tag
  const s = st.snap;
  const y = Math.round(Y(s.mid));
  ctx.strokeStyle = C('--amb'); ctx.setLineDash([1, 2]);
  ctx.beginPath(); ctx.moveTo(0, y + 0.5); ctx.lineTo(w - padR, y + 0.5); ctx.stroke(); ctx.setLineDash([]);
  ctx.fillStyle = C('--amb');
  ctx.fillRect(w - padR + 1, y - 8, padR - 1, 16);
  ctx.fillStyle = '#000'; ctx.font = FONT(10, 600); ctx.textBaseline = 'middle';
  ctx.fillText(px(s.mid), w - padR + 8, y);

  const b = bars[bars.length - 1];
  $('ohlc').innerHTML = `O <b>${px(b.o)}</b> H <b>${px(b.h)}</b> L <b>${px(b.l)}</b> C <b>${px(b.c)}</b> · VWAP <b style="color:#b48cff">${px(b.vwap)}</b>`;
}

function drawVolume() {
  const [ctx, w, h] = fit($('volume'));
  const bars = st.bars.slice(-BARS);
  if (!bars.length) return;
  const padR = 64;
  const cw = (w - padR) / BARS;
  let m = 1;
  for (const b of bars) m = Math.max(m, b.vol);
  const bw = Math.max(1, Math.floor(cw * 0.62));
  bars.forEach((b, i) => {
    const x = Math.round((BARS - bars.length + i) * cw + cw / 2) - (bw >> 1);
    const hb = (b.buy / m) * (h - 6), hs = ((b.vol - b.buy) / m) * (h - 6);
    ctx.fillStyle = C('--up'); ctx.globalAlpha = 0.55; ctx.fillRect(x, h - hb, bw, hb);
    ctx.fillStyle = C('--dn'); ctx.fillRect(x, h - hb - hs, bw, hs); ctx.globalAlpha = 1;
  });
  ctx.font = FONT(9); ctx.fillStyle = C('--faint'); ctx.textBaseline = 'top';
  ctx.fillText(`VOL ${compact(m)}`, w - padR + 8, 4);
  ctx.fillText('buy / sell', w - padR + 8, 16);
}

function drawDepth() {
  const [ctx, w, h] = fit($('depth'));
  const s = st.snap;
  if (!s.bids.length || !s.asks.length) return;
  const cum = (lv) => { let c = 0; return lv.map(([p, q]) => [p, (c += q)]); };
  const B = cum(s.bids), A = cum(s.asks);
  const lo = B[B.length - 1][0], hi = A[A.length - 1][0];
  const m = Math.max(B[B.length - 1][1], A[A.length - 1][1]);
  const X = (p) => ((p - lo) / Math.max(1, hi - lo)) * w;
  const Y = (q) => h - 2 - (q / m) * (h - 8);
  const side = (pts, col, fill) => {
    ctx.beginPath(); ctx.moveTo(X(pts[0][0]), h);
    let prev = Y(0);
    for (const [p, q] of pts) { ctx.lineTo(X(p), prev); ctx.lineTo(X(p), (prev = Y(q))); }
    ctx.lineTo(X(pts[pts.length - 1][0]), h); ctx.closePath();
    ctx.fillStyle = fill; ctx.fill(); ctx.strokeStyle = col; ctx.lineWidth = 1; ctx.stroke();
  };
  side(B, C('--up'), C('--up-a'));
  side(A, C('--dn'), C('--dn-a'));
  ctx.font = FONT(9); ctx.fillStyle = C('--faint'); ctx.textBaseline = 'top';
  ctx.fillText(`${compact(B[B.length - 1][1])} bid`, 4, 4);
  const t = `ask ${compact(A[A.length - 1][1])}`;
  ctx.fillText(t, w - ctx.measureText(t).width - 4, 4);
}

// Distribution of 1-minute mid returns over every bar the engine has kept.
function computeHist() {
  const r = [];
  for (let i = 1; i < st.bars.length; i++) {
    if (st.bars[i].start % SESSION === 0) continue; // skip the overnight join
    r.push(Math.log(st.bars[i].mid / st.bars[i - 1].mid));
  }
  if (r.length < 30) return null;
  const mean = r.reduce((a, b) => a + b, 0) / r.length;
  let m2 = 0, m4 = 0;
  for (const x of r) { const d = x - mean; m2 += d * d; m4 += d ** 4; }
  m2 /= r.length; m4 /= r.length;
  const sd = Math.sqrt(m2);
  const bins = 33, lo = -8, hi = 8, bw = (hi - lo) / bins;
  const dens = new Array(bins).fill(0);
  let beyond4 = 0;
  for (const x of r) {
    const z = (x - mean) / sd;
    if (Math.abs(z) > 4) beyond4++;
    const b = Math.floor((z - lo) / bw);
    if (b >= 0 && b < bins) dens[b]++;
  }
  return { n: r.length, kurt: m4 / (m2 * m2) - 3, sd, beyond4, dens: dens.map((c) => c / (r.length * bw)), lo, bw, bins };
}

function drawHist() {
  const [ctx, w, h] = fit($('hist'));
  const H = st.hist;
  if (!H) return;
  const padL = 28, padB = 16;
  const ymin = Math.log10(1e-4), ymax = Math.log10(0.6);
  const X = (z) => padL + ((z + 8) / 16) * (w - padL - 4);
  const Y = (d) => 4 + (1 - (Math.log10(Math.max(d, 1e-4)) - ymin) / (ymax - ymin)) * (h - padB - 4);
  ctx.font = FONT(9); ctx.textBaseline = 'middle'; ctx.lineWidth = 1;
  for (const e of [-4, -3, -2, -1]) {
    const y = crisp(Y(10 ** e));
    ctx.strokeStyle = C('--rule'); ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(w, y); ctx.stroke();
    ctx.fillStyle = C('--faint'); ctx.fillText(`1e${e}`, 0, y);
  }
  ctx.textBaseline = 'alphabetic';
  for (const z of [-8, -4, 0, 4, 8]) {
    ctx.fillStyle = C('--faint'); ctx.fillText(`${z}σ`, X(z) - 8, h - 3);
  }
  for (let i = 0; i < H.bins; i++) {
    if (!H.dens[i]) continue;
    const z0 = H.lo + i * H.bw;
    const x0 = Math.round(X(z0)) + 1, x1 = Math.round(X(z0 + H.bw));
    const y = Math.round(Y(H.dens[i]));
    ctx.fillStyle = C('--faint');
    ctx.fillRect(x0, y, Math.max(1, x1 - x0), h - padB - y);
  }
  if (st.ref) {
    ctx.strokeStyle = C('--amb'); ctx.lineWidth = 1.2;
    ctx.beginPath();
    let pen = false;
    st.ref.density.forEach((d, i) => {
      if (d <= 0) { pen = false; return; }
      const xa = X(st.ref.edges[i]), xb = X(st.ref.edges[i + 1]), y = Y(d);
      pen ? ctx.lineTo(xa, y) : ctx.moveTo(xa, y);
      ctx.lineTo(xb, y);
      pen = true;
    });
    ctx.stroke();
  }
  ctx.strokeStyle = C('--val'); ctx.lineWidth = 1.2;
  ctx.beginPath();
  for (let z = -8; z <= 8; z += 0.05) {
    const d = Math.exp(-z * z / 2) / Math.sqrt(2 * Math.PI);
    if (d < 1e-4) continue;
    const x = X(z), y = Y(d);
    z === -8 || d < 1.1e-4 ? ctx.moveTo(x, y) : ctx.lineTo(x, y);
  }
  ctx.stroke();
  ctx.fillStyle = C('--val'); ctx.fillText('gaussian', w - 62, 14);
  const ref = st.ref ? ` · 80 sessions <b style="color:var(--amb)">${st.ref.kurt.toFixed(1)}</b>, tail α <b style="color:var(--amb)">${st.ref.tail.toFixed(1)}</b>` : '';
  $('kurt').innerHTML = `excess kurtosis: today <b>${H.kurt.toFixed(1)}</b> (n=${H.n})${ref}`;
}

// ---------------------------------------------------------------- DOM
function regime(f) {
  if (f < 0.7) return ['CALM', 'var(--dim)'];
  if (f < 1.4) return ['NORMAL', 'var(--tx)'];
  if (f < 2.5) return ['VOLATILE', 'var(--amb)'];
  return ['STRESSED', 'var(--dn)'];
}

function drawDom() {
  const s = st.snap;
  const day = Math.floor(s.step / SESSION);
  const open = st.bars.find((b) => b.start === day * SESSION);
  const prevClose = st.bars.filter((b) => b.start < day * SESSION).pop();
  const ref = prevClose ? prevClose.mid : open ? open.o : s.mid;
  const chg = s.mid - ref;

  const last = $('q-last');
  last.textContent = px(s.mid);
  if (s.mid !== st.prevMid) {
    last.className = s.mid > st.prevMid ? 'up' : 'dn';
    st.prevMid = s.mid;
  }
  $('q-chg').className = `chg ${chg >= 0 ? 'up' : 'dn'}`;
  $('q-chg').textContent = `${signed(chg / 100)}  ${signed((chg / ref) * 100)}%`;
  const topB = s.bids[0], topA = s.asks[0];
  $('q-bid').textContent = topB ? `${px(topB[0])} × ${compact(topB[1])}` : '—';
  $('q-ask').textContent = topA ? `${px(topA[0])} × ${compact(topA[1])}` : '—';
  $('q-spr').textContent = topB && topA ? `${topA[0] - topB[0]}t` : '—';
  const cur = st.bars[st.bars.length - 1];
  $('q-vwap').textContent = cur ? px(cur.vwap) : '—';
  const dayVol = st.bars.filter((b) => b.start >= day * SESSION).reduce((a, b) => a + b.vol, 0);
  $('q-vol').textContent = compact(dayVol);
  const [rg, rc] = regime(s.volf);
  $('q-reg').textContent = `${rg} ${s.volf.toFixed(2)}×`;
  $('q-reg').style.color = rc;
  const phase = s.phase < 0.04 ? 'OPENING' : s.phase > 0.96 ? 'CLOSING' : 'CONTINUOUS';
  $('q-sess').textContent = `DAY ${day + 1} · ${phase}`;
  $('q-time').textContent = clock(s.step);

  // ladder
  const asks = s.asks.slice(0, LADDER), bids = s.bids.slice(0, LADDER);
  const maxQ = Math.max(1, ...asks.map((l) => l[1]), ...bids.map((l) => l[1]));
  const row = (cls, [p, q, n], touch) =>
    `<div class="lr ${cls}${touch ? ' touch' : ''}"><i style="width:${(q / maxQ) * 100}%"></i><span class="px">${px(p)}</span><span class="sz">${int(q)}</span><span class="n">${n}</span></div>`;
  const pad = (k) => '<div class="lr"></div>'.repeat(Math.max(0, LADDER - k));
  const spread = topA && topB ? topA[0] - topB[0] : 0;
  $('ladder').innerHTML =
    pad(asks.length) + asks.map((l, i) => row('a', l, i === 0)).reverse().join('') +
    `<div class="sp"><span>spread <b>${spread}t</b></span><span>σ<sub>1s</sub> <b>${s.rvol.toFixed(2)}t</b></span><span>value <b style="color:var(--val)">${$('show-value').checked ? px(s.value) : '·····'}</b></span></div>` +
    bids.map((l, i) => row('b', l, i === 0)).join('') + pad(bids.length);
  const qb = bids.slice(0, 5).reduce((a, l) => a + l[1], 0), qa = asks.slice(0, 5).reduce((a, l) => a + l[1], 0);
  const imb = qb + qa ? (qb - qa) / (qb + qa) : 0;
  $('imb').innerHTML = `imbalance L5 <b class="${imb >= 0 ? 'up' : 'dn'}">${signed(imb * 100, (x) => x.toFixed(0))}%</b>`;

  // time & sales
  const seen = st.renderedSeq;
  st.renderedSeq = st.tape.length ? st.tape[0].seq : seen;
  $('tas').innerHTML = st.tape.slice(0, 30).map((t) => {
    const cls = `${t.qty >= BLOCK ? 'blk' : ''}${t.seq > seen ? ' new' : ''}`;
    return `<div class="${cls}"><span class="t">${clock(t.step)}</span><span class="${t.side > 0 ? 'b' : 's'}">${px(t.price)} ${t.side > 0 ? '▲' : '▼'}</span><span class="z">${int(t.qty)}</span></div>`;
  }).join('');

  // participants
  const agents = st.market.agents().filter((a) => a.kind !== 'liquidator' || a.volume > 0);
  $('agents').innerHTML = agents.map((a) => {
    const cls = a.pnl > 0 ? 'up' : a.pnl < 0 ? 'dn' : '';
    return `<tr class="${a.kind === 'user' ? 'you' : ''}" title="${a.kind} · ${a.open} resting orders"><td>${a.name}</td><td class="r ${cls}">${money(a.pnl)}</td><td class="r">${int(a.inventory)}</td><td class="r">${compact(a.volume)}</td></tr>`;
  }).join('');

  $('hash').textContent = st.market.tapeHash();
  $('perf').textContent = st.perf.ns
    ? `${(st.perf.ops / 1e6).toFixed(2)}M orders/s · ${Math.round(st.perf.ns)} ns/order · wasm`
    : '';
}

// ---------------------------------------------------------------- loop
// ?record draws on a timer instead of rAF, so a headless or background tab still
// renders (used to capture docs/img/crash.gif).
const RECORD = new URLSearchParams(location.search).has('record');
const nextFrame = RECORD ? (cb) => setTimeout(() => cb(performance.now()), 33) : (cb) => requestAnimationFrame(cb);

function frame(now) {
  if (!st.paused) {
    st.carry += (st.speed / STEP_S) / 60; // steps per frame at 60 fps
    const n = Math.floor(st.carry);
    st.carry -= n;
    if (n > 0) {
      const before = st.market.orders();
      const t0 = performance.now();
      st.market.run(n);
      // A frame is microseconds of work, below the browser's coarse timer, so
      // accumulate ~1 s windows before dividing.
      st.perf.ms += performance.now() - t0;
      st.perf.orders += st.market.orders() - before;
    }
    if (now - st.perf.since > 1000 && st.perf.orders > 2000 && st.perf.ms > 0) {
      st.perf.ns = (st.perf.ms * 1e6) / st.perf.orders;
      st.perf.ops = 1e9 / st.perf.ns;
      st.perf = { ...st.perf, ms: 0, orders: 0, since: now };
    }
    read();
  }
  drawCandles();
  drawVolume();
  drawDepth();
  if (now - st.lastHist > 1000 || !st.hist) {
    st.lastHist = now;
    st.hist = computeHist();
    drawHist();
  }
  if (now - st.lastDom > 90) {
    st.lastDom = now;
    drawDom();
  }
  nextFrame(frame);
}

// ---------------------------------------------------------------- controls
function say(html) { $('msg').innerHTML = html; }

// Event explanations also appear over the chart, where the eye already is.
let bannerTimer;
function announce(label, html) {
  say(html);
  const b = $('banner');
  b.innerHTML = `<b>${label}</b><span>${html}</span>`;
  b.classList.add('on');
  clearTimeout(bannerTimer);
  bannerTimer = setTimeout(() => b.classList.remove('on'), 14000);
}

function mark(label) { st.events.push({ step: st.snap.step, label }); }

const EVENTS = {
  up() {
    st.market.shockValue(st.snap.value * 0.03); mark('NEWS +3%');
    announce('NEWS +3%', 'Good news: the latent value jumps 3%. Only the arbitrageurs see it. Watch them lift offers while the market makers learn from the one-sided flow and re-centre their quotes.');
  },
  down() {
    st.market.shockValue(-st.snap.value * 0.03); mark('NEWS −3%');
    announce('NEWS −3%', 'Bad news: the latent value drops 3%. The price discovers it through order flow, not instantly: the arbitrageurs\' trades are the only channel.');
  },
  crash() {
    // 100k over 20 s: the most damaging pace in the crash study, just slow
    // enough to fill. Faster sales hit the price band and go unfilled.
    st.market.liquidate(100_000, 200); mark('FORCED SELLER');
    announce('FORCED SELLER', 'A fund must dump <b>100,000 lots in 20 seconds</b>. Market makers hit their inventory limits and arbitrage capital is finite, so the price falls far below value and recovers only as that capital returns. This pace is the worst case in the research: faster sales hit the price band and go unfilled. <a href="research/">Why speed matters more than size →</a>');
  },
  pull() {
    st.market.pullLiquidity(300); mark('MMs PULL');
    announce('LIQUIDITY PULLED', 'All market makers cancel and stay out for 30 seconds. The spread blows out and the remaining flow walks the book, as it did on 6 May 2010.');
  },
};

function buildParams() {
  $('params').innerHTML = PARAMS.map(([k, label, min, max, step, fmt]) =>
    `<label class="pr"><span>${label}</span><input type="range" data-p="${k}" min="${min}" max="${max}" step="${step}" value="${st.params[k]}"><b id="pv-${k}">${fmt(st.params[k])}</b></label>`).join('');
  $('params').addEventListener('input', (e) => {
    const k = e.target.dataset.p;
    if (!k) return;
    const v = Number(e.target.value);
    st.params[k] = v;
    st.market.setParam(k, v);
    $(`pv-${k}`).textContent = PARAMS.find((p) => p[0] === k)[5](v);
  });
}

function wire() {
  const speed = $('speed');
  speed.min = 0; speed.max = SPEEDS.length - 1; speed.step = 1;
  speed.value = SPEEDS.indexOf(st.speed);
  const showSpeed = () => { $('speed-v').textContent = `${st.speed}×`; };
  speed.oninput = () => { st.speed = SPEEDS[Number(speed.value)]; showSpeed(); };
  showSpeed();

  $('pause').onclick = () => { st.paused = !st.paused; $('pause').firstChild.textContent = st.paused ? 'Resume' : 'Pause'; };
  const reset = () => boot(Math.max(0, Math.floor(Number($('seed').value) || 0)));
  $('reset').onclick = reset;
  $('seed').onchange = reset;
  document.querySelectorAll('[data-shock]').forEach((b) => (b.onclick = () => EVENTS[b.dataset.shock]()));
  const intro = $('intro');
  try { if (localStorage.getItem('mercury.intro') === 'hidden') intro.classList.add('gone'); } catch {}
  $('intro-x').onclick = () => {
    intro.classList.add('gone');
    try { localStorage.setItem('mercury.intro', 'hidden'); } catch {}
    st.lastHist = 0;
    dispatchEvent(new Event('resize'));
  };

  const qty = () => Math.max(1, Math.floor(Number($('qty').value) || 0));
  const mkt = (side) => {
    const q = qty(), f = st.market.submitMarket(side, q);
    say(`${side > 0 ? 'Bought' : 'Sold'} <b>${int(f)}</b> of ${int(q)} lots at market${f < q ? ' · rest cancelled at the price band' : ''}.`);
  };
  $('buy').onclick = () => mkt(1);
  $('sell').onclick = () => mkt(-1);
  const limit = (side) => {
    let p = Number($('limit').value);
    if (!p) { p = (side > 0 ? st.snap.bid : st.snap.ask) / 100; $('limit').value = p.toFixed(2); }
    const q = qty(), f = st.market.submitLimit(side, Math.round(p * 100), q);
    say(`${side > 0 ? 'Bid' : 'Offer'} ${int(q)} @ ${p.toFixed(2)}: <b>${int(f)}</b> filled, ${int(q - f)} resting in the book.`);
  };
  $('bid').onclick = () => limit(1);
  $('offer').onclick = () => limit(-1);
  $('cxl').onclick = () => { st.market.cancelAll(); say('Cancelled all your resting orders.'); };

  const keys = { ' ': 'pause', r: 'reset', b: 'buy', s: 'sell', c: 'cxl' };
  const shocks = { 1: 'up', 2: 'down', 3: 'crash', 4: 'pull' };
  addEventListener('keydown', (e) => {
    if (e.target.tagName === 'INPUT' || e.metaKey || e.ctrlKey || e.altKey) return;
    const k = e.key.toLowerCase();
    if (keys[k]) { e.preventDefault(); $(keys[k]).click(); }
    else if (shocks[k]) { e.preventDefault(); EVENTS[shocks[k]](); }
  });
  addEventListener('resize', () => { st.lastHist = 0; });
}

async function loadReference() {
  try {
    const runs = await Promise.all([1, 2, 3, 4, 5, 6, 7, 8].map((s) =>
      fetch(`research/data/stylized-seed${s}.json`).then((r) => (r.ok ? r.json() : Promise.reject(r.status)))));
    const edges = runs[0].hist_edges;
    const density = edges.slice(1).map((_, i) => runs.reduce((a, r) => a + r.hist_density[i], 0) / runs.length);
    const med = (k) => runs.map((r) => r[k]).sort((a, b) => a - b)[runs.length >> 1];
    st.ref = { edges, density, kurt: med('excess_kurtosis'), tail: med('tail_exponent') };
  } catch { st.ref = null; } // the live histogram still works on its own
}

await document.fonts.ready;
loadReference();
buildParams();
wire();
await boot(42);
nextFrame(frame);
