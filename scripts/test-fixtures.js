#!/usr/bin/env node
'use strict';

// The regression suite: drives the stress fixture (fixtures/stress, built with `uitq run`) through the
// CLI as a user or an agent would, and checks the expected values handed over from finance-sample
// (fixtures/stress/EXPECTED.md), each tagged with the bug it guards.
//
//   PORT=8348 node scripts/test-fixtures.js ios|android [mode ...]
//
// The app must be running and connected (label "stress"). Coordinates are relative to each mode's
// root, so the checks hold on any screen size.

const path = require('path');
const { spawnSync } = require('child_process');

const PORT = process.env.PORT || '8347';
const platform = process.argv[2];
if (platform !== 'ios' && platform !== 'android') {
  console.error('usage: node scripts/test-fixtures.js ios|android [mode ...]');
  process.exit(2);
}
const only = new Set(process.argv.slice(3));
const DEVICE = process.env.DEVICE || `stress,${platform}`;
// This repository's CLI, or an installed one (UITQ_CLI=$(which uitq)).
const CLI = process.env.UITQ_CLI || path.join(__dirname, '..', 'packages', 'ui-tree-query-cli', 'bin', 'uitq.js');

let failures = 0, passes = 0;
const skipped = [];
function check(name, fn) {
  try {
    fn();
    passes++;
    console.log(`ok    ${platform}: ${name}`);
  } catch (e) {
    failures++;
    console.log(`FAIL  ${platform}: ${name}\n      ${String(e.message).split('\n').join('\n      ')}`);
  }
}
function assert(ok, msg) {
  if (!ok) throw new Error(msg);
}
function near(a, b, tol, what) {
  assert(typeof a === 'number' && Math.abs(a - b) <= tol, `${what}: ${a}, expected ${b} ±${tol}`);
}

/** Runs the CLI: { code, out } (stdout and stderr together). */
function uitq(...args) {
  const r = spawnSync(process.execPath, [CLI, ...args, '-d', DEVICE, '--port', PORT], { encoding: 'utf8', timeout: 120000 });
  return { code: r.status, out: `${r.stdout || ''}${r.stderr || ''}` };
}
function json(...args) {
  const r = uitq(...args, '--json');
  try {
    return JSON.parse(r.out.slice(r.out.indexOf('{')));
  } catch {
    throw new Error(`no JSON from uitq ${args.join(' ')}: ${r.out.slice(0, 300)}`);
  }
}
/** The joined measure entry of a test id (the first on screen), or null. */
function el(id) {
  const j = (json('measure', '--testID', id, '--all').result || {}).joined || [];
  return j.find((e) => e.status !== 'detached') || null;
}
function rect(id) {
  const e = el(id);
  assert(e && e.native, `${id} not found`);
  return e.native.screenVisibleRect && e.native.screenVisibleRect.w ? e.native.screenVisibleRect : e.native.screenFrame;
}
function frame(id) {
  const e = el(id);
  assert(e && e.native, `${id} not found`);
  return e.native.screenFrame;
}
function rel(id, root) {
  const r = rect(id), o = frame(root);
  return { x: r.x - o.x, y: r.y - o.y, w: r.w, h: r.h };
}
function pause(ms) {
  Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);
}
function hits() {
  const e = el('stress-hits');
  return e && typeof e.text === 'string' ? e.text : '';
}
class Skip extends Error {}
function crashScreen() {
  const top = json('testids');
  return top.result && (top.result.redBox || top.result.fatalError);
}
function open(mode) {
  const r = uitq('nav', `uitqstress://stress?m=${mode}`);
  assert(r.code === 0, `nav to ${mode}: ${r.out}`);
  pause(500);
  // The SWM bottom sheet's own crash when its screen mounts again (bug AB, iOS): a library bug, not
  // uitq's; this mode needs a fresh app.
  const fatal = crashScreen();
  if (fatal && /bottom sheet detent/i.test(fatal.message || '')) throw new Skip('the bottom-sheet library crashed on remount (its bug AB, a RedBox); restart the app to run this mode');
  uitq('tap', 'stress-reset');
}
const want = (m) => !only.size || only.has(m);

