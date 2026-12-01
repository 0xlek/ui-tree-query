'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fc = require('fast-check');
const { parseReference, referenceScreen, appFrames, compare, glob } = require('../src/compare');
const { FUZZ } = require('./helpers');

const measured = {
  joined: [
    { testID: 'card', status: 'visible', native: { screenFrame: { x: 20, y: 120, w: 350, h: 152 } } },
    { testID: 'card', status: 'visible', native: { screenFrame: { x: 0, y: 0, w: 1, h: 1 } } },
    { testID: 'title', status: 'visible', react: { box: { x: 20, y: 60, w: 200, h: 22.3 } } },
    { testID: 'chip', status: 'offscreen', native: { screenFrame: { x: 400, y: 160, w: 90, h: 36 } } },
    { type: 'RCTView' },
  ],
};

test('reference formats', () => {
  assert.deepEqual([...parseReference({ ids: { a: [1, 2, 3, 4] } })], [['a', { x: 1, y: 2, w: 3, h: 4 }]]);
  assert.deepEqual(parseReference({ a: { x: 1, y: 2, width: 3, height: 4 } }).get('a'), { x: 1, y: 2, w: 3, h: 4 });
  for (const bad of [null, [], {}, { a: [1, 2, 3] }, { a: 'x' }, { ids: { a: [1, 2, NaN, 4] } }]) assert.throws(() => parseReference(bad));
});

test('first frame per test id, native before React', () => {
  const f = appFrames(measured);
  assert.deepEqual(f.get('card').rect, { x: 20, y: 120, w: 350, h: 152 });
  assert.equal(f.get('title').rect.h, 22.3);
  assert.equal(f.size, 3);
});

test('rows report ok, off and missing within the tolerance, with alignment and field selection', () => {
  const ref = parseReference({ card: [20, 119, 350, 152], title: [20, 59, 200, 22], chip: [400, 159, 100, 36], gone: [0, 0, 1, 1] });
  const plain = compare(ref, appFrames(measured));
  const by = Object.fromEntries(plain.rows.map((r) => [r.id, r]));
  assert.equal(by.card.status, 'ok');
  assert.equal(by.title.status, 'ok');
  assert.equal(by.chip.status, 'off');
  assert.deepEqual(by.chip.delta, { x: 0, y: 1, w: -10, h: 0 });
  assert.equal(by.gone.status, 'missing');
  assert.equal(compare(ref, appFrames(measured), { check: 'xyh' }).rows.find((r) => r.id === 'chip').status, 'ok');
  const aligned = compare(ref, appFrames(measured), { align: 'card', tolerance: 0.05 });
  assert.deepEqual(aligned.offset, { x: 0, y: 1 });
  assert.equal(aligned.rows.find((r) => r.id === 'card').status, 'ok');
  assert.equal(aligned.rows.find((r) => r.id === 'title').status, 'off');
  assert.throws(() => compare(ref, appFrames(measured), { align: 'gone' }), /--align/);
});

test('fuzz: compare accepts any measure result', () => {
  fc.assert(
    fc.property(fc.oneof(fc.anything(), fc.record({ joined: fc.anything() })), (m) => {
      const rows = compare(parseReference({ a: [0, 0, 1, 1] }), appFrames(m)).rows;
      assert.equal(rows.length, 1);
    }),
    { numRuns: FUZZ ? 5000 : 300 },
  );
});

