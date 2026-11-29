'use strict';

// `touches` lines for elements that take drags (Gesture Handler pans, pinches, sliders). Pure.

const n = (v) => String(Math.round(v * 10) / 10);

/** "x past ±10, fails past y ±5": a pan's activation offsets in words. */
function offsetText(o) {
  if (!o) return '';
  const pair = (a, b) => (a !== undefined && b !== undefined && Math.abs(a + b) < 1e-6 ? `±${n(Math.abs(b))}` : [a, b].filter((v) => v !== undefined).map(n).join('/'));
  const parts = [];
  const ax = pair(o.activeOffsetXStart, o.activeOffsetXEnd), ay = pair(o.activeOffsetYStart, o.activeOffsetYEnd);
  const fx = pair(o.failOffsetXStart, o.failOffsetXEnd), fy = pair(o.failOffsetYStart, o.failOffsetYEnd);
  if (ax || ay) parts.push(`starts past ${[ax && `x ${ax}`, ay && `y ${ay}`].filter(Boolean).join(', ')}`);
  if (fx || fy) parts.push(`fails past ${[fx && `x ${fx}`, fy && `y ${fy}`].filter(Boolean).join(', ')}`);
  return parts.join(', ');
}

/** Each drag host as a line, with what it competes with. */
function dragLines(drags, { platform } = {}) {
  return (drags || []).map((d) => {
    const name = d.testID || (d.label ? `${d.label} (via ${d.type})` : d.type) || `#${d.tag}`;
    const o = d.offsets;
    const notes = [];
    const off = offsetText(o);
    if (off) notes.push(off);
    const horizontal = !o || o.activeOffsetXStart !== undefined || o.activeOffsetXEnd !== undefined || (o.activeOffsetYStart === undefined && o.activeOffsetYEnd === undefined);
    const vertical = !o || o.activeOffsetYStart !== undefined || o.activeOffsetYEnd !== undefined || (o.activeOffsetXStart === undefined && o.activeOffsetXEnd === undefined);
    const pan = (d.gestures || []).includes('pan');
    if (pan && d.inScrollView && vertical) notes.push(`competes with scroll view ${d.inScrollView} for vertical drags`);
    const area = d.hitRect || d.visibleRect;
    if (d.hitRect && d.visibleRect && d.hitRect.x - d.visibleRect.x >= 1) notes.push(`hitSlop leaves out the left ${n(d.hitRect.x - d.visibleRect.x)} pt`);
    if (pan && platform === 'ios' && horizontal && area && area.x < 20) notes.push('reaches the left edge: competes with the back swipe');
    return `${name} (${(d.gestures || []).join(', ')})${notes.length ? `: ${notes.join('; ')}` : ''}`;
  });
}

module.exports = { dragLines, offsetText };
