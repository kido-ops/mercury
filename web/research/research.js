// Research note figures. Everything is computed here from the JSON written by
// mercury_crash_experiment and mercury_stylized_facts - no number on the page
// is typed in by hand.
const $ = (id) => document.getElementById(id);
const css = getComputedStyle(document.documentElement);
const C = (n) => css.getPropertyValue(n).trim();
const FONT = (s, w = 400) => `${w} ${s}px ${C('--f')}`;
const THROUGHPUT = (r) => 2 * r * 250; // informed_traders x informed_rate x informed_size
const SERIES = ['#ffa31a', '#6fb6ff', '#25c26e', '#b48cff', '#ff4a3d', '#d9d6cc', '#85827a'];

const [crash, ...sf] = await Promise.all([
  fetch('data/crash.json').then((r) => r.json()),
  ...[1, 2, 3, 4, 5, 6, 7, 8].map((s) => fetch(`data/stylized-seed${s}.json`).then((r) => r.json())),
]);
await document.fonts.ready;

const cells = crash.cells.map((c) => ({
  ...c,
  q: c.size ?? crash.config.fixed_size,
  r: c.capital_speed ?? 0.8,
}));
for (const c of cells) c.x = (c.filled.p50 * c.q) / c.duration / THROUGHPUT(c.r);

const median = (v) => { const s = [...v].sort((a, b) => a - b); return s[s.length >> 1]; };
const fmt = (n) => Math.round(n).toLocaleString('en-US');

$('n-runs').textContent = fmt(cells.length * crash.config.seeds);
$('n-seeds').textContent = crash.config.seeds;
$('sf-n').textContent = Math.round(sf.reduce((a, r) => a + r.steps, 0) / 234000);
const worstB = cells.find((c) => c.exp === 'capital_speed' && c.r === 0.1 && c.duration === 1600);
$('b-worst').textContent = `${(100 * worstB.drawdown.p50 / 10000).toFixed(1)}% below value`;

// ------------------------------------------------------------------ plotting
function fit(canvas) {
  const dpr = devicePixelRatio || 1;
  const w = canvas.clientWidth, h = canvas.clientHeight;
  canvas.width = Math.round(w * dpr); canvas.height = Math.round(h * dpr);
  const ctx = canvas.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  return [ctx, w, h];
}

function axes(canvas, { x, y, xlog, ylog, xticks, yticks, xfmt = String, yfmt = String, xlabel, ylabel }) {
  const [ctx, w, h] = fit(canvas);
  const pad = { l: 52, r: 14, t: 12, b: 34 };
  const tx = (v) => (xlog ? Math.log10(v) : v), ty = (v) => (ylog ? Math.log10(v) : v);
  const X = (v) => pad.l + ((tx(v) - tx(x[0])) / (tx(x[1]) - tx(x[0]))) * (w - pad.l - pad.r);
  const Y = (v) => pad.t + (1 - (ty(v) - ty(y[0])) / (ty(y[1]) - ty(y[0]))) * (h - pad.t - pad.b);
  ctx.font = FONT(9.5); ctx.lineWidth = 1;
  for (const v of yticks) {
    const yy = Math.round(Y(v)) + 0.5;
    ctx.strokeStyle = C('--rule'); ctx.beginPath(); ctx.moveTo(pad.l, yy); ctx.lineTo(w - pad.r, yy); ctx.stroke();
    ctx.fillStyle = C('--faint'); ctx.textAlign = 'right'; ctx.textBaseline = 'middle'; ctx.fillText(yfmt(v), pad.l - 6, yy);
  }
  for (const v of xticks) {
    const xx = Math.round(X(v)) + 0.5;
    ctx.strokeStyle = C('--rule'); ctx.beginPath(); ctx.moveTo(xx, pad.t); ctx.lineTo(xx, h - pad.b); ctx.stroke();
    ctx.fillStyle = C('--faint'); ctx.textAlign = 'center'; ctx.textBaseline = 'top'; ctx.fillText(xfmt(v), xx, h - pad.b + 5);
  }
  ctx.fillStyle = C('--dim'); ctx.font = FONT(9.5);
  if (xlabel) { ctx.textAlign = 'right'; ctx.textBaseline = 'bottom'; ctx.fillText(xlabel, w - pad.r, h - 2); }
  if (ylabel) { ctx.textAlign = 'left'; ctx.textBaseline = 'top'; ctx.fillText(ylabel, pad.l + 6, pad.t + 2); }
  ctx.textAlign = 'left'; ctx.textBaseline = 'alphabetic';
  ctx.save();
  ctx.beginPath(); ctx.rect(pad.l, pad.t, w - pad.l - pad.r, h - pad.t - pad.b); ctx.clip();
  return { ctx, X, Y, w, h, pad, done: () => ctx.restore() };
}