test('ignore globs and anchor "any" for wider screens', () => {
  const ref = parseReference({ screen: { w: 390, h: 844 }, ids: { 'home-screen': [0, 0, 390, 844], badge: [351, 65, 8, 8], title: [52, 62, 286, 22], left: [20, 10, 50, 10] } });
  const wide = appFrames({ joined: [
    { testID: 'home-screen', native: { screenFrame: { x: 0, y: 0, w: 426.7, h: 952 } } },
    { testID: 'badge', native: { screenFrame: { x: 387.7, y: 65, w: 8, h: 8 } } },
    { testID: 'title', native: { screenFrame: { x: 70.35, y: 62, w: 286, h: 22 } } },
    { testID: 'left', native: { screenFrame: { x: 25, y: 10, w: 50, h: 10 } } },
  ] });
  const opts = { refScreen: referenceScreen({ screen: { w: 390, h: 844 } }), appScreen: { w: 426.7, h: 952 }, check: 'x' };
  const left = compare(ref, wide, { ...opts, ignore: ['*-screen'] });
  assert.equal(left.ignored, 1);
  assert.deepEqual(left.rows.filter((r) => r.status === 'off').map((r) => r.id), ['badge', 'title', 'left']);
  const any = compare(ref, wide, { ...opts, ignore: ['*-screen'], anchor: 'any' });
  assert.deepEqual(any.rows.filter((r) => r.status === 'off').map((r) => r.id), ['left'], 'right-anchored and centred pass; a real shift does not');
  assert.throws(() => compare(ref, wide, { anchor: 'any' }), /screen size/);
  assert.equal(referenceScreen({ screen: { w: -1, h: 2 } }), null);
  assert.ok(glob('txn-*').test('txn-10') && !glob('txn-*').test('xtxn-1') && glob('a.b').test('a.b') && !glob('a.b').test('axb'));
});

test('anchor "any" inside containers, --ignore-within, and --allow', () => {
  const { containerOf, allowNodes } = require('../src/compare');
  const ref = parseReference({ ids: {
    screen: [0, 0, 390, 844],
    card: [20, 100, 300, 188], expiry: [236.3, 245, 63.7, 32],
    tile: [20, 333, 108.7, 92], toggle: [76.7, 349, 40, 24],
    tabs: [0, 761, 390, 83], 'tab-1': [97.5, 762, 97.5, 48],
    drift: [40, 400, 50, 20],
  } });
  const app = appFrames({ joined: [
    ['screen', 0, 0, 426.7, 952], ['card', 20, 100, 300, 188], ['expiry', 242.3, 245, 57.7, 32],
    ['tile', 20, 333, 121, 92], ['toggle', 89, 349, 40, 24], ['tabs', 0, 879, 426.7, 73], ['tab-1', 106.7, 880, 106.7, 48],
    ['drift', 45, 400, 50, 20],
  ].map(([testID, x, y, w, h]) => ({ testID, native: { screenFrame: { x, y, w, h } } })) });
  assert.equal(containerOf(ref, 'expiry').id, 'card');
  assert.equal(containerOf(ref, 'tab-1').id, 'tabs');
  const opts = { refScreen: { w: 390, h: 844 }, appScreen: { w: 426.7, h: 952 }, check: 'x', anchor: 'any' };
  const off = (r) => r.rows.filter((x) => x.status === 'off').map((x) => x.id);
  assert.deepEqual(off(compare(ref, app, opts)), ['drift'], 'right-in-card, right-in-tile and proportional tabs pass; a real shift does not');
  const within = compare(ref, app, { ...opts, check: 'xywh', ignoreWithin: ['tabs'] });
  assert.equal(within.ignored, 2);
  assert.ok(!within.rows.some((r) => r.id === 'tab-1'));

  const nodes = [{ testID: 'limit-track', verdict: 'overflowing' }, { testID: 'card-0-holder', verdict: 'truncated' }, { text: 'Blue Bottle Coffee', verdict: 'truncated' }, { testID: 'x', verdict: 'squeezed' }];
  const res = allowNodes(nodes, ['limit-track=overflowing', 'card-*', 'Blue Bottle*=truncated']);
  assert.equal(res.allowed, 3);
  assert.deepEqual(res.kept.map((n) => n.testID), ['x']);
  assert.equal(allowNodes(nodes, ['limit-track=truncated']).allowed, 0, 'a verdict narrows the allowance');
  assert.deepEqual(allowNodes('nope', ['*']), { kept: [], allowed: 0 });
});

