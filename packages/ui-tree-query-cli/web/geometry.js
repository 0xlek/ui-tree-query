// Pure geometry for the screen renderer: no DOM, no canvas. All coordinates are device screen
// units (iOS pt / Android dp), exactly as the app reports them. Loaded by the page as
// window.UitqGeometry and by the tests through require().
(function (root, factory) {
  if (typeof module === 'object' && module.exports) module.exports = factory();
  else root.UitqGeometry = factory();
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';

  const fin = (v) => typeof v === 'number' && Number.isFinite(v);
  const obj = (v) => (v && typeof v === 'object' && !Array.isArray(v) ? v : {});
  const arr = (v) => (Array.isArray(v) ? v : []);

  /** A {x,y,w,h} rect with finite numbers and non-negative size, or null. */
  function rect(r) {
    const o = obj(r);
    if (!fin(o.x) || !fin(o.y) || !fin(o.w) || !fin(o.h) || o.w < 0 || o.h < 0) return null;
    return { x: o.x, y: o.y, w: o.w, h: o.h };
  }

  function intersect(a, b) {
    if (!a || !b) return null;
    const x = Math.max(a.x, b.x);
    const y = Math.max(a.y, b.y);
    const r = Math.min(a.x + a.w, b.x + b.w);
    const btm = Math.min(a.y + a.h, b.y + b.h);
    return r > x && btm > y ? { x, y, w: r - x, h: btm - y } : null;
  }

  function unite(a, b) {
    if (!a) return b;
    if (!b) return a;
    const x = Math.min(a.x, b.x);
    const y = Math.min(a.y, b.y);
    return { x, y, w: Math.max(a.x + a.w, b.x + b.w) - x, h: Math.max(a.y + a.h, b.y + b.h) - y };
  }

  function contains(r, x, y) {
    return !!r && x >= r.x && y >= r.y && x <= r.x + r.w && y <= r.y + r.h;
  }

  /** Parses #RRGGBBAA (both platforms report this order) into an rgba() string, or null. */
  function color(hex) {
    if (typeof hex !== 'string' || !/^#[0-9a-fA-F]{8}$/.test(hex)) return null;
    const n = (i) => parseInt(hex.slice(1 + i * 2, 3 + i * 2), 16);
    const a = n(3) / 255;
    return a < 0.004 ? null : `rgba(${n(0)},${n(1)},${n(2)},${Math.round(a * 1000) / 1000})`;
  }

  /** Rounds for display: at most one decimal, no trailing ".0". */
  function num(v) {
    return fin(v) ? String(Math.round(v * 10) / 10) : '—';
  }

  /**
   * Flattens the native tree into drawable nodes in paint order. Each node gets:
   * - clip: the region it can paint into when the screen is shown as-is (every clipping ancestor);
   * - revealClip: the same, except scroll views do not clip, so off-screen scroll content is visible.
   */
  function flatten(native, { maxNodes = 20000 } = {}) {
    const nodes = [];
    const seen = new Set();
    const stack = [];
    const windows = arr(obj(native).windows);
    for (let i = windows.length - 1; i >= 0; i--) stack.push({ n: windows[i], depth: 0, clip: null, revealClip: null, parent: -1, hidden: false });
    while (stack.length && nodes.length < maxNodes) {
      const { n, depth, clip, revealClip, parent, hidden } = stack.pop();
      if (!n || typeof n !== 'object' || seen.has(n)) continue;
      seen.add(n);
      const frame = rect(n.screenFrame) || rect(n.frame);
      const selfHidden = hidden || n.hidden === true || !(fin(n.alpha) ? n.alpha >= 0.01 : true);
      const tm = obj(n.textMetrics);
      const node = {
        index: nodes.length,
        parent,
        depth,
        tag: Number.isInteger(n.tag) ? n.tag : null,
        cls: typeof n.cls === 'string' ? n.cls : '',
        testID: typeof n.testID === 'string' ? n.testID : null,
        label: typeof n.label === 'string' ? n.label : null,
        frame,
        visible: rect(n.screenVisibleRect),
        hidden: selfHidden,
        alpha: fin(n.alpha) ? Math.max(0, Math.min(1, n.alpha)) : 1,
        background: color(n.backgroundColor),
        cornerRadius: fin(n.cornerRadius) ? n.cornerRadius : 0,
        borderWidth: fin(n.borderWidth) ? n.borderWidth : 0,
        clips: n.clips === true,
        scroll: n.scroll === true,
        contentSize: rect({ x: 0, y: 0, ...obj(n.contentSize) }),
        contentOffset: { x: fin(obj(n.contentOffset).x) ? n.contentOffset.x : 0, y: fin(obj(n.contentOffset).y) ? n.contentOffset.y : 0 },
        text: typeof tm.text === 'string' ? tm.text : null,
        textFrame: rect(tm.textFrame),
        truncated: tm.truncated === true,
        clip,
        revealClip,
      };
      nodes.push(node);
      const childClip = node.clips && frame ? (clip ? intersect(clip, frame) : frame) || { x: 0, y: 0, w: 0, h: 0 } : clip;
      // Revealing restarts clipping at each scroll view: its content is bounded only by clipping views
      // inside it, not by the scroll view, its wrappers or the screen above it.
      const childReveal = node.scroll
        ? null
        : node.clips && frame ? (revealClip ? intersect(revealClip, frame) : frame) || { x: 0, y: 0, w: 0, h: 0 } : revealClip;
      const kids = arr(n.children);
      for (let i = kids.length - 1; i >= 0; i--) {
        stack.push({ n: kids[i], depth: depth + 1, clip: childClip, revealClip: childReveal, parent: node.index, hidden: selfHidden });
      }
    }
    return nodes;
  }

  /** Viewport and full content extent of every scroll view, in screen units. */
  function scrollViews(nodes) {
    return nodes.filter((n) => n.scroll && n.frame).map((n) => {
      const size = n.contentSize || { w: n.frame.w, h: n.frame.h };
      const content = { x: n.frame.x - n.contentOffset.x, y: n.frame.y - n.contentOffset.y, w: Math.max(size.w, n.frame.w), h: Math.max(size.h, n.frame.h) };
      // Extreme but finite inputs can still overflow to infinity; fall back to the viewport.
      return {
        node: n,
        viewport: n.frame,
        content: Object.values(content).every(fin) ? content : { ...n.frame },
        offset: n.contentOffset,
        size,
      };
    });
  }

  /** The area to draw: the screen, plus all scroll content when off-screen content is revealed. */
  function world(screen, nodes, reveal) {
    const o = obj(screen);
    let w = rect({ x: 0, y: 0, w: o.w, h: o.h });
    if (!w || w.w <= 0 || w.h <= 0) w = { x: 0, y: 0, w: 1, h: 1 };
    if (!reveal) return w;
    const sw = w.w;
    const sh = w.h;
    for (const s of scrollViews(nodes)) w = unite(w, s.content);
    // Keep pathological content sizes from producing an unusable canvas.
    const limit = 50;
    const out = {
      x: Math.max(w.x, -sw * limit),
      y: Math.max(w.y, -sh * limit),
      w: Math.min(w.w, sw * limit * 2),
      h: Math.min(w.h, sh * limit * 2),
    };
    // Sums of extreme finite values can overflow; anything unusable falls back to the screen.
    const usable = (r) => Object.values(r).every(fin) && r.w > 0 && r.h > 0;
    if (usable(out)) return out;
    const plain = { x: 0, y: 0, w: sw, h: sh };
    return usable(plain) ? plain : { x: 0, y: 0, w: 1, h: 1 };
  }

  /**
   * Maps world units to canvas CSS pixels. mode "fit" scales the world into maxWidth x maxHeight;
   * a number is an exact zoom where 1 means one CSS pixel per pt/dp (true size).
   */
  function transform(worldRect, mode, maxWidth, maxHeight) {
    const scale = typeof mode === 'number' && fin(mode) && mode > 0
      ? mode
      : Math.max(0.05, Math.min(maxWidth / worldRect.w, (fin(maxHeight) && maxHeight > 0 ? maxHeight : Infinity) / worldRect.h, 4));
    return {
      scale,
      width: Math.max(1, Math.round(worldRect.w * scale)),
      height: Math.max(1, Math.round(worldRect.h * scale)),
      toCanvas: (x, y) => [(x - worldRect.x) * scale, (y - worldRect.y) * scale],
      toWorld: (cx, cy) => [cx / scale + worldRect.x, cy / scale + worldRect.y],
    };
  }

  /** The smallest drawable node whose (clipped) area contains the point, preferring later paint order. */
  function hitTest(nodes, x, y, reveal, accept = () => true) {
    let best = null;
    for (const n of nodes) {
      if (n.hidden || !n.frame || !accept(n)) continue;
      const clip = reveal ? n.revealClip : n.clip;
      const area = clip ? intersect(clip, n.frame) : n.frame;
      if (!contains(area, x, y)) continue;
      const size = n.frame.w * n.frame.h;
      if (!best || size < best.size || (size === best.size && n.index > best.node.index)) best = { node: n, size };
    }
    return best ? best.node : null;
  }

  /** Greedy label placement: keeps candidates (in priority order) whose boxes do not overlap earlier ones. */
  function placeLabels(candidates, gap = 1) {
    const placed = [];
    for (const c of candidates) {
      const r = rect(c.box);
      if (!r) continue;
      const grown = { x: r.x - gap, y: r.y - gap, w: r.w + gap * 2, h: r.h + gap * 2 };
      if (placed.some((p) => intersect(p.box, grown))) continue;
      placed.push({ ...c, box: r });
    }
    return placed;
  }

  return { rect, intersect, unite, contains, color, num, flatten, scrollViews, world, transform, hitTest, placeLabels };
});
