'use strict';

// Web UI for uitq. Each device is drawn on a canvas in its own screen units (pt/dp) at the exact
// screen size, with a screenshot taken in the same main-thread turn as the geometry, optional
// off-screen scroll content, and overlays from the joined React/native data.

const G = window.UitqGeometry;
const VERDICTS = ['invisible-text', 'truncated', 'squeezed', 'exceeds-screen', 'clipping-content', 'letters-cut', 'overflowing', 'wraps', 'fits'];
const VAR = { 'invisible-text': '--v-truncated', truncated: '--v-truncated', squeezed: '--v-squeezed', 'exceeds-screen': '--v-exceeds', 'clipping-content': '--v-clipping', 'letters-cut': '--v-clipping', overflowing: '--v-overflowing', wraps: '--v-wraps', fits: '--v-fits' };
const $ = (id) => document.getElementById(id);
const esc = (s) => String(s).replace(/[&<>"]/g, (ch) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[ch]));
// Responses come from apps and may be malformed; these coerce anything into safe shapes.
const obj = (v) => (v && typeof v === 'object' && !Array.isArray(v) ? v : {});
const arr = (v) => (Array.isArray(v) ? v : []);
const str = (v) => (typeof v === 'string' ? v : typeof v === 'number' && Number.isFinite(v) ? String(v) : '');
const fin = (v) => typeof v === 'number' && Number.isFinite(v);
const n1 = G.num;

const state = {
  devices: [],
  target: '*',
  cmd: 'measure',
  models: new Map(), // device id -> { res, nodes, joinedByTag, image, screen }
  tables: new Map(), // device id -> response for the selected results command
  fps: new Map(), // device id -> { status, recording }
  selected: null,
  running: false,
  timer: null,
  fpsTimer: null,
  view: { zoom: 'fit', reveal: true, layers: { shot: true, native: true, react: false, visible: false, scroll: true, labels: true } },
};

function h(tag, attrs = {}, parent) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (v == null) continue;
    if (k === 'text') e.textContent = v; else if (k === 'html') e.innerHTML = v; else e.setAttribute(k, v);
  }
  if (parent) parent.appendChild(e);
  return e;
}

const verdictOf = (e) => str(e.fit ? obj(e.fit).verdict : e.verdict);
const issuesOf = (e) => arr(e.fit ? obj(e.fit).issues : e.issues).map(obj);
const cssVar = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim() || '#888';
const colorVar = (e) => (e.status === 'hidden' || e.status === 'invisible' || e.status === 'zero-size' || e.status === 'offscreen' || !Object.hasOwn(VAR, verdictOf(e)) ? '--v-off' : VAR[verdictOf(e)]);
const keyOf = (e) => str(e.testID) || `#${str(e.tag) || '?'}`;
const rectText = (r) => { const b = G.rect(r); return b ? `${n1(b.x)}, ${n1(b.y)}  ${n1(b.w)}×${n1(b.h)}` : '—'; };
const nameOf = (e) => { const t = str(e.text); return str(e.testID) || (t ? `"${t.length > 30 ? t.slice(0, 29) + '…' : t}"` : str(e.type) || '?'); };
const pill = (e) => `<span class="pill" style="background:var(${colorVar(e)})">${esc(verdictOf(e) || str(e.status) || '—')}</span>`;
const sizeText = (s) => { const o = obj(s); return fin(o.w) && fin(o.h) ? `${n1(o.w)}×${n1(o.h)}` : '—'; };

function issueText(raw) {
  const i = obj(raw);
  switch (i.kind) {
    case 'truncated': return `needs h ${n1(i.needsHeight)}, has ${n1(i.hasHeight)}; ellipsis ${i.ellipsized === true ? str(i.ellipsizeMode) || 'yes' : 'none'}`;
    case 'squeezed': return `${str(i.axis) || '?'} declared ${n1(i.declared)}, got ${n1(i.assigned)}`;
    case 'overflowing': case 'clipping-content': return Object.entries(obj(i.by)).filter(([, v]) => fin(v) && v > 0).map(([k, v]) => `${k} +${n1(v)}`).join(', ') || str(i.kind);
    case 'exceeds-screen': return `at ${rectText(i.screenFrame)}`;
    case 'wraps': return `natural w ${n1(i.naturalWidth)} in ${n1(i.hasWidth)}`;
    default: return str(i.kind) || '?';
  }
}

function entriesOf(res, cmd) {
  const result = obj(obj(res).result);
  const list = cmd === 'testids' ? result.testIDs : result.joined || result.nodes;
  return arr(list).filter((e) => e && typeof e === 'object' && !Array.isArray(e));
}

