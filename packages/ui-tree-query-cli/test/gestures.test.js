'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const g = require('../src/gestures');

test('taps: a double tap is two short strokes at one point', () => {
  const d = g.taps({ x: 10, y: 20 }, { count: 2, interval: 100, hold: 50 });
  assert.equal(d.strokes.length, 2);
  assert.deepEqual(d.strokes[1].points.map((p) => p.t), [150, 200]);
  assert.throws(() => g.taps({ x: 0, y: 0 }, { count: 0 }), /--taps/);
});

test('path: constant speed over segments, fling vs hold release', () => {
  const s = g.path([{ x: 0, y: 0 }, { x: 0, y: 100 }, { x: 0, y: 400 }], { duration: 400 }).strokes[0].points;
  assert.deepEqual(s.map((p) => p.t), [0, 100, 400]);
  const held = g.path([{ x: 0, y: 0 }, { x: 0, y: 100 }], { duration: 200, release: 'hold', holdEnd: 150 }).strokes[0].points;
  assert.equal(held.length, 3);
  assert.equal(held[2].t, 350);
  assert.deepEqual([held[2].x, held[2].y], [0, 100]);
  assert.throws(() => g.path([{ x: 0, y: 0 }]), /two points/);
  assert.throws(() => g.path([{ x: 0, y: 0 }, { x: 1, y: 1 }], { ease: 'bounce' }), /--ease/);
});

test('moves: up and down by half the element, three times, without lifting', () => {
  const st = g.moves({ x: 200, y: 400 }, 'up 50%, down 50%', { w: 400, h: 600 }, { repeat: 3, duration: 300 }).strokes[0].points;
  assert.equal(st.length, 1 + 6 + 1);  // start, six moves, hold before release
  assert.deepEqual(st.slice(1, 3).map((p) => p.y), [100, 400]);
  assert.equal(st[6].t, 1800);
  assert.deepEqual([st[7].x, st[7].y, st[7].t], [200, 400, 1950]);
  const px = g.moves({ x: 0, y: 0 }, 'right 30, left 10', { w: 100, h: 100 }).strokes[0].points;
  assert.deepEqual(px.slice(1, 3).map((p) => p.x), [30, 20]);
  assert.throws(() => g.moves({ x: 0, y: 0 }, 'sideways 10', { w: 1, h: 1 }), /not a move/);
});

test('pinch: two fingers spread to scale x span, turning by rotate', () => {
  const p = g.pinch({ x: 200, y: 400 }, { scale: 2, span: 100, duration: 300 });
  assert.equal(p.strokes.length, 2);
  const [a, b] = p.strokes.map((s) => s.points);
  assert.equal(Math.hypot(b[0].x - a[0].x, b[0].y - a[0].y), 100);
  assert.equal(Math.hypot(b[1].x - a[1].x, b[1].y - a[1].y), 200);
  const r = g.pinch({ x: 0, y: 0 }, { scale: 1, span: 100, rotate: 90 }).strokes.map((s) => s.points[1]);
  assert.ok(Math.abs(r[0].x) < 0.01 && Math.abs(Math.abs(r[0].y) - 50) < 0.01, JSON.stringify(r));
  assert.equal(g.duration(p), 400);
});
