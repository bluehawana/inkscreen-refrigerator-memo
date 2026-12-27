import { Canvas, W, H } from './canvas.js';
const fmt = (tz, o, d = new Date()) => new Intl.DateTimeFormat('en-GB', { timeZone: tz, ...o }).format(d);
function frame(title, env, i, n) {
  const c = new Canvas();
  c.rect(0, 0, W, 36);
  c.text(title, 12, 26, 'b22', { black: false });
  c.text(fmt(env.TIMEZONE, { weekday: 'short', day: 'numeric', month: 'short' }), W - 12, 25, 'r20', { black: false, align: 'right' });
  for (let k = 0; k < n; k++) { const x = 16 + k * 16; c.disc(x, 288, 4); if (k !== i) c.disc(x, 288, 2, false); }
  if (env.battery !== undefined && env.battery <= 20) {
    const t = `Battery low ${env.battery}%`, w = c.width(t, 'b16') + 16;
    c.rect(76, 277, w, 22); c.text(t, 84, 293, 'b16', { black: false });
  }
  c.text('Updated ' + fmt(env.TIMEZONE, { hour: '2-digit', minute: '2-digit' }), W - 12, 293, 'r16', { align: 'right' });
  return c;
}
export function listScreen({ todos, memo }, env, i, n) {
  const c = frame('To do', env, i, n);
  const memoLines = memo ? c.wrap(memo, 'r20', W - 40, 3) : [];
  const memoH = memoLines.length ? memoLines.length * 24 + 16 : 0, bottom = 272 - memoH;
  const rows = Math.floor((bottom - 44) / 32), more = todos.length > rows, shown = todos.slice(0, more ? rows - 1 : rows);
  let y = 68;
  for (const t of shown) { c.box(14, y - 16, 18, 18); c.text(c.fit(t, 'r20', W - 56), 44, y, 'r20'); y += 32; }
  if (more) c.text(`+ ${todos.length - shown.length} more`, 44, y, 'b16');
  if (!todos.length) c.text('Nothing to do', W / 2, 44 + (bottom - 44) / 2 + 8, 'b28', { align: 'center' });
  if (memoLines.length) { c.box(10, bottom, W - 20, memoH); memoLines.forEach((l, k) => c.text(l, 20, bottom + 25 + k * 24, 'r20')); }
  return c;
}
const kinds = [[0, 'Clear', 'sun'], [2, 'Partly cloudy', 'part'], [3, 'Cloudy', 'cloud'], [48, 'Fog', 'fog'], [57, 'Drizzle', 'rain'], [67, 'Rain', 'rain'], [77, 'Snow', 'snow'], [82, 'Showers', 'rain'], [86, 'Snow showers', 'snow'], [99, 'Thunder', 'bolt']];
const kind = (code) => kinds.find((k) => code <= k[0]) || kinds[2];
function icon(c, type, x, y, s) { // centre x,y; s = half size
  const sun = (sx, sy, r) => { c.disc(sx, sy, r); c.disc(sx, sy, r - 3, false); for (let a = 0; a < 8; a++) { const q = (a * Math.PI) / 4; c.line(sx + Math.cos(q) * r * 1.35, sy + Math.sin(q) * r * 1.35, sx + Math.cos(q) * r * 1.8, sy + Math.sin(q) * r * 1.8, 3); } };
  const cloud = (cy) => { for (const [g, b] of [[0, true], [3, false]]) { c.disc(x - s * 0.45, cy, Math.round(s * 0.36) - g, b); c.disc(x + s * 0.05, cy - s * 0.25, Math.round(s * 0.5) - g, b); c.disc(x + s * 0.55, cy + s * 0.04, Math.round(s * 0.33) - g, b); c.rect(Math.round(x - s * 0.45), Math.round(cy), Math.round(s), Math.round(s * 0.37) - g, b); } };
  if (type === 'sun') return sun(x, y, Math.round(s * 0.5));
  if (type === 'part') sun(x + s * 0.4, y - s * 0.4, Math.round(s * 0.32));
  cloud(type === 'cloud' || type === 'part' ? y + s * 0.1 : y - s * 0.2);
  const b = y + s * 0.35;
  if (type === 'rain') for (const d of [-0.4, 0.05, 0.5]) c.line(x + s * d, b, x + s * (d - 0.18), b + s * 0.4, 3);
  if (type === 'snow') for (const d of [-0.45, 0.05, 0.55]) c.disc(x + s * d, b + s * (d > 0 && d < 0.5 ? 0.4 : 0.15), Math.max(2, Math.round(s * 0.08)));
  if (type === 'fog') for (const d of [0.05, 0.3]) c.line(x - s * 0.7, b + s * d, x + s * 0.7, b + s * d, 3);
  if (type === 'bolt') { c.line(x + s * 0.15, b - 2, x - s * 0.1, b + s * 0.25, 4); c.line(x - s * 0.1, b + s * 0.25, x + s * 0.15, b + s * 0.25, 4); c.line(x + s * 0.15, b + s * 0.25, x - s * 0.1, b + s * 0.55, 4); }
}
const deg = (t) => `${Math.round(t) || 0}°`.replace('-', '−');
export function weatherScreen(w, env, i, n) {
  const c = frame(env.PLACE, env, i, n);
  if (!w) { c.text('Weather unavailable', W / 2, 160, 'b28', { align: 'center' }); return c; }
  const k = kind(w.current.weather_code), d = w.daily;
  icon(c, k[2], 78, 104, 52);
  const x = c.text(deg(w.current.temperature_2m), 150, 128, 'b80');
  c.text(c.fit(k[1], 'b22', W - x - 20), x + 12, 88, 'b22');
  c.text(`${Math.round(w.current.wind_speed_10m)} m/s wind`, x + 12, 114, 'r16');
  c.text(`${d.precipitation_sum[0].toFixed(1)} mm today`, x + 12, 134, 'r16');
  c.rect(12, 164, W - 24, 2);
  for (let q = 0; q < 4; q++) {
    const cx = 56 + q * 96;
    c.text(q ? fmt('UTC', { weekday: 'short' }, new Date(d.time[q] + 'T12:00Z')) : 'Today', cx, 186, 'b16', { align: 'center' });
    icon(c, kind(d.weather_code[q])[2], cx, 215, 24);
    c.text(`${deg(d.temperature_2m_max[q])} / ${deg(d.temperature_2m_min[q])}`, cx, 262, 'r16', { align: 'center' });
  }
  return c;
}
export function newsScreen(items, env, i, n) {
  const c = frame('Local news', env, i, n);
  c.items = []; // rows the display highlights while choosing a story
  if (!items.length) { c.text('News unavailable', W / 2, 160, 'b28', { align: 'center' }); return c; }
  if (!(env.battery <= 20)) c.text('Round button: read', 76, 293, 'r16');
  let y = 62;
  for (const [k, it] of items.slice(0, 4).entries()) {
    const f = k ? 'r20' : 'b22', lines = c.wrap(it.title, f, W - 24, 2), lh = k ? 23 : 26;
    if (y + (lines.length - 1) * lh > 272) break;
    if (k) c.rect(12, y - 24, W - 24, 1);
    lines.forEach((l, q) => c.text(l, 12, y + q * lh, f));
    c.items.push([y - (k ? 22 : 24), y + (lines.length - 1) * lh + 8, it.id]);
    y += lines.length * lh + 11;
  }
  return c;
}
export function storyPages(title, paragraphs, voice = false, max = 10) {
  const m = new Canvas(), rows = m.wrap(title, 'b22', W - 24, 5).map((t) => ({ t, f: 'b22', h: 26 }));
  rows.push({ h: 8 });
  for (const p of paragraphs) { for (const t of m.wrap(p, 'r20', W - 24, Infinity)) rows.push({ t, f: 'r20', h: 24 }); rows.push({ h: 9 }); }
  const pages = [[]]; let y = 0;
  for (const r of rows) {
    if (y + r.h > 230) { if (!r.t) continue; pages.push([]); y = 0; }
    if (!r.t && y === 0) continue;
    pages.at(-1).push({ ...r, y }); y += r.h;
  }
  while (pages.length > 1 && !pages.at(-1).some((r) => r.t)) pages.pop();
  const cut = pages.length > max; pages.length = Math.min(pages.length, max);
  return pages.map((rs, k) => {
    const c = new Canvas();
    c.rect(0, 0, W, 36); c.text('Local news', 12, 26, 'b22', { black: false });
    c.text(`${k + 1} / ${pages.length}`, W - 12, 25, 'r20', { black: false, align: 'right' });
    for (const r of rs) if (r.t) c.text(r.t, 12, 62 + r.y, r.f);
    c.text(cut && k === max - 1 ? 'Continues on svt.se' : pages.length > 1 ? 'Sides: turn page' : '', 12, 293, 'r16');
    c.text(voice ? 'Round: back, hold: listen' : 'Round: back', W - 12, 293, 'r16', { align: 'right' });
    return c;
  });
}