// ----- devices (Server-Sent Events) -----
const connected = () => state.devices.filter((d) => d.state === 'connected');
function ago(iso) {
  const t = Date.parse(str(iso));
  if (Number.isNaN(t)) return '';
  const sec = Math.max(0, Math.round((Date.now() - t) / 1000));
  return sec < 60 ? `${sec}s ago` : sec < 3600 ? `${Math.round(sec / 60)}m ago` : sec < 86400 ? `${Math.round(sec / 3600)}h ago` : `${Math.round(sec / 86400)}d ago`;
}
function renderDevices() {
  const box = $('devices');
  box.innerHTML = '';
  if (!state.devices.length) {
    h('span', { class: 'none', text: 'No apps yet. Launch a debug build with ui-tree-query installed.' }, box);
    return;
  }
  const live = connected();
  if (state.target !== '*' && !live.some((d) => d.id === state.target)) state.target = '*';
  if (live.length > 1) {
    const all = h('button', { type: 'button', class: 'dev all', 'aria-pressed': String(state.target === '*') }, box);
    h('b', { text: 'All connected' }, all);
    h('span', { text: `${live.length} apps` }, all);
    all.addEventListener('click', () => { state.target = '*'; renderDevices(); run(); });
  }
  for (const d of state.devices) {
    const on = d.state === 'connected';
    const pressed = on && (state.target === d.id || (state.target === '*' && live.length === 1));
    const b = h('button', { type: 'button', class: 'dev' + (on ? '' : ' off'), 'aria-pressed': String(pressed), disabled: on ? null : '', title: `${d.id} · ${d.state}` }, box);
    const top = h('span', { class: 'dev-top' }, b);
    h('i', { class: 'dot ' + (on ? 'on' : 'off'), 'aria-hidden': 'true' }, top);
    h('b', { text: `${str(d.appName) || str(d.bundleId) || d.id} ${str(d.appVersion)}${str(d.buildNumber) ? ' (' + str(d.buildNumber) + ')' : ''}` }, top);
    h('span', { class: 'dev-sub', text: `${str(d.bundleId)} · ${str(d.platform)} · ${str(d.os)}` }, b);
    h('span', { class: 'dev-sub', text: `${str(d.deviceName) || str(d.model)}${d.emulator === true ? ' · simulator' : ''} · ${on ? 'connected' : 'disconnected ' + ago(d.lastSeenAt)}${str(d.label) ? ' · ' + str(d.label) : ''}` }, b);
    h('span', { class: 'dev-id', text: d.id }, b);
    if (on) b.addEventListener('click', () => { state.target = d.id; renderDevices(); run(); });
  }
}
function connectEvents() {
  const es = new EventSource('/api/events');
  es.addEventListener('devices', (ev) => {
    const before = connected().length;
    let list;
    try { list = JSON.parse(ev.data); } catch { return; }
    state.devices = arr(list).map(obj).filter((d) => typeof d.id === 'string' && d.id);
    renderDevices();
    if (!before && connected().length) run();
  });
  es.onopen = () => { $('conn').textContent = 'server connected'; $('conn').className = 'conn on'; };
  es.onerror = () => { $('conn').textContent = 'server unreachable'; $('conn').className = 'conn off'; };
}

// ----- requests -----
async function call(device, cmd, params) {
  const r = await fetch(`/api/${cmd}?device=${encodeURIComponent(device)}`, { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify(params) });
  let json;
  try { json = await r.json(); } catch { throw new Error(`${device}: the server sent an unreadable response`); }
  if (!r.ok) throw new Error(`${device}: ${str(obj(json).error) || 'HTTP ' + r.status}`);
  return obj(json);
}

function filterParams() {
  const p = { visibleOnly: !$('all').checked };
  const match = {};
  for (const k of ['testID', 'type', 'owner', 'text']) { const v = $('f-' + k).value.trim(); if (v) match[k] = v; }
  if (Object.keys(match).length) p.match = match;
  return p;
}

const targets = () => (state.target === '*' ? connected().map((d) => d.id) : [state.target]);

async function run() {
  if (state.running || !connected().length) return;
  state.running = true;
  $('run').disabled = true;
  const ids = targets();
  const cmd = state.cmd;
  const shotScale = Math.min(2, Math.max(1, window.devicePixelRatio || 1));
  const notes = [];
  const errors = [];
  await Promise.all(ids.map(async (id) => {
    try {
      // The full tree with a screenshot taken in the same turn drives the screen view and the details.
      const started = performance.now();
      const res = await call(id, 'tree', { visibleOnly: false, screenshot: { scale: shotScale, quality: 0.8 } });
      setModel(id, res);
      const result = obj(res.result);
      const err = str(result.error) || str(result.reactError) || (res.ok === false ? str(res.error) || 'the app returned an error' : '');
      if (err) errors.push(`${id}: ${err}`);
      if (cmd === 'fps') {
        await refreshFps(id);
      } else if (cmd !== 'tree') {
        state.tables.set(id, await call(id, cmd, filterParams()));
      }
      notes.push(`${id} ${Math.round(performance.now() - started)} ms`);
    } catch (e) {
      errors.push(str(e && e.message) || 'request failed');
    }
  }));
  for (const id of [...state.models.keys()]) if (!ids.includes(id)) state.models.delete(id);
  for (const id of [...state.tables.keys()]) if (!ids.includes(id)) state.tables.delete(id);
  $('status').textContent = [`${cmd} · ${notes.join(' · ')}`, ...errors].join('  ');
  $('status').className = 'status' + (errors.length ? ' err' : '');
  state.running = false;
  $('run').disabled = false;
  render();
}

function setModel(id, res) {
  const result = obj(res.result);
  const nodes = G.flatten(result.native);
  const joined = arr(result.joined).map(obj);
  const joinedByTag = new Map(joined.filter((j) => Number.isInteger(j.tag)).map((j) => [j.tag, j]));
  const screen = obj(obj(result.native).screen);
  const model = { res, nodes, joined, joinedByTag, screen: { w: fin(screen.w) ? screen.w : 0, h: fin(screen.h) ? screen.h : 0, scale: fin(screen.scale) ? screen.scale : null }, image: null };
  // The software keyboard is another process's window: it is not in the screenshot, so mark it.
  model.keyboard = G.rect(obj(result.native).keyboard) || G.rect(result.keyboard);
  const shot = obj(result.screenshot);
  if (typeof shot.image === 'string' && shot.image && !shot.error) {
    const img = new Image();
    img.onload = () => drawAll();
    img.src = `data:image/${shot.format === 'png' ? 'png' : 'jpeg'};base64,${shot.image}`;
    model.image = img;
    model.shot = shot;
  }
  state.models.set(id, model);
}

