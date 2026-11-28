'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const { JSDOM, VirtualConsole } = require('jsdom');
const fc = require('fast-check');
const { FUZZ, fixture } = require('./helpers');

const WEB = path.join(__dirname, '..', 'web');
const HTML = fs.readFileSync(path.join(WEB, 'index.html'), 'utf8').replace(/<script src="\/[a-z]+\.js"><\/script>/g, '');
const GEOMETRY = fs.readFileSync(path.join(WEB, 'geometry.js'), 'utf8');
const APP = fs.readFileSync(path.join(WEB, 'app.js'), 'utf8');

const devices = () => {
  const list = fixture('devices.json');
  return [...list, { ...list[0], id: 'ios-dead00', state: 'disconnected', appName: 'Old build', lastSeenAt: new Date(Date.now() - 7200e3).toISOString() }];
};

function treeWithShot() {
  const tree = fixture('ios-tree.json');
  tree.result.screenshot = { format: 'jpeg', image: '/9j/4AAQ', w: 669, h: 951, scale: 2, pixelWidth: 1338, pixelHeight: 1902 };
  return tree;
}

const testIDsReply = {
  ok: true,
  result: {
    duplicateTestIDs: ['row'],
    testIDs: [
      { testID: 'title', source: 'react', type: 'RCTText', status: 'visible', screenFrame: { x: 20, y: 102, w: 629, h: 28.7 }, count: 1 },
      { testID: 'row', source: 'react', type: 'RCTView', status: 'visible', screenFrame: { x: 0, y: 150.7, w: 669, h: 80 }, count: 2 },
    ],
  },
};

function fpsReply(params, fpsState) {
  if (params.action === 'show') fpsState.overlay = true;
  if (params.action === 'hide') fpsState.overlay = false;
  if (params.action === 'start') fpsState.recording = true;
  if (params.action === 'stop') fpsState.recording = false;
  const recording = { id: 'fps-1', status: fpsState.recording ? 'recording' : 'stopped', startedAt: 1.7e12, durationMs: 2000, avgFps: 59.5, minFps: 58, maxFps: 60, low1Fps: 58, frames: 120, dropped: 1, samples: [{ t: 1.7e12 + 1000, fps: 60, frames: 60, dropped: 0 }, { t: 1.7e12 + 2000, fps: 58, frames: 58, dropped: 1 }] };
  if (params.action === 'stop' || params.action === 'read') return { ok: true, result: { recording } };
  return { ok: true, result: { fps: 59.6, refreshRate: 120, overlay: fpsState.overlay, recordings: fpsState.recording ? [recording] : [], ...(params.action === 'start' ? { recording } : {}) } };
}

/** Boots the web UI in jsdom with a stubbed EventSource and fetch. jsdom has no canvas, so drawing is skipped. */
function boot(respond) {
  const virtualConsole = new VirtualConsole();
  const errors = [];
  virtualConsole.on('jsdomError', (e) => { if (!/getContext|Not implemented/.test(String(e.message))) errors.push(e); });
  const dom = new JSDOM(HTML, { runScripts: 'outside-only', url: 'http://localhost:8347/', pretendToBeVisual: true, virtualConsole });
  const w = dom.window;
  const calls = [];
  const fpsState = { overlay: false, recording: false };
  w.addEventListener('error', (e) => errors.push(e.error || e.message));
  class EventSource {
    constructor(url) {
      EventSource.last = this;
      this.url = url;
      this.listeners = {};
    }
    addEventListener(type, fn) { this.listeners[type] = fn; }
    emit(data) { this.listeners.devices({ data: typeof data === 'string' ? data : JSON.stringify(data) }); }
  }
  w.EventSource = EventSource;
  const reply = respond || ((cmd, device, body) => {
    if (cmd === 'tree') return { status: 200, body: treeWithShot() };
    if (cmd === 'testids') return { status: 200, body: testIDsReply };
    if (cmd === 'fps') return { status: 200, body: fpsReply(body, fpsState) };
    return { status: 200, body: fixture(`ios-${cmd}.json`) };
  });
  w.fetch = async (url, init) => {
    const u = new URL(url, 'http://localhost:8347');
    const cmd = u.pathname.split('/').pop();
    const body = init && init.body ? JSON.parse(init.body) : null;
    calls.push({ cmd, device: u.searchParams.get('device'), body });
    const r = await reply(cmd, u.searchParams.get('device'), body);
    if (r instanceof Error) throw r;
    return { ok: r.status < 400, status: r.status, json: async () => (typeof r.body === 'string' ? JSON.parse(r.body) : r.body) };
  };
  w.eval(GEOMETRY);
  w.eval(APP);
  const settle = () => new Promise((r) => setTimeout(r, 30));
  const $ = (sel) => w.document.querySelector(sel);
  const $$ = (sel) => [...w.document.querySelectorAll(sel)];
  return { w, es: EventSource.last, errors, calls, settle, $, $$, fpsState };
}

