'use strict';

// Z-order and touch output: layers at a point, covered elements, touch conflicts, and the style
// changes a press causes. Pure functions over the app's replies.

const { flatten } = require('./styles');

const fin = (v) => typeof v === 'number' && Number.isFinite(v);
const pct = (v) => `${Math.round((v || 0) * 100)}%`;
const r1 = (v) => (fin(v) ? Math.round(v * 10) / 10 : v);
const rect = (r) => (r && fin(r.x) ? `${r1(r.x)},${r1(r.y)} ${r1(r.w)}×${r1(r.h)}` : '-');

function who(d) {
  if (!d) return '-';
  if (d.devOverlay) return String(d.devOverlay);
  const id = d.testID ? d.testID : d.label ? `${d.type || 'view'} around ${d.label}` : d.around ? `${d.type || 'view'} around ${d.around}` : d.near ? `${d.type || 'view'} near ${d.near}` : d.type || d.view || '?';
  const extra = [d.owner, d.testID && d.type].filter(Boolean);
  return extra.length ? `${id} (${extra.join(', ')})` : id;
}

/** `uitq layers`: the stack at a point and where a touch goes. */
/** React Native's native RedBox (a fatal native error, dev only) over the app: said in every view of it. */
function redBoxLines(r, c) {
  if (!r || !r.redBox) return [];
  const m = typeof r.redBox.message === 'string' && r.redBox.message ? `: ${r.redBox.message.replace(/[\u0000-\u001f\u007f-\u009f]/g, ' ')}` : '';
  return ['', c.red(`A React Native RedBox (a native error, dev only) is over the app${m}`)];
}