// ----- screen rendering -----
function render() {
  renderScreens();
  renderTable();
  renderDetail();
  const json = {};
  for (const [id, m] of state.models) json[id] = { tree: redact(m.res), results: state.tables.get(id) || null, fps: state.fps.get(id) || null };
  $('json').textContent = JSON.stringify(json, null, 2);
}

// Screenshot payloads are large; the raw view shows their size instead of the base64 text.
function redact(res) {
  const copy = JSON.parse(JSON.stringify(obj(res)));
  const shot = obj(obj(copy.result).screenshot);
  if (typeof shot.image === 'string') shot.image = `<${shot.image.length} base64 characters>`;
  return copy;
}

function renderScreens() {
  const box = $('screens');
  box.innerHTML = '';
  if (!state.models.size) { h('div', { class: 'empty', text: connected().length ? 'Press Run to query the app.' : 'Waiting for an app to connect…' }, box); return; }
  for (const [id, model] of state.models) {
    const card = h('div', { class: 'screen' }, box);
    const head = h('header', {}, card);
    const dev = state.devices.find((d) => d.id === id);
    h('b', { text: dev ? `${str(dev.appName) || str(dev.bundleId)} · ${str(dev.platform)}` : id }, head);
    h('span', { text: dev ? `${str(dev.deviceName)} · ${str(dev.os)} · ${id}` : id }, head);
    const unit = dev && dev.units === 'dp' ? 'dp' : 'pt';
    const dims = h('div', { class: 'dims' }, card);
    const scrolls = G.scrollViews(model.nodes);
    const main = scrolls.sort((a, b) => b.viewport.w * b.viewport.h - a.viewport.w * a.viewport.h)[0];
    dims.innerHTML = `<span>screen <b>${n1(model.screen.w)} × ${n1(model.screen.h)} ${unit}</b>${model.screen.scale ? ` @${n1(model.screen.scale)}x` : ''}</span>`
      + (main ? `<span>scroll <b>x ${n1(main.offset.x)} · y ${n1(main.offset.y)}</b> of ${n1(main.size.w)} × ${n1(main.size.h)} ${unit}</span>` : '')
      + (model.shot ? `<span>screenshot ${str(model.shot.pixelWidth)}×${str(model.shot.pixelHeight)}px</span>` : '<span>no screenshot</span>');
    if (!(model.screen.w > 0 && model.screen.h > 0)) { h('div', { class: 'empty', text: 'No screen data in this response.' }, card); continue; }
    const canvasBox = h('div', { class: 'canvas-box' }, card);
    const canvas = h('canvas', { 'data-device': id, role: 'img', 'aria-label': `${id} screen` }, canvasBox);
    const pointer = h('div', { class: 'pointer', text: ' ' }, card);
    model.canvas = canvas;
    model.pointer = pointer;
    model.unit = unit;
    canvas.addEventListener('mousemove', (ev) => {
      const pt = toWorld(model, ev);
      if (!pt) return;
      const hit = pick(model, pt[0], pt[1]);
      pointer.textContent = `x ${n1(pt[0])} · y ${n1(pt[1])} ${unit}${hit ? ` · ${hit.label}` : ''}`;
    });
    canvas.addEventListener('mouseleave', () => { pointer.textContent = ' '; });
    canvas.addEventListener('click', (ev) => {
      const pt = toWorld(model, ev);
      const hit = pt && pick(model, pt[0], pt[1]);
      if (hit) select(hit.key);
    });
  }
  drawAll();
}

function toWorld(model, ev) {
  if (!model.transform || !model.canvas) return null;
  const r = model.canvas.getBoundingClientRect();
  return model.transform.toWorld(ev.clientX - r.left, ev.clientY - r.top);
}

/** The element under a point: a React node (smallest frame) when one is there, else a native view. */
function pick(model, x, y) {
  let best = null;
  for (const j of model.joined) {
    const f = G.rect(obj(j.native).screenFrame) || G.rect(obj(j.react).screenLayout);
    if (!f || !G.contains(f, x, y) || j.status === 'hidden' || j.status === 'invisible') continue;
    const size = f.w * f.h;
    if (!best || size < best.size) best = { size, key: keyOf(j), label: `${nameOf(j)} · ${str(j.type)}` };
  }
  if (best) return best;
  const n = G.hitTest(model.nodes, x, y, state.view.reveal);
  return n ? { key: n.testID || `#${n.tag ?? '?'}`, label: n.testID || n.cls } : null;
}

function drawAll() {
  for (const model of state.models.values()) draw(model);
}

function roundRect(ctx, r, radius) {
  const rad = Math.max(0, Math.min(radius, r.w / 2, r.h / 2));
  ctx.beginPath();
  if (rad > 0 && ctx.roundRect) ctx.roundRect(r.x, r.y, r.w, r.h, rad);
  else ctx.rect(r.x, r.y, r.w, r.h);
}

function wrapLines(ctx, text, width) {
  const lines = [];
  for (const para of text.split('\n')) {
    let line = '';
    for (const word of para.split(' ')) {
      const next = line ? `${line} ${word}` : word;
      if (line && ctx.measureText(next).width > width) {
        lines.push(line);
        line = word;
      } else {
        line = next;
      }
    }
    lines.push(line);
  }
  return lines;
}

