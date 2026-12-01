'use strict';

// What a gesture changed on screen, from two visible-only measure replies. Pure.

/** The comparable state of a screen: shown test ids with their text, and the screens on top. */
function state(joined) {
  const ids = new Map();
  const screens = [];
  const where = [];
  for (const j of joined || []) {
    if (/^RNS(Modal)?Screen$/.test(String(j.type)) && j.native) {
      screens.push(j.tag);
      const f = j.native.screenFrame;
      if (f) where.push(`s${j.tag}:${Math.round(f.x)},${Math.round(f.y)}`);
    }
    if (typeof j.testID !== 'string' || ids.has(j.testID)) continue;
    if (!['visible', 'clipped', 'covered', 'keyboard'].includes(j.status)) continue;
    ids.set(j.testID, { text: typeof j.text === 'string' ? j.text : undefined });
    const f = j.native && j.native.screenFrame;
    if (f) where.push(`${j.testID}:${Math.round(f.x)},${Math.round(f.y)},${Math.round(f.w)},${Math.round(f.h)}`);
  }
  // Equal keys on two reads in a row: nothing moved, appeared or changed text in between.
  const key = JSON.stringify([[...ids].map(([k, v]) => [k, v.text]), where]);
  return { ids, screens, key };
}

/** {appeared, disappeared, textChanged, screenChanged} between two states. */
function diff(before, after) {
  const appeared = [...after.ids.keys()].filter((k) => !before.ids.has(k));
  const disappeared = [...before.ids.keys()].filter((k) => !after.ids.has(k));
  const textChanged = [...after.ids.keys()].filter((k) => before.ids.has(k) && before.ids.get(k).text !== after.ids.get(k).text)
    .map((k) => ({ testID: k, before: before.ids.get(k).text, after: after.ids.get(k).text }));
  const screenChanged = before.screens.join(',') !== after.screens.join(',');
  return { appeared, disappeared, textChanged, screenChanged };
}

/** The app's JS errors raised between two reads (each read returns the last ones, numbered). */
function errorsSince(before, after) {
  const list = (r) => (r && Array.isArray(r.jsErrors) ? r.jsErrors : []);
  // Numbered per app process (run): a process started in between numbers its errors from 1 again.
  const seen = new Map();
  for (const e of list(before)) seen.set(e.run, Math.max(seen.get(e.run) || 0, Number(e.seq) || 0));
  return list(after)
    .filter((e) => Number(e.seq) > (seen.get(e.run) || 0))
    .map((e) => ({ message: String(e.message || ''), fatal: !!e.fatal, thrown: e.kind !== 'logged' }));
}

function lines(d, c, max = 8) {
  const out = [];
  const errs = d.errors || [];
  for (const e of errs.slice(0, 3)) {
    const what = e.thrown === false ? 'the app logged an error (console.error) during it' : `the app threw a JS error during it${e.fatal ? ' (fatal)' : ''}`;
    out.push((e.thrown === false ? c.yellow : c.red)(`  ${what}: ${e.message || '(no message)'}`));
  }
  if (errs.length > 3) out.push(c.dim(`  … ${errs.length - 3} more errors`));
  if (errs.some((e) => e.thrown !== false)) out.push(c.dim('  React Native shows it in LogBox (a red screen, or a toast at the bottom) in development; what the app does after it may differ'));
  const errorLines = out.length;
  const list = (a) => a.slice(0, max).join(', ') + (a.length > max ? ` and ${a.length - max} more` : '');
  if (d.screenChanged) out.push(c.yellow('  the screen changed (a screen was pushed, popped or switched)'));
  if (d.appeared.length) out.push(`  appeared: ${list(d.appeared)}`);
  if (d.disappeared.length) out.push(`  disappeared: ${list(d.disappeared)}`);
  for (const t of d.textChanged.slice(0, max)) out.push(`  ${t.testID} text "${t.before ?? ''}" → "${t.after ?? ''}"`);
  if (out.length === errorLines) out.push(c.dim('  nothing else on screen changed (no test id appeared, disappeared or changed its text)'));
  if (d.still === false) out.push(c.yellow('  the screen was still moving 3 s after the fingers lifted; read at that point'));
  return out;
}

module.exports = { state, diff, lines, errorsSince };
