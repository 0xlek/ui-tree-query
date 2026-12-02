'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const L = require('../src/layers');
const { validateParams } = require('../src/server');

const plain = new Proxy({}, { get: () => (s) => String(s) });

test('styleChanges reports rendered differences per element, ignoring tiny float noise', () => {
  const before = { result: { nodes: [{ testID: 'btn', tag: 11, native: { opacity: 1, backgroundColor: '#3B5BFDFF' } }, { testID: 'card', tag: 10, native: { opacity: 1 } }] } };
  const during = { result: { nodes: [{ testID: 'btn', tag: 11, native: { opacity: 1.001, backgroundColor: '#2A44D0FF' } }, { testID: 'card', tag: 10, native: { opacity: 1 } }] } };
  const ch = L.styleChanges(before, during);
  assert.equal(ch.length, 1);
  assert.equal(ch[0].testID, 'btn');
  assert.deepEqual(ch[0].diff.map((d) => d.prop), ['backgroundColor']);
});

test('verdict: the card reacting instead of its button is a conflict', () => {
  const related = { self: new Set([11]), ancestors: new Set([10, 1]), inside: new Set([12]) };
  const cardReacted = [{ id: 'card', testID: 'card', tag: 10, diff: [{ prop: 'opacity' }] }];
  const v = L.verdict({ target: 'btn', prediction: { receiver: { tag: 11, testID: 'btn', decidedIn: 'bubble' } }, held: cardReacted, related });
  assert.match(v.conflict, /card reacted to the press, btn did not/);
  const ok = L.verdict({ target: 'btn', prediction: { receiver: { tag: 11, decidedIn: 'bubble' } }, held: [{ id: 'label', tag: 12, diff: [] }], related });
  assert.equal(ok.conflict, null);
  const stolen = L.verdict({ target: 'btn', prediction: { receiver: { tag: 10, testID: 'card', decidedIn: 'capture' } }, held: [], related });
  assert.match(stolen.conflict, /card takes the touch \(capture\) instead of btn/);
});