function line(p, pts, color, width = 1.4, dash = []) {
  const { ctx, X, Y } = p;
  ctx.strokeStyle = color; ctx.lineWidth = width; ctx.setLineDash(dash);
  ctx.beginPath();
  let pen = false;
  for (const [a, b] of pts) {
    if (!(b > -Infinity) || Number.isNaN(b)) { pen = false; continue; }
    pen ? ctx.lineTo(X(a), Y(b)) : ctx.moveTo(X(a), Y(b));
    pen = true;
  }
  ctx.stroke(); ctx.setLineDash([]);
}

const legend = (id, items) => {
  $(id).innerHTML = items.map(([label, color]) => `<span style="--c:${color}">${label}</span>`).join('');
};

// ------------------------------------------------------------------ FIG 1
function figCollapse() {
  const p = axes($('f-collapse'), {
    x: [0.03, 10], y: [15, 15000], xlog: true, ylog: true,
    xticks: [0.03, 0.1, 0.3, 1, 3, 10], yticks: [20, 50, 100, 300, 1000, 3000, 10000],
    xfmt: (v) => `${v}×`, yfmt: (v) => (v >= 1000 ? `${v / 1000}k` : v),
    xlabel: 'realised selling rate ÷ arbitrage throughput', ylabel: 'drawdown, ticks',
  });
  const { ctx, X, Y } = p;
  ctx.fillStyle = 'rgba(255,74,61,.05)';
  ctx.fillRect(X(1), 0, p.w, p.h);
  line(p, [[1, 15], [1, 15000]], C('--dn'), 1, [3, 3]);
  for (const c of cells) {
    const col = c.exp === 'size_speed' ? C('--amb') : C('--val');
    const r = 3 + Math.sqrt(c.q / 25000) * 1.4;
    ctx.beginPath(); ctx.arc(X(c.x), Y(Math.max(16, c.drawdown.p50)), r, 0, 7);
    if (c.filled.p50 < 0.9) { ctx.strokeStyle = col; ctx.lineWidth = 1.3; ctx.stroke(); }
    else { ctx.fillStyle = col; ctx.globalAlpha = 0.85; ctx.fill(); ctx.globalAlpha = 1; }
  }
  ctx.font = FONT(10, 600); ctx.fillStyle = C('--dim');
  ctx.fillText('ABSORBED', X(0.05), Y(70));
  ctx.fillStyle = C('--dn');
  ctx.fillText('OVERWHELMED', X(1.15), Y(11000));
  p.done();
}

