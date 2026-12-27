import fonts from './fonts.js';
import * as cjk from './cjk.js';
export const W = 400, H = 300;
const cache = new Map();
function glyph(f, c) {
  const id = f + c;
  if (!cache.has(id)) {
    const k = fonts[f][c] ? -1 : cjk.chars.indexOf(c), g = fonts[f][c] || fonts[f]['?'];
    if (k >= 0) cache.set(id, { adv: 20, x: 0, y: -18, w: 24, h: 22, bits: Uint8Array.from(atob(cjk.data.substr(k * 88, 88)), (ch) => ch.charCodeAt(0)) });
    else cache.set(id, g && { adv: g[0], x: g[1], y: g[2], w: g[3], h: g[4], bits: Uint8Array.from(atob(g[5]), (ch) => ch.charCodeAt(0)) });
  }
  return cache.get(id);
}
export class Canvas {
  constructor() { this.buf = new Uint8Array((W / 8) * H).fill(255); } // 1 = white
  px(x, y, black = true) {
    x = Math.round(x); y = Math.round(y);
    if (x < 0 || y < 0 || x >= W || y >= H) return;
    const i = y * (W / 8) + (x >> 3), m = 128 >> (x & 7);
    if (black) this.buf[i] &= ~m; else this.buf[i] |= m;
  }
  rect(x, y, w, h, black = true) { for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) this.px(x + i, y + j, black); }
  box(x, y, w, h, t = 2) { this.rect(x, y, w, t); this.rect(x, y + h - t, w, t); this.rect(x, y, t, h); this.rect(x + w - t, y, t, h); }
  disc(cx, cy, r, black = true) { cx = Math.round(cx); cy = Math.round(cy); for (let y = -r; y <= r; y++) for (let x = -r; x <= r; x++) if (x * x + y * y <= r * r) this.px(cx + x, cy + y, black); }
  line(x0, y0, x1, y1, t = 2) {
    const n = Math.ceil(Math.max(Math.abs(x1 - x0), Math.abs(y1 - y0))) || 1;
    for (let i = 0; i <= n; i++) this.rect(x0 + ((x1 - x0) * i) / n - t / 2, y0 + ((y1 - y0) * i) / n - t / 2, t, t);
  }
  width(s, f) { let n = 0; for (const c of s) n += glyph(f, c)?.adv ?? 0; return n; }
  text(s, x, y, f, { black = true, align = 'left' } = {}) { // y = baseline
    if (align === 'right') x -= this.width(s, f);
    if (align === 'center') x -= this.width(s, f) / 2;
    x = Math.round(x);
    for (const c of s) {
      const g = glyph(f, c); if (!g) continue;
      const stride = (g.w + 7) >> 3;
      for (let j = 0; j < g.h; j++) for (let i = 0; i < g.w; i++)
        if (g.bits[j * stride + (i >> 3)] & (128 >> (i & 7))) this.px(x + g.x + i, y + g.y + j, black);
      x += g.adv;
    }
    return x;
  }
  fit(s, f, max) { if (this.width(s, f) <= max) return s; let a = [...s]; while (a.length && this.width(a.join('').trimEnd() + '…', f) > max) a.pop(); return a.join('').trimEnd() + '…'; }
  wrap(s, f, max, lines) {
    const out = []; let cur = '';
    // Chinese can break between any two characters, but not before closing punctuation.
    for (const m of s.trim().matchAll(/(\s*)([\u3400-\u9fff\u3000-\u30ff\uff00-\uffef][\u3001\u3002\uff01\uff09\uff0c\uff1a\uff1b\uff1f\u300b\u300d]*|[^\s\u3400-\u9fff\u3000-\u30ff\uff00-\uffef]+)/g)) {
      const w = m[2], t = cur ? cur + (m[1] ? ' ' : '') + w : w;
      if (!cur || this.width(t, f) <= max) cur = t; else { out.push(cur); cur = w; }
    }
    if (cur) out.push(cur);
    if (out.length > lines) { out[lines - 1] = out.slice(lines - 1).join(/[\u3000-\u9fff]$/.test(out[lines - 1]) ? '' : ' '); out.length = lines; }
    return out.map((l) => this.fit(l, f, max));
  }
}