/** Paints the native views themselves (backgrounds, borders, text) where no screenshot covers them. */
function paintNative(ctx, model, reveal) {
  for (const n of model.nodes) {
    if (n.hidden || !n.frame) continue;
    const clip = reveal ? n.revealClip : n.clip;
    if (clip && !G.intersect(clip, n.frame)) continue;
    ctx.save();
    if (clip) { ctx.beginPath(); ctx.rect(clip.x, clip.y, clip.w, clip.h); ctx.clip(); }
    ctx.globalAlpha = n.alpha;
    const j = n.tag != null ? model.joinedByTag.get(n.tag) : null;
    const style = obj(j && j.style);
    // Android RN views paint backgrounds with their own drawable, so native reports no color;
    // React's declared background and radius stand in for drawing content outside the screenshot.
    const background = n.background || (typeof style.backgroundColor === 'string' ? style.backgroundColor : null);
    const radius = n.cornerRadius || (fin(style.borderRadius) ? style.borderRadius : 0);
    if (background) { roundRect(ctx, n.frame, radius); ctx.fillStyle = background; ctx.fill(); }
    if (n.borderWidth > 0) { roundRect(ctx, n.frame, radius); ctx.lineWidth = n.borderWidth; ctx.strokeStyle = 'rgba(0,0,0,0.5)'; ctx.stroke(); }
    const text = str(j && j.text) || n.text;
    if (text && (j ? str(j.type).endsWith('Text') : n.text)) {
      const size = fin(style.fontSize) ? style.fontSize : 14;
      const box = n.textFrame || n.frame;
      ctx.beginPath();
      ctx.rect(n.frame.x, n.frame.y, n.frame.w, n.frame.h);
      ctx.clip();
      ctx.fillStyle = typeof style.color === 'string' ? style.color : '#111';
      ctx.font = `${size}px -apple-system, Roboto, system-ui, sans-serif`;
      ctx.textBaseline = 'top';
      const lineHeight = fin(style.lineHeight) ? style.lineHeight : size * 1.2;
      wrapLines(ctx, text, Math.max(1, box.w)).forEach((line, i) => ctx.fillText(line, box.x, box.y + i * lineHeight));
    }
    ctx.restore();
  }
}

