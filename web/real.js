// Mercury vs real markets. Three sources, the same statistics:
//   MERCURY   80 simulated sessions (research/data/stylized-seed*.json)
//   NASDAQ    one full day of TotalView-ITCH for 8 stocks, order book rebuilt
//             message by message (research/data/nasdaq.json, tools/itch/)
//   BTC-USD   Coinbase, live: every trade over the public WebSocket, plus the
//             last 7 days of 1-minute candles from the public REST API.
// Nothing here feeds the simulator; it only measures.
const $ = (id) => document.getElementById(id);
const css = getComputedStyle(document.documentElement);
const C = (n) => css.getPropertyValue(n).trim();
const FONT = (s, w = 400) => `${w} ${s}px ${C('--f')}`;
const COL = { mercury: '#ffa31a', nasdaq: '#6fb6ff', btc: '#25c26e' };
const median = (v) => { const s = v.filter(Number.isFinite).sort((a, b) => a - b); return s.length ? s[s.length >> 1] : NaN; };

// ------------------------------------------------------------------ statistics
function acf(x, lag) {
  const n = x.length;
  if (lag >= n) return NaN;
  let m = 0; for (const v of x) m += v; m /= n;
  let num = 0, den = 0;
  for (let i = 0; i < n; i++) { const d = x[i] - m; den += d * d; if (i + lag < n) num += d * (x[i + lag] - m); }
  return den > 0 ? num / den : NaN;
}
function logLags(lo, hi, perDecade) {
  const out = [];
  for (let l = lo; l <= hi * 1.0001; l *= 10 ** (1 / perDecade)) { const k = Math.round(l); if (out[out.length - 1] !== k) out.push(k); }
  return out;
}
function slope(xs, ys) {
  const p = xs.map((x, i) => [x, ys[i]]).filter(([x, y]) => x > 0 && y > 0).map(([x, y]) => [Math.log(x), Math.log(y)]);
  if (p.length < 3) return NaN;
  const mx = p.reduce((a, q) => a + q[0], 0) / p.length, my = p.reduce((a, q) => a + q[1], 0) / p.length;
  return p.reduce((a, q) => a + (q[0] - mx) * (q[1] - my), 0) / p.reduce((a, q) => a + (q[0] - mx) ** 2, 0);
}
function returnStats(r) {
  const n = r.length, m = r.reduce((a, b) => a + b, 0) / n;
  let m2 = 0, m4 = 0; for (const x of r) { const d = x - m; m2 += d * d; m4 += d ** 4; }
  m2 /= n; m4 /= n;
  const sd = Math.sqrt(m2), z = r.map((x) => (x - m) / sd);
  const az = z.map(Math.abs).sort((a, b) => b - a), k = Math.max(10, Math.floor(az.length / 40));
  let hill = 0; for (let i = 0; i < k; i++) hill += Math.log(az[i] / az[k]);
  const lo = -8, w = 16 / 41, dens = new Array(41).fill(0);
  for (const v of z) { const b = Math.floor((v - lo) / w); if (b >= 0 && b < 41) dens[b]++; }
  return {
    n, kurt: m4 / (m2 * m2) - 3, tail: k / hill, acf1: acf(r, 1), absAcf1: acf(r.map(Math.abs), 1),
    edges: Array.from({ length: 42 }, (_, i) => lo + i * w), dens: dens.map((c) => c / (n * w)),
  };
}

// ------------------------------------------------------------------ sources
const S = { mercury: null, nasdaq: null, btc: { signs: [], lastTaker: null, candles: null, price: 0, prev: 0, tape: [] } };

async function loadMercury() {
  const runs = await Promise.all([1, 2, 3, 4, 5, 6, 7, 8].map((s) => fetch(`research/data/stylized-seed${s}.json`).then((r) => r.json())));
  S.mercury = {
    kurt: median(runs.map((r) => r.excess_kurtosis)), tail: median(runs.map((r) => r.tail_exponent)),
    acf1: median(runs.map((r) => r.return_acf[0])), absAcf1: median(runs.map((r) => r.abs_acf[0])),
    gamma: median(runs.map((r) => r.sign_acf_gamma)),
    signLags: runs[0].sign_acf_lags, signAcf: runs[0].sign_acf_lags.map((_, i) => median(runs.map((r) => r.sign_acf[i]))),
    edges: runs[0].hist_edges, dens: runs[0].hist_edges.slice(1).map((_, i) => runs.reduce((a, r) => a + r.hist_density[i], 0) / runs.length),
    label: '80 sessions',
  };
}

async function loadNasdaq() {
  const d = await fetch('research/data/nasdaq.json').then((r) => (r.ok ? r.json() : Promise.reject(r.status)));
  const sy = d.symbols;
  S.nasdaq = {
    kurt: d.pooled.excess_kurtosis, tail: d.pooled.tail_exponent,
    acf1: median(sy.map((s) => s.return_acf[0])),
    absAcf1: median(sy.map((s) => s.abs_acf[0])),
    gamma: median(sy.map((s) => s.sign_acf_gamma)),
    signLags: sy[0].sign_acf_lags, signAcf: sy[0].sign_acf_lags.map((_, i) => median(sy.map((s) => s.sign_acf[i]))),
    edges: d.pooled.hist_edges, dens: d.pooled.hist_density,
    label: `${sy.length} stocks · ${(sy.reduce((a, s) => a + s.aggressive_orders, 0) / 1e6).toFixed(1)}M orders`,
  };
}