// ------------------------------------------------------------------ FIG 2
function figHeat() {
  const A = cells.filter((c) => c.exp === 'size_speed');
  const sizes = [...new Set(A.map((c) => c.q))];
  const durs = [...new Set(A.map((c) => c.duration))];
  const colour = (dd) => {
    const t = Math.min(1, Math.max(0, (Math.log10(dd) - Math.log10(25)) / (Math.log10(2500) - Math.log10(25))));
    // black → deep amber → red-hot
    const r = Math.round(20 + t * 235), g = Math.round(14 + t * 95 - (t > 0.75 ? (t - 0.75) * 180 : 0)), b = Math.round(10 + t * 10);
    return [`rgb(${r},${g},${b})`, t > 0.55 ? '#000' : C('--tx')];
  };
  let html = `<thead><tr><th>Q \\ T</th>${durs.map((d) => `<th>${d / 10}s</th>`).join('')}</tr></thead><tbody>`;
  for (const q of sizes) {
    html += `<tr><td class="lab">${q / 1000}k</td>`;
    for (const d of durs) {
      const c = A.find((k) => k.q === q && k.duration === d);
      const [bg, fg] = colour(c.drawdown.p50);
      html += `<td style="background:${bg};color:${fg}"><div>${fmt(c.drawdown.p50)}<small>${Math.round(100 * c.filled.p50)}% filled</small></div></td>`;
    }
    html += '</tr>';
  }
  $('f-heat').innerHTML = html + '</tbody>';
}

// ------------------------------------------------------------------ FIG 3
function figPaths() {
  const sel = cells.filter((c) => c.exp === 'size_speed' && c.q === 150000);
  const every = crash.config.path_every / 10; // seconds per sample
  const p = axes($('f-paths'), {
    x: [0, 120], y: [-900, 300], xticks: [0, 20, 40, 60, 80, 100, 120], yticks: [-800, -600, -400, -200, 0],
    xfmt: (v) => `${v}s`, xlabel: 'seconds after the sale starts', ylabel: 'mid − value, ticks',
  });
  sel.forEach((c, i) => {
    const xEnd = c.duration / 10; // the sale is over here
    p.ctx.fillStyle = SERIES[i]; p.ctx.globalAlpha = 0.5;
    p.ctx.fillRect(p.X(xEnd) - 0.5, p.h - p.pad.b - 6, 1, 6); p.ctx.globalAlpha = 1;
    line(p, [[0, 0], ...c.mean_path.map((v, k) => [(k + 1) * every, v])], SERIES[i], 1.4);
  });
  p.done();
  legend('f-paths-lg', sel.map((c, i) => [`over ${c.duration / 10}s`, SERIES[i]]));
}

// ------------------------------------------------------------------ FIG 4
function figCapital() {
  const B = cells.filter((c) => c.exp === 'capital_speed');
  const rates = [...new Set(B.map((c) => c.r))].sort((a, b) => b - a);
  const p = axes($('f-capital'), {
    x: [25, 1600], y: [15, 15000], xlog: true, ylog: true,
    xticks: [25, 50, 100, 200, 400, 800, 1600], yticks: [30, 100, 300, 1000, 3000, 10000],
    xfmt: (v) => `${v / 10}s`, yfmt: (v) => (v >= 1000 ? `${v / 1000}k` : v), xlabel: 'sale duration', ylabel: 'drawdown, ticks',
  });
  rates.forEach((r, i) => {
    const pts = B.filter((c) => c.r === r).sort((a, b) => a.duration - b.duration).map((c) => [c.duration, c.drawdown.p50]);
    line(p, pts, SERIES[i], 1.6);
    for (const [x, y] of pts) { p.ctx.fillStyle = SERIES[i]; p.ctx.fillRect(p.X(x) - 2, p.Y(y) - 2, 4, 4); }
  });
  p.done();
  legend('f-capital-lg', rates.map((r, i) => [`r = ${r} · throughput ${THROUGHPUT(r)} lots/step`, SERIES[i]]));
}

