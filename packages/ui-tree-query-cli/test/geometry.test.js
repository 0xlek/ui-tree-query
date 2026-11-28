'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fc = require('fast-check');
const G = require('../web/geometry');
const { FUZZ } = require('./helpers');

const R = (x, y, w, h) => ({ x, y, w, h });
const view = (over) => ({ cls: 'V', hidden: false, alpha: 1, children: [], ...over });

// A screen with a clipping wrapper around a scroll view scrolled by 300; one item sits above the
// screen, one inside it and one below it.
function scrolled() {
  return {
    screen: { w: 400, h: 800, scale: 3 },
    windows: [view({
      cls: 'Window', screenFrame: R(0, 0, 400, 800), clips: true,
      children: [view({
        cls: 'Wrapper', screenFrame: R(0, 100, 400, 600), clips: true,
        children: [view({
          cls: 'Scroll', tag: 2, screenFrame: R(0, 100, 400, 600), clips: true, scroll: true,
          contentSize: { w: 400, h: 2000 }, contentOffset: { x: 0, y: 300 },
          children: [view({
            cls: 'Content', tag: 3, screenFrame: R(0, -200, 400, 2000),
            children: [
              view({ tag: 10, testID: 'above', screenFrame: R(10, -150, 100, 50), backgroundColor: '#FF000080' }),
              view({ tag: 11, testID: 'inside', screenFrame: R(10, 300, 100, 50) }),
              view({ tag: 12, testID: 'below', screenFrame: R(10, 1500, 100, 50) }),
              view({ tag: 13, testID: 'hidden', screenFrame: R(10, 400, 100, 50), hidden: true }),
            ],
          })],
        })],
      })],
    })],
  };
}

test('rect helpers', () => {
  assert.equal(G.rect({ x: 1, y: 2, w: -1, h: 3 }), null);
  assert.equal(G.rect({ x: NaN, y: 0, w: 1, h: 1 }), null);
  assert.deepEqual(G.intersect(R(0, 0, 10, 10), R(5, 5, 10, 10)), R(5, 5, 5, 5));
  assert.equal(G.intersect(R(0, 0, 10, 10), R(10, 0, 5, 5)), null);
  assert.deepEqual(G.unite(R(0, 0, 10, 10), R(20, -5, 5, 5)), R(0, -5, 25, 15));
  assert.ok(G.contains(R(0, 0, 10, 10), 10, 10));
  assert.equal(G.color('#FF000080'), 'rgba(255,0,0,0.502)');
  assert.equal(G.color('#00000000'), null);
  assert.equal(G.color('red'), null);
  assert.equal(G.num(28.6666), '28.7');
  assert.equal(G.num(300), '300');
  assert.equal(G.num(undefined), '—');
});

test('flatten keeps paint order, hiddenness and both clip chains', () => {
  const nodes = G.flatten(scrolled());
  assert.deepEqual(nodes.map((n) => n.cls), ['Window', 'Wrapper', 'Scroll', 'Content', 'V', 'V', 'V', 'V']);
  const byId = Object.fromEntries(nodes.filter((n) => n.testID).map((n) => [n.testID, n]));
  // As shown on screen, everything is clipped by the scroll viewport.
  assert.deepEqual(byId.inside.clip, R(0, 100, 400, 600));
  // Revealed, scroll content is not clipped by the scroll view or anything above it.
  assert.equal(byId.above.revealClip, null);
  assert.equal(byId.below.revealClip, null);
  assert.equal(byId.hidden.hidden, true);
  assert.equal(byId.above.background, 'rgba(255,0,0,0.502)');
  assert.equal(nodes[1].revealClip.y, 0, 'wrappers above the scroll view still clip in reveal mode');
});

test('scroll views report viewport, content extent and offset', () => {
  const [s] = G.scrollViews(G.flatten(scrolled()));
  assert.deepEqual(s.viewport, R(0, 100, 400, 600));
  assert.deepEqual(s.content, R(0, -200, 400, 2000));
  assert.deepEqual(s.offset, { x: 0, y: 300 });
  const bad = G.scrollViews(G.flatten({ windows: [{ scroll: true, screenFrame: R(0, 0, 10, 10), contentOffset: { x: NaN, y: -Infinity } }] }));
  assert.deepEqual(bad[0].offset, { x: 0, y: 0 });
});

