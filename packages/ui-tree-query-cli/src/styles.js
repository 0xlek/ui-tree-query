'use strict';

// Style helpers for the CLI: flattening the core's style blocks for display, perceptual color
// distance, and comparing app styles with design reference styles. Pure functions.

const fin = (v) => typeof v === 'number' && Number.isFinite(v);
const obj = (v) => (v && typeof v === 'object' && !Array.isArray(v) ? v : null);

/** { "text.color": "#..", "radii.topLeft": 16, ... } from a nested style block (arrays kept whole). */
function flatten(block, prefix = '', out = {}) {
  const o = obj(block);
  if (!o) return out;
  for (const [k, v] of Object.entries(o)) {
    const key = prefix ? `${prefix}.${k}` : k;
    if (obj(v)) flatten(v, key, out);
    else out[key] = v;
  }
  return out;
}

function parseHex(s) {
  if (typeof s !== 'string' || !/^#[0-9a-fA-F]{8}$/.test(s)) return null;
  const n = (i) => parseInt(s.slice(1 + i * 2, 3 + i * 2), 16);
  return { r: n(0), g: n(1), b: n(2), a: n(3) / 255 };
}

function lab({ r, g, b }) {
  const lin = (c) => {
    const v = c / 255;
    return v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4;
  };
  const [R, G, B] = [lin(r), lin(g), lin(b)];
  const X = (R * 0.4124 + G * 0.3576 + B * 0.1805) / 0.95047;
  const Y = R * 0.2126 + G * 0.7152 + B * 0.0722;
  const Z = (R * 0.0193 + G * 0.1192 + B * 0.9505) / 1.08883;
  const f = (t) => (t > 216 / 24389 ? Math.cbrt(t) : (24389 / 27 * t + 16) / 116);
  return { L: 116 * f(Y) - 16, a: 500 * (f(X) - f(Y)), b: 200 * (f(Y) - f(Z)) };
}

/**
 * Perceptual distance (CIE76 ΔE in Lab, about 2.3 is just noticeable) between two #RRGGBBAA colors,
 * with an alpha difference counted as 100 per unit; null when either is not a color.
 */
function deltaE(x, y) {
  const a = parseHex(x);
  const b = parseHex(y);
  if (!a || !b) return null;
  const p = lab(a);
  const q = lab(b);
  return Math.hypot(p.L - q.L, p.a - q.a, p.b - q.b) + Math.abs(a.a - b.a) * 100;
}

/** Properties compared against a design reference, with the tolerance each uses. */
const CHECKS = [
  ['backgroundColor', 'color'], ['opacity', 0.02],
  ['borderWidths.top', 0.5], ['borderWidths.right', 0.5], ['borderWidths.bottom', 0.5], ['borderWidths.left', 0.5],
  ['borderColors.top', 'color'], ['borderColors.right', 'color'], ['borderColors.bottom', 'color'], ['borderColors.left', 'color'],
  ['radii.topLeft', 0.5], ['radii.topRight', 0.5], ['radii.bottomRight', 0.5], ['radii.bottomLeft', 0.5],
  ['text.color', 'color'], ['text.fontSize', 0.5], ['text.fontWeight', 99], ['text.lineHeight', 0.5], ['text.letterSpacing', 0.1],
  ['svg.fill', 'color'], ['svg.stroke', 'color'], ['svg.strokeWidth', 0.5],
];

/**
 * The value the app shows for a property: rendered (native) when the platform reports it, else the
 * declared React value. Returns { value, source } or null.
 */
function appValue(node, prop) {
  const native = flatten(node && node.native);
  const react = flatten(node && node.react);
  if (prop in native) return { value: native[prop], source: 'native' };
  if (prop in react) return { value: react[prop], source: 'react' };
  // Text on a container (a tab, a button) is drawn by its first Text descendant.
  const dt = node && node.descendantText;
  if (dt && prop.startsWith('text.')) {
    const k = prop.slice(5);
    if (dt.native && k in dt.native) return { value: dt.native[k], source: 'native (child Text)' };
    if (dt.react && k in dt.react) return { value: dt.react[k], source: 'react (child Text)' };
  }
  // Borders and radii the app never set are 0, matching the design's computed "0px".
  if (/^(borderWidths|radii)\./.test(prop)) return { value: 0, source: 'default' };
  return null;
}

/**
 * Compares design reference styles ({id: style block in the same schema}) with the app's `styles`
 * nodes. Rows: {id, prop, ref, app, source, delta, status: ok|off|missing}.
 */
/** #RRGGBBAA with its alpha multiplied by `opacity` (what a plain view with that opacity shows). */
function withOpacity(hex, opacity) {
  const c = parseHex(hex);
  if (!c || !fin(opacity)) return hex;
  const a = Math.round(Math.max(0, Math.min(1, c.a * opacity)) * 255).toString(16).padStart(2, '0').toUpperCase();
  return hex.slice(0, 7).toUpperCase() + a;
}

function compareStyles(refStyles, nodes, { colorTolerance = 2.3, only } = {}) {
  const byId = new Map();
  for (const n of Array.isArray(nodes) ? nodes : []) if (n && typeof n.testID === 'string' && !byId.has(n.testID)) byId.set(n.testID, n);
  const rows = [];
  for (const [id, block] of Object.entries(obj(refStyles) || {})) {
    if (only && !only(id)) continue;
    const ref = flatten(block);
    const node = byId.get(id);
    for (const [prop, tol] of CHECKS) {
      if (!(prop in ref)) continue;
      if (!node) {
        rows.push({ id, prop, ref: ref[prop], app: null, source: null, delta: null, status: 'missing' });
        continue;
      }
      const got = appValue(node, prop);
      if (!got) {
        // Text props only apply where the app draws text; a missing color on a container is not an error.
        if (prop.startsWith('text.') || prop.startsWith('svg.')) continue;
        if (prop === 'backgroundColor' && parseHex(ref[prop]) && parseHex(ref[prop]).a === 0) continue;
        rows.push({ id, prop, ref: ref[prop], app: null, source: null, delta: null, status: 'off' });
        continue;
      }
      let delta;
      let off;
      let note;
      // A background drawn at reduced opacity looks like the same color with that alpha: compare what
      // shows, so #0E1726 at opacity 0.4 matches a design's #0E172666.
      const opacityOf = (o) => (fin(o) ? o : 1);
      const refOpacity = opacityOf(ref.opacity);
      const appOpacity = opacityOf((appValue(node, 'opacity') || {}).value);
      const plain = !(node.descendantText || flatten(node.native)['text.color'] || flatten(node.native)['svg.fill']);
      if (tol === 'color') {
        delta = deltaE(ref[prop], got.value);
        off = delta === null ? ref[prop] !== got.value : delta > colorTolerance;
        if (off && prop === 'backgroundColor' && (refOpacity !== 1 || appOpacity !== 1)) {
          const shown = deltaE(withOpacity(ref[prop], refOpacity), withOpacity(got.value, appOpacity));
          if (shown !== null && shown <= colorTolerance) {
            off = false;
            delta = shown;
            note = `same after opacity (app ${appOpacity}, design ${refOpacity})`;
          }
        }
      } else if (prop === 'opacity' && plain && fin(got.value) && fin(ref[prop]) && Math.abs(got.value - ref[prop]) > tol &&
                 parseHex(ref.backgroundColor) && parseHex((appValue(node, 'backgroundColor') || {}).value) &&
                 deltaE(withOpacity(ref.backgroundColor, ref[prop]), withOpacity(appValue(node, 'backgroundColor').value, got.value)) <= colorTolerance) {
        // Opacity on a view that only draws its background is the background's alpha.
        delta = Math.round((got.value - ref[prop]) * 100) / 100;
        off = false;
        note = 'folded into the background color, which matches';
      } else {
        delta = fin(ref[prop]) && fin(got.value) ? Math.round((got.value - ref[prop]) * 100) / 100 : null;
        off = delta === null ? ref[prop] !== got.value : Math.abs(delta) > tol;
      }
      rows.push({ id, prop, ref: ref[prop], app: got.value, source: got.source, delta: delta === null ? null : Math.round(delta * 100) / 100, status: off ? 'off' : 'ok', ...(note ? { note } : {}) });
    }
  }
  return rows;
}

module.exports = { flatten, deltaE, compareStyles, appValue, parseHex, withOpacity, CHECKS };
