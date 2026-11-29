'use strict';
const test = require('node:test');
const assert = require('node:assert');
const { dragLines } = require('../src/drags');

test('a pan inside a scroll view is listed with its offsets and what it competes with', () => {
  const [line] = dragLines([{ label: 'budgets-content', type: 'RNGestureHandlerDetector', gestures: ['pan'], inScrollView: 'budgets-scroll',
    offsets: { activeOffsetXStart: -10, activeOffsetXEnd: 10, failOffsetYStart: -5, failOffsetYEnd: 5 }, visibleRect: { x: 0, y: 100, w: 390, h: 400 } }], { platform: 'ios' });
  assert.match(line, /budgets-content \(via RNGestureHandlerDetector\) \(pan\)/);
  assert.match(line, /starts past x ±10, fails past y ±5/);
  assert.match(line, /reaches the left edge: competes with the back swipe/);
  assert.doesNotMatch(line, /vertical drags/, 'horizontal-only pan does not take vertical drags');
  const [plain] = dragLines([{ testID: 'sheet', gestures: ['pan'], inScrollView: 'list', visibleRect: { x: 40 } }], { platform: 'android' });
  assert.match(plain, /competes with scroll view list for vertical drags/);
});

test('a pan whose hitSlop leaves out the left edge does not compete with the back swipe', () => {
  const [line] = dragLines([{ testID: 'pager', gestures: ['pan'], offsets: { activeOffsetXStart: -12, activeOffsetXEnd: 12 },
    visibleRect: { x: 0, y: 100, w: 390, h: 500 }, hitRect: { x: 24, y: 100, w: 366, h: 500 } }], { platform: 'ios' });
  assert.match(line, /hitSlop leaves out the left 24 pt/);
  assert.doesNotMatch(line, /back swipe/);
});