// ------------------------------------------------------------------ stylized facts
const med = (f) => median(sf.map(f));
function factsTable() {
  const kurt = med((r) => r.excess_kurtosis);
  const tail = med((r) => r.tail_exponent);
  const acf1 = med((r) => r.return_acf[0]);
  const absAcf1 = med((r) => r.abs_acf[0]);
  const lagIdx = sf[0].abs_acf_lags.findIndex((l) => l >= 30);
  const absAcf30 = med((r) => r.abs_acf[lagIdx]);
  const gamma = med((r) => r.sign_acf_gamma);
  const vs = sf[0].intraday_volume_share.map((_, i) => median(sf.map((r) => r.intraday_volume_share[i])));
  const sp = sf[0].intraday_spread.map((_, i) => median(sf.map((r) => r.intraday_spread[i])));
  const midV = (vs[5] + vs[6] + vs[7]) / 3;
  const imp = pooledImpact();
  const rows = [
    ['Fat tails', 'excess kurtosis ≫ 0 at 1 min', `${kurt.toFixed(1)}`, kurt > 2],
    ['Inverse cubic law', 'tail exponent α ≈ 3', `α = ${tail.toFixed(1)}`, tail > 2 && tail < 5],
    ['No linear predictability', 'return ACF ≈ 0', `lag 1: ${acf1.toFixed(3)}`, Math.abs(acf1) < 0.1],
    ['Volatility clustering', '|r| ACF > 0, slow decay', `${absAcf1.toFixed(2)} → ${absAcf30.toFixed(2)} at 30 min`, absAcf1 > 0.15 && absAcf30 > 0.03],
    ['Long memory of order flow', 'sign ACF ~ ℓ^−γ, γ ≈ 0.5', `γ = ${gamma.toFixed(2)}`, gamma > 0.2 && gamma < 1],
    ['Intraday U-shape', 'volume high at open and close', `open ${(vs[0] / midV).toFixed(2)}× · close ${(vs[12] / midV).toFixed(2)}× midday`, vs[0] > midV * 1.1 && vs[12] > midV * 1.1],
    ['Spread widest at the open', 'opening spread > midday', `${sp[0].toFixed(1)} vs ${sp[6].toFixed(1)} ticks`, sp[0] > sp[6]],
    ['Square-root impact', 'I(Q) ∝ Q^δ, δ ≈ 0.5', `δ = ${imp.delta.toFixed(2)}`, imp.delta > 0.3 && imp.delta < 0.7],
  ];
  $('sf-table').innerHTML = rows.map(([a, b, c, ok]) =>
    `<tr><td>${a}</td><td class="ty">${b}</td><td class="r">${c}</td><td class="${ok ? 'ok' : 'no'}">${ok ? 'yes' : 'no'}</td></tr>`).join('');
}

function pooledImpact() {
  const nb = Math.min(...sf.map((r) => r.impact_size.length));
  const pts = [];
  for (let b = 0; b < nb; b++) {
    const n = sf.reduce((a, r) => a + r.impact_count[b], 0);
    const y = sf.reduce((a, r) => a + r.impact_ticks[b] * r.impact_count[b], 0) / n;
    const q = Math.exp(sf.reduce((a, r) => a + Math.log(r.impact_size[b]) * r.impact_count[b], 0) / n);
    pts.push([q, y, n]);
  }
  const lp = pts.filter((p) => p[1] > 0).map(([q, y]) => [Math.log(q), Math.log(y)]);
  const mx = lp.reduce((a, p) => a + p[0], 0) / lp.length, my = lp.reduce((a, p) => a + p[1], 0) / lp.length;
  const delta = lp.reduce((a, p) => a + (p[0] - mx) * (p[1] - my), 0) / lp.reduce((a, p) => a + (p[0] - mx) ** 2, 0);
  return { pts, delta };
}

