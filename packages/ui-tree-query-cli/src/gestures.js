'use strict';

// Turns what a person does (taps, swipes along points, continuous moves up and down, pinches) into
// gesture strokes for the app's native player: {strokes: [{points: [{t, x, y, ease?}]}]}, times in
// ms from the start, positions in screen pt/dp. Pure functions.

const fin = (v) => typeof v === 'number' && Number.isFinite(v);
const EASES = ['linear', 'ease-in', 'ease-out', 'ease-in-out'];
const r2 = (v) => Math.round(v * 100) / 100;

function point(text, flag) {
  const m = /^\s*(-?\d*\.?\d+)\s*,\s*(-?\d*\.?\d+)\s*$/.exec(text || '');
  if (!m) throw new Error(`${flag} must be x,y in pt/dp, e.g. 200,400`);
  return { x: Number(m[1]), y: Number(m[2]) };
}

function checkEase(ease) {
  if (ease !== undefined && !EASES.includes(ease)) throw new Error(`--ease must be one of ${EASES.join(', ')}`);
  return ease || 'linear';
}

/** One or more taps at a point: `taps` 2 is a double tap. */
function taps(at, { count = 1, interval = 120, hold = 60 } = {}) {
  if (!(count >= 1 && count <= 10)) throw new Error('--taps must be 1 to 10');
  const strokes = [];
  let t = 0;
  for (let i = 0; i < count; i++) {
    strokes.push({ points: [{ t, x: at.x, y: at.y }, { t: t + hold, x: at.x, y: at.y }] });
    t += hold + interval;
  }
  return { strokes };
}

/**
 * One finger along points: down at the first, through each, up at the last. `duration` is the time
 * of the whole path, shared by the segments in proportion to their length (constant speed), each
 * segment eased with `ease`. `release`: 'fling' lifts while moving (a scroll view keeps going);
 * 'hold' stops for `holdEnd` ms first (it stops where the finger stops). `holdStart` presses before moving.
 */
function path(points, { duration = 300, ease, release = 'fling', holdStart = 0, holdEnd = 150 } = {}) {
  if (points.length < 2) throw new Error('a swipe needs at least two points');
  if (!(duration > 0)) throw new Error('--duration must be more than 0 ms');
  if (!['fling', 'hold'].includes(release)) throw new Error('--release must be fling or hold');
  const e = checkEase(ease);
  const lengths = points.slice(1).map((p, i) => Math.hypot(p.x - points[i].x, p.y - points[i].y));
  const total = lengths.reduce((a, b) => a + b, 0);
  const out = [{ t: 0, x: points[0].x, y: points[0].y }];
  let t = holdStart;
  if (holdStart > 0) out.push({ t, x: points[0].x, y: points[0].y });
  for (let i = 1; i < points.length; i++) {
    t += total > 0 ? (duration * lengths[i - 1]) / total : duration / (points.length - 1);
    out.push({ t: r2(t), x: points[i].x, y: points[i].y, ease: e });
  }
  if (release === 'hold') {
    const last = points[points.length - 1];
    out.push({ t: r2(t + holdEnd), x: last.x, y: last.y });
  }
  return { strokes: [{ points: out }] };
}

/**
 * Continuous moves from a start point, without lifting: "up 50%, down 50%" (percent of the
 * element's size along that axis, or plain pt/dp), each taking `duration` ms with `ease`,
 * repeated `repeat` times, then released. Returns the stroke and the points it visits.
 */
function moves(start, text, rect, { repeat = 1, duration = 300, ease = 'ease-in-out', release = 'hold', holdStart = 0, holdEnd = 150 } = {}) {
  const steps = String(text || '').split(',').map((s) => s.trim()).filter(Boolean);
  if (!steps.length) throw new Error('--moves needs steps like "up 50%, down 50%"');
  if (!(repeat >= 1 && repeat <= 50)) throw new Error('--repeat must be 1 to 50');
  const e = checkEase(ease);
  const parsed = steps.map((s) => {
    const m = /^(up|down|left|right)\s+(-?\d*\.?\d+)(%?)$/i.exec(s);
    if (!m) throw new Error(`"${s}" is not a move: use up|down|left|right <amount>[%]`);
    const dir = m[1].toLowerCase();
    const along = dir === 'up' || dir === 'down' ? rect.h : rect.w;
    const amount = m[3] ? (Number(m[2]) / 100) * along : Number(m[2]);
    const sign = dir === 'up' || dir === 'left' ? -1 : 1;
    return dir === 'up' || dir === 'down' ? { dx: 0, dy: sign * amount } : { dx: sign * amount, dy: 0 };
  });
  const pts = [{ t: 0, x: start.x, y: start.y }];
  let t = holdStart;
  if (holdStart > 0) pts.push({ t, x: start.x, y: start.y });
  let { x, y } = start;
  for (let r = 0; r < repeat; r++) {
    for (const m of parsed) {
      x += m.dx;
      y += m.dy;
      t += duration;
      pts.push({ t: r2(t), x: r2(x), y: r2(y), ease: e });
    }
  }
  if (release === 'hold') pts.push({ t: r2(t + holdEnd), x: r2(x), y: r2(y) });
  else if (release !== 'fling') throw new Error('--release must be fling or hold');
  return { strokes: [{ points: pts }] };
}

/**
 * Two fingers around `center`, `span` apart (horizontal, turned by `rotateFrom`), moving to `span x
 * scale` apart and turning by `rotate` degrees over `duration`: scale > 1 spreads (zoom in), < 1 pinches.
 */
function pinch(center, { scale = 2, span = 120, rotate = 0, rotateFrom = 0, duration = 400, ease = 'ease-in-out', holdEnd = 100 } = {}) {
  if (!(scale > 0)) throw new Error('--scale must be more than 0');
  if (!(span > 0)) throw new Error('--span must be more than 0');
  const e = checkEase(ease);
  const rad = (d) => (d * Math.PI) / 180;
  const finger = (sign) => {
    const at = (r, a) => ({ x: r2(center.x + sign * (r / 2) * Math.cos(rad(a))), y: r2(center.y + sign * (r / 2) * Math.sin(rad(a))) });
    const a0 = at(span, rotateFrom);
    const a1 = at(span * scale, rotateFrom + rotate);
    return { points: [{ t: 0, ...a0 }, { t: duration, ...a1, ease: e }, { t: duration + holdEnd, ...a1 }] };
  };
  return { strokes: [finger(-1), finger(1)] };
}

function duration(g) {
  let end = 0;
  for (const s of g.strokes) for (const p of s.points) end = Math.max(end, p.t);
  return end;
}

module.exports = { point, taps, path, moves, pinch, duration, EASES };
