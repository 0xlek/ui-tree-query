'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('path');
const shots = require('../src/shots');

const node = (testID, status, extra = {}) => ({
  tag: extra.tag || 10, testID, status,
  native: { screenFrame: { x: 10, y: 20, w: 100, h: 40 }, screenVisibleRect: { x: 10, y: 20, w: 60, h: 40 } },
  ...extra,
});

test('screenshot plan: seen crops to what is visible (padded), alone draws the view by its tag', () => {
  const [seen] = shots.plan([node('card', 'clipped')], { pad: 4 });
  assert.deepEqual(seen.params, { rect: { x: 6, y: 16, w: 68, h: 48 } });
  assert.match(seen.note, /visible part/);
  const [alone] = shots.plan([node('card', 'clipped', { tag: 42 })], { alone: true });
  assert.deepEqual(alone.params, { tag: 42 });
  assert.match(alone.note, /drawn whole here/);
});

test('screenshot plan: what is not on screen, or has no view of its own, is said and skipped', () => {
  assert.match(shots.plan([node('a', 'offscreen')])[0].skip, /scroll it into view/);
  assert.equal(shots.plan([node('a', 'offscreen')], { alone: true })[0].params.tag, 10);  // drawn alone all the same
  assert.match(shots.plan([{ tag: 5, testID: 'flat', status: 'flattened' }], { alone: true })[0].skip, /flattened into its parent/);
  assert.match(shots.plan([node('a', 'zero-size')], { alone: true })[0].skip, /zero-size/);
  const covered = shots.plan([node('a', 'covered', { coveredBy: { by: [{ testID: 'sheet' }] } })])[0];
  assert.match(covered.note, /covered by "sheet": the picture shows that/);
});

test('screenshot plan: names per match, --index picks one, files go where -o says', () => {
  const list = shots.plan([node('row', 'visible'), node('row', 'visible'), node(undefined, 'visible', { type: 'RCTView', tag: 7 })]);
  assert.deepEqual(list.map((s) => s.name), ['row', 'row-2', 'RCTView']);
  assert.equal(shots.plan([node('a', 'visible'), node('b', 'visible')], { index: 1 })[0].node.testID, 'b');
  assert.deepEqual(shots.plan([node('a', 'visible')], { index: 3 }), []);
  assert.equal(shots.fileFor('x/one.png', 'card', 'png', true), path.resolve('x/one.png'));
  assert.equal(shots.fileFor('out/', 'card', 'png', false), path.resolve('out/card.png'));
  assert.equal(shots.fileFor(undefined, 'card', 'png', false), path.resolve('card.png'));
  assert.equal(shots.namesFile('a.png'), true);
  assert.equal(shots.namesFile('dir/'), false);
  assert.equal(shots.namesFile(__dirname.replace(/$/, '')), false);  // an existing directory
  // item, item, item-2: no name used twice, case aside.
  const names = shots.plan([node('item', 'visible'), node('item', 'visible'), node('item-2', 'visible'), node('Item', 'visible')]).map((s) => s.name);
  assert.deepEqual(names, ['item', 'item-2', 'item-2-2', 'Item-3']);
  assert.match(shots.plan([node('a', 'invisible')], { alone: true })[0].skip, /opacity 0/);
});