function draw(model) {
  const canvas = model.canvas;
  if (!canvas || !(model.screen.w > 0)) return;
  const reveal = state.view.reveal;
  const layers = state.view.layers;
  const world = G.world(model.screen, model.nodes, reveal);
  const box = canvas.parentElement;
  // Fit matches the panel width; tall content scrolls inside the canvas box instead of shrinking.
  const card = canvas.closest('.screen');
  const maxW = Math.max(160, ((card && card.clientWidth) || 380) - 22);
  const zoom = state.view.zoom === 'fit' ? 'fit' : Number(state.view.zoom);
  const t = G.transform(world, zoom, maxW, Infinity);
  model.transform = t;
  model.world = world;
  const dpr = window.devicePixelRatio || 1;
  canvas.style.width = `${t.width}px`;
  canvas.style.height = `${t.height}px`;
  canvas.width = Math.min(16384, Math.round(t.width * dpr));
  canvas.height = Math.min(16384, Math.round(t.height * dpr));
  const ctx = canvas.getContext && canvas.getContext('2d');
  if (!ctx) return;
  const k = t.scale * dpr;
  ctx.setTransform(k, 0, 0, k, -world.x * k, -world.y * k);
  const px = 1 / t.scale; // one CSS pixel in world units
  const screenRect = { x: 0, y: 0, w: model.screen.w, h: model.screen.h };

  ctx.fillStyle = cssVar('--screen');
  ctx.fillRect(world.x, world.y, world.w, world.h);
  ctx.fillStyle = '#fff';
  ctx.fillRect(0, 0, screenRect.w, screenRect.h);

  // Native content everywhere it is revealed; the screenshot then covers the screen with real pixels.
  paintNative(ctx, model, reveal);
  const img = model.image;
  if (layers.shot && img && img.complete && img.naturalWidth > 0) ctx.drawImage(img, 0, 0, screenRect.w, screenRect.h);

  if (reveal) {
    // Dim everything outside the physical screen.
    ctx.save();
    ctx.beginPath();
    ctx.rect(world.x, world.y, world.w, world.h);
    ctx.rect(0, 0, screenRect.w, screenRect.h);
    ctx.fillStyle = 'rgba(10,15,19,0.55)';
    ctx.fill('evenodd');
    ctx.restore();
  }

  if (layers.scroll) {
    for (const s of G.scrollViews(model.nodes)) {
      ctx.save();
      ctx.setLineDash([6 * px, 4 * px]);
      ctx.lineWidth = 1.5 * px;
      ctx.strokeStyle = cssVar('--accent');
      ctx.strokeRect(s.content.x, s.content.y, s.content.w, s.content.h);
      ctx.setLineDash([]);
      ctx.lineWidth = 2 * px;
      ctx.strokeRect(s.viewport.x, s.viewport.y, s.viewport.w, s.viewport.h);
      ctx.font = `${11 * px}px ui-monospace, Menlo, monospace`;
      ctx.fillStyle = cssVar('--accent');
      ctx.textBaseline = 'bottom';
      ctx.fillText(`scroll y ${n1(s.offset.y)} / ${n1(s.size.h)}`, s.viewport.x + 4 * px, s.viewport.y - 2 * px);
      ctx.restore();
    }
  }

  const labels = [];
  for (const j of model.joined) {
    const frame = G.rect(obj(j.native).screenFrame);
    const react = G.rect(obj(j.react).screenLayout);
    const visible = G.rect(obj(j.native).screenVisibleRect);
    const key = keyOf(j);
    const selected = state.selected === key;
    const problem = verdictOf(j) && verdictOf(j) !== 'fits';
    if (!selected && !j.testID && !problem) continue;
    if ((j.status === 'hidden' || j.status === 'invisible') && !selected) continue;
    const color = cssVar(colorVar(j));
    ctx.save();
    if (layers.visible && visible) { ctx.fillStyle = color; ctx.globalAlpha = 0.18; ctx.fillRect(visible.x, visible.y, visible.w, visible.h); ctx.globalAlpha = 1; }
    if ((layers.native || selected) && frame) {
      ctx.strokeStyle = color;
      ctx.lineWidth = (selected ? 3 : problem ? 1.75 : 1) * px;
      ctx.strokeRect(frame.x, frame.y, frame.w, frame.h);
    }
    if (layers.react && react) {
      ctx.setLineDash([4 * px, 3 * px]);
      ctx.strokeStyle = '#111';
      ctx.lineWidth = 1 * px;
      ctx.strokeRect(react.x, react.y, react.w, react.h);
    }
    ctx.restore();
    const at = frame || react;
    if (layers.labels && at && j.testID) {
      const text = str(j.testID);
      ctx.font = `${10.5 * px}px ui-monospace, Menlo, monospace`;
      const w = ctx.measureText(text).width + 6 * px;
      labels.push({ text, color, selected, box: { x: at.x, y: at.y - 14 * px >= world.y ? at.y - 14 * px : at.y, w, h: 13 * px } });
    }
  }
  // Selected and problem labels first, then the rest where there is room.
  labels.sort((a, b) => Number(b.selected) - Number(a.selected));
  for (const l of G.placeLabels(labels)) {
    ctx.fillStyle = l.color;
    ctx.globalAlpha = 0.92;
    ctx.fillRect(l.box.x, l.box.y, l.box.w, l.box.h);
    ctx.globalAlpha = 1;
    ctx.fillStyle = '#fff';
    ctx.textBaseline = 'top';
    ctx.font = `${10.5 * px}px ui-monospace, Menlo, monospace`;
    ctx.fillText(l.text, l.box.x + 3 * px, l.box.y + 1.5 * px);
  }

  ctx.lineWidth = 2 * px;
  ctx.strokeStyle = cssVar('--accent');
  ctx.strokeRect(0, 0, screenRect.w, screenRect.h);

  // Last, so element labels never cover the keyboard marker.
  if (model.keyboard && model.keyboard.w > 0 && model.keyboard.h > 0) {
    const kb = model.keyboard;
    ctx.save();
    ctx.fillStyle = 'rgba(10,15,19,0.35)';
    ctx.fillRect(kb.x, kb.y, kb.w, kb.h);
    ctx.setLineDash([4 * px, 3 * px]);
    ctx.lineWidth = 1.5 * px;
    ctx.strokeStyle = '#fff';
    ctx.strokeRect(kb.x, kb.y, kb.w, kb.h);
    ctx.font = `600 ${12 * px}px ui-monospace, Menlo, monospace`;
    const text = `keyboard ${n1(kb.w)}×${n1(kb.h)} at y ${n1(kb.y)}`;
    ctx.fillStyle = 'rgba(10,15,19,0.85)';
    ctx.fillRect(kb.x + 4 * px, kb.y + 4 * px, ctx.measureText(text).width + 8 * px, 18 * px);
    ctx.fillStyle = '#fff';
    ctx.textBaseline = 'top';
    ctx.fillText(text, kb.x + 8 * px, kb.y + 7 * px);
    ctx.restore();
  }
}

// ----- results -----
function renderTable() {
  const panel = $('table');
  panel.innerHTML = '';
  if (state.cmd === 'tree') return renderTree(panel);
  if (state.cmd === 'fps') return renderFps(panel);
  const rows = [];
  for (const [id, res] of state.tables) for (const e of entriesOf(res, state.cmd)) rows.push([id, e]);
  if (!rows.length) { h('p', { class: 'hint', text: state.tables.size ? 'No nodes matched.' : 'Run a query to see results.' }, panel); return; }
  const multi = state.tables.size > 1;
  const t = h('table', {}, panel);
  const hr = h('tr', {}, h('thead', {}, t));
  const testIDs = state.cmd === 'testids';
  const cols = testIDs ? ['test id', 'source', 'type', 'status', 'screen frame', 'repeats'] : ['element', 'type', 'status', 'verdict', 'screen frame', 'detail'];
  [...(multi ? ['device'] : []), ...cols].forEach((x) => h('th', { text: x }, hr));
  const tb = h('tbody', {}, t);
  for (const [id, e] of rows) {
    const tr = h('tr', { class: state.selected === keyOf(e) ? 'sel' : null }, tb);
    if (multi) h('td', { class: 'mono', text: id }, tr);
    if (testIDs) {
      h('td', { class: 'mono', text: str(e.testID) }, tr);
      h('td', { text: str(e.source) }, tr);
      h('td', { class: 'mono', text: str(e.type) }, tr);
      h('td', { text: str(e.status) }, tr);
      h('td', { class: 'mono', text: rectText(e.screenFrame) }, tr);
      h('td', { text: fin(e.count) && e.count > 1 ? `×${e.count}` : '' }, tr);
    } else {
      h('td', { class: 'mono', text: nameOf(e) }, tr);
      h('td', { class: 'mono', text: str(e.type) }, tr);
      h('td', { text: str(e.status) }, tr);
      h('td', { html: pill(e) }, tr);
      h('td', { class: 'mono', text: rectText(G.rect(obj(e.native).screenFrame) || e.screenFrame) }, tr);
      h('td', { class: 'mono', text: issuesOf(e).map(issueText).join('; ') }, tr);
    }
    tr.addEventListener('click', () => select(keyOf(e)));
  }
  const dups = [...new Set([...state.tables.values()].flatMap((r) => arr(obj(obj(r).result).duplicateTestIDs).map(str).filter(Boolean)))];
  if (dups.length) h('p', { class: 'status err', text: `Duplicate test ids (ambiguous selectors): ${dups.join(', ')}` }, panel);
}

