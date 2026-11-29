'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const fc = require('fast-check');

const SOURCE = fs.readFileSync(path.join(__dirname, '../../js/ui-tree-query-walker.js'), 'utf8');
const FUZZ = !!process.env.FUZZ;

/** Runs the walker exactly as the native module does: `(source)()` in a fresh JS realm. */
function walk(globals = {}) {
  const ctx = vm.createContext({ ...globals });
  const out = vm.runInContext(`(${SOURCE})()`, ctx, { timeout: 5000 });
  assert.equal(typeof out, 'string');
  return { result: JSON.parse(out), ctx };
}

function fiber(tag, type, props, extra = {}) {
  return { tag, type, memoizedProps: props, child: null, sibling: null, stateNode: null, ...extra };
}

function link(parent, ...children) {
  parent.child = children[0] || null;
  children.forEach((c, i) => (c.sibling = children[i + 1] || null));
  return parent;
}

function hookWith(...roots) {
  return { renderers: new Map([[1, {}]]), getFiberRoots: () => new Set(roots) };
}

function host(type, tag, props, rect) {
  return fiber(5, type, props, { stateNode: { node: { rect }, canonical: { nativeTag: tag } } });
}

const fum = {
  getBoundingClientRect: (node, withTransform) => (withTransform ? node.rect : node.rect.map((v, i) => (i === 1 ? v + 1 : v))),
};

test('reports a missing devtools hook', () => {
  assert.deepEqual(walk().result, { error: 'no-devtools-hook', nodes: [] });
});

test('reports no roots until a commit is seen, then captures roots from commits', () => {
  const calls = [];
  const hook = { onCommitFiberRoot: (...a) => calls.push(a) };
  const { result, ctx } = walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: hook });
  assert.equal(result.error, 'no-fiber-roots');
  const app = link(fiber(3, null, null), host('RCTView', 7, { testID: 'a' }, [0, 0, 10, 10]));
  hook.onCommitFiberRoot(1, { current: app }, 'extra');
  assert.equal(calls.length, 1, 'the original onCommitFiberRoot still runs');
  assert.deepEqual(calls[0][2], 'extra');
  const again = JSON.parse(vm.runInContext(`(${SOURCE})()`, ctx));
  assert.equal(again.error, null);
  assert.equal(again.nodes.length, 2);
  assert.equal(hook.__uiTreeQueryPatched, true);
});

test('walks fibers in pre-order with parents, names, tags, props, text and rects', () => {
  function Card() {}
  Card.displayName = 'Card';
  const forwardRef = { render: function Button() {} };
  const memo = { type: { type: 'Inner', displayName: '' } };
  const text = fiber(6, null, 'Hello');
  const label = link(host('RCTText', 12, { testID: 'label', numberOfLines: 1 }, [5, 6, 7, 8]), text);
  const box = link(host('RCTView', 10, { testID: 'box', style: [{ width: 10 }, [{ height: 4 }]], onPress() {}, children: ['x'], _private: 1, animated: { __getValue: () => 3 } }, [1, 2, 3, 4]), label);
  const root = link(fiber(3, null, null, { stateNode: { containerInfo: { containerTag: 11 } } }),
    link(fiber(0, Card, {}), link(fiber(11, forwardRef, {}), link(fiber(14, memo, {}), box))));
  const { result } = walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: hookWith({ current: root }), nativeFabricUIManager: fum });
  assert.equal(result.error, null);
  const n = result.nodes;
  assert.deepEqual(n.map((x) => x.kind), [3, 0, 11, 14, 5, 5, 6]);
  assert.deepEqual(n.map((x) => x.parent), [-1, 0, 1, 2, 3, 4, 5]);
  assert.deepEqual(n.map((x) => x.type), [null, 'Card', 'Button', 'Inner', 'RCTView', 'RCTText', null]);
  assert.equal(n[0].rootTag, 11);
  assert.equal(n[4].tag, 10);
  assert.deepEqual(n[4].props, { testID: 'box', style: [{ width: 10 }, [{ height: 4 }]], animated: 3 });
  assert.deepEqual(n[4].rect, [1, 2, 3, 4]);
  assert.deepEqual(n[4].box, [1, 3, 3, 4]);
  assert.equal(n[6].text, 'Hello');
  assert.equal(n[6].props, null);
  assert.deepEqual(n[5].props, { testID: 'label', numberOfLines: 1 });
});

