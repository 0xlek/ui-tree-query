'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fc = require('fast-check');
const { parseReference, appFrames, compare } = require('../src/compare');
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