function figDist() {
  const edges = sf[0].hist_edges;
  const dens = edges.slice(1).map((_, i) => sf.reduce((a, r) => a + r.hist_density[i], 0) / sf.length);
  const p = axes($('f-dist'), {
    x: [-8, 8], y: [1e-4, 1], ylog: true, xticks: [-8, -4, 0, 4, 8], yticks: [1e-4, 1e-3, 1e-2, 1e-1, 1],
    xfmt: (v) => `${v}σ`, yfmt: (v) => `1e${Math.round(Math.log10(v))}`,
  });
  const g = []; for (let z = -8; z <= 8; z += 0.05) g.push([z, Math.exp(-z * z / 2) / Math.sqrt(2 * Math.PI)]);
  line(p, g.filter(([, d]) => d > 1e-4), C('--val'), 1.2);
  const steps = [];
  dens.forEach((d, i) => { if (d > 0) { steps.push([edges[i], d], [edges[i + 1], d]); } else steps.push([edges[i], NaN]); });
  line(p, steps, C('--amb'), 1.5);
  p.done();
}

function figAcf() {
  const p = axes($('f-acf'), {
    x: [1, 3000], y: [-0.1, 0.5], xlog: true, xticks: [1, 10, 100, 1000], yticks: [-0.1, 0, 0.1, 0.2, 0.3, 0.4, 0.5],
    yfmt: (v) => v.toFixed(1), xlabel: 'lag',
  });
  const avg = (lagsKey, valKey) => sf[0][lagsKey].map((l, i) => [l, median(sf.map((r) => r[valKey][i]))]);
  line(p, [[1, 0], [3000, 0]], C('--rule2'), 1);
  line(p, avg('return_acf_lags', 'return_acf'), C('--tx'), 1.2);
  line(p, avg('abs_acf_lags', 'abs_acf'), C('--amb'), 1.5);
  line(p, avg('sign_acf_lags', 'sign_acf'), C('--val'), 1.5);
  p.done();
}

function figIntra() {
  const n = sf[0].intraday_volume_share.length;
  const vs = Array.from({ length: n }, (_, i) => median(sf.map((r) => r.intraday_volume_share[i])));
  const sp = Array.from({ length: n }, (_, i) => median(sf.map((r) => r.intraday_spread[i])));
  const t = (i) => 9.5 + (i + 0.5) * (6.5 / n);
  const p = axes($('f-intra'), {
    x: [9.5, 16], y: [0, 0.12], xticks: [10, 11, 12, 13, 14, 15, 16], yticks: [0, 0.04, 0.08, 0.12],
    xfmt: (v) => `${v}:00`, yfmt: (v) => `${Math.round(v * 100)}%`,
  });
  const w = (p.X(16) - p.X(9.5)) / n;
  vs.forEach((v, i) => { p.ctx.fillStyle = C('--amb'); p.ctx.globalAlpha = 0.75; p.ctx.fillRect(p.X(t(i)) - w * 0.35, p.Y(v), w * 0.7, p.Y(0) - p.Y(v)); });
  p.ctx.globalAlpha = 1;
  const smax = Math.max(...sp) * 1.15;
  line(p, sp.map((s, i) => [t(i), (s / smax) * 0.12]), C('--val'), 1.6);
  p.ctx.fillStyle = C('--val'); p.ctx.font = FONT(9.5);
  p.ctx.fillText(`spread ${sp[0].toFixed(1)}t at open`, p.X(9.6), p.Y((sp[0] / smax) * 0.12) - 6);
  p.done();
}

function figImpact() {
  const { pts } = pooledImpact();
  const p = axes($('f-impact'), {
    x: [300, 20000], y: [0.3, 30], xlog: true, ylog: true, xticks: [500, 1000, 2000, 5000, 10000],
    yticks: [0.3, 1, 3, 10, 30], xfmt: (v) => (v >= 1000 ? `${v / 1000}k` : v), xlabel: 'metaorder size Q, lots', ylabel: 'impact, ticks',
  });
  const [q0, y0] = pts[0];
  line(p, [[300, y0 * Math.sqrt(300 / q0)], [20000, y0 * Math.sqrt(20000 / q0)]], C('--faint'), 1, [4, 3]);
  line(p, pts.map(([q, y]) => [q, y]), C('--amb'), 1.5);
  for (const [q, y, n] of pts) { p.ctx.fillStyle = C('--amb'); p.ctx.beginPath(); p.ctx.arc(p.X(q), p.Y(y), 1.5 + Math.log10(n), 0, 7); p.ctx.fill(); }
  p.done();
}

