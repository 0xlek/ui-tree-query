'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const fc = require('fast-check');

const SOURCE = fs.readFileSync(path.join(__dirname, '../../js/ui-tree-query-actions.js'), 'utf8');
const FUZZ = !!process.env.FUZZ;

/** Runs the script exactly as the native module does: `(source)(<params JSON>)` in a fresh JS realm. */
function act(globals, params) {
  const ctx = vm.createContext(Object.defineProperties({}, Object.getOwnPropertyDescriptors(globals)));
  const out = vm.runInContext(`(${SOURCE})(${JSON.stringify(params)})`, ctx, { timeout: 5000 });
  assert.equal(typeof out, 'string');
  return JSON.parse(out);
}

function fiber(tag, type, props, extra = {}) {
  return { tag, type, memoizedProps: props, child: null, sibling: null, return: null, stateNode: null, ...extra };
}

function link(parent, ...children) {
  parent.child = children[0] || null;
  children.forEach((c, i) => {
    c.sibling = children[i + 1] || null;
    c.return = parent;
  });
  return parent;
}

/** Root > Pressable(onPress) > View#go, plus a disabled one, duplicates and a ScrollView. */
function app() {
  const calls = [];
  const commands = [];
  function Pressable() {}
  const go = fiber(5, 'RCTView', { testID: 'go' });
  const off = fiber(5, 'RCTView', { testID: 'off' });
  const dupA = fiber(5, 'RCTView', { testID: 'dup' });
  const dupB = fiber(5, 'RCTView', { testID: 'dup' });
  const plain = fiber(5, 'RCTView', { testID: 'plain' });
  const list = fiber(5, 'RCTScrollView', { testID: 'list' }, { stateNode: { node: { id: 'list-node' } } });
  const pressGo = link(fiber(11, Pressable, { onPress: (e) => calls.push(['go', typeof e.persist]) }), go);
  const pressOff = link(fiber(11, Pressable, { onPress: () => calls.push(['off']), disabled: true }), off);
  const pressDup = link(fiber(11, Pressable, { onPress: () => calls.push(['dup']) }), dupA, dupB);
  const root = link(fiber(3, null, null), pressGo, pressOff, pressDup, plain, list);
  const globals = {
    __REACT_DEVTOOLS_GLOBAL_HOOK__: { renderers: new Map([[1, {}]]), getFiberRoots: () => new Set([{ current: root }]) },
    nativeFabricUIManager: { dispatchCommand: (node, name, args) => commands.push([node.id, name, args]) },
  };
  return { globals, calls, commands };
}

test('tap calls the nearest onPress with an event-like object', () => {
  const { globals, calls } = app();
  const r = act(globals, { action: 'tap', testID: 'go' });
  assert.equal(r.ok, true);
  assert.equal(r.handler, 'Pressable');
  assert.deepEqual(calls, [['go', 'function']]);
});

test('tap refuses disabled, missing, handler-less and ambiguous targets', () => {
  const { globals, calls } = app();
  assert.match(act(globals, { action: 'tap', testID: 'off' }).error, /disabled/);
  assert.match(act(globals, { action: 'tap', testID: 'nope' }).error, /No element has testID "nope"/);
  assert.match(act(globals, { action: 'tap', testID: 'plain' }).error, /no onPress/);
  assert.match(act(globals, { action: 'tap', testID: 'dup' }).error, /2 mounted elements/);
  assert.equal(act(globals, { action: 'tap', testID: 'dup', index: 1 }).ok, true);
  assert.match(act(globals, { action: 'tap', testID: 'dup', index: 5 }).error, /out of range/);
  assert.deepEqual(calls, [['dup']]);
});

test('scroll sends the ScrollView its own commands', () => {
  const { globals, commands } = app();
  assert.equal(act(globals, { action: 'scroll', testID: 'list', y: 400 }).ok, true);
  assert.equal(act(globals, { action: 'scroll', testID: 'list', to: 'end', animated: true }).ok, true);
  assert.match(act(globals, { action: 'scroll', testID: 'go' }).error, /not a ScrollView/);
  assert.deepEqual(JSON.parse(JSON.stringify(commands)), [['list-node', 'scrollTo', [0, 400, false]], ['list-node', 'scrollToEnd', [true]]]);
});

test('no React, no Fabric and broken globals give errors, not exceptions', () => {
  assert.match(act({}, { action: 'tap', testID: 'go' }).error, /no React roots/);
  const { globals } = app();
  assert.match(act({ ...globals, nativeFabricUIManager: undefined }, { action: 'scroll', testID: 'list' }).error, /Fabric/);
  const hostile = { get __REACT_DEVTOOLS_GLOBAL_HOOK__() { throw new Error('boom'); } };
  assert.equal(act(hostile, { action: 'tap', testID: 'go' }).ok, false);
  assert.match(act(globals, { action: 'explode', testID: 'go' }).error, /unknown action/);
});

test('fuzz: any params and any fiber shapes return JSON and never throw', () => {
  const junk = fc.anything({ maxDepth: 3 });
  fc.assert(
    fc.property(junk, junk, junk, (params, props, type) => {
      const f = fiber(5, type, props);
      const root = link(fiber(3, null, null), f);
      f.return = root;
      const r = act({ __REACT_DEVTOOLS_GLOBAL_HOOK__: { renderers: new Map([[1, {}]]), getFiberRoots: () => new Set([{ current: root }]) } }, params);
      assert.equal(typeof r.ok, 'boolean');
    }),
    { numRuns: FUZZ ? 3000 : 200 },
  );
});

test('route reads the focused route path and every navigator from the navigation state', () => {
  // expo-router: a root stack whose first route is a tab navigator; Budgets pushed on top of tabs.
  const state = {
    type: 'stack', index: 1, key: 'stack-1',
    routes: [
      { name: '(tabs)', key: 'tabs-1', state: { type: 'tab', index: 0, key: 'tab-1', routes: [{ name: 'index', key: 'i-1' }, { name: 'cards', key: 'c-1' }] } },
      { name: 'budgets', key: 'b-1', params: { month: '2026-11' } },
    ],
  };
  const navigator = fiber(0, function NativeStackView() {}, { state, navigation: {}, descriptors: {} });
  const root = link(fiber(3, null, null), link(navigator, fiber(5, 'RCTView', { testID: 'budgets-screen' })));
  const r = act({ __REACT_DEVTOOLS_GLOBAL_HOOK__: { renderers: new Map([[1, {}]]), getFiberRoots: () => new Set([{ current: root }]) } }, { action: 'route' });
  assert.equal(r.ok, true);
  assert.deepEqual(r.focused, ['budgets']);
  assert.equal(r.navigators[0].type, 'stack');
  assert.deepEqual(r.navigators[0].routes.map((x) => x.name), ['(tabs)', 'budgets']);
  assert.deepEqual(r.navigators[0].routes[1].params, { month: '2026-11' });
  // Without a navigator: found false, not an error.
  const bare = act({ __REACT_DEVTOOLS_GLOBAL_HOOK__: { renderers: new Map([[1, {}]]), getFiberRoots: () => new Set([{ current: link(fiber(3, null, null), fiber(5, 'RCTView', {})) }]) } }, { action: 'route' });
  assert.equal(bare.found, false);
});