async function loadCandles() {
  // 7 days of 1-minute candles, 300 per request (the API's page size).
  const end = Math.floor(Date.now() / 60000) * 60, closes = new Map();
  for (let t = end - 7 * 86400; t < end; t += 300 * 60) {
    const url = `https://api.exchange.coinbase.com/products/BTC-USD/candles?granularity=60&start=${new Date(t * 1000).toISOString()}&end=${new Date(Math.min(end, t + 299 * 60) * 1000).toISOString()}`;
    try {
      const rows = await fetch(url).then((r) => r.json());
      for (const [time, , , , close] of rows) closes.set(time, close);
    } catch { /* a missing page only shortens the sample */ }
    $('rl-status').textContent = `loading BTC-USD history · ${closes.size.toLocaleString('en-US')} minutes`;
    await new Promise((r) => setTimeout(r, 140)); // stay well under the public rate limit
  }
  const times = [...closes.keys()].sort((a, b) => a - b), r = [];
  for (let i = 1; i < times.length; i++) if (times[i] - times[i - 1] === 60) r.push(Math.log(closes.get(times[i]) / closes.get(times[i - 1])));
  S.btc.candles = returnStats(r);
}

function connect() {
  const ws = new WebSocket('wss://ws-feed.exchange.coinbase.com');
  ws.onopen = () => ws.send(JSON.stringify({ type: 'subscribe', product_ids: ['BTC-USD'], channels: ['matches'] }));
  ws.onmessage = (e) => {
    const m = JSON.parse(e.data);
    if (m.type !== 'match') return;
    const b = S.btc;
    // `side` is the maker's side, so a sell-side maker means a buyer took liquidity.
    const sign = m.side === 'sell' ? 1 : -1;
    if (m.taker_order_id !== b.lastTaker) { b.signs.push(sign); b.lastTaker = m.taker_order_id; }
    if (b.signs.length > 60000) b.signs.splice(0, 10000);
    b.prev = b.price || +m.price; b.price = +m.price;
    b.tape.unshift({ px: +m.price, q: +m.size, s: sign, t: m.time.slice(11, 19) });
    if (b.tape.length > 9) b.tape.length = 9;
  };
  ws.onclose = () => setTimeout(connect, 3000); // reconnect quietly
}

// ------------------------------------------------------------------ drawing
function fit(canvas) {
  const dpr = devicePixelRatio || 1, w = canvas.clientWidth, h = canvas.clientHeight;
  if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) { canvas.width = Math.round(w * dpr); canvas.height = Math.round(h * dpr); }
  const ctx = canvas.getContext('2d'); ctx.setTransform(dpr, 0, 0, dpr, 0, 0); ctx.clearRect(0, 0, w, h);
  return [ctx, w, h];
}

function plot(canvas, { x, y, xlog, ylog, xt, yt, xf = String, yf = String }) {
  const [ctx, w, h] = fit(canvas), L = 40, R = 8, T = 6, B = 18;
  const tx = (v) => (xlog ? Math.log10(v) : v), ty = (v) => (ylog ? Math.log10(v) : v);
  const X = (v) => L + ((tx(v) - tx(x[0])) / (tx(x[1]) - tx(x[0]))) * (w - L - R);
  const Y = (v) => T + (1 - (ty(v) - ty(y[0])) / (ty(y[1]) - ty(y[0]))) * (h - T - B);
  ctx.font = FONT(9); ctx.lineWidth = 1;
  for (const v of yt) { const yy = Math.round(Y(v)) + 0.5; ctx.strokeStyle = C('--rule'); ctx.beginPath(); ctx.moveTo(L, yy); ctx.lineTo(w - R, yy); ctx.stroke(); ctx.fillStyle = C('--faint'); ctx.textAlign = 'right'; ctx.textBaseline = 'middle'; ctx.fillText(yf(v), L - 5, yy); }
  for (const v of xt) { ctx.fillStyle = C('--faint'); ctx.textAlign = 'center'; ctx.textBaseline = 'top'; ctx.fillText(xf(v), X(v), h - B + 4); }
  ctx.textAlign = 'left'; ctx.textBaseline = 'alphabetic';
  ctx.save(); ctx.beginPath(); ctx.rect(L, T, w - L - R, h - T - B); ctx.clip();
  const line = (pts, col, width = 1.5) => {
    ctx.strokeStyle = col; ctx.lineWidth = width; ctx.beginPath(); let pen = false;
    for (const [a, b] of pts) { if (!(b > (ylog ? 0 : -Infinity))) { pen = false; continue; } pen ? ctx.lineTo(X(a), Y(b)) : ctx.moveTo(X(a), Y(b)); pen = true; }
    ctx.stroke();
  };
  return { ctx, line, done: () => ctx.restore() };
}

