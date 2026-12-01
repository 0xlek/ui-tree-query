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

test('a gesture report says the app raised a JS error during it, only the new ones', () => {
  const red = { yellow: (s) => s, dim: (s) => s, red: (s) => `!${s}` };
  const before = { jsErrors: [{ seq: 3, run: 1, message: 'old warning', kind: 'logged' }] };
  const afterRead = { jsErrors: [{ seq: 3, run: 1, message: 'old warning', kind: 'logged' }, { seq: 4, run: 1, message: '[Reanimated] Invalid color value: "rgba(17, 17, 19, 9.45e-7)"', fatal: true, kind: 'thrown' }] };
  const errors = after.errorsSince(before, afterRead);
  assert.deepEqual(errors, [{ message: '[Reanimated] Invalid color value: "rgba(17, 17, 19, 9.45e-7)"', fatal: true, thrown: true }]);
  // The app restarted between the reads: its errors are numbered from 1 again, and are all new.
  assert.deepEqual(after.errorsSince(before, { jsErrors: [{ seq: 1, run: 2, message: 'boom', kind: 'thrown' }] }).map((e) => e.message), ['boom']);
  // A console.error is said as logged, not thrown.
  const logged = after.lines({ ...after.diff(after.state([]), after.state([])), errors: [{ message: 'Warning: x', fatal: false, thrown: false }] }, red).join('\n');
  assert.match(logged, /logged an error \(console\.error\) during it: Warning: x/);
  const d = { ...after.diff(after.state([]), after.state([])), errors };
  const text = after.lines(d, red).join('\n');
  assert.match(text, /^!  the app threw a JS error during it \(fatal\): \[Reanimated\] Invalid color value/);
  assert.match(text, /nothing else on screen changed/);
  assert.deepEqual(after.errorsSince(undefined, { jsErrors: [{ seq: 1, message: 'x' }] }), [{ message: 'x', fatal: false, thrown: true }]);
  assert.deepEqual(after.errorsSince(afterRead, afterRead), []);
});
