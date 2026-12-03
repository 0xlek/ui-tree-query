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

const pct = (v) => `${Math.round(v * 100)}%`;

function overlap(a, b) {
  if (!a || !b) return 0;
  const w = Math.min(a.x + a.w, b.x + b.w) - Math.max(a.x, b.x);
  const h = Math.min(a.y + a.h, b.y + b.h) - Math.max(a.y, b.y);
  return w > 0 && h > 0 && a.w > 0 && a.h > 0 ? (w * h) / (a.w * a.h) : 0;
}

/**
 * What the picture of a node will say about how the user sees it: what is drawn over it (from the
 * coverage the app measured, translucent covers too), the keyboard over it, a clip.
 */
function note(n, alone, keyboard) {
  const parts = [];
  const c = n.coveredBy;
  const kinds = c ? [['opaque', c.opaque], ['translucent', c.translucent], ['unknown: a view whose pixels cannot be judged', c.unknown]]
    .filter(([, v]) => v >= 0.01) : [];
  if (n.status === 'covered' || kinds.length) {
    // Named after what hides it most: the largest opaque cover when there is one, else the largest cover.
    const list = c && Array.isArray(c.by) ? c.by : [];
    const pool = c && c.opaque >= 0.01 && list.some((b) => b.opaque) ? list.filter((b) => b.opaque) : list;
    const by = [...pool].sort((a, b) => (b.share || 0) - (a.share || 0))[0] || null;
    parts.push(`covered by ${coverName(by)}${kinds.length ? ` (${kinds.map(([k, v]) => `${pct(Math.min(1, v))} ${k}`).join(', ')})` : ''}`);
  }
  const usable = (r) => rectOf(r) && r.w > 0 && r.h > 0 ? r : null;
  const frame = n.native && (usable(n.native.screenVisibleRect) || usable(n.native.screenFrame));
  // The keyboard's share of what is on screen of it (a "keyboard" status can also be a frame that only touches it).
  const kb = overlap(frame, keyboard);
  if (kb >= 0.01) parts.push(`under the keyboard (${pct(kb)} of it)`);
  else if (n.status === 'keyboard') parts.push('under the keyboard');
  if (n.status === 'clipped') parts.push('partly clipped by a parent');
  if (alone) {
    // Its own status too when that is not already said (offscreen, hidden by a scroll, …).
    const said = ['visible', 'covered', 'clipped', 'keyboard'];
    if (n.status && !said.includes(n.status)) parts.unshift(n.status);
    return parts.length ? `on screen it is ${parts.join(', ')}; drawn alone here` : '';
  }
  if (!parts.length) return '';
  const said = parts.join(', ');
  const tail = kb >= 0.01 || n.status === 'keyboard' ? ': the picture shows the app under the keyboard (the system draws it; it is not in the picture)' : ': the picture shows that';
  return `${said.charAt(0).toUpperCase()}${said.slice(1)}${n.status === 'clipped' && parts.length === 1 ? ': the picture shows the visible part' : tail}`;
}

function rectOf(r) {
  return r && [r.x, r.y, r.w, r.h].every(Number.isFinite) ? r : null;
}

/**
 * The pictures to take: [{node, name, params} | {node, name, skip}]. `index` picks one match;
 * `pad` widens a seen picture by that many pt/dp on each side.
 */
function plan(nodes, { alone = false, pad = 0, index, keyboard } = {}) {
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
      return { node: n, name, params: { tag: n.tag }, note: note(n, true, keyboard) };
    }
    const native = n.native || {};
    // What the user sees of it: the visible part when a parent clips it.
    const frame = rectOf(native.screenVisibleRect) && native.screenVisibleRect.w > 0 && native.screenVisibleRect.h > 0
      ? native.screenVisibleRect : rectOf(native.screenFrame) || rectOf(n.react && n.react.screenLayout);
    if (!frame || frame.w <= 0 || frame.h <= 0) return { node: n, name, skip: 'no frame on screen' };
    const rect = { x: frame.x - pad, y: frame.y - pad, w: frame.w + 2 * pad, h: frame.h + 2 * pad };
    return { node: n, name, params: { rect }, note: note(n, false, keyboard), index: i };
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
