'use strict';

// When navigation has settled: the route and the screens' positions stopped changing and no screen
// is animating. Pure, for the CLI and its tests.

/** One comparable sample from a `route` and a `screens` reply. */
function sample(route, screens) {
  const r = (route && route.result) || {};
  const list = ((screens && screens.result && screens.result.screens) || []).map((s) => ({
    tag: s.tag, f: s.frame && [s.frame.x, s.frame.y, s.frame.w, s.frame.h].map((v) => Math.round(v * 2) / 2).join(','), a: Math.round((s.alpha ?? 1) * 100),
  }));
  return {
    key: JSON.stringify([r.focused || null, list]),
    animating: ((screens && screens.result && screens.result.screens) || []).some((s) => s.animating),
    focused: r.focused || null,
  };
}

/** Settled once the last `need` samples are the same and none of them is animating. */
function settled(samples, need = 3) {
  if (samples.length < need) return false;
  const last = samples.slice(-need);
  return last.every((s) => s.key === last[0].key && !s.animating);
}

function routeText(focused) {
  return focused && focused.length ? focused.join(' › ') : '(no navigator found)';
}

module.exports = { sample, settled, routeText };