test('the world is the exact screen, plus scroll content when revealed', () => {
  const native = scrolled();
  const nodes = G.flatten(native);
  assert.deepEqual(G.world(native.screen, nodes, false), R(0, 0, 400, 800));
  assert.deepEqual(G.world(native.screen, nodes, true), R(0, -200, 400, 2000));
  assert.deepEqual(G.world({}, [], false), R(0, 0, 1, 1));
  const huge = G.flatten({ windows: [view({ scroll: true, screenFrame: R(0, 0, 10, 10), contentSize: { w: 10, h: 1e9 } })] });
  assert.ok(G.world({ w: 10, h: 10 }, huge, true).h <= 1000, 'pathological content is bounded');
});

test('transform: fit to width, exact zoom, and exact inverse', () => {
  const world = R(0, -200, 400, 2000);
  const fit = G.transform(world, 'fit', 200, Infinity);
  assert.equal(fit.scale, 0.5);
  assert.equal(fit.width, 200);
  assert.equal(fit.height, 1000);
  const trueSize = G.transform(world, 1, 200, 300);
  assert.equal(trueSize.scale, 1);
  assert.equal(trueSize.width, 400);
  assert.deepEqual(trueSize.toCanvas(0, 0), [0, 200]);
  const [x, y] = fit.toWorld(...fit.toCanvas(123.4, 567.8));
  assert.ok(Math.abs(x - 123.4) < 1e-9 && Math.abs(y - 567.8) < 1e-9);
});

test('hit testing picks the smallest visible element and respects the view mode', () => {
  const nodes = G.flatten(scrolled());
  assert.equal(G.hitTest(nodes, 20, 310, false).testID, 'inside');
  assert.equal(G.hitTest(nodes, 20, -140, false), null, 'off-screen content cannot be hit on the plain screen');
  assert.equal(G.hitTest(nodes, 20, -140, true).testID, 'above');
  assert.notEqual((G.hitTest(nodes, 20, 410, true) || {}).testID, 'hidden');
});

test('labels never overlap', () => {
  const placed = G.placeLabels([
    { text: 'a', box: R(0, 0, 50, 10) },
    { text: 'b', box: R(40, 5, 50, 10) },
    { text: 'c', box: R(60, 20, 50, 10) },
    { text: 'bad', box: R(0, 0, NaN, 1) },
  ]);
  assert.deepEqual(placed.map((p) => p.text), ['a', 'c']);
});

test('fuzz: geometry accepts any native tree and stays finite', () => {
  const r = fc.record({ x: fc.oneof(fc.double(), fc.integer()), y: fc.double(), w: fc.oneof(fc.double(), fc.nat()), h: fc.oneof(fc.double(), fc.nat()) });
  const node = fc.letrec((tie) => ({
    node: fc.record({
      cls: fc.anything(), tag: fc.anything(), testID: fc.anything(), hidden: fc.anything(), alpha: fc.oneof(fc.double(), fc.anything()),
      screenFrame: fc.oneof(r, fc.anything()), screenVisibleRect: fc.oneof(r, fc.anything()), clips: fc.boolean(), scroll: fc.boolean(),
      contentSize: fc.oneof(r, fc.anything()), contentOffset: fc.oneof(r, fc.anything()), backgroundColor: fc.oneof(fc.hexaString({ minLength: 8, maxLength: 8 }).map((s) => '#' + s), fc.anything()),
      textMetrics: fc.anything(),
      children: fc.oneof({ depthSize: 'small' }, fc.constant([]), fc.array(tie('node'), { maxLength: 4 }), fc.anything()),
    }),
  })).node;
  fc.assert(
    fc.property(fc.oneof(fc.anything(), fc.record({ windows: fc.array(node, { maxLength: 3 }) })), fc.record({ w: fc.oneof(fc.double(), fc.nat()), h: fc.oneof(fc.double(), fc.nat()) }), fc.boolean(), fc.double(), fc.double(), (native, screen, reveal, px, py) => {
      const nodes = G.flatten(native);
      for (const n of nodes) assert.ok(n.frame === null || Object.values(n.frame).every(Number.isFinite));
      const world = G.world(screen, nodes, reveal);
      assert.ok(Object.values(world).every(Number.isFinite) && world.w > 0 && world.h > 0);
      const t = G.transform(world, 'fit', 400, Infinity);
      assert.ok(Number.isFinite(t.scale) && t.scale > 0 && t.width >= 1 && t.height >= 1);
      const hit = G.hitTest(nodes, px, py, reveal);
      assert.ok(hit === null || nodes.includes(hit));
      G.scrollViews(nodes).forEach((s) => assert.ok(Object.values(s.content).every(Number.isFinite)));
    }),
    { numRuns: FUZZ ? 5000 : 300 },
  );
});