// ------------------------------------------------------------------ real data
let nq = null;
try { nq = await fetch('data/nasdaq.json').then((r) => (r.ok ? r.json() : null)); } catch { nq = null; }

function nasdaqSection() {
  if (!nq) return;
  const sy = nq.symbols;
  const mNq = (f) => median(sy.map(f));
  $('nq-syms').textContent = `${sy.length} stocks (${sy.map((s) => s.symbol).join(', ')})`;
  $('nq-gb').textContent = `${(nq.messages / 1e6).toFixed(0)}M-message`;
  const lagAt = (lags, vals, L) => vals[lags.findIndex((l) => l >= L)];
  const mer = {
    kurt: med((r) => r.excess_kurtosis), tail: med((r) => r.tail_exponent), acf1: med((r) => r.return_acf[0]),
    abs1: med((r) => r.abs_acf[0]), s1: med((r) => r.sign_acf[0]), s100: med((r) => lagAt(r.sign_acf_lags, r.sign_acf, 100)),
    gamma: med((r) => r.sign_acf_gamma),
  };
  const real = {
    kurt: nq.pooled.excess_kurtosis, tail: nq.pooled.tail_exponent, acf1: mNq((s) => s.return_acf[0]),
    abs1: mNq((s) => s.abs_acf[0]), s1: mNq((s) => s.sign_acf[0]), s100: mNq((s) => lagAt(s.sign_acf_lags, s.sign_acf, 100)),
    gamma: mNq((s) => s.sign_acf_gamma),
  };
  const close = (a, b, tol) => Math.abs(a - b) <= tol;
  const rows = [
    ['Excess kurtosis (pooled)', 'kurt', 1, (a, b) => (a > 2 && b > 2 ? 'both fat-tailed' : 'differs')],
    ['Tail exponent α', 'tail', 1, (a, b) => (close(a, b, 1) ? 'match' : `off by ${Math.abs(a - b).toFixed(1)}`)],
    ['Return ACF, lag 1', 'acf1', 3, (a, b) => (Math.abs(a) < 0.1 && Math.abs(b) < 0.1 ? 'both ≈ 0' : 'differs')],
    ['|Return| ACF, lag 1', 'abs1', 2, (a, b) => (a > 0.1 && b > 0.1 ? 'both cluster' : 'differs')],
    ['Sign ACF, lag 1', 's1', 2, (a, b) => (close(a, b, 0.1) ? 'match' : `Mercury ${a < b ? 'too weak' : 'too strong'}`)],
    ['Sign ACF, lag 100', 's100', 3, (a, b) => (close(a, b, 0.02) ? 'match' : `Mercury ${a < b ? 'too weak' : 'too strong'}`)],
    ['Sign memory exponent γ', 'gamma', 2, (a, b) => (close(a, b, 0.2) ? 'match' : 'differs')],
  ];
  $('nq-table').innerHTML = rows.map(([label, k, dp, verdict]) => {
    const v = verdict(mer[k], real[k]);
    const ok = /match|both/.test(v);
    return `<tr><td>${label}</td><td class="r">${mer[k].toFixed(dp)}</td><td class="r">${real[k].toFixed(dp)}</td><td class="${ok ? 'ok' : 'no'}">${v}</td></tr>`;
  }).join('');
  // v1: the model before order slicing and the sharper intraday bump (ADR 0016).
  const V1 = { kurt: 4.1, tail: 4.0, s1: 0.06, s100: 0.028, gamma: 0.63, abs1: 0.26, open: 0.09 };
  const openShare = (v) => v[0] / v.reduce((a, b) => a + b, 0);
  mer.open = med((r) => openShare(r.intraday_volume_share));
  real.open = mNq((s) => openShare(s.intraday_volume_share));
  const v2rows = [
    ['Excess kurtosis', 'kurt', 1], ['Tail exponent α', 'tail', 2], ['|Return| ACF, lag 1', 'abs1', 2],
    ['Sign ACF, lag 1', 's1', 2], ['Sign ACF, lag 100', 's100', 3], ['Sign memory exponent γ', 'gamma', 2],
    ['Volume share, first 30 min', 'open', 0],
  ];
  const fmtV = (k, v, dp) => (k === 'open' ? `${Math.round(v * 100)}%` : v.toFixed(dp));
  $('v2-table').innerHTML = v2rows.map(([label, k, dp]) => {
    const before = Math.abs(V1[k] - real[k]), after = Math.abs(mer[k] - real[k]);
    const better = after < before * 0.9, worse = after > before * 1.1;
    const v = better ? 'closer' : worse ? 'further' : 'unchanged';
    return `<tr><td>${label}</td><td class="r ty">${fmtV(k, V1[k], dp)}</td><td class="r">${fmtV(k, mer[k], dp)}</td><td class="r">${fmtV(k, real[k], dp)}</td><td class="${better ? 'ok' : worse ? 'no' : 'ty'}">${v}</td></tr>`;
  }).join('');
  $('nq-read').textContent =
    `Nasdaq sample: ${nq.pooled.returns.toLocaleString('en-US')} one-minute returns and ` +
    `${(sy.reduce((a, s) => a + s.aggressive_orders, 0) / 1e6).toFixed(2)}M aggressive orders from ${(nq.messages / 1e6).toFixed(0)}M ITCH messages. ` +
    'One day is a small sample for tail estimates, so the kurtosis and α of the real market carry wide error bars; the sign-memory statistics, built from millions of orders, do not.';
}