function renderTree(panel) {
  for (const [id, model] of state.models) {
    if (state.models.size > 1) h('div', { class: 'devlabel', text: id }, panel);
    const result = obj(model.res.result);
    const byTag = new Map(model.joined.map((j) => [j.tag, j]));
    const root = h('div', { class: 'tree' }, panel);
    const line = (n) => {
      const j = byTag.get(n.tag);
      const t = str(n.text);
      return `<span class="t">${esc(str(n.type) || '?')}</span> ${str(n.testID) ? `<span class="id">${esc(str(n.testID))}</span> ` : ''}${t && !arr(n.children).length ? esc(`"${t.slice(0, 40)}"`) + ' ' : ''}${j ? pill(j) : ''}`;
    };
    const seen = new Set();
    (function walk(list, parent, depth) {
      if (depth > 200) return;
      for (const raw of arr(list)) {
        if (!raw || typeof raw !== 'object' || seen.has(raw)) continue;
        seen.add(raw);
        const n = obj(raw);
        if (arr(n.children).length) {
          const d = h('details', { open: '' }, parent);
          const s = h('summary', { html: line(n) }, d);
          s.addEventListener('click', (ev) => { if (ev.target.tagName !== 'SUMMARY') return; select(keyOf(n)); });
          walk(n.children, d, depth + 1);
        } else {
          const div = h('div', { class: 'leaf', html: line(n) }, parent);
          div.addEventListener('click', () => select(keyOf(n)));
        }
      }
    })(result.react, root, 0);
  }
}

function renderDetail() {
  const box = $('detail');
  box.innerHTML = '';
  const hits = [];
  for (const [id, model] of state.models) {
    const e = model.joined.find((x) => keyOf(x) === state.selected);
    if (e) { hits.push([id, e, model]); continue; }
    const n = model.nodes.find((x) => (x.testID || `#${x.tag ?? '?'}`) === state.selected);
    if (n) hits.push([id, { testID: n.testID, type: n.cls, tag: n.tag, status: n.hidden ? 'hidden' : n.visible ? 'visible' : 'offscreen', native: { cls: n.cls, screenFrame: n.frame, screenVisibleRect: n.visible }, testIDSource: 'native-only' }, model]);
  }
  if (!hits.length) { h('p', { class: 'hint', text: state.models.size ? 'Click an element on a screen or a row to see it here.' : 'Run a query to start.' }, box); return; }
  const first = hits[0][1];
  h('h3', { text: `${nameOf(first)} · ${str(first.type)}` }, box);
  for (const [id, e, model] of hits) {
    if (hits.length > 1 || state.models.size > 1) h('div', { class: 'devlabel', text: id }, box);
    const dl = h('dl', { class: 'kv' }, box);
    const unit = model.unit || '';
    const native = obj(e.native);
    const react = obj(e.react);
    const delta = G.rect(e.delta);
    const rows = [
      ['status', `${str(e.status) || '—'}${e.mismatch === true ? ' · React and native disagree' : ''}`],
      ['test id', str(e.testID) ? `${str(e.testID)}${str(e.testIDSource) ? ` (${str(e.testIDSource)})` : ''}` : null],
      ['verdict', verdictOf(e) || null],
      ...issuesOf(e).map((i) => [str(i.kind) || 'issue', issueText(i)]),
      ['native', e.native ? str(native.cls) : 'no native view'],
      [`screen frame ${unit}`, rectText(native.screenFrame)],
      ['visible', rectText(native.screenVisibleRect)],
      ['React layout', rectText(react.screenLayout)],
      ['React box', rectText(react.box)],
      ['delta', delta ? `${n1(delta.x)}, ${n1(delta.y)}  ${n1(delta.w)}×${n1(delta.h)}` : null],
      ['content', G.rect(e.contentRect) ? rectText(e.contentRect) : null],
    ];
    const fit = obj(e.fit);
    if (fit.assigned) rows.push(['assigned', sizeText(fit.assigned)]);
    if (fit.natural) rows.push(['text natural', sizeText(fit.natural)], ['text wrapped', sizeText(fit.wrapped)], ['lines', `${str(fit.lines) || '?'} needed, ${str(fit.renderedLines) || '?'} shown`], ['text frame', rectText(fit.textFrame)]);
    if (str(e.text)) rows.push(['text', str(e.text)]);
    if (e.style && typeof e.style === 'object' && Object.keys(e.style).length) {
      let style;
      try { style = JSON.stringify(e.style); } catch { style = '—'; }
      rows.push(['style', style]);
    }
    for (const [k, v] of rows) {
      if (v == null || v === '') continue;
      h('dt', { text: k }, dl);
      h('dd', { text: v }, dl);
    }
    renderStyles(e.styles, box);
  }
}

