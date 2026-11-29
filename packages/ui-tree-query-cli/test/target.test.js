'use strict';
const test = require('node:test');
const assert = require('node:assert');
const { chooseCopy } = require('../src/target');

const copies = [{ testID: 'f', tag: 10, status: 'detached' }, { testID: 'f', tag: 20, status: 'visible' }];

test('one copy on screen is chosen without --index, and said so', () => {
  const r = chooseCopy(copies, 'f');
  assert.equal(r.node.tag, 20);
  assert.equal(r.index, 1);
  assert.match(r.note, /using #1, the only one on screen/);
});

test('--index counts every copy in tree order, the same for every command', () => {
  assert.equal(chooseCopy(copies, 'f', 0).node.tag, 10);
  assert.equal(chooseCopy(copies, 'f', 1).node.tag, 20);
  assert.throws(() => chooseCopy(copies, 'f', 2), /out of range: 2 element/);
});

test('several copies on screen need --index, listing each status', () => {
  const two = [{ testID: 'f', status: 'visible' }, { testID: 'f', status: 'clipped' }];
  assert.throws(() => chooseCopy(two, 'f'), /2 elements have testID "f" \(#0 visible, #1 clipped\); add --index 0\.\.1/);
  assert.throws(() => chooseCopy([], 'f'), /No element has testID "f"/);
});