test('parent links beat geometry for --ignore-within and containers', () => {
  const { referenceParents, containerOf } = require('../src/compare');
  // scroll content (row) overlaps the tab bar in the reference, but is not inside it.
  const data = { ids: { tabs: [0, 761, 390, 83], tab: [0, 762, 97.5, 48], row: [20, 770, 350, 40], track: [36, 549, 318, 8], tick: [289.4, 546, 2, 14], card: [20, 483, 350, 158] },
    parents: { tab: 'tabs', tick: 'track', track: 'card', bogus: 7 } };
  const ref = parseReference(data);
  const parents = referenceParents(data);
  assert.equal(parents.size, 3);
  const frames = appFrames({ joined: [['tabs', 0, 879, 426.7, 73], ['tab', 0, 880, 106.7, 48], ['row', 20, 770, 386.7, 40], ['track', 36, 554, 354.7, 8], ['tick', 318.7, 551, 2, 14], ['card', 20, 488, 386.7, 158]]
    .map(([testID, x, y, w, h]) => ({ testID, native: { screenFrame: { x, y, w, h } } })) });
  const geometric = compare(ref, frames, { ignoreWithin: ['tabs'] });
  assert.ok(!geometric.rows.some((r) => r.id === 'row'), 'without parents, overlap is mistaken for nesting');
  const nested = compare(ref, frames, { ignoreWithin: ['tabs'], parents });
  assert.ok(nested.rows.some((r) => r.id === 'row') && !nested.rows.some((r) => r.id === 'tab'));
  assert.equal(containerOf(ref, 'tick', () => true, parents).id, 'track');
  const any = compare(ref, frames, { anchor: 'any', check: 'x', refScreen: { w: 390, h: 844 }, appScreen: { w: 426.7, h: 952 }, parents });
  assert.equal(any.rows.find((r) => r.id === 'tick').status, 'ok', '80 % of the wider track');
  const cyclic = referenceParents({ parents: { a: 'b', b: 'a' } });
  assert.equal(containerOf(parseReference({ a: [0, 0, 1, 1], b: [0, 0, 2, 2] }), 'a', () => false, cyclic), null);
});

test('appFrames: SVG geometry, nested Text spans, and nested Text without runs', () => {
  const { appFrames, compare, glob } = require('../src/compare');
  const frames = appFrames({
    joined: [
      { testID: 'arc', status: 'visible', native: { screenFrame: { x: 36, y: 709, w: 132, h: 132 }, geometry: { x: 44, y: 717, w: 116, h: 116 } } },
      { testID: 'cents', status: 'flattened', textSpan: { screenFrame: { x: 180, y: 143, w: 34.5, h: 28 } } },
      { testID: 'bare', status: 'flattened' },
    ],
  });
  assert.deepEqual(frames.get('arc').rect, { x: 44, y: 717, w: 116, h: 116 });
  assert.deepEqual(frames.get('cents').rect, { x: 180, y: 143, w: 34.5, h: 28 });
  assert.equal(frames.get('bare').rect, null);
  const ref = new Map([['arc', { x: 44, y: 717, w: 116, h: 116 }], ['cents', { x: 180.25, y: 143, w: 34.59, h: 28 }], ['bare', { x: 0, y: 0, w: 10, h: 10 }]]);
  const report = compare(ref, frames);
  assert.deepEqual(report.rows.map((r) => r.status), ['ok', 'ok', 'unmeasurable']);
  assert.throws(() => compare(ref, frames, { align: 'bare' }), /nested Text/);
  assert.ok(glob('Blue?Bottle*').test('Blue Bottle Coffee'));
  assert.ok(!glob('a?c').test('ac'));
  assert.ok(glob('ü?').test('üé'));
  assert.ok(!glob('a.b').test('axb'));
});

test('compare measures the copy that is shown when a testID is mounted more than once', () => {
  const measured = { joined: [
    { testID: 'title', status: 'detached', native: { screenFrame: { x: 0, y: 0, w: 10, h: 10 } } },  // an inactive tab's copy
    { testID: 'title', status: 'offscreen', native: { screenFrame: { x: 500, y: 0, w: 10, h: 10 } } },
    { testID: 'title', status: 'visible', native: { screenFrame: { x: 20, y: 40, w: 100, h: 24 } } },
    { testID: 'title', status: 'visible', native: { screenFrame: { x: 999, y: 999, w: 1, h: 1 } } },  // a later shown copy: the first shown wins
  ] };
  const f = appFrames(measured).get('title');
  assert.equal(f.status, 'visible');
  assert.deepEqual(f.rect, { x: 20, y: 40, w: 100, h: 24 });
});