test('reads roots from both getFiberRoots and commits without duplicates', () => {
  const root = { current: link(fiber(3, null, null), host('RCTView', 1, {}, [0, 0, 1, 1])) };
  const hook = hookWith(root);
  hook.onCommitFiberRoot = () => {};
  const first = walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: hook });
  hook.onCommitFiberRoot(1, root);
  const again = JSON.parse(vm.runInContext(`(${SOURCE})()`, first.ctx));
  assert.equal(again.nodes.length, 2);
});

test('survives hostile objects in the fiber tree', () => {
  const throwing = {};
  Object.defineProperty(throwing, 'boom', { enumerable: true, get() { throw new Error('getter'); } });
  const proxy = new Proxy({}, { ownKeys() { throw new Error('ownKeys'); }, get() { throw new Error('get'); } });
  const cyclic = { a: 1 };
  cyclic.self = cyclic;
  const big = { arr: new Array(5000).fill(1), str: 'x'.repeat(100000), n: 10n ** 30n, nan: NaN, inf: -Infinity, sym: Symbol('s'), deep: { a: { b: { c: { d: { e: { f: { g: { h: 1 } } } } } } } } };
  const badType = new Proxy({}, { get() { throw new Error('type'); } });
  const textObj = { toString() { throw new Error('toString'); } };
  const a = host('RCTView', 1, throwing, [0, 0, 1, 1]);
  const b = host('RCTView', 2, proxy, [0, 0, 1, 1]);
  const c = host('RCTView', 3, cyclic, [NaN, Infinity, 1, 'x']);
  const d = host('RCTView', 4, big, null);
  const e = fiber(0, badType, {});
  const f = fiber(6, null, textObj);
  const g = fiber(5, 'RCTView', {}, { stateNode: new Proxy({}, { get() { throw new Error('stateNode'); } }) });
  const root = link(fiber(3, null, null), a, b, c, d, e, f, g);
  a.child = root; // cycle back to the root
  g.sibling = c; // sibling chain loops back
  const hostile = {
    getBoundingClientRect(node) {
      if (!node.rect) throw new Error('measure');
      return node.rect;
    },
  };
  const { result } = walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: hookWith({ current: root }), nativeFabricUIManager: hostile });
  assert.equal(result.error, null);
  const byTag = Object.fromEntries(result.nodes.filter((n) => n.tag).map((n) => [n.tag, n]));
  assert.deepEqual(byTag[1].props, {});
  assert.equal(byTag[2].props, null);
  assert.deepEqual(byTag[3].props, { a: 1, self: null });
  assert.deepEqual(byTag[3].rect, [0, 0, 1, 0]);
  assert.equal(byTag[4].props.arr.length, 100);
  assert.equal(byTag[4].props.str.length, 2000);
  assert.equal(byTag[4].props.n, '1000000000000000000000000000000');
  assert.equal(byTag[4].props.nan, null);
  assert.equal(byTag[4].props.inf, null);
  assert.ok(!('sym' in byTag[4].props));
  assert.equal(byTag[4].rect, null);
  assert.equal(result.nodes.length, 8, 'root plus seven hosts, each visited once despite both cycles');
});

test('survives a broken hook', () => {
  const frozen = Object.freeze({ renderers: 'nope', getFiberRoots() { throw new Error('roots'); } });
  assert.equal(walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: frozen }).result.error, 'no-fiber-roots');
  const throwingHook = new Proxy({}, { get() { throw new Error('hook'); } });
  assert.equal(walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: throwingHook }).result.error, 'no-fiber-roots');
  assert.equal(walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: 42 }).result.error, 'no-devtools-hook');
});

