'use strict';

// Compares the app's measured frames with reference rectangles (for example read from an HTML design
// with getBoundingClientRect). Pure: takes parsed JSON, returns rows; the CLI does the I/O.

const fin = (v) => typeof v === 'number' && Number.isFinite(v);

/** Accepts {ids:{id:rect}} or {id:rect}, where rect is [x,y,w,h] or {x,y,w,h}. Returns Map id -> rect. */
function parseReference(data) {
  if (!data || typeof data !== 'object' || Array.isArray(data)) throw new Error('Reference must be a JSON object of testID -> [x, y, w, h]');
  const src = data.ids && typeof data.ids === 'object' && !Array.isArray(data.ids) ? data.ids : data;
  const out = new Map();
  for (const [id, v] of Object.entries(src)) {
    const r = Array.isArray(v) ? { x: v[0], y: v[1], w: v[2], h: v[3] } : v && typeof v === 'object' ? { x: v.x, y: v.y, w: v.w ?? v.width, h: v.h ?? v.height } : null;
    if (!r || ![r.x, r.y, r.w, r.h].every(fin)) throw new Error(`Reference "${id}" is not [x, y, w, h] or {x, y, w, h}`);
    out.set(id, r);
  }
  if (!out.size) throw new Error('Reference has no rectangles');
  return out;
}

/** Optional {screen:{w,h}} in the reference file: the design's screen size, used by anchor "any". */
function referenceScreen(data) {
  const s = data && typeof data === 'object' ? data.screen : null;
  return s && fin(s.w) && s.w > 0 && fin(s.h) && s.h > 0 ? { w: s.w, h: s.h } : null;
}

/** Glob with * and ?, case-sensitive, like the app's testID filter. */
function glob(pattern) {
  // Same grammar as the app's matcher: * any run, ? one character (code point), the rest literal.
  let re = '';
  for (const ch of pattern) re += ch === '*' ? '.*' : ch === '?' ? '.' : ch.replace(/[.+?^${}()|[\]\\]/g, '\\$&');
  return new RegExp(`^${re}$`, 'su');
}

const SHOWN = new Set(['visible', 'clipped', 'covered', 'keyboard']);

/**
 * One frame per testID from a measure result: SVG geometry or native screen frame, else React's
 * on-screen box. Of several copies (an inactive tab, a screen under the top one), the first one shown.
 */
function appFrames(measureResult) {
  const frames = new Map();
  const joined = measureResult && Array.isArray(measureResult.joined) ? measureResult.joined : [];
  for (const j of joined) {
    if (!j || typeof j.testID !== 'string') continue;
    const had = frames.get(j.testID);
    if (had && (SHOWN.has(had.status) || !SHOWN.has(j.status))) continue;
    // A Text nested in another Text is drawn by its parent paragraph: its frame is the box of its run
    // in that paragraph (measured natively), and without that it has no frame of its own.
    if (j.textSpan && j.textSpan.screenFrame) {
      frames.set(j.testID, { rect: j.textSpan.screenFrame, status: j.status });
      continue;
    }
    if (j.status === 'flattened' || j.status === 'detached') {
      frames.set(j.testID, { rect: null, status: j.status });
      continue;
    }
    // SVG shapes use their geometry (no stroke, like SVG getBBox() and browser references); the view
    // frame differs per platform (iOS includes the stroke, Android does not).
    const f = (j.native && (j.native.geometry || j.native.screenFrame)) || (j.react && (j.react.screenLayout || j.react.box));
    if (f && [f.x, f.y, f.w, f.h].every(fin)) frames.set(j.testID, { rect: f, status: j.status });
  }
  return frames;
}

/**
 * Rows of {id, ref, app, delta, status: ok|off|missing|unmeasurable}. `align` shifts the reference so that element's
 * origin matches the app (absorbs safe-area and header offsets); `check` limits the compared fields.
 */
const inside = (a, b) => a.x >= b.x - 0.5 && a.y >= b.y - 0.5 && a.x + a.w <= b.x + b.w + 0.5 && a.y + a.h <= b.y + b.h + 0.5;

/** Optional {parents:{id: parentId}} in the reference file: the design's real nesting. */
function referenceParents(data) {
  const p = data && typeof data === 'object' && data.parents && typeof data.parents === 'object' && !Array.isArray(data.parents) ? data.parents : null;
  const out = new Map();
  if (p) for (const [k, v] of Object.entries(p)) if (typeof v === 'string' && v) out.set(k, v);
  return out;
}

/**
 * The element `id` sits in: its nearest usable ancestor from the reference's parent links when the
 * file has them, otherwise the smallest other reference rect that contains it.
 */
function containerOf(reference, id, usable = () => true, parents = new Map()) {
  if (parents.size) {
    const seen = new Set();
    for (let p = parents.get(id); p && !seen.has(p); p = parents.get(p)) {
      seen.add(p);
      if (reference.has(p) && usable(p)) return { id: p, c: reference.get(p) };
    }
    return null;
  }
  const r = reference.get(id);
  let best = null;
  for (const [cid, c] of reference) {
    if (cid === id || !usable(cid) || !inside(r, c) || (c.w === r.w && c.h === r.h && c.x === r.x && c.y === r.y)) continue;
    if (!best || c.w * c.h <= best.c.w * best.c.h) best = { id: cid, c };
  }
  return best;
}