test('lists registered devices with app details and state', async () => {
  const ui = boot();
  assert.match(ui.$('#screens').textContent, /Waiting for an app/);
  ui.es.emit(devices());
  await ui.settle();
  const buttons = ui.$$('#devices .dev');
  assert.equal(buttons.length, 4, 'All connected + three devices');
  const dead = buttons.find((b) => b.textContent.includes('Old build'));
  assert.ok(dead.disabled);
  assert.match(dead.textContent, /disconnected 2h ago/);
  assert.deepEqual(ui.errors, []);
});

test('queries the tree with a same-moment screenshot and shows exact screen dimensions', async () => {
  const ui = boot();
  ui.es.emit(devices());
  await ui.settle();
  const trees = ui.calls.filter((c) => c.cmd === 'tree');
  assert.equal(trees.length, 2);
  assert.deepEqual(trees[0].body, { visibleOnly: false, screenshot: { scale: 1, quality: 0.8 } });
  assert.equal(ui.calls.filter((c) => c.cmd === 'measure').length, 2);
  const cards = ui.$$('#screens .screen');
  assert.equal(cards.length, 2);
  const dims = cards[0].querySelector('.dims').textContent;
  assert.match(dims, /screen 669 × 951 pt @3x/);
  assert.match(dims, /scroll x 0 · y \d+(\.\d)? of 669 × \d+(\.\d)? pt/);
  assert.match(dims, /screenshot 1338×1902px/);
  assert.ok(cards[0].querySelector('canvas'));
  const rows = ui.$$('#table tbody tr');
  assert.equal(rows.length, fixture('ios-measure.json').result.joined.length * 2);
  rows.find((r) => r.textContent.includes('padded-cut')).dispatchEvent(new ui.w.MouseEvent('click'));
  await ui.settle();
  assert.match(ui.$('#detail h3').textContent, /padded-cut · RCTText/);
  assert.match(ui.$('#detail').textContent, /screen frame pt/);
  assert.doesNotMatch(ui.$('#json').textContent, /\/9j\/4AAQ/, 'raw JSON hides the base64 image');
  assert.match(ui.$('#json').textContent, /<8 base64 characters>/);
  assert.deepEqual(ui.errors, []);
});

test('view controls redraw without errors', async () => {
  const ui = boot();
  ui.es.emit(devices().slice(0, 1));
  await ui.settle();
  for (const [sel, value] of [['#zoom', '1'], ['#zoom', '2'], ['#zoom', 'fit']]) {
    ui.$(sel).value = value;
    ui.$(sel).dispatchEvent(new ui.w.Event('change'));
  }
  ui.$('#reveal').checked = false;
  ui.$('#reveal').dispatchEvent(new ui.w.Event('change'));
  for (const cb of ui.$$('.layers input')) {
    cb.checked = !cb.checked;
    cb.dispatchEvent(new ui.w.Event('change'));
  }
  ui.$('#screens canvas').dispatchEvent(new ui.w.MouseEvent('mousemove', { clientX: 10, clientY: 10 }));
  ui.$('#screens canvas').dispatchEvent(new ui.w.MouseEvent('click', { clientX: 10, clientY: 10 }));
  assert.deepEqual(ui.errors, []);
});

test('test ids, tree and filters', async () => {
  const ui = boot();
  ui.es.emit(devices().slice(0, 1));
  await ui.settle();
  ui.$('#f-testID').value = 'row-*';
  ui.$('.cmds button[data-cmd="testids"]').click();
  await ui.settle();
  assert.deepEqual(ui.calls.at(-1), { cmd: 'testids', device: devices()[0].id, body: { visibleOnly: true, match: { testID: 'row-*' } } });
  const head = ui.$$('#table th').map((t) => t.textContent);
  assert.deepEqual(head, ['test id', 'source', 'type', 'status', 'screen frame', 'repeats']);
  assert.match(ui.$('#table').textContent, /×2/);
  assert.match(ui.$('#table').textContent, /Duplicate test ids \(ambiguous selectors\): row/);
  ui.$('.cmds button[data-cmd="tree"]').click();
  await ui.settle();
  assert.ok(ui.$$('#table .tree details').length > 3);
  assert.deepEqual(ui.errors, []);
});

