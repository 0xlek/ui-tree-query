'use strict';

// Which of the elements with one test id a command acts on. Pure, for the CLI and its tests.
// Every command counts copies the same way: all React copies, in the core's (tree) order, so
// --index means the same element for tap, press, swipe and measure.

const SHOWN = new Set(['visible', 'clipped', 'keyboard', 'covered']);

function listing(copies) {
  return copies.map((j, i) => `#${i} ${j.status || 'unknown'}`).join(', ');
}

/** {node, index, note} for test id `id` among `joined` (a measure reply), or throws. */
function chooseCopy(joined, id, index) {
  const copies = (joined || []).filter((j) => j.testID === id);
  if (!copies.length) {
    const e = new Error(`No element has testID "${id}" (if the screen is still changing, try again in a moment)`);
    e.notJudged = true;
    throw e;
  }
  if (index !== undefined && index !== null) {
    const node = copies[index];
    if (!node) throw new Error(`--index ${index} is out of range: ${copies.length} element(s) have testID "${id}" (${listing(copies)})`);
    return { node, index, note: null };
  }
  if (copies.length === 1) return { node: copies[0], index: 0, note: null };
  const shown = copies.filter((j) => SHOWN.has(j.status));
  if (shown.length === 1) {
    const i = copies.indexOf(shown[0]);
    return { node: shown[0], index: i, note: `${copies.length} elements have testID "${id}"; using #${i}, the only one on screen (${listing(copies)}; --index picks another)` };
  }
  throw new Error(`${copies.length} elements have testID "${id}" (${listing(copies)}); add --index 0..${copies.length - 1} to choose one`);
}

/** What a person would do to make an element with this status touchable. */
function reachAdvice(status) {
  return { offscreen: 'Scroll it into view (uitq scroll <list> --dy …)', keyboard: 'Close the keyboard (uitq blur) or scroll it into view', covered: 'Close what covers it',
           detached: 'Navigate to its screen first', hidden: 'Show it first', 'zero-size': 'Give it a size first', flattened: 'Tap the element around it' }[status] || 'Bring it on screen';
}

/**
 * Where a finger reaches a run of nested Text (<Text onPress> inside a paragraph), which has no view
 * of its own: its first line in the paragraph that draws it. Null for anything else.
 */
function textRun(j) {
  const rects = j && j.status === 'flattened' && j.textSpan && Array.isArray(j.textSpan.rects) ? j.textSpan.rects : [];
  return rects.find((r) => r && r.w > 0 && r.h > 0) || null;
}

module.exports = { chooseCopy, SHOWN, reachAdvice, textRun };