function compare(reference, frames, { tolerance = 1, align, check = 'xywh', ignore = [], ignoreWithin = [], anchor = 'left', refScreen, appScreen, parents = new Map() } = {}) {
  const skip = ignore.map(glob);
  // --ignore-within: everything whose reference rect lies inside a matching element (the element too).
  const within = ignoreWithin.map(glob);
  const roots = [...reference].filter(([id]) => within.some((re) => re.test(id)));
  const under = (id, rid) => {
    if (!parents.size) return inside(reference.get(id), reference.get(rid));
    const seen = new Set();
    for (let p = parents.get(id); p && !seen.has(p); p = parents.get(p)) {
      if (p === rid) return true;
      seen.add(p);
    }
    return false;
  };
  const skipped = (id) => skip.some((re) => re.test(id)) || roots.some(([rid]) => rid === id || under(id, rid));
  // anchor "any": x also passes when the element keeps its distance from the screen's right edge or
  // centre, or its left / right / centre / proportional position inside its smallest containing
  // reference element, so a wider device does not flag right-aligned, centred or stretched layouts.
  const anyAnchor = anchor === 'any' && refScreen && appScreen;
  if (anchor === 'any' && !anyAnchor) throw new Error('--anchor any needs the screen size of the reference ({"screen":{"w":390,"h":844}} or --ref-width) and of the app');
  let dx = 0;
  let dy = 0;
  if (align) {
    const a = frames.get(align);
    const r = reference.get(align);
    if (!a || !r) throw new Error(`--align "${align}" must be in both the reference and the app`);
    if (!a.rect) throw new Error(`--align "${align}" is a nested Text without a frame of its own; align on another element`);
    dx = a.rect.x - r.x;
    dy = a.rect.y - r.y;
  }
  const rows = [];
  let ignored = 0;
  for (const [id, r0] of reference) {
    if (skipped(id)) {
      ignored++;
      continue;
    }
    const ref = { x: r0.x + dx, y: r0.y + dy, w: r0.w, h: r0.h };
    const a = frames.get(id);
    if (!a) {
      rows.push({ id, ref, app: null, delta: null, status: 'missing' });
      continue;
    }
    if (!a.rect) {
      rows.push({ id, ref, app: null, delta: null, status: 'unmeasurable', reason: 'nested Text: drawn inside its parent Text, no frame of its own' });
      continue;
    }
    const delta = {};
    let off = false;
    for (const k of ['x', 'y', 'w', 'h']) {
      delta[k] = Math.round((a.rect[k] - ref[k]) * 10) / 10;
      let bad = Math.abs(a.rect[k] - ref[k]) > tolerance;
      if (bad && k === 'x' && anyAnchor) {
        const e = a.rect;
        const tries = [
          (appScreen.w - e.x - e.w) - (refScreen.w - ref.x - ref.w),
          (e.x + e.w / 2 - appScreen.w / 2) - (ref.x + ref.w / 2 - refScreen.w / 2),
        ];
        const box = containerOf(reference, id, (cid) => frames.has(cid) && !!frames.get(cid).rect, parents);
        if (box) {
          const ca = frames.get(box.id).rect;
          const cr = { x: box.c.x + dx, w: box.c.w };
          tries.push(
            (e.x - ca.x) - (ref.x - cr.x),
            (ca.x + ca.w - e.x - e.w) - (cr.x + cr.w - ref.x - ref.w),
            (e.x + e.w / 2 - ca.x - ca.w / 2) - (ref.x + ref.w / 2 - cr.x - cr.w / 2),
            cr.w > 0 ? e.x - (ca.x + (ref.x - cr.x) * (ca.w / cr.w)) : Infinity,
          );
        }
        bad = tries.every((t) => !(Math.abs(t) <= tolerance));
      }
      if (check.includes(k) && bad) off = true;
    }
    rows.push({ id, ref, app: a.rect, appStatus: a.status, delta, status: off ? 'off' : 'ok' });
  }
  return { rows, offset: { x: dx, y: dy }, tolerance, check, anchor, ignored };
}

/**
 * --allow for fits/squeezed: "glob" or "glob=verdict", matched against a node's testID or text.
 * Returns { kept, allowed } so intended issues are counted rather than listed.
 */
function allowNodes(nodes, rules) {
  const parsed = rules.map((r) => {
    const i = r.lastIndexOf('=');
    return i > 0 ? { re: glob(r.slice(0, i)), verdict: r.slice(i + 1) } : { re: glob(r), verdict: null };
  });
  const kept = [];
  let allowed = 0;
  for (const n of Array.isArray(nodes) ? nodes : []) {
    const keys = [n && n.testID, n && n.text].filter((v) => typeof v === 'string');
    const ok = parsed.some((p) => keys.some((k) => p.re.test(k)) && (!p.verdict || p.verdict === (n && n.verdict)));
    if (ok) allowed++;
    else kept.push(n);
  }
  return { kept, allowed };
}

module.exports = { parseReference, referenceScreen, referenceParents, appFrames, compare, glob, containerOf, allowNodes };
