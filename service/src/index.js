import { listScreen, weatherScreen, newsScreen, storyPages } from './screens.js';
const SCREENS = 3;
const enc = new TextEncoder();
async function allowed(req, env) {
  if (!env.API_KEY) return false;
  const h = (s) => crypto.subtle.digest('SHA-256', enc.encode(s));
  const [a, b] = await Promise.all([h(req.headers.get('authorization') || ''), h('Bearer ' + env.API_KEY)]);
  const x = new Uint8Array(a), y = new Uint8Array(b); let d = 0;
  for (let i = 0; i < x.length; i++) d |= x[i] ^ y[i];
  return d === 0;
}
const src = (url, ttl) => fetch(url, { cf: { cacheTtl: ttl, cacheEverything: true }, signal: AbortSignal.timeout(8000) }).then((r) => { if (!r.ok) throw new Error(`${new URL(url).host} ${r.status}`); return r; });
async function weather(env) {
  const q = new URLSearchParams({ latitude: env.LATITUDE, longitude: env.LONGITUDE, timezone: env.TIMEZONE, forecast_days: '4', wind_speed_unit: 'ms', current: 'temperature_2m,weather_code,wind_speed_10m', daily: 'weather_code,temperature_2m_max,temperature_2m_min,precipitation_sum' });
  try { return await (await src('https://api.open-meteo.com/v1/forecast?' + q, 900)).json(); } catch (e) { console.error('weather', e.message); return null; }
}
const ent = { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: ' ', ndash: '–', mdash: '—', hellip: '…', shy: '' };
const plain = (t) => t.replace(/<!\[CDATA\[([\s\S]*?)\]\]>/g, '$1').replace(/<br\s*\/?>/gi, ' ').replace(/<[^>]+>/g, '').replace(/&(#x[\da-f]{1,6}|#\d{1,7}|\w+);/gi, (m, e) => {
  if (e[0] !== '#') return ent[e] ?? m;
  const n = /^#x/i.test(e) ? parseInt(e.slice(2), 16) : +e.slice(1);
  return n <= 0x10ffff ? String.fromCodePoint(n) : '';
}).replace(/\s+/g, ' ').trim();
const hash = (s) => { let h = 2166136261; for (const c of enc.encode(s)) h = Math.imul(h ^ c, 16777619); return (h >>> 0).toString(16).padStart(8, '0'); };
export const parseFeed = (xml) => [...xml.matchAll(/<item\b[\s\S]*?<\/item>/g)].map(([it]) => {
  const get = (t) => plain(it.match(new RegExp(`<${t}\\b[^>]*>([\\s\\S]*?)</${t}>`))?.[1] ?? ''), link = get('link');
  return { title: get('title'), link, desc: get('description'), id: hash(link) };
}).filter((x) => x.title);
async function news(env) { try { return parseFeed(await (await src(env.NEWS_FEED, 900)).text()); } catch (e) { console.error('news', e.message); return []; } }
// Article text is in bare <p> tags; everything from the footer on is about the site, not the story.
export function articleText(html) {
  const start = html.indexOf('<article'), body = html.slice(Math.max(0, start)), end = body.search(/class="[^"]*(ArticleFooter|TagPills|TransparencyBox|RelatedLinks)/);
  return [...(end > 0 ? body.slice(0, end) : body).matchAll(/<p>([\s\S]*?)<\/p>/g)].map((m) => plain(m[1])).filter(Boolean);
}
async function loadStory(env, id) {
  const it = (await news(env)).find((x) => x.id === id);
  if (!it) return null;
  let text = [];
  try {
    const u = new URL(it.link);
    if (u.protocol === 'https:' && u.host === new URL(env.NEWS_FEED).host) text = articleText(await (await src(u.href, 900)).text());
  } catch (e) { console.error('story', e.message); }
  return { title: it.title, desc: it.desc, text };
}
async function story(env, id) {
  const s = await loadStory(env, id);
  if (!s) return storyPages('Story no longer available', ['Go back and choose another one.']);
  return storyPages(s.title, s.text.length ? s.text : [s.desc, 'The full text could not be loaded.'].filter(Boolean), !!env.GOOGLE_TTS_KEY);
}
// Splits a story into pieces of whole sentences. The first is short so that speech starts quickly.
export function speechParts(texts, first = 250, rest = 900) {
  const parts = ['']; 
  for (const p of texts) for (const s of p.match(/[^.!?]+[.!?]*["”’)]*\s*|[.!?]+/g) || []) for (let i = 0; i < s.length; i += rest) {
    const piece = s.slice(i, i + rest), limit = parts.length === 1 ? first : rest;
    if (parts.at(-1) && parts.at(-1).length + piece.length > limit) parts.push(piece.trim() + ' ');
    else parts[parts.length - 1] += piece.trim() + ' ';
  }
  return parts.map((x) => x.trim()).filter(Boolean).slice(0, 12);
}
export function wavData(b) { // the sound itself, without the WAV header
  const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
  if (b.length < 12 || v.getUint32(0) !== 0x52494646) return b;
  for (let i = 12; i + 8 <= b.length;) { const n = v.getUint32(i + 4, true); if (v.getUint32(i) === 0x64617461) return b.subarray(i + 8, Math.min(b.length, i + 8 + n)); i += 8 + n + (n & 1); }
  return b.subarray(0, 0);
}
async function speech(env, id, part) {
  if (!env.GOOGLE_TTS_KEY) return new Response('Speech is not set up\n', { status: 503 });
  const s = await loadStory(env, id);
  if (!s) return new Response('No such story\n', { status: 404 });
  const end = (t) => (/[.!?]["”’)]*$/.test(t) ? t : t + '.'), parts = speechParts([s.title, ...(s.text.length ? s.text : [s.desc])].filter(Boolean).map(end));
  if (!(part >= 0 && part < parts.length)) return new Response('No such part\n', { status: 404 });
  const r = await fetch('https://texttospeech.googleapis.com/v1/text:synthesize', {
    method: 'POST', headers: { 'content-type': 'application/json', 'x-goog-api-key': env.GOOGLE_TTS_KEY }, signal: AbortSignal.timeout(25000),
    body: JSON.stringify({ input: { text: parts[part] }, voice: { languageCode: env.VOICE.slice(0, 5), name: env.VOICE }, audioConfig: { audioEncoding: 'MULAW', sampleRateHertz: 16000 } }),
  }).catch((e) => ({ ok: false, status: 0, text: async () => e.message }));
  if (!r.ok) { console.error('speech', r.status, (await r.text()).slice(0, 400)); return new Response('Speech provider failed\n', { status: 502 }); }
  const { audioContent } = await r.json(), raw = Uint8Array.fromBase64 ? Uint8Array.fromBase64(audioContent) : Uint8Array.from(atob(audioContent), (c) => c.charCodeAt(0));
  return new Response(wavData(raw), { headers: { 'content-type': 'application/octet-stream', 'cache-control': 'no-store', 'x-parts': String(parts.length) } });
}
export const lines = (t) => t.split(/\r?\n/).map((l) => l.trim()).filter(Boolean).slice(0, 100);
function sleepSeconds(env) { // quiet at night, otherwise one screen per interval
  const h = +new Intl.DateTimeFormat('en-GB', { timeZone: env.TIMEZONE, hour: '2-digit', hourCycle: 'h23' }).format(new Date());
  return h >= 23 || h < 6 ? 3600 : +env.INTERVAL_MINUTES * 60;
}
export default {
  async fetch(req, env) {
    const url = new URL(req.url);
    if (!(await allowed(req, env))) return new Response('Unauthorized\n', { status: 401 });
    if (req.method === 'POST' && (url.pathname === '/todos' || url.pathname === '/memo')) {
      let text = await req.text();
      if (text.length > 10000) return new Response('Too long\n', { status: 413 });
      if ((req.headers.get('content-type') || '').includes('json')) { // from the iPhone shortcut: { "text": "one\ntwo" }
        try { text = String(JSON.parse(text).text ?? ''); } catch { return new Response('Bad JSON\n', { status: 400 }); }
        if (url.pathname === '/todos') {
          const isMemo = /^(memo|备忘)\s*[:：]\s*/i, all = lines(text), memo = all.filter((l) => isMemo.test(l)).map((l) => l.replace(isMemo, '')), todos = all.filter((l) => !isMemo.test(l));
          await Promise.all([env.STORE.put('todos', JSON.stringify(todos)), env.STORE.put('memo', memo.join(' '))]);
          return new Response(`Fridge updated: ${todos.length} to-do(s), ${memo.length} memo(s)\n`);
        }
      }
      const items = lines(text);
      await env.STORE.put(url.pathname.slice(1), url.pathname === '/todos' ? JSON.stringify(items) : items.join(' '));
      return new Response(`Saved ${items.length} line(s)\n`);
    }
    if (req.method === 'GET' && url.pathname === '/speech') return speech(env, url.searchParams.get('id'), Number(url.searchParams.get('part') ?? 0));
    if (req.method === 'GET' && url.pathname === '/story') {
      const pages = await story(env, url.searchParams.get('id')), out = new Uint8Array(pages.length * 15000);
      pages.forEach((p, k) => out.set(p.buf, k * 15000));
      return new Response(out, { headers: { 'content-type': 'application/octet-stream', 'cache-control': 'no-store' } });
    }
    if (req.method === 'GET' && url.pathname === '/frame') {
      const i = (Math.abs(parseInt(url.searchParams.get('n'), 10)) || 0) % SCREENS;
      const bat = url.searchParams.get('bat'), charging = url.searchParams.get('chg') === '1';
      const battery = /^\d{1,3}$/.test(bat || '') && !charging ? Math.min(100, +bat) : undefined, view = { ...env, battery };
      let c;
      if (i === 0) { const [t, memo] = await Promise.all([env.STORE.get('todos', 'json'), env.STORE.get('memo')]); c = listScreen({ todos: t || [], memo: memo || '' }, view, i, SCREENS); }
      else if (i === 1) c = weatherScreen(await weather(env), view, i, SCREENS);
      else c = newsScreen(await news(env), view, i, SCREENS);
      return new Response(c.buf, { headers: { 'content-type': 'application/octet-stream', 'cache-control': 'no-store', 'x-screens': String(SCREENS), ...(c.items?.length ? { 'x-items': c.items.map((r) => r.join('-')).join(',') } : {}), 'x-sleep': String(battery <= 10 ? 3600 : sleepSeconds(env)) } });
    }
    return new Response('Not found\n', { status: 404 });
  },
};
