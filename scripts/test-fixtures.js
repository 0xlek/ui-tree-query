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
const CLI = path.join(__dirname, '..', 'packages', 'ui-tree-query-cli', 'bin', 'uitq.js');

let failures = 0, passes = 0;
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
function open(mode) {
  const r = uitq('nav', `uitqstress://stress?m=${mode}`);
  assert(r.code === 0, `nav to ${mode}: ${r.out}`);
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

  lay() {
    open('lay');
    check('lay: align ly-grid, even spacing (P)', () => {
      const r = uitq('align', '--testID', 'ly-grid');
      assert(r.code === 0, r.out);
    });
  },
};

(async () => {
  const ping = uitq('ping');
  if (ping.code !== 0) {
    console.error(`the fixture is not connected as "${DEVICE}" on port ${PORT}: run it with uitq run ${platform} in fixtures/stress\n${ping.out}`);
    process.exit(2);
  }
  for (const [m, fn] of Object.entries(modes)) {
    if (!want(m)) continue;
    try {
      fn();
    } catch (e) {
      failures++;
      console.log(`FAIL  ${platform}: ${m} could not run: ${e.message}`);
    }
  }
  console.log(`\n${passes} passed, ${failures} failed`);
  process.exit(failures ? 1 : 0);
})();