const modes = {
  geo() {
    open('geo');
    check('geo: transformed frames (rotate 45°, scale ×2, skew, nested)', () => {
      const rot = rel('geo-rot', 'geo-root');
      near(rot.x, 40.5, 1, 'geo-rot x'); near(rot.w, 99, 1, 'geo-rot w'); near(rot.h, 99, 1, 'geo-rot h');
      const sc = rel('geo-scale', 'geo-root');
      near(sc.x, 175, 1, 'geo-scale x'); near(sc.w, 100, 1, 'geo-scale w');
      near(rel('geo-skew', 'geo-root').w, 103.1, 1, 'geo-skew w');
      const n = rel('geo-nest-child', 'geo-root');
      near(n.x, 277.5, 1, 'geo-nest-child x'); near(n.w, 25, 1, 'geo-nest-child w');
    });
    check('geo: clipped child shows 30 of 60', () => {
      const e = el('geo-clipped');
      assert(e.status === 'clipped', `status ${e.status}`);
      near(e.native.screenVisibleRect.w, 30, 1, 'visible width');
    });
    check('geo: zero-size elements refuse a tap (J)', () => {
      for (const id of ['geo-edge', 'geo-scale0', 'geo-zero']) {
        const r = uitq('tap', id);
        assert(r.code !== 0 && /Give it a size first/.test(r.out), `${id}: ${r.out}`);
      }
    });
    check('geo: opacity-0 ghost over geo-under (A)', () => {
      uitq('tap', 'stress-reset');
      if (platform === 'ios') {
        assert(el('geo-ghost').status === 'hidden', `ghost status ${el('geo-ghost').status}`);
        const r = uitq('tap', 'geo-under');
        assert(r.code === 0 && /under:1/.test(hits()), `${r.out} hits ${hits()}`);
      } else {
        assert(el('geo-ghost').status === 'invisible', `ghost status ${el('geo-ghost').status}`);
        assert(uitq('tap', 'geo-under').code !== 0, 'tap geo-under should refuse');
        const r = uitq('tap', 'geo-ghost');
        assert(r.code === 0 && /invisible/.test(r.out) && /ghost:1/.test(hits()), `${r.out} hits ${hits()}`);
      }
    });
    check('geo: an overflow is said once, at geo-root (canary.67)', () => {
      const r = uitq('check');
      const lines = r.out.split('\n').filter((l) => /overflowing/.test(l));
      assert(lines.some((l) => /geo-root .*right \+1[67]\d\d/.test(l)), r.out);
      assert(!lines.some((l) => /RNSScreen|SafeAreaView|RNCSafeArea/.test(l) && /overflowing/.test(l)), `ancestor lines: ${lines.join(' | ')}`);
    });
  },

  text() {
    open('text');
    check('text: a real finger on a nested link (D)', () => {
      const r = uitq('tap', 'tx-link');
      assert(r.code === 0 && /taken by tx-link/.test(r.out) && /link:1/.test(hits()), `${r.out} hits ${hits()}`);
    });
    check('text: a deep nested run', () => {
      const r = uitq('tap', 'tx-deep-run');
      assert(r.code === 0 && /deepRun:1/.test(hits()), `${r.out} hits ${hits()}`);
    });
    check('text: tx-long1 truncated, tx-long wraps', () => {
      assert(el('tx-long1').fit.verdict === 'truncated', JSON.stringify(el('tx-long1').fit));
      assert(el('tx-long').fit.verdict === 'wraps', JSON.stringify(el('tx-long').fit));
    });
    check('text: adjustsFontSizeToFit shrinks 30 → about 12–13 (E)', () => {
      const r = json('styles', '--testID', 'tx-fit');
      const n = r.result.nodes[0];
      const size = n.native.text.fontSize;
      assert(size > 10 && size < 15, `fontSize ${size}`);
    });
  },

  list() {
    open('list');
    check('list: scroll to the end of 3000 rows, tap the last', () => {
      const s = uitq('scroll', 'ls-list', '--to', 'end');
      assert(s.code === 0, s.out);
      const r = uitq('tap', 'ls-row-2999');
      assert(r.code === 0 && /row2999:1/.test(hits()), `${r.out} hits ${hits()}`);
    });
  },

  overlay() {
    open('overlay');
    check('overlay: RN Modal buttons, the target under it refuses (C)', () => {
      const o = uitq('tap', 'ov-open-modal');
      assert(o.code === 0, o.out);
      pause(800);  // the Modal fades in
      const t = uitq('tap', 'ov-target');
      assert(t.code !== 0, `tap ov-target under the Modal should refuse: ${t.out}`);
      const ok = uitq('tap', 'md-ok');
      assert(ok.code === 0 && /mdOk:1/.test(hits()), `${ok.out} hits ${hits()}`);
      const c = uitq('tap', 'md-close');
      pause(800);
      assert(c.code === 0 && /mdClose:1/.test(hits()), `${c.out} hits ${hits()}`);
    });
    check('overlay: the pointerEvents none veil lets ov-target be tapped', () => {
      uitq('tap', 'ov-veil');
      const r = uitq('tap', 'ov-target');
      uitq('tap', 'ov-veil');
      assert(r.code === 0 && /target:1/.test(hits()), `${r.out} hits ${hits()}`);
    });
  },

  z() {
    open('z');
    check('z: zIndex 2 beats its sibling (z-c → c:1)', () => {
      const r = uitq('tap', 'z-c');
      assert(r.code === 0 && /c:1/.test(hits()), `${r.out} hits ${hits()}`);
    });
    if (platform === 'android') {
      check('z: z-a refuses, z-b takes the touch despite z-a\'s elevation (Q)', () => {
        assert(uitq('tap', 'z-a').code !== 0, 'tap z-a should refuse');
      });
    }
  },

  tf() {
    open('tf');
    check('tf: letters-cut (T), ellipsis middle and head (U)', () => {
      assert(el('tf-tight').fit.verdict === 'letters-cut', JSON.stringify(el('tf-tight').fit));
      const mid = el('tf-mid').fit.issues.find((i) => i.kind === 'truncated');
      const head = el('tf-head').fit.issues.find((i) => i.kind === 'truncated');
      assert(mid && mid.ellipsizeMode === 'middle', JSON.stringify(el('tf-mid').fit));
      assert(head && head.ellipsizeMode === 'head', JSON.stringify(el('tf-head').fit));
    });
  },

  ty() {
    open('ty');
    check('ty: maxLength 5 keeps "abcde" (R)', () => {
      const r = json('type', 'ty-max', 'abcdefgh');
      const t = JSON.stringify(r);
      assert(/"abcde"/.test(t), t.slice(0, 300));
    });
  },

  vis() {
    open('vis');
    check('vis: SVG shapes measured in the canvas (viewBox 100x50 drawn 200x100) (L)', () => {
      const r = rel('vs-rect', 'vs-svg-box');
      near(r.x, 16, 1, 'vs-rect x'); near(r.y, 26, 1, 'vs-rect y'); near(r.w, 68, 1, 'vs-rect w'); near(r.h, 48, 1, 'vs-rect h');
      const c = rel('vs-circle', 'vs-svg-box');
      near(c.x, 108, 1, 'vs-circle x'); near(c.w, 64, 1, 'vs-circle w');
      const d = rel('vs-diamond', 'vs-svg-box');
      near(d.x, 85.9, 1, 'vs-diamond x'); near(d.w, 28.3, 1, 'vs-diamond w');
    });
    check('vis: a rounded clip draws about 13.5 % of the corner child (M)', () => {
      const e = el('vs-corner');
      assert(e.status === 'clipped', `status ${e.status}`);
      near(e.drawnShare, 0.135, 0.02, 'drawn share');
    });
    if (platform === 'ios') {
      check('vis: iOS says the blur filter is not drawn', () => {
        const r = uitq('styles', '--testID', 'vs-blur', '--diffs');
        assert(/filter/.test(r.out), r.out);
      });
    } else {
      check('vis: Android says the iOS shadow props are not drawn (N)', () => {
        const r = uitq('styles', '--testID', 'vs-shadow', '--diffs');
        assert((r.out.match(/not drawn on Android/g) || []).length >= 4, r.out);
      });
    }
  },

  scr() {
    open('scr');
    check('scr: horizontal scroll to the end reaches its max', () => {
      const r = uitq('scroll', 'sc-h', '--to', 'end');
      const m = /now at ([\d.]+),[\d.]+ of max ([\d.]+),/.exec(r.out);
      assert(r.code === 0 && m && Math.abs(Number(m[1]) - Number(m[2])) < 1, r.out);
    });
  },

  stk() {
    open('stk');
    check('stk: rows under the sticky header refuse, the next row is tapped', () => {
      uitq('scroll', 'stk-scroll', '--y', '200');
      pause(400);
      const r5 = uitq('tap', 'stk-row-5');
      assert(r5.code === 0 && /row5:1/.test(hits()), `${r5.out} hits ${hits()}`);
      assert(uitq('tap', 'stk-row-4').code !== 0, 'tap stk-row-4 under the header should refuse');
    });
  },

  ax() {
    open('ax');
    check('ax: hidden from screen readers, with the reason (AD)', () => {
      const aria = el('ax-aria');
      assert(/aria-hidden/.test(String(aria.a11yHidden)), JSON.stringify(aria.a11yHidden));
      const own = platform === 'ios' ? 'ax-h-btn' : 'ax-n-btn';
      assert(el(own).a11yHidden, `${own} should be hidden from screen readers`);
    });
  },

  dm() {
    open('dm');
    check('dm: text in the colour of the background under it is invisible-text; a clear contrast fits', () => {
      assert(el('dm-same').fit.verdict === 'invisible-text', JSON.stringify(el('dm-same').fit));
      assert(el('dm-near').fit.verdict === 'invisible-text', JSON.stringify(el('dm-near').fit));
      assert(el('dm-far').fit.verdict === 'fits', JSON.stringify(el('dm-far').fit));
    });
  },

  gest() {
    open('gest');
    check('gest: a single tap and a double tap', () => {
      uitq('press', 'gs-taps');
      pause(600);
      uitq('press', 'gs-taps', '--taps', '2');
      pause(600);
      assert(/single:1/.test(hits()) && /double:1/.test(hits()), `hits ${hits()}`);
    });
    check('gest: a long press held 800 ms goes to gs-long, no conflict', () => {
      const r = uitq('press', 'gs-long', '--hold', '800');
      assert(r.code === 0 && /long:1/.test(hits()) && !/CONFLICT/.test(r.out), `${r.out} hits ${hits()}`);
    });
    check('gest: a pinch with both fingers on screen (K)', () => {
      const r = uitq('pinch', 'gs-pinch', '--scale', '2');
      pause(500);
      assert(r.code === 0 && /pinchEnd/.test(hits()), `${r.out} hits ${hits()}`);
    });
  },

  lay() {
    open('lay');
    check('lay: align ly-grid, even spacing (P)', () => {
      const r = uitq('align', '--testID', 'ly-grid');
      assert(r.code === 0, r.out);
    });
  },
  // Last: on iOS the sheet library can crash on remount (bug AB, a RedBox), which ends the run.
  sheet() {
    open('sheet');
    check('sheet: no bottom-sheet internals in check at any detent (canary.66)', () => {
      // iOS: the library crashes on remount once the percentage detent was used (bug AB, its own case in
      // EXPECTED.md), so the routine run uses the point detent there.
      for (const i of platform === 'ios' ? [1] : [1, 2]) {
        uitq('tap', `sh-open-${i}`);
        pause(900);
        const r = uitq('check');
        assert(!/BottomSheet(View|SurfaceView|ContentWrapperView|PortalHostView)\s/.test(r.out), `detent ${i}: ${r.out}`);
      }
      uitq('tap', 'sh-open-0');
      pause(900);
    });
    check('sheet: the modal sheet\'s backdrop is a named touch-blocker', () => {
      uitq('tap', 'sh-open-modal');
      pause(1200);
      const r = uitq('check');
      uitq('tap', 'sm-close');
      pause(900);
      assert(/touch-blocker\s+\S+ (around|near) sm-content/.test(r.out), r.out);
    });
  },

};