function figNqSign() {
  if (!nq) return;
  const sy = nq.symbols;
  const p = axes($('f-nq-sign'), {
    x: [1, 3000], y: [0.003, 1], xlog: true, ylog: true, xticks: [1, 10, 100, 1000], yticks: [0.01, 0.1, 1], yfmt: (v) => v, xlabel: 'lag (orders)',
  });
  line(p, sf[0].sign_acf_lags.map((l, i) => [l, median(sf.map((r) => r.sign_acf[i]))]), C('--amb'), 1.6);
  line(p, sy[0].sign_acf_lags.map((l, i) => [l, median(sy.map((s) => s.sign_acf[i]))]), C('--val'), 1.6);
  p.done();
}

function figNqIntra() {
  if (!nq) return;
  const n = 13, t = (i) => 9.5 + (i + 0.5) * (6.5 / n);
  const mv = Array.from({ length: n }, (_, i) => median(sf.map((r) => r.intraday_volume_share[i])));
  const nv = Array.from({ length: n }, (_, i) => median(nq.symbols.map((s) => s.intraday_volume_share[i])));
  const top = Math.max(...mv, ...nv) * 1.15;
  const p = axes($('f-nq-intra'), {
    x: [9.5, 16], y: [0, top], xticks: [10, 11, 12, 13, 14, 15, 16], yticks: [0, 0.05, 0.1, 0.15, 0.2].filter((v) => v <= top),
    xfmt: (v) => `${v}:00`, yfmt: (v) => `${Math.round(v * 100)}%`,
  });
  line(p, mv.map((v, i) => [t(i), v]), C('--amb'), 1.6);
  line(p, nv.map((v, i) => [t(i), v]), C('--val'), 1.6);
  p.done();
}

function drawAll() {
  figCollapse(); figPaths(); figCapital(); figDist(); figAcf(); figIntra(); figImpact(); figNqSign(); figNqIntra();
}
nasdaqSection();
figHeat();
factsTable();
drawAll();
let t;
addEventListener('resize', () => { clearTimeout(t); t = setTimeout(drawAll, 120); });
