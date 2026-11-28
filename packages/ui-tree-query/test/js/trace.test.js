'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const babel = require('@babel/core');
const plugin = require('../../babel');

const run = (code, filename = '/app/src/Sheet.tsx', opts = {}) =>
  babel.transformSync(code, { filename, root: '/app', babelrc: false, configFile: false, plugins: [[plugin, opts]] }).code;

test('babel plugin rewrites interpolate calls with the call site', () => {
  const out = run(`import { interpolate, interpolateColor as ic } from 'react-native-reanimated';
const a = () => { 'worklet'; return interpolate(x, [0, 1], [0, 10]); };
const b = ic(p, [0, 1], ['red', 'blue'], 'HSV');
const keep = interpolate;`);
  assert.match(out, /import \{ __uitqInterpolate as _uitqInterpolate, __uitqInterpolateColor as _uitqInterpolateColor \} from "@0xlek\/ui-tree-query\/js\/reanimated"/);
  assert.match(out, /_uitqInterpolate\("src\/Sheet\.tsx:2:37", x, \[0, 1\], \[0, 10\]\)/);
  assert.match(out, /_uitqInterpolateColor\("src\/Sheet\.tsx:3:11", p, \[0, 1\], \['red', 'blue'\], 'HSV'\)/);
  assert.match(out, /const keep = interpolate;/, 'non-call references keep the original');
});

test('babel plugin leaves other code alone', () => {
  const shadowed = `import { interpolate } from 'react-native-reanimated';
function f(interpolate) { return interpolate(1); }`;
  assert.doesNotMatch(run(shadowed), /_uitq/);
  assert.doesNotMatch(run(`import { interpolate } from 'other-lib'; interpolate(1, [0], [0]);`), /_uitq/);
  assert.doesNotMatch(run(`import { interpolate } from 'react-native-reanimated'; interpolate(1, [0, 1], [0, 1]);`, '/app/node_modules/x/a.js'), /_uitq/);
  assert.doesNotMatch(run(`import { interpolate } from 'react-native-reanimated'; interpolate(1, [0, 1], [0, 1]);`, undefined, { enabled: false }), /_uitq/);
  assert.doesNotMatch(run(`import type { interpolate } from 'react-native-reanimated';`.replace('import type', 'import')), /_uitq/);
});

test('trace is a set of no-ops without the native module', () => {
  delete globalThis.__uitqTrace;
  const { trace } = require('../../js/index');
  assert.equal(trace.installed, false);
  assert.equal(trace.start('t'), -1);
  assert.equal(trace.log('t', 'x', 1), -1);
  const style = { opacity: 1 };
  assert.equal(trace.style('t', 'id', style), style, 'style passes the object through');
  assert.equal(trace.active(), false);
  const remove = trace.animated('t', 'v', { addListener() { throw new Error('should not listen'); } });
  assert.equal(typeof remove, 'function');
  assert.ok(Object.isFrozen(trace));
});
