'use strict';

// Traced copies of Reanimated's interpolate / interpolateColor. The Babel plugin
// (@0xlek/ui-tree-query/babel) rewrites app calls to these in development and adds the call site
// as the label. They return exactly what Reanimated returns; while no recording captures
// interpolations the extra cost is one host-function call that returns immediately.

const { interpolate: reanimatedInterpolate, interpolateColor: reanimatedInterpolateColor } = require('react-native-reanimated');
require('./index');

const I = globalThis.__uitqTrace ? globalThis.__uitqTrace.interp : undefined;

function __uitqInterpolate(label, x, inputRange, outputRange, type) {
  'worklet';
  const y = reanimatedInterpolate(x, inputRange, outputRange, type);
  if (I !== undefined) I(label, x, inputRange, outputRange, y, type);
  return y;
}

function __uitqInterpolateColor(label, x, inputRange, outputRange, colorSpace, options) {
  'worklet';
  const y = reanimatedInterpolateColor(x, inputRange, outputRange, colorSpace, options);
  if (I !== undefined) I(label, x, inputRange, outputRange, y, 'clamp', colorSpace || 'RGB');
  return y;
}

module.exports = { __uitqInterpolate, __uitqInterpolateColor };