/** Declared (React) vs rendered (native) styles, differences first, with color swatches. */
function renderStyles(styles, box) {
  const st = obj(styles);
  const flat = (o, prefix = '', out = {}) => {
    for (const [k, v] of Object.entries(obj(o))) {
      const key = prefix ? `${prefix}.${k}` : k;
      if (v && typeof v === 'object' && !Array.isArray(v)) flat(v, key, out);
      else out[key] = v;
    }
    return out;
  };
  const react = flat(st.react);
  const native = flat(st.native);
  const diffs = new Set(arr(st.diffs).map((d) => str(obj(d).prop)));
  const keys = [...new Set([...Object.keys(react), ...Object.keys(native)])]
    .sort((a, b) => Number(diffs.has(b)) - Number(diffs.has(a)) || a.localeCompare(b));
  if (!keys.length) return;
  h('h4', { text: diffs.size ? `Styles · ${diffs.size} difference${diffs.size === 1 ? '' : 's'}` : 'Styles · declared and rendered agree' }, box);
  const table = h('table', { class: 'styles' }, box);
  const head = h('tr', {}, h('thead', {}, table));
  for (const t of ['property', 'React (declared)', 'native (rendered)']) h('th', { text: t }, head);
  const body = h('tbody', {}, table);
  const cell = (v, tr) => {
    const td = h('td', {}, tr);
    if (typeof v === 'string' && /^#[0-9A-Fa-f]{8}$/.test(v)) {
      const sw = h('span', { class: 'swatch' }, td);
      sw.style.background = `#${v.slice(1, 7)}${v.slice(7, 9)}`;
    }
    td.appendChild(document.createTextNode(v === undefined ? '—' : v === null ? 'none' : typeof v === 'number' ? String(Math.round(v * 100) / 100) : typeof v === 'string' ? v : JSON.stringify(v)));
  };
  for (const k of keys) {
    const tr = h('tr', { class: diffs.has(k) ? 'diff' : k in react && k in native ? 'same' : 'one' }, body);
    h('td', { text: k }, tr);
    cell(react[k], tr);
    cell(native[k], tr);
  }
}

function select(key) {
  state.selected = state.selected === key ? null : key;
  renderTable();
  renderDetail();
  drawAll();
}

// ----- FPS -----
async function refreshFps(id, params = { action: 'status' }) {
  const entry = state.fps.get(id) || {};
  const res = await call(id, 'fps', params);
  const result = obj(res.result);
  if (result.recording) entry.recording = obj(result.recording);
  if (params.action === 'status' || params.action === 'show' || params.action === 'hide' || params.action === 'start') entry.status = result;
  if (result.error) entry.error = str(result.error); else delete entry.error;
  state.fps.set(id, entry);
  return result;
}

// FPS cards are built once and then updated in place, so polling never replaces a button mid-click.
function renderFps(panel) {
  const ids = targets();
  state.fpsCards = new Map();
  if (!ids.length) { h('p', { class: 'hint', text: 'Connect an app to measure FPS.' }, panel); return; }
  const grid = h('div', { class: 'fps-grid' }, panel);
  for (const id of ids) {
    const card = h('div', { class: 'fps-card', 'data-device': id }, grid);
    const head = h('header', {}, card);
    h('b', { text: id }, head);
    const rate = h('span', {}, head);
    const live = h('div', { class: 'fps-live' }, card);
    const actions = h('div', { class: 'fps-actions' }, card);
    const overlay = h('button', { type: 'button', 'data-action': 'overlay' }, actions);
    const record = h('button', { type: 'button', 'data-action': 'record' }, actions);
    const error = h('p', { class: 'status err', hidden: '' }, card);
    const summary = h('div', { class: 'fps-summary' }, card);
    const chart = h('canvas', { class: 'fps-chart', role: 'img', 'aria-label': `FPS over time for ${id}` }, card);
    overlay.addEventListener('click', () => {
      const status = obj(obj(state.fps.get(id)).status);
      fpsAction(id, { action: status.overlay === true ? 'hide' : 'show' });
    });
    record.addEventListener('click', () => {
      const running = arr(obj(obj(state.fps.get(id)).status).recordings).map(obj).find((r) => r.status === 'recording');
      fpsAction(id, running ? { action: 'stop', id: str(running.id) } : { action: 'start', interval: 250 });
    });
    state.fpsCards.set(id, { rate, live, overlay, record, error, summary, chart });
    updateFpsCard(id);
  }
}

