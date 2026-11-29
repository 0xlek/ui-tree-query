'use strict';

// Trace recorder: debug-only helpers that record values over time (animation progress, worklet
// styles, gesture positions, anything) into the native C++ recorder, read back with `uitq trace`.
//
// Every function is a JSI host function, callable from the JS thread and from worklets on the UI
// thread. A call costs a clock read and a copy into a preallocated buffer; it does nothing at all
// when no recording with that tag is running. Analysis happens only when the recording is dumped.
// In release builds (and without the native module) every function is a no-op worklet.

const NOOP_HANDLE = -1;

function noop() {
  'worklet';
  return NOOP_HANDLE;
}
function passStyle(_tag, _id, style) {
  'worklet';
  return style;
}
function inactive() {
  'worklet';
  return false;
}

function native() {
  if (typeof __DEV__ !== 'undefined' && !__DEV__) return undefined;
  if (globalThis.__uitqTrace) return globalThis.__uitqTrace;
  try {
    const { requireOptionalNativeModule } = require('expo-modules-core');
    const mod = requireOptionalNativeModule('UiTreeQuery');
    if (mod && typeof mod.installTrace === 'function') mod.installTrace();
  } catch (e) {
    // Expo Go or a build without the module: the API stays a no-op.
  }
  return globalThis.__uitqTrace;
}

const T = native();

/**
 * Records an Animated.Value / Animated.ValueXY as JS sees it. Each value is stamped when the JS thread
 * handles the listener, so it lags while JS is busy, and a native-driver animation only reaches JS
 * through this listener after the fact: for what is drawn, watch the view (`trace.watch`), which the
 * native sampler reads on every frame.
 */
function animated(tag, name, value) {
  if (!T || !value || typeof value.addListener !== 'function') return () => {};
  // Listeners get {value} (Animated.Value) or {x, y} (Animated.ValueXY). A plain number takes the
  // recorder's fast path (no property enumeration); nothing is done while no recording runs.
  const id = value.addListener((v) => {
    if (!T.active()) return;
    T.log(tag, name, v && typeof v.value === 'number' ? v.value : v);
  });
  return () => value.removeListener(id);
}

const trace = Object.freeze({
  /** Whether the native recorder is installed. */
  installed: !!T,
  /** start(tag, {max, capacity, keep, interpolations, watch}) -> handle. Idempotent while running. */
  start: T ? T.start : noop,
  /** stop(tag?) stops one recording, or all of them. */
  stop: T ? T.stop : noop,
  /** mark(tagOrHandle, name, payload?) records a named event. */
  mark: T ? T.mark : noop,
  /** log(tagOrHandle, name, value | object) records numbers, strings, booleans or a flat/nested object. */
  log: T ? T.log : noop,
  /** style(tagOrHandle, id, style) -> style: records the style a useAnimatedStyle updater returns. */
  style: T ? T.style : passStyle,
  /** watch(tagOrHandle, testIDs, props?) samples the rendered views on every frame natively. */
  watch: T ? T.watch : noop,
  /** handle(tag) -> number, for the fastest calls (skips the tag lookup). */
  handle: T ? T.handle : noop,
  /** active() -> true while any recording runs. */
  active: T ? T.active : inactive,
  animated,
});

module.exports = { trace };
