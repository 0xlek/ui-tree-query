'use strict';
const test = require('node:test');
const assert = require('node:assert');
const { sample, settled } = require('../src/settle');

const route = (focused) => ({ result: { focused } });
const screens = (x, animating = false) => ({ result: { screens: [{ tag: 1, frame: { x: 0, y: 0, w: 390, h: 844 } }, { tag: 2, frame: { x, y: 0, w: 390, h: 844 }, animating }] } });

test('navigation settles once the route and the screens stop changing', () => {
  // A push in flight: budgets slides in from 390 to 0.
  const s = [sample(route(['budgets']), screens(390, true)), sample(route(['budgets']), screens(224, true)), sample(route(['budgets']), screens(40))];
  assert.equal(settled(s), false, 'still moving');
  s.push(sample(route(['budgets']), screens(0)), sample(route(['budgets']), screens(0)));
  assert.equal(settled(s), false, 'two equal samples are not enough');
  s.push(sample(route(['budgets']), screens(0)));
  assert.equal(settled(s), true);
  // A screen flagged as animating is never settled, even when its frame did not change.
  const anim = [1, 2, 3].map(() => sample(route(['budgets']), screens(0, true)));
  assert.equal(settled(anim), false);
});