test('caps output for huge trees', () => {
  let head = fiber(3, null, null);
  const root = { current: head };
  for (let i = 0; i < 60000; i++) {
    const next = host('RCTView', i + 1, {}, [0, 0, 1, 1]);
    head.child = next;
    head = next;
  }
  const started = Date.now();
  const { result } = walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: hookWith(root), nativeFabricUIManager: fum });
  assert.equal(result.nodes.length, 50000);
  assert.equal(result.error, 'truncated');  // the CLI treats this as no answer (exit 2)
  assert.ok(Date.now() - started < 5000);
});

test('does not modify app data', () => {
  const props = { testID: 'a', style: { width: 1 }, list: [1, 2] };
  const snapshot = structuredClone(props);
  const root = { current: link(fiber(3, null, null), host('RCTView', 1, props, [0, 0, 1, 1])) };
  walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: hookWith(root), nativeFabricUIManager: fum });
  assert.deepEqual(props, snapshot);
});

// ---------------------------------------------------------------------------------------------
// Fuzzing: random fiber graphs (cycles, shared nodes, arbitrary values everywhere) must always
// produce well-formed output. Failures are shrunk by fast-check to a minimal counterexample.

const hostileValue = fc.oneof(
  { depthSize: 'small' },
  fc.anything({ withBigInt: true, withMap: true, withSet: true, withTypedArray: true, withDate: true, withNullPrototype: true, withSparseArray: true, withBoxedValues: true, withObjectString: true }),
  fc.constant(new Proxy({}, { get() { throw new Error('get'); }, ownKeys() { throw new Error('keys'); } })),
  fc.constant(Object.defineProperty({}, 'x', { enumerable: true, get() { throw new Error('x'); } })),
  fc.constant(Symbol('s')),
  fc.constant(() => 1),
  fc.constant({ __getValue() { throw new Error('animated'); } }),
);

const fiberGraph = fc.integer({ min: 1, max: 40 }).chain((n) =>
  fc.record({
    fibers: fc.array(
      fc.record({
        tag: fc.oneof(fc.constantFrom(0, 1, 3, 5, 6, 7, 10, 11, 14, 15), hostileValue),
        type: fc.oneof(fc.constantFrom('RCTView', 'RCTText', null), hostileValue),
        props: hostileValue,
        nativeTag: fc.oneof(fc.integer(), hostileValue),
        rect: fc.oneof(fc.array(fc.double(), { minLength: 4, maxLength: 4 }), hostileValue),
        child: fc.option(fc.integer({ min: 0, max: n - 1 })),
        sibling: fc.option(fc.integer({ min: 0, max: n - 1 })),
        stateNodeKind: fc.constantFrom('host', 'none', 'weird'),
        weirdStateNode: hostileValue,
      }),
      { minLength: n, maxLength: n },
    ),
    roots: fc.array(fc.integer({ min: 0, max: n - 1 }), { minLength: 0, maxLength: 3 }),
    measureThrows: fc.boolean(),
  }));

function buildGraph({ fibers, roots, measureThrows }) {
  const objs = fibers.map((f) => ({
    tag: f.tag,
    type: f.type,
    memoizedProps: f.props,
    stateNode: f.stateNodeKind === 'host' ? { node: { rect: f.rect }, canonical: { nativeTag: f.nativeTag } } : f.stateNodeKind === 'weird' ? f.weirdStateNode : null,
  }));
  fibers.forEach((f, i) => {
    objs[i].child = f.child == null ? null : objs[f.child];
    objs[i].sibling = f.sibling == null ? null : objs[f.sibling];
  });
  return {
    __REACT_DEVTOOLS_GLOBAL_HOOK__: hookWith(...roots.map((r) => ({ current: objs[r] }))),
    nativeFabricUIManager: {
      getBoundingClientRect(node) {
        if (measureThrows) throw new Error('measure');
        return node.rect;
      },
    },
  };
}

