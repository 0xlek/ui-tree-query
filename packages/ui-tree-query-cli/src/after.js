'use strict';

// What a gesture changed on screen, from two visible-only measure replies. Pure.

/** The comparable state of a screen: shown test ids with their text, and the screens on top. */
function state(joined) {
  const ids = new Map();
  const screens = [];
  for (const j of joined || []) {
    if (/^RNS(Modal)?Screen$/.test(String(j.type)) && j.native) screens.push(j.tag);
    if (typeof j.testID !== 'string' || ids.has(j.testID)) continue;
    if (!['visible', 'clipped', 'covered', 'keyboard'].includes(j.status)) continue;
    ids.set(j.testID, { text: typeof j.text === 'string' ? j.text : undefined });
  }
  return { ids, screens };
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

function lines(d, c, max = 8) {
  const out = [];
  const list = (a) => a.slice(0, max).join(', ') + (a.length > max ? ` and ${a.length - max} more` : '');
  if (d.screenChanged) out.push(c.yellow('  the screen changed (a screen was pushed, popped or switched)'));
  if (d.appeared.length) out.push(`  appeared: ${list(d.appeared)}`);
  if (d.disappeared.length) out.push(`  disappeared: ${list(d.disappeared)}`);
  for (const t of d.textChanged.slice(0, max)) out.push(`  ${t.testID} text "${t.before ?? ''}" → "${t.after ?? ''}"`);
  if (!out.length) out.push(c.dim('  nothing else on screen changed (no test id appeared, disappeared or changed its text)'));
  return out;
}

module.exports = { state, diff, lines };