test('fps cards drive the counter and recordings and survive polling', async (t) => {
  const ui = boot();
  t.after(() => ui.w.close());
  ui.es.emit(devices().slice(0, 1));
  await ui.settle();
  ui.$('.cmds button[data-cmd="fps"]').click();
  await ui.settle();
  const card = ui.$('.fps-card');
  assert.match(card.textContent, /120 Hz display · hardware vsync/);
  assert.match(card.querySelector('.fps-live').textContent, /60\s*fps/);
  const overlay = card.querySelector('[data-action="overlay"]');
  const record = card.querySelector('[data-action="record"]');
  overlay.click();
  await ui.settle();
  assert.ok(ui.calls.some((c) => c.cmd === 'fps' && c.body.action === 'show'));
  assert.equal(overlay.textContent, 'Hide on-device counter');
  record.click();
  await ui.settle();
  assert.ok(ui.calls.some((c) => c.cmd === 'fps' && c.body.action === 'start' && c.body.interval === 250));
  assert.equal(record.textContent, 'Stop fps-1');
  await new Promise((r) => setTimeout(r, 1100));
  assert.equal(ui.$('.fps-card [data-action="record"]'), record, 'polling updates the card in place');
  record.click();
  await ui.settle();
  assert.ok(ui.calls.some((c) => c.cmd === 'fps' && c.body.action === 'stop' && c.body.id === 'fps-1'));
  assert.match(card.querySelector('.fps-summary').textContent, /fps-1 stopped · 2s · avg 59.5 · min 58 · max 60 · 1% low 58 · 120 frames · 1 dropped/);
  assert.deepEqual(ui.errors, []);
});

test('shows server and app errors', async () => {
  const ui = boot((cmd, device) => (device.startsWith('ios') ? { status: 409, body: { error: 'ios-1 is disconnected' } } : new Error('network down')));
  ui.es.emit(devices());
  await ui.settle();
  assert.ok(ui.$('#status').classList.contains('err'));
  assert.match(ui.$('#status').textContent, /is disconnected/);
  assert.match(ui.$('#status').textContent, /network down/);
});

test('fuzz: any device list or response renders without errors', async (t) => {
  const rejections = [];
  const onRejection = (e) => rejections.push(e);
  process.on('unhandledRejection', onRejection);
  t.after(() => process.off('unhandledRejection', onRejection));
  const anyJson = fc.anything({ maxDepth: 4, withNullPrototype: true });
  const r = fc.oneof(fc.record({ x: fc.double(), y: fc.double(), w: fc.double(), h: fc.double() }), anyJson);
  const entry = fc.record({ testID: fc.anything(), tag: fc.anything(), type: fc.anything(), text: fc.anything(), status: fc.constantFrom('visible', 'clipped', 'hidden', 'offscreen', 7), fit: fc.anything(), native: fc.oneof(fc.record({ screenFrame: r, screenVisibleRect: r }), anyJson), react: fc.anything(), contentRect: r, issues: fc.anything(), verdict: fc.anything(), screenFrame: r, delta: fc.anything(), style: fc.anything() });
  const native = fc.record({ screen: fc.oneof(fc.record({ w: fc.double(), h: fc.double() }), anyJson), windows: fc.oneof(fc.array(fc.record({ screenFrame: r, scroll: fc.boolean(), contentSize: r, contentOffset: r, clips: fc.boolean(), backgroundColor: fc.anything(), children: fc.anything() }), { maxLength: 3 }), anyJson) });
  const response = fc.oneof(anyJson, fc.record({ ok: fc.anything(), ms: fc.anything(), result: fc.oneof(anyJson, fc.record({ screen: fc.anything(), native, screenshot: fc.anything(), joined: fc.array(entry, { maxLength: 6 }), nodes: fc.array(entry, { maxLength: 6 }), testIDs: fc.array(entry, { maxLength: 4 }), react: fc.anything(), recording: fc.anything(), recordings: fc.anything() })) }));
  const deviceList = fc.oneof(anyJson, fc.array(fc.record({ id: fc.oneof(fc.string({ minLength: 1 }), fc.anything()), state: fc.constantFrom('connected', 'disconnected', 'x'), appName: fc.anything(), lastSeenAt: fc.anything(), emulator: fc.anything(), units: fc.anything() }), { maxLength: 3 }));
  await fc.assert(
    fc.asyncProperty(deviceList, response, fc.constantFrom('measure', 'fits', 'squeezed', 'testids', 'tree', 'fps'), async (list, body, cmd) => {
      const ui = boot(() => ({ status: 200, body }));
      ui.$(`.cmds button[data-cmd="${cmd}"]`).click();
      ui.es.emit(list);
      ui.es.emit('not json');
      await ui.settle();
      const firstRow = ui.$('#table tbody tr, #table .leaf');
      if (firstRow) firstRow.dispatchEvent(new ui.w.MouseEvent('click'));
      const canvas = ui.$('#screens canvas');
      if (canvas) canvas.dispatchEvent(new ui.w.MouseEvent('click', { clientX: 5, clientY: 5 }));
      await ui.settle();
      assert.deepEqual(ui.errors, []);
      ui.w.close();
    }),
    { numRuns: FUZZ ? 800 : 50 },
  );
  assert.deepEqual(rejections, []);
});