test('fuzz: arbitrary fiber graphs always yield well-formed output', () => {
  fc.assert(
    fc.property(fiberGraph, (spec) => {
      const { result } = walk(buildGraph(spec));
      assert.ok(Array.isArray(result.nodes));
      assert.ok(result.nodes.length <= 20000);
      result.nodes.forEach((node, i) => {
        assert.ok(Number.isInteger(node.parent) && node.parent < i && node.parent >= -1, 'parent precedes child');
        assert.equal(typeof node.kind, 'number');
        assert.ok(node.type === null || typeof node.type === 'string');
        assert.ok(node.tag === null || Number.isFinite(node.tag));
        for (const r of [node.rect, node.box]) {
          assert.ok(r === null || (Array.isArray(r) && r.length === 4 && r.every(Number.isFinite)));
        }
      });
    }),
    { numRuns: FUZZ ? 20000 : 400 },
  );
});

test('props are read only from host views, and app getters are never called', () => {
  let getterCalls = 0;
  const bigData = Array.from({ length: 10000 }, (_, i) => ({ id: i, title: `row ${i}` }));
  const shared = {};
  Object.defineProperty(shared, 'value', { enumerable: true, get() { getterCalls++; return 1; } });
  // A composite (a FlatList-like component) receiving big data and a shared value; a host with a getter prop.
  const hostProps = { testID: 'row', style: { opacity: 1 } };
  Object.defineProperty(hostProps, 'expensive', { enumerable: true, get() { getterCalls++; return 2; } });
  const list = fiber(0, function List() {}, { data: bigData, progress: shared });
  const row = host('RCTView', 10, hostProps, [0, 0, 100, 40]);
  link(list, row);
  const root = link(fiber(3, null, null, { stateNode: { containerInfo: 1 } }), list);
  const { result } = walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: hookWith({ current: root }), nativeFabricUIManager: fum });
  assert.equal(getterCalls, 0, 'no getter was called');
  const composite = result.nodes.find((n) => n.type === 'List');
  assert.equal(composite.props, null, 'composite props are not serialised');
  const h = result.nodes.find((n) => n.kind === 5);
  assert.equal(h.props.testID, 'row');
  assert.equal(h.props.expensive, undefined);
  assert.ok(JSON.stringify(result).length < 5000, `output stays small: ${JSON.stringify(result).length}`);
});

// React Native dev (deepFreezeAndThrowOnMutationInDev): every key of an unfrozen object becomes an
// identity getter plus a throwing setter, then the object is frozen. As in the canary.21 audit's
// walker-json-test.js.
function devFreeze(o) {
  if (typeof o !== 'object' || o === null || Object.isFrozen(o)) return o;
  for (const k of Object.keys(o)) {
    const v = o[k];
    Object.defineProperty(o, k, { get: () => v });
    Object.defineProperty(o, k, { set() { throw new Error('frozen'); } });
  }
  Object.freeze(o);
  for (const k of Object.keys(o)) devFreeze(o[k]);
  return o;
}

test('dev-frozen inline style and accessibilityState are copied; unfrozen accessors are never called', () => {
  const sheet = Object.freeze({ fontSize: 12, lineHeight: 12, height: 12, fontWeight: '600' });
  const props = devFreeze({
    testID: 'avatar-more',
    style: [Object.freeze({ overflow: 'hidden' }), [sheet, { color: '#fff', fontSize: 11, lineHeight: 11, height: 11 }]],
    accessibilityState: { disabled: true },
  });
  let called = false;
  const shared = {};
  Object.defineProperty(shared, 'value', { enumerable: true, get: () => { called = true; return 1; } });
  const root = { current: link(fiber(3, null, null), host('RCTView', 2, { ...props, animated: shared }, [0, 0, 1, 1])) };
  const { result } = walk({ __REACT_DEVTOOLS_GLOBAL_HOOK__: hookWith(root), nativeFabricUIManager: fum });
  const node = result.nodes.find((n) => n.kind === 5);
  assert.deepEqual(node.props.style, [{ overflow: 'hidden' }, [{ fontSize: 12, lineHeight: 12, height: 12, fontWeight: '600' }, { color: '#fff', fontSize: 11, lineHeight: 11, height: 11 }]]);
  assert.deepEqual(node.props.accessibilityState, { disabled: true });
  assert.equal(called, false, "a shared value's getter is not called");
});
