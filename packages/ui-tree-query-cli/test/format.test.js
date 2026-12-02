'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fc = require('fast-check');
const format = require('../src/format');
const { FUZZ, fixture } = require('./helpers');

// Tests run without a TTY, so output has no ANSI colors; any control character is a leak.
const CONTROL = /[\u0000-\u0009\u000b-\u001f\u007f-\u009f]/;

test('formats real responses', () => {
  const fits = format.fits(fixture('ios-fits.json'));
  assert.match(fits, /ELEMENT\s+TYPE\s+STATUS\s+VERDICT/);
  assert.match(fits, /padded-cut\s+RCTText\s+visible\s+truncated/);
  assert.match(fits, /shrunk-a.*squeezed.*width 150 → 95/);
  const sq = format.squeezed(fixture('ios-squeezed.json'));
  assert.ok(!/\bwraps\b/.test(sq.split('\n').slice(2).join('\n')), 'squeezed never lists wraps');
  const measure = format.measure(fixture('ios-measure.json'));
  assert.match(measure, /clipped-child RCTView #\d+/);
  assert.match(measure, /visible\s+20,\d+(\.\d+)? 100×40/);
  const tree = format.tree(fixture('ios-tree.json'));
  assert.match(tree, /^\s+RCTText title/m);
  // Nesting survives (two spaces per level), and a labelled Text shows its text too.
  const nested = format.tree({ device: 'ios', result: { react: [{ type: 'RCTView', tag: 1, children: [{ type: 'RCTView', tag: 2, children: [{ type: 'RCTText', tag: 3, testID: 'month-label', text: 'November 2026' }] }] }] } });
  assert.match(nested, /\n    RCTText month-label "November 2026"/);
  assert.match(nested, /\n  RCTView/);
  const devices = format.devices(fixture('devices.json'));
  assert.match(devices, /^ID\s+APP\s+BUNDLE ID\s+VERSION\s+PLATFORM\s+OS\s+DEVICE\s+STATE/);
  assert.match(devices, /ios-[0-9a-f]{6}\s+ui-tree-query-example\s+expo\.modules\.uitreequery\.example\s+1\.0\.0 \(1\)\s+ios/);
  assert.equal(format.ping({ ok: true, device: 'ios-1', app: 'X', ms: 3 }), 'pong  ios-1  X  3 ms');
});

test('formats test ids and fps replies', () => {
  const ids = {
    device: 'ios-1', app: 'App', ms: 4,
    result: {
      duplicateTestIDs: ['row'],
      testIDs: [
        { testID: 'title', source: 'react', type: 'RCTText', status: 'visible', screenFrame: { x: 20, y: 80, w: 300, h: 28 }, count: 1 },
        { testID: 'row', source: 'react', type: 'RCTView', status: 'clipped', screenFrame: { x: 0, y: 120, w: 300, h: 40 }, count: 2 },
        { testID: 'badge', source: 'native-only', type: 'UIImageView', status: 'visible', screenFrame: { x: 1, y: 2, w: 3, h: 4 }, count: 1 },
      ],
    },
  };
  const table = format.testids(ids);
  assert.match(table, /3 test ids/);
  assert.match(table, /title\s+react\s+RCTText\s+visible\s+20,80 300×28/);
  assert.match(table, /row\s+react\s+RCTView\s+clipped\s+0,120 300×40\s+×2/);
  assert.match(table, /badge\s+native-only\s+UIImageView/);
  assert.match(table, /Duplicate test ids \(ambiguous selectors\): row/);
  assert.equal(format.testids(ids, { plain: true }), 'title\nrow\nbadge');
  assert.match(format.testids({ result: { testIDs: [] } }), /No test ids on screen/);

  const status = { device: 'android-1', result: { fps: 58.4, refreshRate: 120, overlay: true, recordings: [{ id: 'fps-1', status: 'recording', durationMs: 4200, avgFps: 59, frames: 250, dropped: 3 }] } };
  assert.match(format.fps(status), /58\.4 fps · 120 Hz display · overlay on/);
  assert.match(format.fps(status), /fps-1 recording · 4\.2s · avg 59/);
  const start = 1_700_000_000_000;
  const rec = { result: { recording: { id: 'fps-2', status: 'stopped', startedAt: start, durationMs: 2000, avgFps: 45, minFps: 30, maxFps: 60, low1Fps: 30, frames: 90, dropped: 30, expiresAt: start + 1_802_000, samples: [{ t: start + 1000, fps: 60, frames: 60, dropped: 0 }, { t: start + 2000, fps: 30, frames: 30, dropped: 30 }] } } };
  const text = format.fps(rec);
  assert.match(text, /fps-2 stopped · 2\.0s · avg 45 · min 30 · max 60 · 1% low 30 · 90 frames · 30 dropped/);
  assert.match(text, /\+1\.0s\s+60 fps/);
  assert.match(text, /\+2\.0s\s+30 fps .* 30 dropped/);
  assert.equal(format.fps(rec, { csv: true }), `time_iso,elapsed_s,fps,frames,dropped\n${new Date(start + 1000).toISOString()},1.000,60,60,0\n${new Date(start + 2000).toISOString()},2.000,30,30,30`);
  assert.match(format.fps({ result: { error: 'no running recording' } }), /no running recording/);
});

test('handles empty and error responses', () => {
  assert.match(format.fits({ result: { nodes: [] } }), /every node fits/);
  assert.match(format.measure({ result: { joined: [] } }), /No matching nodes/);
  assert.match(format.tree({ result: { react: [], reactError: 'no-devtools-hook' } }), /no-devtools-hook/);
  assert.match(format.devices([]), /No apps/);
  assert.match(format.ping({ ok: false, error: 'x' }), /x/);
});

test('prototype property names in data do not reach Object.prototype', () => {
  for (const name of ['valueOf', 'toString', 'constructor', 'hasOwnProperty']) {
    const res = {
      result: {
        joined: [{ tag: 0, testID: name, status: name, fit: { verdict: name, issues: [{ kind: name, by: {} }] } }],
        nodes: [{ verdict: name, testID: name, issues: [] }],
      },
    };
    for (const f of ['fits', 'measure', 'tree']) assert.equal(typeof format[f](res), 'string');
  }
});

test('strips terminal control characters from app data', () => {
  const evil = '\u001b[2J\u001b]0;pwned\u0007name\rX';
  const out = format.fits({ device: evil, result: { nodes: [{ testID: evil, type: evil, status: evil, verdict: evil, issues: [{ kind: evil }] }] } });
  assert.ok(!CONTROL.test(out), JSON.stringify(out));
  assert.ok(!CONTROL.test(format.devices([{ id: evil, appName: evil, lastSeenAt: evil, state: evil }])));
});

const shapes = fc.oneof(
  fc.record({ result: fc.record({ testIDs: fc.array(fc.record({ testID: fc.anything(), source: fc.anything(), status: fc.anything(), screenFrame: fc.anything(), count: fc.anything() })), duplicateTestIDs: fc.anything() }) }),
  fc.record({ result: fc.record({ recording: fc.record({ id: fc.anything(), startedAt: fc.anything(), expiresAt: fc.anything(), samples: fc.array(fc.record({ t: fc.oneof(fc.double(), fc.anything()), fps: fc.anything(), dropped: fc.anything() })) }), recordings: fc.anything(), fps: fc.anything(), error: fc.anything() }) }),
  fc.anything({ withBigInt: true, withNullPrototype: true, maxDepth: 4 }),
  fc.record({ ok: fc.anything(), device: fc.anything(), ms: fc.anything(), result: fc.anything() }),
  fc.record({ result: fc.record({ nodes: fc.array(fc.anything()), joined: fc.array(fc.anything()), react: fc.anything(), screen: fc.anything() }) }),
  fc.record({ result: fc.record({ joined: fc.array(fc.record({ tag: fc.anything(), testID: fc.anything(), status: fc.anything(), fit: fc.record({ verdict: fc.string(), issues: fc.array(fc.record({ kind: fc.constantFrom('truncated', 'squeezed', 'overflowing', 'clipping-content', 'exceeds-screen', 'wraps', 'x'), by: fc.anything(), screenFrame: fc.anything() })) }), react: fc.anything(), native: fc.anything(), delta: fc.anything() })) }) }),
);

test('fuzz: every formatter accepts any response shape', () => {
  const cyclic = { result: { react: [] } };
  cyclic.result.react.push({ children: cyclic.result.react });
  assert.equal(typeof format.tree(cyclic), 'string');
  fc.assert(
    fc.property(shapes, (res) => {
      for (const f of ['fits', 'squeezed', 'measure', 'tree', 'ping', 'devices', 'testids', 'fps']) {
        if (f === 'fps') assert.equal(typeof format.fps(res, { csv: true }), 'string');
        if (f === 'testids') assert.equal(typeof format.testids(res, { plain: true }), 'string');
        const out = format[f](res);
        assert.equal(typeof out, 'string', f);
        assert.ok(!CONTROL.test(out), `${f} leaked a control character`);
      }
    }),
    { numRuns: FUZZ ? 20000 : 500 },
  );
});

test('rects are rounded, cut single lines report width, scroll reports where it landed', () => {
  assert.equal(format.rect({ x: 320.3333435058594, y: 398.66666662693024, w: 49.66666793823242, h: 20 }), '320.3,398.7 49.7×20');
  assert.equal(format.issueText({ kind: 'truncated', needsWidth: 312.4, hasWidth: 238, needsHeight: 44, hasHeight: 22, ellipsized: true, ellipsizeMode: 'tail' }), 'needs w 312.4, has 238, ellipsis tail');
  assert.equal(format.issueText({ kind: 'truncated', needsWidth: null, needsHeight: 44, hasHeight: 22, ellipsized: false }), 'needs h 44, has 22, ellipsis none');
  const res = { device: 'ios-1', app: 'A', ms: 3, result: { ok: true, action: 'scroll', testID: 'list', type: 'RCTScrollView' } };
  const out = format.action(res, { offset: { x: 0, y: 1120.5 }, max: { x: 0, y: 1120.5 }, requested: { y: 99999 } });
  assert.match(out, /now at 0,1120\.5 of max 0,1120\.5/);
  assert.match(out, /requested y 99999; clamped/);
  assert.doesNotMatch(format.action(res, { offset: { x: 0, y: 400 }, max: { x: 0, y: 900 }, requested: { y: 400 } }), /clamped/);
  assert.match(format.action({ ...res, result: { ok: true, action: 'tap', testID: 'go', handler: 'Pressable' } }), /tapped go/);
});

test('text fields, the keyboard and under-keyboard issues', () => {
  assert.equal(format.inputText({ text: 'Bo', length: 2, focused: true, selection: { start: 2, end: 2 }, placeholder: 'Name' }), '"Bo" · focused · selection 2-2 · placeholder "Name"');
  assert.equal(format.inputText({ secure: true, length: 7, focused: false }), 'secure, 7 characters · not focused');
  assert.equal(format.issueText({ kind: 'under-keyboard', covered: 0.5, focused: true }), '50% behind the keyboard, focused');
  const res = { device: 'ios-1', app: 'A', ms: 3, result: { ok: true, action: 'type', testID: 'name', input: { text: 'B', length: 1 } } };
  const out = format.action(res, { keyboard: { x: 0, y: 500, w: 390, h: 344 }, input: { text: 'Bo', length: 2, focused: true }, issue: { kind: 'under-keyboard', covered: 1, focused: true } });
  assert.match(out, /typed into name · "Bo" · focused · keyboard 0,500 390×344 · 100% behind the keyboard, focused/);
  assert.match(format.action({ ...res, result: { ok: true, action: 'blur' } }), /dismissed the keyboard/);
  assert.match(format.action({ ...res, result: { ok: true, action: 'blur', testID: 'name' } }, { keyboard: null }), /blurred name.*keyboard hidden/);
  assert.match(format.fits({ device: 'd', result: { keyboard: { x: 0, y: 500, w: 390, h: 344 }, nodes: [] } }), /keyboard 0,500 390×344/);
  for (const v of [{}, { input: 5 }, { input: { text: {} } }]) assert.doesNotMatch(format.inputText(v.input), CONTROL);
});

test('typed text shows its new lines and never puts a control character on the terminal', () => {
  const { inputText } = require('../src/format');
  const out = inputText({ text: 'one\n\u009b2J\u001b[31m' });
  assert.match(out, /"one\\n\\u009b2J\\u001b\[31m"/);
  assert.doesNotMatch(out, /[\u0000-\u001f\u007f-\u009f]/);
});

test('styles shows why a declared value is not drawn, in the native column', () => {
  const { styles } = require('../src/format');
  const res = { device: 'd', result: { nodes: [{ testID: 'vs-shadow', type: 'RCTView', tag: 1, status: 'visible',
    react: { shadow: { color: '#000000FF', radius: 8 } }, native: {},
    diffs: [{ prop: 'shadow.color', react: '#000000FF', native: 'not drawn on Android (use elevation or boxShadow)' }] }] } };
  const out = styles(res).replace(/\x1b\[[0-9;]*m/g, '');
  assert.match(out, /≠\s+shadow\.color\s+#000000FF\s+not drawn on Android \(use elevation or boxShadow\)/);
});

test('styles says when the system text size scaled a font, and measure says when screen readers skip an element', () => {
  const { styles, measure } = require('../src/format');
  const strip = (s) => s.replace(/\x1b\[[0-9;]*m/g, '');
  const res = { device: 'd', result: { fontScale: 1.353, nodes: [{ testID: 'fs-scaled', type: 'RCTText', tag: 1, status: 'visible',
    react: { text: { fontSize: 16 } }, native: { text: { fontSize: 21.65 } }, diffs: [{ prop: 'text.fontSize', react: 16, native: 21.65 }] }] } };
  assert.match(strip(styles(res)), /≠\s+text\.fontSize\s+16\s+21\.65 \(system text size ×1\.35\)/);
  // Capped below the system size by maxFontSizeMultiplier: both are said.
  res.result.nodes[0].native.text.fontSize = 19.2;
  res.result.nodes[0].diffs[0].native = 19.2;
  assert.match(strip(styles(res)), /system text size ×1\.35, capped at ×1\.2 by maxFontSizeMultiplier/);
  // Without a raised system text size, a difference is just a difference.
  res.result.fontScale = undefined;
  assert.doesNotMatch(strip(styles(res)), /system text size/);
  const m = { device: 'd', result: { joined: [{ testID: 'ax-aria', type: 'RCTView', status: 'visible', a11yHidden: 'aria-hidden', native: {} }] } };
  assert.match(strip(measure(m)), /a11y\s+hidden from screen readers \(aria-hidden\)/);
});

test('styles: a capped font scale read back from whole pixels is said to the nearest 0.05', () => {
  // ax-capped on a Pixel 9 (density 2.625): 16 × 1.2 = 19.2 dp drawn as 51 px, read as 19.43.
  const res = { device: 'android-x', result: { fontScale: 1.5, nodes: [{ testID: 'ax-capped', react: { text: { fontSize: 16 } }, native: { text: { fontSize: 19.43 } }, diffs: [{ prop: 'text.fontSize' }] }] } };
  assert.match(format.styles(res), /capped at ×1\.2 by maxFontSizeMultiplier/);
});

test('styles: a system text size below default explains the smaller fonts', () => {
  // fair-toucan's iPhone at fontScale 0.823: 16 drawn as 13.17.
  const res = { device: 'ios-x', result: { fontScale: 0.823, nodes: [{ testID: 'ax-scaled', react: { text: { fontSize: 16 } }, native: { text: { fontSize: 13.17 } }, diffs: [{ prop: 'text.fontSize' }] }] } };
  const out = format.styles(res);
  assert.match(out, /\(system text size ×0\.82\)/);
  assert.doesNotMatch(out, /capped/);
});