function layers(res, c) {
  const r = (res && res.result) || {};
  const lines = [`${res.device} · stack at ${r1(r.at && r.at.x)},${r1(r.at && r.at.y)}, top first`];
  for (let [i, v] of (r.stack || []).entries()) {
    const paint = v.opaque ? c.bold('opaque') : v.paints ? 'translucent' : c.dim('draws nothing');
    if (v.passThrough) v = { ...v, pointerEvents: 'passes touches through (native)' };
    const bits = [paint, `alpha ${v.alpha}`];
    if (v.background) bits.push(`background ${v.background}`);
    if (v.contents) bits.push('content');
    if (fin(v.z)) bits.push(`z ${v.z}`);
    if (v.pointerEvents) bits.push(`pointerEvents ${v.pointerEvents}`);
    bits.push(v.takesTouch ? c.green('takes touches') : c.dim('no touches'));
    lines.push(`  ${String(i + 1).padStart(2)}. ${c.cyan(who(v))} ${c.dim(`${v.view} #${v.order}`)}  ${rect(v.rect)}  ${bits.join(' · ')}`);
  }
  lines.push(...touchLines(r.touch, c));
  lines.push(...redBoxLines(r, c));
  return lines.join('\n');
}

function touchLines(t, c, { holdMs } = {}) {
  const out = [];
  if (!t || !t.hit) return [c.yellow('A touch here reaches nothing that takes touches.')];
  const via = t.viaHitSlop ? ' (within its hitSlop: the view itself is not under the point)' : '';
  const handled = t.receiver
    ? t.receiver.disabled
      ? `, whose handler ${c.bold(who(t.receiver))} is disabled: it refuses the touch`
      : `, handled by ${c.bold(who(t.receiver))} (${t.receiver.decidedIn})`
    : c.yellow(', which has no touch handlers: a tap does nothing');
  out.push(`Touch: lands on ${c.cyan(who(t.hit))}${via}${handled}`);
  if (t.model && t.model.hit) {
    out.push(c.dim(`  (UIKit's own hit test; uitq's model would have said ${who(t.model.hit)}, which a native container passes through)`));
  }
  if (t.alsoFires) out.push(c.yellow(`  the same tap also fires ${who(t.alsoFires)} (${t.alsoFires.decidedIn}): both handlers run`));
  // A long press is no drag: held past its delay (Gesture Handler's default is 500 ms), it takes the touch.
  const longs = (t.dragTakers || []).filter((d) => d.gesture === 'longPress');
  const drags = (t.dragTakers || []).filter((d) => d.gesture !== 'longPress');
  if (drags.length) out.push(c.dim(`  a drag here goes to ${drags.map((d) => `${who(d)} (${d.gesture})`).join(', ')}`));
  if (longs.length) {
    const held = holdMs >= 500;
    out.push((held ? c.yellow : c.dim)(`  ${held ? `held ${holdMs} ms, it goes to` : 'held past its delay (500 ms by default), it goes to'} ${longs.map((d) => `${who(d)} (longPress)`).join(', ')}${held && t.receiver ? `, not ${who(t.receiver)}` : ''}`));
  }
  if (t.mayCapture && t.mayCapture.length) out.push(c.yellow(`  may be captured first by ${t.mayCapture.map(who).join(', ')} (onStartShouldSetResponderCapture); press it to see`));
  if (t.competitors && t.competitors.length) out.push(c.dim(`  also listening on the way: ${t.competitors.map(who).join(', ')}`));
  return out;
}

/** Coverers with a dev overlay's views folded into one row (the largest share). */
function devOnce(by) {
  const dev = by.filter((b) => b.devOverlay);
  if (dev.length < 2) return by;
  const top = dev.reduce((a, b) => (b.share > a.share ? b : a));
  return by.filter((b) => !b.devOverlay || b === top);
}

/** `uitq covered`: elements drawn over, overlays, z conflicts. */
function covered(res, c, { allowed = 0 } = {}) {
  const r = (res && res.result) || {};
  const lines = [];
  const nodes = r.nodes || [];
  if (!nodes.length) lines.push(c.green('Nothing is drawn over any element.'));
  for (const n of nodes) {
    const cv = n.coverage || {};
    const hidden = cv.opaque >= 0.99 ? c.red('hidden') : cv.opaque > 0 ? c.yellow(`${pct(cv.opaque)} hidden`) : cv.unknown > 0 ? '' : `${pct(cv.translucent)} tinted`;
    const maybe = cv.unknown > 0 ? c.yellow(`${pct(cv.unknown)} under content whose transparency is unknown (image, video, Skia, web): may be hidden`) : '';
    lines.push(`${c.cyan(n.testID || n.type)} ${c.dim(n.type || '')} ${rect(n.rect)}  ${[hidden, maybe].filter(Boolean).join(', ')}${(cv.opaque > 0 || cv.unknown > 0) && cv.translucent > 0 ? `, ${pct(cv.translucent)} tinted` : ''}`);
    if (n.stack) lines.push(c.dim(`    uniform overlap ${n.stack.overlap} pt ×${n.stack.count} along ${n.stack.axis} with its siblings (a stack, likely intended: --allow '${n.testID || n.type}' accepts it)`));
    else for (const b of devOnce(cv.by || [])) lines.push(`    ${b.opaque ? c.red('opaque') : b.unknown ? c.yellow('unknown opacity') : 'translucent'} ${who(b)} ${c.dim(`${b.view} #${b.order}`)} over ${pct(b.share)} of it`);
  }
  // A dev overlay over app content is the tester's setup, not the app: said once.
  const dev = nodes.flatMap((n) => ((n.coverage || {}).by || []).filter((b) => b.devOverlay));
  if (dev.length) lines.push(c.yellow(`${dev[0].devOverlay} covers ${new Set(nodes.filter((n) => ((n.coverage || {}).by || []).some((b) => b.devOverlay)).map((n) => n.testID || n.type)).size} element(s): dismiss it for clean results.`));
  for (const o of r.overlays || []) {
    if (o.transparent) {
      lines.push('', `${c.bold('Overlay')} ${c.cyan(who(o))} covers ${pct(o.coversScreen)} of the screen and draws nothing, but ${c.yellow('takes the touches')}: nothing under it can be tapped (a transparent scrim)`);
      continue;
    }
    lines.push('', `${c.bold('Overlay')} ${c.cyan(who(o))} covers ${pct(o.coversScreen)} of the screen and is drawn over content on ${pct(o.drawnOverContent)} of it · ${o.opaque ? 'opaque' : `translucent (background ${o.background || 0})`} · ${o.blocksTouches ? c.yellow('takes the touches') : 'lets touches through'}`);
  }
  for (const z of r.zConflicts || []) {
    lines.push('', `${c.yellow('z-order')} ${c.cyan(who(z.drawnAbove))} (zIndex ${z.drawnAbove.zIndex}${fin(z.drawnAbove.z) ? `, native z ${z.drawnAbove.z}` : ''}) is drawn over ${c.cyan(who(z.declaredAbove))} (zIndex ${z.declaredAbove.zIndex}): ${z.reason}`);
  }
  if (allowed) lines.push(c.dim(`${allowed} allowed by --allow`));
  lines.push(...redBoxLines(r, c));
  return `${res.device} · covered\n${lines.join('\n')}`;
}

/**
 * Native style changes between two `styles` replies, per element: matched by native tag (two copies
 * of a test id, a pushed screen twice, are different elements), else by test id. An element whose
 * native view was not read in one of them (a detached copy) has nothing to compare.
 */
function styleChanges(before, after) {
  const key = (n) => (Number.isInteger(n.tag) ? `#${n.tag}` : n.testID);
  const prev = new Map(((before && before.result && before.result.nodes) || []).filter((n) => n.native).map((n) => [key(n), flatten(n.native)]));
  const changes = [];
  for (const n of (after && after.result && after.result.nodes) || []) {
    const was = n.native && prev.get(key(n));
    if (!was) continue;
    const now = flatten(n.native);
    const diff = [];
    for (const k of new Set([...Object.keys(was), ...Object.keys(now)])) {
      const a = was[k], b = now[k];
      if (k === 'drawnFrame' || k.startsWith('svg.drawnFrame') || k.startsWith('svg.geometry')) continue;
      const stable = (v) => (typeof v === 'string' ? v.replace(/0x[0-9a-f]+/gi, '0x') : v);
      const same = fin(a) && fin(b) ? Math.abs(a - b) < 0.005 : JSON.stringify(stable(a)) === JSON.stringify(stable(b));
      if (!same) diff.push({ prop: k, from: a, to: b });
    }
    if (diff.length) changes.push({ id: n.testID || `#${n.tag}`, testID: n.testID, tag: n.tag, type: n.type, diff });
  }
  return changes;
}

/**
 * Who reacted to a press: the elements whose rendered style changed while it was held, relative to
 * the element the press was aimed at (`targetTag`, with its ancestors and descendants by tag path).
 */
function verdict({ target, prediction, held, related, pressing = [], drag = false, disabled = false, holdMs = 0 }) {
  // A press at coordinates only (no test id) has no target to judge: just report who reacted.
  if (!related.self.size) {
    const responders = pressing.filter((p) => typeof p.pressState === 'string' && p.pressState.startsWith('RESPONDER_ACTIVE'));
    return { reacted: held.map((ch) => ch.id), own: [], ancestors: [], responders: responders.map((r) => r.testID || r.type), conflict: null, note: null };
  }
  const reacted = held.map((ch) => ch.id);
  const own = held.filter((ch) => related.self.has(ch.tag) || related.inside.has(ch.tag));
  const ancestors = held.filter((ch) => related.ancestors.has(ch.tag));
  // Held past the long-press delay (500 ms by default), the touch goes to the long-press taker, not the
  // element a tap would reach.
  const longPress = holdMs >= 500 ? ((prediction && prediction.dragTakers) || []).find((d) => d.gesture === 'longPress') : null;
  const receiver = longPress || (prediction && prediction.receiver);
  // Pressability state while the touch is held: the decisive signal for Pressable / Touchable*.
  // Only the target's own press state proves anything about the target (a plain View responder
  // has none; its children's state says nothing about it).
  const mine = pressing.filter((p) => related.self.has(p.tag));
  const active = (p) => typeof p.pressState === 'string' && p.pressState.startsWith('RESPONDER_ACTIVE');
  const responders = pressing.filter(active);
  let conflict = null;
  const capturesItself = ((prediction && prediction.mayCapture) || []).some((m) => related.self.has(m.tag));
  if (!capturesItself && receiver && receiver.tag !== undefined && !related.self.has(receiver.tag) && !related.inside.has(receiver.tag)) {
    conflict = `${who(receiver)} takes the touch (${receiver.decidedIn}) instead of ${target}`;
  }
  if (!own.length && ancestors.length) conflict = `${ancestors.map((a) => a.testID || a.type).join(', ')} reacted to the press, ${target} did not`;
  if (mine.length && !mine.some(active)) {
    const others = responders.filter((p) => !mine.includes(p));
    const capture = ((prediction && prediction.mayCapture) || []).map(who);
    const by = others.length ? `${others.map((o) => o.testID || o.type).join(', ')} became the responder`
      : capture.length ? `${capture.join(', ')} captured it (onStartShouldSetResponderCapture)` : 'another element took it';
    conflict = `${target} never became the responder while the touch was held (${mine.map((m) => m.pressState).join(', ')}): ${by}`;
  }
  if (mine.some(active)) conflict = null;
  // One tap runs two handlers: the receiver's and another one's (a Gesture Handler button inside a
  // Pressable card fires both, measured on iOS and Android).
  const also = prediction && prediction.alsoFires;
  if (!conflict && also && !drag && !disabled) conflict = `a tap on ${target} also fires ${who(also)} (${also.decidedIn}): both handlers run`;
  let note = null;
  // Expected refusals, not conflicts: a disabled element, an element under something that takes the
  // touch (a sheet or scrim drawn over it), and a drag that a scroll view takes.
  const hit = prediction && prediction.hit;
  const hitRelated = hit && hit.tag !== undefined && (related.self.has(hit.tag) || related.inside.has(hit.tag) || related.ancestors.has(hit.tag));
  const isScroll = (x) => x && typeof x.type === 'string' && /ScrollView/.test(x.type);
  if (conflict && disabled) {
    note = `${target} is disabled, so it does not take the touch`;
    conflict = null;
  } else if (conflict && hit && hit.tag !== undefined && !hitRelated) {
    note = `${target} is under ${who(hit)}, which is drawn over it and gets the touch`;
    conflict = null;
  } else if (conflict && drag && (isScroll(receiver) || responders.some((r) => isScroll(r)))) {
    note = `the drag scrolls ${who(receiver)}, which is the responder a drag should have`;
    conflict = null;
  }
  return { reacted, own: own.map((o) => o.id), ancestors: ancestors.map((a) => a.id), responders: responders.map((r) => r.testID || r.type), conflict, note };
}

function changeLines(changes, c, limit = 8) {
  const out = [];
  for (const ch of changes.slice(0, limit)) {
    const parts = ch.diff.slice(0, 4).map((d) => `${d.prop} ${fmt(d.from)} → ${fmt(d.to)}`);
    out.push(`    ${c.cyan(ch.testID || ch.type || ch.id)} ${parts.join(' · ')}${ch.diff.length > 4 ? c.dim(` (+${ch.diff.length - 4})`) : ''}`);
  }
  if (changes.length > limit) out.push(c.dim(`    … ${changes.length - limit} more`));
  return out;
}

function fmt(v) {
  if (v === undefined) return '-';
  if (fin(v)) return String(r1(v));
  return typeof v === 'string' ? v : JSON.stringify(v);
}

// What is wrong with how a touch reaches an element with handlers (problem), what is only worth
// saying (note), and what a screen reader misses (a11y).
function touchProblem(n, { verify = false } = {}) {
  const t = n.touch || {};
  const receiver = t.receiver;
  let problem = null, note = null;
  if (n.disabled) note = 'disabled: refuses touches';
  else if (n.coveredBy) note = `under ${who(n.coveredBy)}, which takes the touch (a sheet, scrim or overlay drawn over it)`;
  else if (t.alsoFires && receiver && receiver.tag === n.tag) problem = `a tap also fires ${who(t.alsoFires)} (${t.alsoFires.decidedIn}): both handlers run`;
  else if (!t.hit) problem = 'nothing takes a touch at its middle';
  else if (!receiver) problem = `the touch lands on ${who(t.hit)}, which has no handlers`;
  else if (receiver.tag !== n.tag && !(t.mayCapture || []).some((m) => m.tag === n.tag)) problem = `${who(receiver)} takes it (${receiver.decidedIn})`;
  else if (t.mayCapture && t.mayCapture.some((m) => m.tag !== n.tag) && !verify) problem = `may be captured by ${t.mayCapture.filter((m) => m.tag !== n.tag).map(who).join(', ')}; run with --verify to press it`;
  // Screen readers announce the role and the label (visible text is the fallback label).
  const a11y = [];
  if (!n.role) a11y.push('no accessibilityRole');
  const spoken = n.label || (typeof n.text === 'string' && n.text.trim()) || n.contentText;
  if (!spoken) a11y.push('no accessibilityLabel and no text inside');
  // Pressable by a finger, but hidden from VoiceOver / TalkBack: a screen-reader user cannot reach it.
  if (n.a11yHidden) a11y.push(`hidden from screen readers (${n.a11yHidden})`);
  return { problem, note, a11y, spoken };
}

module.exports = { touchProblem, layers, covered, styleChanges, verdict, changeLines, touchLines, who, rect };
