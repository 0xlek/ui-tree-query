'use strict';

// Production stand-ins for the traced interpolate / interpolateColor: plain Reanimated calls.

const { interpolate, interpolateColor } = require('react-native-reanimated');

function __uitqInterpolate(_label, x, inputRange, outputRange, type) {
  'worklet';
  return interpolate(x, inputRange, outputRange, type);
}

function __uitqInterpolateColor(_label, x, inputRange, outputRange, colorSpace, options) {
  'worklet';
  return interpolateColor(x, inputRange, outputRange, colorSpace, options);
}

module.exports = { __uitqInterpolate, __uitqInterpolateColor };