const steps = (edges, dens) => { const p = []; dens.forEach((d, i) => { p.push([edges[i], d], [edges[i + 1], d]); }); return p; };

function liveSign() {
  const s = S.btc.signs;
  const lags = logLags(1, Math.min(1000, Math.floor(s.length / 8)), 8);
  const vals = lags.map((l) => acf(s, l));
  const fitL = [], fitV = [];
  lags.forEach((l, i) => { if (l >= 10) { fitL.push(l); fitV.push(vals[i]); } });
  return { lags, vals, acf1: vals[0], gamma: fitL.length >= 4 ? -slope(fitL, fitV) : NaN, n: s.length };
}

function draw() {
  const live = liveSign();
  // sign memory
  const p = plot($('rl-sign'), { x: [1, 3000], y: [0.005, 1], xlog: true, ylog: true, xt: [1, 10, 100, 1000], yt: [0.01, 0.1, 1], yf: (v) => v });
  if (S.mercury) p.line(S.mercury.signLags.map((l, i) => [l, S.mercury.signAcf[i]]), COL.mercury);
  if (S.nasdaq) p.line(S.nasdaq.signLags.map((l, i) => [l, S.nasdaq.signAcf[i]]), COL.nasdaq);
  if (live.lags.length > 1) p.line(live.lags.map((l, i) => [l, live.vals[i]]), COL.btc, 1.8);
  p.done();
  // return distribution
  const q = plot($('rl-dist'), { x: [-8, 8], y: [1e-4, 1], ylog: true, xt: [-8, -4, 0, 4, 8], yt: [1e-4, 1e-2, 1], xf: (v) => `${v}σ`, yf: (v) => `1e${Math.round(Math.log10(v))}` });
  const g = []; for (let z = -8; z <= 8; z += 0.05) g.push([z, Math.exp(-z * z / 2) / Math.sqrt(2 * Math.PI)]);
  q.line(g, C('--faint'), 1);
  if (S.mercury) q.line(steps(S.mercury.edges, S.mercury.dens), COL.mercury);
  if (S.nasdaq) q.line(steps(S.nasdaq.edges, S.nasdaq.dens), COL.nasdaq);
  if (S.btc.candles) q.line(steps(S.btc.candles.edges, S.btc.candles.dens), COL.btc);
  q.done();

  // table
  const f = (v, d = 2) => (Number.isFinite(v) ? v.toFixed(d) : '…');
  const c = S.btc.candles, m = S.mercury, n = S.nasdaq;
  const rows = [
    ['Excess kurtosis', m?.kurt, n?.kurt, c?.kurt, 1, '≫ 0'],
    ['Tail exponent α', m?.tail, n?.tail, c?.tail, 1, '≈ 3'],
    ['Return ACF lag 1', m?.acf1, n?.acf1, c?.acf1, 3, '≈ 0'],
    ['|Return| ACF lag 1', m?.absAcf1, n?.absAcf1, c?.absAcf1, 2, '> 0'],
    ['Sign ACF lag 1', m?.signAcf[0], n?.signAcf[0], live.acf1, 2, '> 0'],
    ['Sign memory γ', m?.gamma, n?.gamma, live.gamma, 2, '0.2–0.8'],
  ];
  $('rl-table').innerHTML =
    `<thead><tr><th>1-min statistic</th><th class="r" style="color:${COL.mercury}">Mercury</th><th class="r" style="color:${COL.nasdaq}">Nasdaq</th><th class="r" style="color:${COL.btc}">BTC live</th><th class="r">Theory</th></tr></thead><tbody>` +
    rows.map(([k, a, b, d, dp, th]) => `<tr><td>${k}</td><td class="r">${f(a, dp)}</td><td class="r">${f(b, dp)}</td><td class="r">${f(d, dp)}</td><td class="r ty">${th}</td></tr>`).join('') +
    `<tr><td class="ty">sample</td><td class="r ty">${m?.label ?? '…'}</td><td class="r ty">${n?.label ?? 'not loaded'}</td><td class="r ty">${live.n.toLocaleString('en-US')} orders${c ? ` · ${(c.n / 1440).toFixed(0)}d` : ''}</td><td></td></tr></tbody>`;

  const b = S.btc;
  if (b.price) {
    $('rl-status').innerHTML = `<b style="color:${b.price >= b.prev ? 'var(--up)' : 'var(--dn)'}">BTC-USD ${b.price.toLocaleString('en-US', { minimumFractionDigits: 2 })}</b> · Coinbase live · ${live.n.toLocaleString('en-US')} aggressive orders seen`;
    $('rl-tape').innerHTML = b.tape.map((t) => `<div><span class="t">${t.t}</span><span class="${t.s > 0 ? 'b' : 's'}">${t.px.toFixed(2)} ${t.s > 0 ? '▲' : '▼'}</span><span class="z">${t.q.toFixed(4)}</span></div>`).join('');
  }
}

await document.fonts.ready;
connect();
loadMercury().catch(() => {});
loadNasdaq().catch(() => {});
loadCandles().catch(() => {});
setInterval(draw, 1000);
draw();
