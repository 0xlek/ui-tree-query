'use strict';
const test = require('node:test');
const assert = require('node:assert');
const after = require('../src/after');

const plain = { yellow: (s) => s, dim: (s) => s };

test('a gesture report says what changed: a month swipe changes a label, a back swipe changes the screen', () => {
  const month = after.diff(
    after.state([{ testID: 'month-label', status: 'visible', text: 'November 2026' }, { testID: 'month-next', status: 'visible' }]),
    after.state([{ testID: 'month-label', status: 'visible', text: 'October 2026' }, { testID: 'month-next', status: 'visible' }]));
  assert.deepEqual(month.textChanged, [{ testID: 'month-label', before: 'November 2026', after: 'October 2026' }]);
  assert.match(after.lines(month, plain).join('\n'), /month-label text "November 2026" → "October 2026"/);
  const back = after.diff(
    after.state([{ type: 'RNSScreen', tag: 12, native: {} }, { type: 'RNSScreen', tag: 40, native: {} }, { testID: 'budgets-back', status: 'visible' }]),
    after.state([{ type: 'RNSScreen', tag: 12, native: {} }, { testID: 'balance-card', status: 'visible' }]));
  assert.equal(back.screenChanged, true);
  assert.deepEqual(back.appeared, ['balance-card']);
  assert.deepEqual(back.disappeared, ['budgets-back']);
  const none = after.diff(after.state([]), after.state([]));
  assert.match(after.lines(none, plain)[0], /nothing else on screen changed/);
});

test('a screen still moving gives a different key: frames are part of it', () => {
  const at = (x) => [{ testID: 'month-label', status: 'visible', text: 'Nov', native: { screenFrame: { x, y: 10, w: 100, h: 20 } } }];
  assert.notEqual(after.state(at(0)).key, after.state(at(40)).key);
  assert.equal(after.state(at(40)).key, after.state(at(40.2)).key);
});