(async () => {
  // Right after `uitq run: launched` the app may not have connected yet, or React Native may still be
  // starting (no JS runtime, no navigator): every check would fail. Wait until it is connected and a
  // navigator answers (route exits 0), or a crash screen shows (said per mode below), for at most 3
  // minutes of wall-clock time.
  const deadline = Date.now() + 180000;
  const firstConnect = Date.now() + 120000;
  for (let first = true; ; first = false) {
    const ping = uitq('ping');
    if (ping.code === 0) {
      const r = uitq('route');
      if (r.code === 0 || crashScreen()) break;
    } else if (/No device matches/.test(ping.out) && Date.now() < firstConnect) {
      // A server that has not met the app yet (a fresh UITQ_HOME, as in CI): its first connection.
    } else if (!/is disconnected|within \d+s|did not answer/.test(ping.out)) {
      // Not a fixture on its way back (wrong DEVICE or PORT, no server, nothing matches): no use waiting.
      console.error(`the fixture is not connected as "${DEVICE}" on port ${PORT}: run it with uitq run ${platform} in fixtures/stress\n${ping.out}`);
      process.exit(2);
    }
    if (Date.now() > deadline) {
      console.error(ping.code !== 0
        ? `the fixture is not connected as "${DEVICE}" on port ${PORT}: run it with uitq run ${platform} in fixtures/stress\n${ping.out}`
        : `the fixture did not show a screen within 3 minutes (uitq route: ${uitq('route').out.trim().split('\n').pop()})`);
      process.exit(2);
    }
    if (first) console.log('waiting for the app to connect and show its first screen…');
    spawnSync('sleep', ['2']);
  }
  for (const [m, fn] of Object.entries(modes)) {
    if (!want(m)) continue;
    // A RedBox or fatal error screen over the app (a crash) makes every check meaningless: said once.
    const fatal = crashScreen();
    if (fatal && /bottom sheet detent/i.test(fatal.message || '')) {
      console.log(`SKIP  ${platform}: ${m}: the bottom-sheet library's crash (bug AB) is over the app; restart the app`);
      skipped.push(m);
      continue;
    }
    if (fatal) {
      failures++;
      console.log(`FAIL  ${platform}: ${m} not run: a crash screen is over the app (${fatal.message || fatal.title || 'RedBox'}); restart the app`);
      continue;
    }
    try {
      fn();
    } catch (e) {
      if (e instanceof Skip) {
        console.log(`SKIP  ${platform}: ${m}: ${e.message}`);
        skipped.push(m);
        continue;
      }
      failures++;
      console.log(`FAIL  ${platform}: ${m} could not run: ${e.message}`);
    }
  }
  console.log(`\n${passes} passed, ${failures} failed${skipped.length ? `, modes skipped: ${skipped.join(', ')} (their checks did not run)` : ''}`);
  process.exit(failures ? 1 : 0);
})();