test('layers and covered render stacks, overlays and z conflicts', () => {
  const lay = L.layers({ device: 'ios-1', result: { at: { x: 10, y: 20 }, stack: [
    { testID: 'backdrop', view: 'V', order: 9, rect: { x: 0, y: 0, w: 400, h: 800 }, alpha: 1, background: 0.4, opaque: false, paints: true, takesTouch: false, pointerEvents: 'none' },
    { testID: 'btn', view: 'V', order: 4, rect: { x: 0, y: 0, w: 100, h: 40 }, alpha: 1, background: 1, opaque: true, paints: true, takesTouch: true }],
    touch: { hit: { testID: 'btn' }, receiver: { testID: 'btn', decidedIn: 'bubble' }, competitors: [{ testID: 'card' }] } } }, plain);
  assert.match(lay, /1\. backdrop .*translucent.*pointerEvents none.*no touches/);
  assert.match(lay, /Touch: lands on btn, handled by btn \(bubble\)/);
  assert.match(lay, /also listening on the way: card/);
  const cov = L.covered({ device: 'ios-1', result: {
    nodes: [{ testID: 'toast', type: 'RCTView', rect: { x: 20, y: 55, w: 350, h: 48 }, coverage: { opaque: 0.8, translucent: 0.2, by: [{ testID: 'header', view: 'V', order: 7, opaque: true, share: 0.8 }] } }],
    overlays: [{ testID: 'backdrop', coversScreen: 1, drawnOverContent: 0.9, opaque: false, background: 0.4, blocksTouches: true }],
    zConflicts: [{ drawnAbove: { testID: 'b', zIndex: 0, z: 6 }, declaredAbove: { testID: 'a', zIndex: 2 }, reason: 'native z wins' }] } }, plain);
  assert.match(cov, /toast .*80% hidden, 20% tinted/);
  assert.match(cov, /opaque header V #7 over 80% of it/);
  assert.match(cov, /Overlay backdrop covers 100% of the screen.*takes the touches/);
  assert.match(cov, /z-order b \(zIndex 0, native z 6\) is drawn over a \(zIndex 2\): native z wins/);
  assert.match(L.covered({ device: 'x', result: { nodes: [] } }, plain), /Nothing is drawn over any element/);
});

test('validateParams: touch, layers and covered', () => {
  assert.deepEqual(validateParams({ phase: 'down', x: 1, y: 2 }, 'touch'), { phase: 'down', x: 1, y: 2 });
  assert.throws(() => validateParams({ phase: 'tap', x: 1, y: 2 }, 'touch'), /phase must be/);
  assert.throws(() => validateParams({ phase: 'up' }, 'touch'), /needs phase, x and y/);
  assert.throws(() => validateParams({ phase: 'up', x: 1, y: 2, z: 3 }, 'touch'), /Unknown touch field/);
  assert.deepEqual(validateParams({ at: { x: 3, y: 4 } }, 'layers'), { at: { x: 3, y: 4 } });
  assert.throws(() => validateParams({}, 'layers'), /layers needs at/);
  assert.deepEqual(validateParams({ min: 0.05, all: true }, 'covered'), { min: 0.05, all: true });
  assert.throws(() => validateParams({ min: 5 }, 'covered'), /min must be a share/);
});

test('verdict uses Pressability state while held: a captured button never becomes the responder', () => {
  const related = { self: new Set([11]), ancestors: new Set([10]), inside: new Set() };
  const prediction = { receiver: { tag: 11, testID: 'btn', decidedIn: 'bubble' }, mayCapture: [{ testID: 'card' }] };
  const stolen = L.verdict({ target: 'btn', prediction, held: [], related, pressing: [{ tag: 11, testID: 'btn', pressState: 'NOT_RESPONDER' }] });
  assert.match(stolen.conflict, /btn never became the responder while the touch was held \(NOT_RESPONDER\): card captured it/);
  const fine = L.verdict({ target: 'btn', prediction, held: [{ id: 'card', tag: 10, diff: [] }], related, pressing: [{ tag: 11, testID: 'btn', pressState: 'RESPONDER_ACTIVE_PRESS_IN' }] });
  assert.equal(fine.conflict, null);
  assert.deepEqual(fine.responders, ['btn']);
});

test('verdict: disabled, covered and scrolled presses are expected, not conflicts', () => {
  const { verdict } = require('../src/layers');
  const related = { self: new Set([10]), ancestors: new Set([1]), inside: new Set() };
  const notResponder = [{ tag: 10, testID: 'month-next', pressState: 'NOT_RESPONDER' }];
  const disabled = verdict({ target: 'month-next', prediction: { hit: { tag: 10 }, receiver: { tag: 10, decidedIn: 'bubble' } }, held: [], related, pressing: notResponder, disabled: true });
  assert.equal(disabled.conflict, null);
  assert.match(disabled.note, /disabled/);
  const covered = verdict({ target: 'row', prediction: { hit: { tag: 50, testID: 'budget-sheet' } }, held: [], related, pressing: [{ tag: 10, testID: 'row', pressState: 'NOT_RESPONDER' }] });
  assert.equal(covered.conflict, null);
  assert.match(covered.note, /under budget-sheet/);
  const drag = verdict({ target: 'title', prediction: { hit: { tag: 10 }, receiver: { tag: 2, type: 'RCTScrollView', testID: 'scroll', decidedIn: 'handlers' } }, held: [], related, drag: true });
  assert.equal(drag.conflict, null);
  assert.match(drag.note, /scrolls/);
  // A real one stays: the card captures the touch meant for its button.
  const real = verdict({ target: 'button', prediction: { hit: { tag: 10 }, receiver: { tag: 1, testID: 'card', decidedIn: 'capture' } }, held: [], related, pressing: [{ tag: 10, pressState: 'NOT_RESPONDER' }, { tag: 1, testID: 'card', pressState: 'RESPONDER_ACTIVE_PRESS_IN' }] });
  assert.match(real.conflict, /never became the responder/);
});

test('verdict: a tap that fires two handlers is a conflict', () => {
  const { verdict, touchLines } = require('../src/layers');
  const related = { self: new Set([11]), ancestors: new Set([10]), inside: new Set() };
  const prediction = { hit: { tag: 11, relation: 'self' }, receiver: { tag: 11, testID: 'rb', decidedIn: 'rngh-button' }, alsoFires: { tag: 10, testID: 'card', decidedIn: 'bubble' } };
  const v = verdict({ target: 'rb', prediction, held: [], related, pressing: [] });
  assert.match(v.conflict, /also fires card/);
  const c = new Proxy({}, { get: () => (s) => s });
  assert.match(touchLines({ ...prediction, hit: { testID: 'rb' }, dragTakers: [{ testID: 'row', gesture: 'pan' }] }, c).join('\n'), /also fires card[\s\S]*drag here goes to row \(pan\)/);
});

test('a held press goes to a Gesture Handler long press, not "a drag"', () => {
  // finance-sample's gs-long (RNGH LongPress, 500 ms) inside gs-scroll: press --hold 800 fires it.
  const { touchLines } = require('../src/layers');
  const c = new Proxy({}, { get: () => (s) => s });
  const t = { hit: { testID: 'gs-long' }, receiver: { testID: 'gs-scroll', decidedIn: 'bubble' }, dragTakers: [{ testID: 'gs-long', gesture: 'longPress' }, { testID: 'gs-scroll', gesture: 'pan' }] };
  const held = touchLines(t, c, { holdMs: 800 }).join('\n');
  assert.match(held, /held 800 ms, it goes to gs-long \(longPress\), not gs-scroll/);
  assert.match(held, /a drag here goes to gs-scroll \(pan\)/);
  assert.doesNotMatch(held, /drag here goes to gs-long/);
  assert.match(touchLines(t, c, { holdMs: 90 }).join('\n'), /held past its delay \(500 ms by default\), it goes to gs-long/);
});

test('the LogBox toast is named as a dev overlay, with one banner', () => {
  const { covered, who } = require('../src/layers');
  const plain = new Proxy({}, { get: () => (x) => x });
  const res = { result: { nodes: [{ testID: 'tab-bar', type: 'RCTView', rect: { x: 0, y: 800, w: 400, h: 80 }, coverage: { opaque: 0.3, translucent: 0, by: [{ type: 'RCTView', view: 'ReactViewGroup', order: 191, opaque: true, share: 0.3, devOverlay: 'React Native LogBox toast (dev only)' }] } }] } };
  const out = covered(res, plain);
  assert.match(out, /opaque React Native LogBox toast \(dev only\)/);
  assert.match(out, /covers 1 element\(s\): dismiss it/);
  assert.equal(who({ type: 'RCTView', devOverlay: 'React Native LogBox toast (dev only)' }), 'React Native LogBox toast (dev only)');
});

test('a uniform overlap stack is said once, not as each sibling covering it', () => {
  const { covered } = require('../src/layers');
  const plain = new Proxy({}, { get: () => (x) => x });
  const out = covered({ result: { nodes: [{ testID: 'av-0', type: 'RCTView', rect: { x: 0, y: 0, w: 32, h: 32 }, stack: { overlap: 8, count: 3, axis: 'x' }, coverage: { opaque: 0.25, translucent: 0, by: [{ testID: 'av-1', view: 'V', order: 2, opaque: true, share: 0.25 }] } }] } }, plain);
  assert.match(out, /uniform overlap 8 pt ×3 along x with its siblings/);
  assert.doesNotMatch(out, /opaque av-1/);
});

test('styleChanges keeps two copies of a test id apart (a screen pushed twice)', () => {
  const nodes = (bg) => ({ result: { nodes: [
    { testID: 'screen', tag: 10, native: { backgroundColor: '#FFFFFFFF' } },
    { testID: 'screen', tag: 20, native: { backgroundColor: bg } },
  ] } });
  assert.deepEqual(L.styleChanges(nodes('#000000FF'), nodes('#000000FF')), []);
  const ch = L.styleChanges(nodes('#000000FF'), nodes('#FF0000FF'));
  assert.equal(ch.length, 1);
  assert.equal(ch[0].tag, 20);
});

test('covered prints a dev overlay once per element, not each of its views', () => {
  const plain = new Proxy({}, { get: () => (s) => s });
  const dev = 'React Native LogBox toast (dev only)';
  const out = L.covered({ device: 'd', result: { nodes: [{ testID: 'tab-bar', type: 'RCTView', rect: { x: 0, y: 0, w: 10, h: 10 }, coverage: { opaque: 0.5, by: [
    { opaque: true, devOverlay: dev, view: 'V', order: 191, share: 0.5 }, { opaque: true, devOverlay: dev, view: 'V', order: 192, share: 0.5 }, { opaque: true, devOverlay: dev, view: 'T', order: 199, share: 0.2 }] } }] } }, plain);
  assert.equal(out.split('\n').filter((l) => /^    .*LogBox/.test(l)).length, 1);
});

test('verdict: a press held past the long-press delay is judged against the long-press taker', () => {
  // fair-toucan: press gs-long --hold 800 fired long:1, yet said the scroll view takes the touch.
  const related = { self: new Set([7]), inside: new Set(), ancestors: new Set([3]) };
  const prediction = { receiver: { tag: 3, testID: 'gs-scroll', type: 'RCTScrollView', decidedIn: 'bubble' },
    dragTakers: [{ tag: 7, testID: 'gs-long', gesture: 'longPress' }] };
  const v = L.verdict({ target: "gs-long", prediction, held: [], related, holdMs: 800 });
  assert.equal(v.conflict, null);
  const short = L.verdict({ target: "gs-long", prediction, held: [], related, holdMs: 120 });
  assert.match(short.conflict, /gs-scroll .* takes the touch/);
});
