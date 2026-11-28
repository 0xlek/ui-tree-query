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

/** The first frame per testID from a measure result: native screen frame, else React's on-screen box. */
function appFrames(measureResult) {
  const frames = new Map();
  const joined = measureResult && Array.isArray(measureResult.joined) ? measureResult.joined : [];
  for (const j of joined) {
    if (!j || typeof j.testID !== 'string' || frames.has(j.testID)) continue;
    const f = (j.native && j.native.screenFrame) || (j.react && (j.react.screenLayout || j.react.box));
    if (f && [f.x, f.y, f.w, f.h].every(fin)) frames.set(j.testID, { rect: f, status: j.status });
  }
  return frames;
}

/**
 * Rows of {id, ref, app, delta, status: ok|off|missing}. `align` shifts the reference so that element's
 * origin matches the app (absorbs safe-area and header offsets); `check` limits the compared fields.
 */
function compare(reference, frames, { tolerance = 1, align, check = 'xywh' } = {}) {
  let dx = 0;
  let dy = 0;
  if (align) {
    const a = frames.get(align);
    const r = reference.get(align);
    if (!a || !r) throw new Error(`--align "${align}" must be in both the reference and the app`);
    dx = a.rect.x - r.x;
    dy = a.rect.y - r.y;
  }
  const rows = [];
  for (const [id, r0] of reference) {
    const ref = { x: r0.x + dx, y: r0.y + dy, w: r0.w, h: r0.h };
    const a = frames.get(id);
    if (!a) {
      rows.push({ id, ref, app: null, delta: null, status: 'missing' });
      continue;
    }
    const delta = {};
    let off = false;
    for (const k of ['x', 'y', 'w', 'h']) {
      delta[k] = Math.round((a.rect[k] - ref[k]) * 10) / 10;
      if (check.includes(k) && Math.abs(a.rect[k] - ref[k]) > tolerance) off = true;
    }
    rows.push({ id, ref, app: a.rect, appStatus: a.status, delta, status: off ? 'off' : 'ok' });
  }
  return { rows, offset: { x: dx, y: dy }, tolerance, check };
}

module.exports = { parseReference, appFrames, compare };
