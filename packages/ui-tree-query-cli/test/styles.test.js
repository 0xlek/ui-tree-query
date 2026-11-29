'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const zlib = require('zlib');
const fc = require('fast-check');
const { decodePng, pixelAt, inkShare } = require('../src/png');
const { flatten, deltaE, compareStyles } = require('../src/styles');
const format = require('../src/format');
const { FUZZ } = require('./helpers');

/** Minimal PNG encoder for tests: RGB/RGBA, 8 or 16 bit, every row with the given filter type. */
function png(width, height, pixel, { alpha = false, bits = 8, filter = 0 } = {}) {
  const channels = alpha ? 4 : 3;
  const bps = bits / 8;
  const stride = width * channels * bps;
  const raw = Buffer.alloc(height * (stride + 1));
  const prevRow = Buffer.alloc(stride);
  for (let y = 0; y < height; y++) {
    const row = Buffer.alloc(stride);
    for (let x = 0; x < width; x++) {
      const p = pixel(x, y);
      for (let c = 0; c < channels; c++) {
        const v = p[c];
        if (bps === 2) row.writeUInt16BE(v * 257, (x * channels + c) * 2);
        else row[x * channels + c] = v;
      }
    }
    const off = y * (stride + 1);
    raw[off] = filter;
    for (let i = 0; i < stride; i++) {
      const a = i >= channels * bps ? row[i - channels * bps] : 0;
      raw[off + 1 + i] = filter === 1 ? (row[i] - a) & 255 : filter === 2 ? (row[i] - prevRow[i]) & 255 : row[i];
    }
    row.copy(prevRow);
  }
  const chunk = (type, data) => {
    const len = Buffer.alloc(4);
    len.writeUInt32BE(data.length);
    return Buffer.concat([len, Buffer.from(type, 'latin1'), data, Buffer.alloc(4)]);
  };
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(width, 0);
  ihdr.writeUInt32BE(height, 4);
  ihdr[8] = bits;
  ihdr[9] = alpha ? 6 : 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

test('PNG decoding: 8 and 16 bit, RGB and RGBA, filtered rows', () => {
  const pixel = (x, y) => [x * 40, y * 50, 200, 128];
  for (const opts of [{}, { alpha: true }, { bits: 16 }, { bits: 16, alpha: true }, { filter: 1 }, { filter: 2, alpha: true }]) {
    const img = decodePng(png(5, 4, pixel, opts));
    assert.equal(img.width, 5);
    assert.equal(pixelAt(img, 3, 2), `#${(120).toString(16).toUpperCase()}64C8${opts.alpha ? '80' : 'FF'}`, JSON.stringify(opts));
  }
  assert.equal(inkShare(decodePng(png(4, 4, () => [0, 0, 0]))), 0);
  assert.equal(inkShare(decodePng(png(4, 4, (x) => (x < 2 ? [0, 0, 0] : [255, 255, 255])))), 0.5);
  assert.throws(() => decodePng(Buffer.from('nope')));
  fc.assert(fc.property(fc.uint8Array({ maxLength: 200 }), (bytes) => {
    try { decodePng(Buffer.from(bytes)); } catch (e) { assert.ok(e instanceof Error); }
  }), { numRuns: FUZZ ? 5000 : 300 });
});

test('perceptual color distance', () => {
  assert.equal(deltaE('#3B5BFDFF', '#3B5BFDFF'), 0);
  assert.ok(deltaE('#3B5BFDFF', '#3C5BFDFF') < 1, 'one step is not noticeable');
  assert.ok(deltaE('#3B5BFDFF', '#FF0000FF') > 50);
  assert.ok(deltaE('#000000FF', '#00000080') > 40, 'alpha counts');
  assert.equal(deltaE('red', '#FF0000FF'), null);
});

test('compareStyles: rendered first, declared as fallback, tolerances per property', () => {
  const nodes = [
    { testID: 'card', native: { backgroundColor: '#3B5BFDFF', radii: { topLeft: 24, topRight: 24, bottomRight: 24, bottomLeft: 24 } }, react: { backgroundColor: '#3B5BFDFF' } },
    { testID: 'title', native: { text: { color: '#0E1726FF', fontSize: 28, fontWeight: 700 } }, react: { text: { fontSize: 28 } } },
    { testID: 'plain', native: {}, react: {} },
  ];
  const ref = {
    card: { backgroundColor: '#3C5BFDFF', radii: { topLeft: 24, topRight: 24, bottomRight: 24, bottomLeft: 20 }, borderWidths: { top: 0 } },
    title: { text: { color: '#0E1726FF', fontSize: 28, fontWeight: 600, lineHeight: 34 } },
    plain: { backgroundColor: '#00000000', text: { color: '#000000FF' } },
    gone: { backgroundColor: '#FFFFFFFF' },
  };
  const rows = compareStyles(ref, nodes);
  const off = rows.filter((r) => r.status !== 'ok').map((r) => `${r.id}:${r.prop}:${r.status}`);
  assert.deepEqual(off, ['card:radii.bottomLeft:off', 'title:text.fontWeight:off', 'gone:backgroundColor:missing']);
  assert.equal(rows.find((r) => r.id === 'card' && r.prop === 'backgroundColor').status, 'ok', 'within ΔE 2.3');
  assert.equal(rows.find((r) => r.id === 'card' && r.prop === 'borderWidths.top').source, 'default');
  assert.equal(compareStyles(ref, nodes, { colorTolerance: 0.1 }).find((r) => r.prop === 'backgroundColor' && r.id === 'card').status, 'off');
  assert.equal(compareStyles(ref, 'junk').filter((r) => r.status === 'missing').length, 13, 'every reference property of every id');
  assert.deepEqual(flatten({ a: { b: 1, c: [1, 2] }, d: null }), { 'a.b': 1, 'a.c': [1, 2], d: null });
  const tab = compareStyles({ tab: { text: { color: '#3B5BFDFF', fontSize: 11 } } }, [{ testID: 'tab', native: {}, react: {}, descendantText: { native: { color: '#3B5BFDFF', fontSize: 11 } } }]);
  assert.deepEqual(tab.map((r) => `${r.prop}:${r.status}:${r.source}`), ['text.color:ok:native (child Text)', 'text.fontSize:ok:native (child Text)']);
});

test('styles output marks declared vs rendered differences', () => {
  const res = { device: 'ios-1', app: 'A', ms: 2, result: { nodes: [
    { testID: 'card', type: 'RCTView', tag: 4, status: 'visible', react: { backgroundColor: '#0000FFFF', opacity: 0.5 }, native: { backgroundColor: '#FF0000FF', opacity: 0.5, effect: { kind: 'glass', interactive: true } },
      diffs: [{ prop: 'backgroundColor', react: '#0000FFFF', native: '#FF0000FF' }] },
  ] } };
  const out = format.styles(res);
  assert.match(out, /card .*1 difference/);
  assert.match(out, /≠\s+backgroundColor\s+#0000FFFF\s+#FF0000FF/);
  assert.match(out, /=\s+opacity\s+0\.5\s+0\.5/);
  assert.match(out, /effect\.kind\s+—\s+glass/);
  assert.doesNotMatch(format.styles(res, { diffsOnly: true }), /opacity/);
  assert.match(format.styles({ result: { nodes: [] } }, { diffsOnly: true }), /No differences/);
});

test('compareStyles: a background at reduced opacity matches the same color with that alpha', () => {
  const ref = { 'sheet-backdrop': { backgroundColor: '#0E172666' }, scrim: { backgroundColor: '#0E1726FF', opacity: 0.4 } };
  const nodes = [
    { testID: 'sheet-backdrop', native: { backgroundColor: '#0E1726FF', opacity: 0.4 } },
    { testID: 'scrim', native: { backgroundColor: '#0E172666', opacity: 1 } },
  ];
  const rows = compareStyles(ref, nodes);
  const bg = rows.find((r) => r.id === 'sheet-backdrop' && r.prop === 'backgroundColor');
  assert.equal(bg.status, 'ok');
  assert.match(bg.note, /same after opacity/);
  const op = rows.find((r) => r.id === 'scrim' && r.prop === 'opacity');
  assert.equal(op.status, 'ok', JSON.stringify(op));
  assert.match(op.note, /folded/);
  // A real difference stays off.
  const off = compareStyles({ x: { backgroundColor: '#0E172666' } }, [{ testID: 'x', native: { backgroundColor: '#FF0000FF', opacity: 0.4 } }]);
  assert.equal(off.find((r) => r.prop === 'backgroundColor').status, 'off');
});