function updateFpsCard(id) {
  const card = state.fpsCards && state.fpsCards.get(id);
  if (!card) return;
  const entry = state.fps.get(id) || {};
  const status = obj(entry.status);
  card.rate.textContent = fin(status.refreshRate) ? `${n1(status.refreshRate)} Hz display · hardware vsync` : 'hardware vsync';
  card.live.innerHTML = `${fin(status.fps) ? Math.round(status.fps) : '—'} <small>fps</small>`;
  const running = arr(status.recordings).map(obj).find((r) => r.status === 'recording');
  card.overlay.textContent = status.overlay === true ? 'Hide on-device counter' : 'Show on-device counter';
  card.overlay.classList.toggle('on', status.overlay === true);
  card.record.textContent = running ? `Stop ${str(running.id)}` : 'Start recording';
  card.record.classList.toggle('on', !!running);
  card.error.hidden = !entry.error;
  card.error.textContent = entry.error || '';
  const r = entry.recording ? obj(entry.recording) : null;
  const expires = fin(r && r.expiresAt) && !Number.isNaN(new Date(r.expiresAt).getTime()) ? ` · kept until ${new Date(r.expiresAt).toLocaleTimeString()}` : '';
  card.summary.textContent = r
    ? `${str(r.id)} ${str(r.status)} · ${n1((r.durationMs || 0) / 1000)}s · avg ${n1(r.avgFps)} · min ${n1(r.minFps)} · max ${n1(r.maxFps)} · 1% low ${n1(r.low1Fps)} · ${str(r.frames)} frames · ${str(r.dropped)} dropped${expires}`
    : 'No recording yet. Start one to sample FPS over time.';
  card.chart.hidden = !r;
  if (r) drawFpsChart(card.chart, r, fin(status.refreshRate) ? status.refreshRate : 60);
}

async function fpsAction(id, params) {
  try {
    await refreshFps(id, params);
    await refreshFps(id);
  } catch (e) {
    state.fps.set(id, { ...(state.fps.get(id) || {}), error: str(e && e.message) });
  }
  updateFpsCard(id);
}

function drawFpsChart(canvas, rec, refresh) {
  const samples = arr(rec.samples).map(obj).filter((s) => fin(s.t) && fin(s.fps));
  const dpr = window.devicePixelRatio || 1;
  const w = canvas.clientWidth || 320;
  const hgt = canvas.clientHeight || 160;
  canvas.width = Math.round(w * dpr);
  canvas.height = Math.round(hgt * dpr);
  const ctx = canvas.getContext && canvas.getContext('2d');
  if (!ctx || samples.length < 1) return;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  const top = Math.max(refresh, ...samples.map((s) => s.fps)) * 1.1;
  const t0 = samples[0].t;
  const span = Math.max(1, samples[samples.length - 1].t - t0);
  const x = (t) => 32 + ((t - t0) / span) * (w - 40);
  const y = (v) => hgt - 18 - (v / top) * (hgt - 28);
  ctx.font = '10px ui-monospace, Menlo, monospace';
  ctx.fillStyle = cssVar('--muted');
  ctx.strokeStyle = cssVar('--line');
  for (const v of [0, refresh / 2, refresh]) {
    ctx.beginPath(); ctx.moveTo(32, y(v)); ctx.lineTo(w - 8, y(v)); ctx.stroke();
    ctx.fillText(String(Math.round(v)), 4, y(v) + 3);
  }
  ctx.fillText(`${n1(span / 1000)}s`, w - 40, hgt - 4);
  ctx.strokeStyle = cssVar('--accent');
  ctx.lineWidth = 1.5;
  ctx.beginPath();
  samples.forEach((s, i) => (i ? ctx.lineTo(x(s.t), y(s.fps)) : ctx.moveTo(x(s.t), y(s.fps))));
  ctx.stroke();
  ctx.fillStyle = cssVar('--v-truncated');
  for (const s of samples) if (fin(s.dropped) && s.dropped > 0) ctx.fillRect(x(s.t) - 1, hgt - 16, 2, 6);
}

function pollFps() {
  clearInterval(state.fpsTimer);
  if (state.cmd !== 'fps') return;
  state.fpsTimer = setInterval(async () => {
    await Promise.all(targets().map(async (id) => {
      try {
        const result = await refreshFps(id);
        const running = arr(result.recordings).map(obj).find((r) => r.status === 'recording');
        if (running) await refreshFps(id, { action: 'read', id: str(running.id) });
      } catch { /* shown on the next action */ }
      updateFpsCard(id);
    }));
  }, 1000);
}

// ----- wiring -----
document.querySelectorAll('.cmds button').forEach((b) => b.addEventListener('click', () => {
  state.cmd = b.dataset.cmd;
  document.querySelectorAll('.cmds button').forEach((x) => x.setAttribute('aria-pressed', String(x === b)));
  pollFps();
  run();
}));
document.querySelectorAll('.layers input').forEach((cb) => cb.addEventListener('change', () => {
  state.view.layers[cb.dataset.layer] = cb.checked;
  drawAll();
}));
$('reveal').addEventListener('change', () => { state.view.reveal = $('reveal').checked; drawAll(); });
$('zoom').addEventListener('change', () => { state.view.zoom = $('zoom').value; drawAll(); });
document.querySelectorAll('.tabs button').forEach((b) => b.addEventListener('click', () => {
  document.querySelectorAll('.tabs button').forEach((x) => x.setAttribute('aria-selected', String(x === b)));
  $('table').hidden = b.dataset.tab !== 'table';
  $('json').hidden = b.dataset.tab !== 'json';
}));
$('run').addEventListener('click', run);
$('all').addEventListener('change', run);
document.querySelectorAll('.filters input').forEach((i) => i.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') run(); }));
$('auto').addEventListener('change', () => {
  clearInterval(state.timer);
  const ms = Number($('auto').value);
  if (ms) state.timer = setInterval(run, ms);
});
window.addEventListener('resize', () => drawAll());
const legend = $('legend');
VERDICTS.forEach((v) => h('span', { class: 'pill', style: `background: var(${VAR[v]})`, text: v }, legend));
h('span', { class: 'pill', style: 'background: var(--v-off)', text: 'hidden / offscreen' }, legend);

connectEvents();
render();
