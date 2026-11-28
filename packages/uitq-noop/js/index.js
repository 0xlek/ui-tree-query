'use strict';

// Production stand-in for @0xlek/ui-tree-query: the same exports, each doing nothing. The Babel
// plugin (@0xlek/ui-tree-query/babel) points imports of the real package here in production
// bundles, so debugging calls can stay in app code at almost no cost.

function noop() {
  'worklet';
  return -1;
}
function passStyle(_target, _id, style) {
  'worklet';
  return style;
}
function inactive() {
  'worklet';
  return false;
}
function animated() {
  return function stop() {};
}

const trace = Object.freeze({
  installed: false,
  start: noop,
  stop: noop,
  mark: noop,
  log: noop,
  style: passStyle,
  watch: noop,
  handle: noop,
  active: inactive,
  animated,
});

module.exports = { trace };
