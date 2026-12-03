'use strict';

// `uitq screenshot --testID`: one picture per matching element. Two kinds:
//   seen  (default): the screen cropped to the element, as the user sees it (whatever covers it too);
//   alone (--alone): the element's own native view drawn by itself, its exact pixels, transparent around.
// Planned here from `measure`'s nodes; the app captures each (Screenshot.swift / Screenshot.kt).

const path = require('path');

const NOT_ON_SCREEN = {
  offscreen: 'not on screen (scrolled away): scroll it into view first',
  hidden: 'hidden (display none, or an ancestor hides it)',
  invisible: 'invisible (opacity 0)',
  'zero-size': 'zero-size: nothing to show',
  detached: 'not attached to the screen',
};

function coverName(by) {
  const d = by || {};
  return d.testID ? `"${d.testID}"` : d.owner || d.type || d.cls || 'another view';
}

/** What the picture of a node will say about how the user sees it. */
function note(n, alone) {
  const s = n.status;
  if (s === 'covered') {
    const by = n.coveredBy && Array.isArray(n.coveredBy.by) && n.coveredBy.by[0];
    return alone ? `on screen it is covered by ${coverName(by)}; drawn alone here` : `covered by ${coverName(by)}: the picture shows that`;
  }
  if (s === 'clipped') return alone ? 'on screen part of it is clipped; drawn whole here' : 'partly clipped by a parent: the picture shows the visible part';
  if (s === 'keyboard') {
    return alone ? 'on screen the keyboard covers it; drawn alone here'
      : 'under the keyboard: it covers it on screen, but the keyboard is drawn by the system and is not in the picture (it shows the app under it)';
  }
  if (alone && s && s !== 'visible') return `on screen it is ${s}; drawn alone here`;
  return '';
}

function rectOf(r) {
  return r && [r.x, r.y, r.w, r.h].every(Number.isFinite) ? r : null;
}

/**
 * The pictures to take: [{node, name, params} | {node, name, skip}]. `index` picks one match;
 * `pad` widens a seen picture by that many pt/dp on each side.
 */
function plan(nodes, { alone = false, pad = 0, index } = {}) {
  let list = nodes;
  if (index !== undefined) list = nodes[index] ? [nodes[index]] : [];
  // File names, unique without regard to case (macOS file systems): item, item-2, …
  const used = new Set();
  const unique = (base) => {
    for (let k = 1; ; k++) {
      const name = k === 1 ? base : `${base}-${k}`;
      if (!used.has(name.toLowerCase())) {
        used.add(name.toLowerCase());
        return name;
      }
    }
  };
  return list.map((n, i) => {
    const name = unique(String(n.testID || n.type || `node-${n.tag}`).replace(/[^A-Za-z0-9._-]+/g, '_'));
    const why = NOT_ON_SCREEN[n.status];
    if (why && !alone) return { node: n, name, skip: why };
    if (alone) {
      if (!n.native || !Number.isInteger(n.tag) || n.status === 'flattened') {
        return { node: n, name, skip: 'flattened into its parent: it has no native view of its own to draw (the seen picture works)' };
      }
      // Drawn alone, a hidden or fully transparent view is an empty picture.
      if (['detached', 'zero-size', 'hidden', 'invisible'].includes(n.status)) return { node: n, name, skip: why };
      return { node: n, name, params: { tag: n.tag }, note: note(n, true) };
    }
    const native = n.native || {};
    // What the user sees of it: the visible part when a parent clips it.
    const frame = rectOf(native.screenVisibleRect) && native.screenVisibleRect.w > 0 && native.screenVisibleRect.h > 0
      ? native.screenVisibleRect : rectOf(native.screenFrame) || rectOf(n.react && n.react.screenLayout);
    if (!frame || frame.w <= 0 || frame.h <= 0) return { node: n, name, skip: 'no frame on screen' };
    const rect = { x: frame.x - pad, y: frame.y - pad, w: frame.w + 2 * pad, h: frame.h + 2 * pad };
    return { node: n, name, params: { rect }, note: note(n, false), index: i };
  });
}

/** Whether -o names one file (not a directory): it has an extension, and is not an existing directory. */
function namesFile(out, fs = require('fs')) {
  if (!out || out.endsWith('/') || !path.extname(out)) return false;
  try {
    return !fs.statSync(out).isDirectory();
  } catch {
    return true;
  }
}

/** Where each picture goes: -o file for one, -o dir/ (or the current directory) for several. */
function fileFor(out, name, ext, oneFile) {
  if (oneFile) return path.resolve(out);
  return path.resolve(out || '.', `${name}.${ext}`);
}

module.exports = { plan, fileFor, namesFile, note };
