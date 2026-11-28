'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const babel = require('@babel/core');
const plugin = require('../../babel');

const NOOP = path.dirname(require.resolve('@0xlek/uitq-noop/package.json'));

const run = (code, { caller, opts = {}, filename = '/app/src/Screen.tsx' } = {}) =>
  babel.transformSync(code, { filename, root: '/app', babelrc: false, configFile: false, caller, plugins: [[plugin, opts]] }).code;

test('the noop package has the real API, every function doing nothing', () => {
  globalThis.__DEV__ = true;
  const real = require('../../js/index.js').trace;
  const noop = require('@0xlek/uitq-noop').trace;
  assert.deepEqual(Object.keys(noop).sort(), Object.keys(real).sort());
  for (const k of Object.keys(real)) assert.equal(typeof noop[k], typeof real[k], k);
  assert.equal(noop.installed, false);
  const style = { opacity: 1 };
  assert.equal(noop.style('t', 'id', style), style, 'style passes the style through');
  assert.equal(noop.active(), false);
  assert.equal(noop.start('t'), -1);
  assert.equal(typeof noop.animated('t', 'v', { addListener() {}, removeListener() {} }), 'function');
  assert.ok(Object.isFrozen(noop));
});

test('the noop types are the real types', () => {
  assert.equal(fs.readFileSync(path.join(NOOP, 'js/index.d.ts'), 'utf8'), fs.readFileSync(path.join(__dirname, '../../js/index.d.ts'), 'utf8'));
});

test('production bundles import the noop package everywhere; development keeps the real one', () => {
  const src = [
    "import { trace } from '@0xlek/ui-tree-query';",
    "export { trace as t } from '@0xlek/ui-tree-query/js';",
    "export * from '@0xlek/ui-tree-query/js/index.js';",
    "const r = require('@0xlek/ui-tree-query/js/reanimated');",
    "const lazy = import('@0xlek/ui-tree-query');",
    "import other from '@0xlek/ui-tree-query-cli';",
    "import plugin from '@0xlek/ui-tree-query/app.plugin';",
  ].join('\n');
  const prod = run(src, { caller: { name: 'metro', isDev: false } });
  const index = path.join(NOOP, 'js/index.js');
  const rean = path.join(NOOP, 'js/reanimated.js');
  assert.equal(prod.split(index).length - 1, 4, prod);
  assert.equal(prod.split(rean).length - 1, 1, prod);
  assert.match(prod, /["']@0xlek\/ui-tree-query-cli["']/, 'other packages are untouched');
  assert.match(prod, /["']@0xlek\/ui-tree-query\/app.plugin["']/, 'non-runtime entry points are untouched');
  assert.doesNotMatch(prod, /from ["']@0xlek\/ui-tree-query["']/);
  // node_modules too: a library that uses the real package gets the noop in production.
  assert.match(run(src, { caller: { name: 'metro', isDev: false }, filename: '/app/node_modules/lib/index.js' }), new RegExp(index.replace(/[.*+?^${}()|[\]\\/]/g, '\\$&')));
  const dev = run(src, { caller: { name: 'metro', isDev: true } });
  assert.match(dev, /from ["']@0xlek\/ui-tree-query["']/);
  assert.doesNotMatch(dev, /uitq-noop/);
  // An explicit option wins over the caller.
  assert.doesNotMatch(run(src, { caller: { name: 'metro', isDev: false }, opts: { enabled: true } }), /uitq-noop/);
});

test('without a caller, NODE_ENV production selects the noop package', () => {
  const was = process.env.NODE_ENV;
  process.env.NODE_ENV = 'production';
  try {
    assert.match(run("import { trace } from '@0xlek/ui-tree-query';"), /uitq-noop/);
  } finally {
    process.env.NODE_ENV = was;
  }
});
