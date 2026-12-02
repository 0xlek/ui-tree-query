#!/usr/bin/env node
'use strict';
// End-to-end check against the example app running on real simulators/emulators: every layer
// (native snapshot, JS walker, C++ core, server) together. Uses a running `uitq serve` on PORT,
// or starts a server itself and waits for the apps to reconnect.
// Usage: node scripts/test-e2e.js [ios] [android]     (default: both)

const assert = require('assert/strict');

const path = require('path');
const { decodePng, pixelAt, inkShare: ink } = require(path.join(__dirname, '../packages/ui-tree-query-cli/src/png'));
const { deltaE } = require(path.join(__dirname, '../packages/ui-tree-query-cli/src/styles'));
const inkShare = (png) => ink(decodePng(png));
const { query, api, NoServer } = require(path.join(__dirname, '../packages/ui-tree-query-cli/src/client'));
const { createServer } = require(path.join(__dirname, '../packages/ui-tree-query-cli/src/server'));
const traceCheck = require(path.join(__dirname, '../packages/ui-tree-query-cli/src/trace'));
const gestures = require(path.join(__dirname, '../packages/ui-tree-query-cli/src/gestures'));

const PORT = Number(process.env.PORT || 8347);
// Other apps with the module may be connected too; select by app name and platform together.
const APP = 'ui-tree-query-example';
const BUNDLE = 'expo.modules.uitreequery.example';
const platforms = process.argv.slice(2).length ? process.argv.slice(2) : ['ios', 'android'];

// Verdicts that do not depend on screen size.
const EXPECTED = {
  title: 'fits', 'box-a': 'fits', 'box-b': 'fits', 'box-c': 'fits', 'clipped-child': 'fits',
  clipper: 'clipping-content', squeezed: 'truncated', 'shrunk-a': 'squeezed', 'shrunk-b': 'squeezed',
  'overflow-parent': 'overflowing', 'overflow-child': 'fits', wrapping: 'wraps', 'truncated-2': 'truncated',
  'padded-fits': 'wraps', 'padded-cut': 'truncated', 'clip-mode': 'truncated', 'height-cut': 'truncated',
  // scroll content past the edge and nested Text are not layout problems
  'nested-text': 'fits', 'press-me': 'fits', chips: 'fits', 'chip-0': 'fits', 'chip-7': 'fits',
  'field-name': 'fits', 'field-secret': 'fits', 'invisible-label': 'invisible-text',
};
const STATUS = { 'clipped-child': 'clipped', invisible: 'hidden', offscreen: 'offscreen', title: 'visible', 'box-a': 'visible' };
const ELLIPSIS = { squeezed: true, 'truncated-2': true, 'padded-cut': true, 'clip-mode': false, 'height-cut': false };

let failures = 0;
function check(name, fn) {
  try {
    fn();
    console.log(`ok    ${name}`);
  } catch (e) {
    failures++;
    console.log(`FAIL  ${name}\n      ${String(e.message).split('\n').join('\n      ')}`);
  }
}

async function main() {
  let server = null;
  try {
    await api({ port: PORT, path: '/api/devices' });
  } catch (e) {
    if (!(e instanceof NoServer)) throw e;
    server = createServer({ port: PORT });
    await server.listen();
    for (const p of platforms) await server.waitForDevice(`${APP},${p}`, 20000);
  }
  const run = (platform, cmd, params) => query({ port: PORT, device: `${APP},${platform}`, cmd, params, waitMs: 20000 });
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  const results = {};
  try {
    for (const platform of platforms) {
      // Start from a known state: no keyboard, the fixture list scrolled to the top.
      await run(platform, 'blur', {});
      await sleep(800);
      await run(platform, 'scroll', { testID: 'main', to: 'start' });
      await sleep(400);
      const fits = await run(platform, 'fits', { visibleOnly: false });
      const measure = await run(platform, 'measure', { visibleOnly: false });
      const tree = await run(platform, 'tree', {});
      results[platform] = { fits, measure };
      const byId = Object.fromEntries(fits.result.nodes.filter((n) => n.testID).map((n) => [n.testID, n]));
      const measured = Object.fromEntries(measure.result.joined.filter((n) => n.testID).map((n) => [n.testID, n]));
      const screen = fits.result.screen;

      check(`${platform}: registered with full identity (${fits.device})`, () => {
        assert.match(fits.device, new RegExp(`^${platform}-[0-9a-f]{6}$`));
        assert.equal(fits.app, APP);
      });
      check(`${platform}: React data present`, () => {
        assert.equal(measure.result.reactError, undefined);
        assert.equal(measure.result.error, undefined);
      });
      check(`${platform}: platform-independent verdicts`, () => {
        const wrong = Object.entries(EXPECTED).filter(([id, v]) => byId[id]?.verdict !== v).map(([id, v]) => `${id}: expected ${v}, got ${byId[id]?.verdict}`);
        assert.deepEqual(wrong, []);
      });
      check(`${platform}: screen-dependent verdicts match the measured screen`, () => {
        for (const id of ['past-edge', 'rotated']) {
          const f = byId[id].screenFrame;
          // exceeds-screen means partly off screen; a view entirely off screen is status "offscreen".
          const outside = f.x < -0.5 || f.y < -0.5 || f.x + f.w > screen.w + 0.5 || f.y + f.h > screen.h + 0.5;
          const fullyOff = f.x + f.w <= 0 || f.x >= screen.w || f.y + f.h <= 0 || f.y >= screen.h;
          assert.equal(byId[id].verdict, outside && !fullyOff ? 'exceeds-screen' : 'fits', `${id} at ${JSON.stringify(f)} on ${screen.w}x${screen.h}`);
          if (fullyOff) assert.equal(byId[id].status, 'offscreen', id);
        }
      });
      check(`${platform}: statuses`, () => {
        for (const [id, s] of Object.entries(STATUS)) assert.equal(measured[id].status, s, id);
      });
      check(`${platform}: ellipsis detection`, () => {
        for (const [id, e] of Object.entries(ELLIPSIS)) {
          const issue = byId[id].issues.find((i) => i.kind === 'truncated');
          assert.equal(issue.ellipsized, e, id);
        }
      });
      check(`${platform}: React layout matches native frames for every mounted node`, () => {
        const mounted = measure.result.joined.filter((j) => j.native);
        assert.ok(mounted.length > 20);
        const off = mounted.filter((j) => j.mismatch).map((j) => `${j.testID || j.type}#${j.tag} delta ${JSON.stringify(j.delta)}`);
        assert.deepEqual(off, []);
        assert.ok(measure.result.joined.every((j) => j.react && j.react.layout), 'every node has a React layout');
      });
      check(`${platform}: text only on text nodes`, () => {
        const withText = measure.result.joined.filter((j) => j.text);
        assert.ok(withText.length >= 8);
        assert.ok(withText.every((j) => /^RCT(Virtual)?Text$/.test(j.type)), withText.map((j) => j.type).join(','));
      });
      check(`${platform}: box equals layout except where transformed`, () => {
        // SVG shapes are laid out at the canvas size by React; their native views are the shapes.
        const differs = measure.result.joined.filter((j) => j.testID && !/^chart2?-/.test(j.testID) && j.react.box && Math.abs(j.react.box.y - j.react.layout.y) > 0.5).map((j) => j.testID);
        assert.deepEqual(differs, ['rotated']);
      });
      check(`${platform}: tree returns both hierarchies`, () => {
        assert.ok(tree.result.react.length > 0 && tree.result.native.windows.length > 0);
      });

      check(`${platform}: squeezed lists no scroll content and only lists wraps when asked`, () => {
        const sq = fits.result.nodes.filter((n) => n.verdict !== 'fits' && n.verdict !== 'wraps');
        const scrolled = sq.filter((n) => n.verdict === 'exceeds-screen' && !['past-edge', 'rotated'].includes(n.testID));
        assert.deepEqual(scrolled.map((n) => `${n.testID || n.type} ${JSON.stringify(n.screenFrame)}`), []);
      });
      const wrapsList = await run(platform, 'squeezed', { visibleOnly: false, wraps: true });
      const plainList = await run(platform, 'squeezed', { visibleOnly: false });
      check(`${platform}: squeezed --wraps adds wrapping text`, () => {
        assert.ok(wrapsList.result.nodes.some((n) => n.testID === 'wrapping'));
        assert.ok(!plainList.result.nodes.some((n) => n.testID === 'wrapping'));
      });

      const countText = async () => {
        const m = await run(platform, 'measure', { visibleOnly: false, match: { testID: 'press-count' } });
        return m.result.joined[0] && m.result.joined[0].text;
      };
      const before = await countText();
      const tapped = await run(platform, 'tap', { testID: 'press-me' });
      await sleep(400);
      const after = await countText();
      const missing = await run(platform, 'tap', { testID: 'no-such-id' });
      check(`${platform}: tap presses the element and re-renders`, () => {
        assert.equal(tapped.result.ok, true, JSON.stringify(tapped.result));
        assert.equal(Number(after.match(/\d+/)[0]), Number(before.match(/\d+/)[0]) + 1, `${before} -> ${after}`);
        assert.equal(missing.result.ok, false);
      });

      // An action that timed out while the JS thread was busy does not run when it frees up (a retry
      // after the timeout would press twice).
      {
      const c0 = await countText();
      const busy = run(platform, 'tap', { testID: 'js-busy' });
      await sleep(300);
      const late = await run(platform, 'tap', { testID: 'press-me' });
      await busy;
      await sleep(2500);
      const c1 = await countText();
      check(`${platform}: a tap that timed out on a busy JS thread is not performed afterwards`, () => {
        assert.equal(late.result.ok, false, JSON.stringify(late.result));
        assert.match(String(late.result.error), /did not respond.*not performed/);
        assert.equal(c1, c0);
      });
      }

      // A timed press replaced by a plain one: waiting for the lift answers at once (it will not come).
      {
        await run(platform, 'scroll', { testID: 'main', x: 0, y: 0 });
        await sleep(300);
        const pm = await run(platform, 'measure', { visibleOnly: false, match: { testID: 'title' } });
        const f = pm.result.joined[0].native.screenFrame;
        const at = { x: f.x + f.w / 2, y: f.y + f.h / 2 };
        const first = await run(platform, 'touch', { phase: 'down', ...at, liftAfterMs: 8000 });
        await run(platform, 'touch', { phase: 'down', ...at });
        const t0 = Date.now();
        const awaited = await run(platform, 'touch', { phase: 'await' });
        const waited = Date.now() - t0;
        await run(platform, 'touch', { phase: 'up', ...at });
        check(`${platform}: waiting for a lift that a new press replaced answers at once`, () => {
          assert.equal(first.result.ok, true, JSON.stringify(first.result));
          assert.equal(awaited.result.replaced, true, JSON.stringify(awaited.result));
          assert.equal(awaited.result.ok, false);  // the press it waited for did not lift as planned
          assert.ok(waited < 2000, `waited ${waited} ms`);
        });
      }

      // open delivers only the app's own URLs: another scheme would leave the app (both platforms refuse it).
      {
        const away = await run(platform, 'open', { url: 'tel:5550100' });
        check(`${platform}: open refuses a URL of another app's scheme`, () => {
          assert.equal(away.result.ok, false, JSON.stringify(away.result));
        });
      }

      const chipX = async () => {
        const m = await run(platform, 'measure', { visibleOnly: false, match: { testID: 'chip-7' } });
        return m.result.joined[0].native.screenFrame.x;
      };
      const x0 = await chipX();
      const scrolled = await run(platform, 'scroll', { testID: 'chips', to: 'end' });
      await sleep(400);
      const x1 = await chipX();
      await run(platform, 'scroll', { testID: 'chips', to: 'start' });
      await sleep(400);
      const x2 = await chipX();
      await run(platform, 'scroll', { testID: 'chips', to: 'end' });
      await sleep(400);
      const chipsEnd = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'chips' } })).result.joined.find((j) => j.native && j.native.scroll);
      await run(platform, 'scroll', { testID: 'chips', to: 'start' });
      await sleep(400);
      check(`${platform}: measure reports a scroll view's offset and content size`, () => {
        const n = chipsEnd.native;
        const max = n.contentSize.w - n.frame.w;
        assert.ok(max > 100, `content ${n.contentSize.w} in ${n.frame.w}`);
        assert.ok(n.contentOffset && Math.abs(n.contentOffset.x - max) < 1, `offset ${JSON.stringify(n.contentOffset)}, max ${max}`);
      });
      check(`${platform}: a cut single line reports the width it needs`, () => {
        const issue = byId.squeezed.issues.find((i) => i.kind === 'truncated');
        assert.ok(issue.needsWidth > issue.hasWidth, JSON.stringify(issue));
        assert.equal(byId['truncated-2'].issues.find((i) => i.kind === 'truncated').needsWidth, null);
      });
      check(`${platform}: scroll moves a horizontal ScrollView to its end and back`, () => {
        assert.equal(scrolled.result.ok, true, JSON.stringify(scrolled.result));
        assert.ok(x1 < x0 - 100, `chip-7 x ${x0} -> ${x1}`);
        assert.ok(Math.abs(x2 - x0) < 0.5, `chip-7 back at ${x2}, started at ${x0}`);
      });

      // Text fields: type through the platform's input path, read the field back, and watch the keyboard.
      const fieldOf = async (id) => {
        const f = await run(platform, 'fits', { visibleOnly: false, match: { testID: id } });
        return { node: f.result.nodes.find((n) => n.testID === id), keyboard: f.result.keyboard };
      };
      const textOf = async (id) => (await run(platform, 'measure', { visibleOnly: false, match: { testID: id } })).result.joined[0].text;
      await run(platform, 'blur', {});
      await sleep(800);
      const typed = await run(platform, 'type', { testID: 'field-name', text: 'Ada', clear: true });
      await sleep(400);
      const nameAfterType = (await fieldOf('field-name')).node.input;
      const echo1 = await textOf('field-echo');
      await run(platform, 'type', { testID: 'field-name', text: ' Lovelace' });
      await sleep(400);
      const appended = (await fieldOf('field-name')).node.input;
      await run(platform, 'type', { testID: 'field-name', text: 'Bo', clear: true });
      await sleep(300);
      await run(platform, 'type', { testID: 'field-name', text: '', submit: true });
      await sleep(400);
      const submittedText = await textOf('field-submitted');
      await run(platform, 'type', { testID: 'field-secret', text: 'hunter2', clear: true });
      await sleep(400);
      const secret = (await fieldOf('field-secret')).node.input;
      const notAField = await run(platform, 'type', { testID: 'press-me', text: 'x' });
      check(`${platform}: type fires onChangeText and onSubmitEditing, and fields read back`, () => {
        assert.equal(typed.result.ok, true, JSON.stringify(typed.result));
        assert.equal(nameAfterType.text, 'Ada');
        assert.equal(nameAfterType.focused, true);
        assert.equal(echo1, 'Name: Ada');
        assert.equal(appended.text, 'Ada Lovelace');
        assert.equal(submittedText, 'Submitted: Bo');
        assert.equal(secret.secure, true);
        assert.equal(secret.length, 7);
        assert.equal(secret.text, undefined, 'secure text is never reported');
        assert.equal(notAField.result.ok, false);
      });

      // softwareKeyboard: a simulator with a hardware keyboard connected shows the keyboard anyway.
      await run(platform, 'focus', { testID: 'field-bottom', softwareKeyboard: true });
      await sleep(1200);
      const covered = await fieldOf('field-bottom');
      await run(platform, 'blur', {});
      await sleep(1200);
      const uncovered = await fieldOf('field-bottom');
      check(`${platform}: the keyboard is reported and a field behind it is under-keyboard`, () => {
        if (process.env.ALLOW_FLOATING_KEYBOARD && !covered.keyboard) {
          // A floating (stylus / handwriting) keyboard covers nothing; the field must then be fine.
          assert.equal(covered.node.verdict, 'fits');
          return;
        }
        assert.ok(covered.keyboard && covered.keyboard.h > 100, `keyboard ${JSON.stringify(covered.keyboard)} (a floating keyboard reports none; set ALLOW_FLOATING_KEYBOARD=1 to accept that)`);
        assert.equal(covered.node.verdict, 'under-keyboard', JSON.stringify(covered.node.issues));
        assert.equal(covered.node.status, 'keyboard');
        assert.equal(covered.node.input.focused, true);
        assert.equal(uncovered.keyboard, null);
        assert.equal(uncovered.node.verdict, 'fits');
        assert.equal(uncovered.node.input.focused, false);
      });

      const st = await run(platform, 'styles', { visibleOnly: false });
      const sn = Object.fromEntries(st.result.nodes.filter((n) => n.testID).map((n) => [n.testID, n]));
      check(`${platform}: declared and rendered styles agree, read natively`, () => {
        for (const id of ['style-card', 'style-text', 'chart-bar', 'chart-dot', 'chart-line', 'blend-box']) {
          assert.ok(sn[id], `${id} missing`);
          assert.deepEqual(sn[id].diffs, [], `${id} diffs ${JSON.stringify(sn[id].diffs)}`);
        }
        const card = sn['style-card'].native;
        assert.equal(card.backgroundColor, '#3B5BFDFF');
        assert.equal(card.opacity, 0.9);
        assert.equal(card.radii.topLeft, 12);
        assert.equal(card.borderWidths.top, 2);
        assert.equal(card.borderColors.top, '#0E1726FF');
        if (platform === 'ios') assert.equal(card.shadow.radius, 6);
        else assert.equal(card.elevation, 4);
        const text = sn['style-text'].native.text;
        assert.equal(text.color, '#FFFFFFFF');
        assert.equal(text.fontSize, 17);
        assert.equal(text.fontWeight, 600);
        assert.equal(text.lineHeight, 22);
        assert.ok(Math.abs(text.letterSpacing - 0.5) < 0.05, `letterSpacing ${text.letterSpacing}`);
        assert.equal(sn['style-text'].native.effectiveOpacity, 0.9, 'opacity inherited from the card');
        const bar = sn['chart-bar'].native.svg;
        assert.equal(bar.fill, '#12A150FF');
        assert.equal(bar.stroke, '#0E1726FF');
        assert.equal(bar.strokeWidth, 2);
        assert.ok(bar.drawnFrame && bar.drawnFrame.w >= 30 && bar.drawnFrame.h >= 40, `drawn ${JSON.stringify(bar.drawnFrame)}`);
        assert.equal(sn['chart-dot'].native.svg.fill, '#3B5BFD80');
        assert.equal(sn['chart-line'].native.svg.opacity, 0.8);
        assert.equal(sn['blend-box'].native.blendMode, 'multiply');
        if (platform === 'ios') {
          assert.equal(sn.blur.native.effect.kind, 'blur', JSON.stringify(sn.blur.native.effect));
          assert.equal(sn.glass.native.effect.kind, 'glass', JSON.stringify(sn.glass.native.effect));
          assert.equal(sn.glass.native.effect.interactive, true);
          assert.equal(sn.glass.react.effect.glassEffectStyle, 'regular');
        }
      });

      // Fixes from the Portfolio review: one SVG frame convention, measurable nested Text, placeholder
      // colors, sRGB pixels, and no UIKit-owned ids while the keyboard is up.
      const nestedM = await run(platform, 'measure', { visibleOnly: false, match: { testID: 'nested-*' } });
      check(`${platform}: a nested Text is measured from its paragraph's run`, () => {
        const para = nestedM.result.joined.find((j) => j.testID === 'nested-text');
        const span = nestedM.result.joined.find((j) => j.testID === 'nested-bold');
        assert.ok(span && span.textSpan, JSON.stringify(span));
        const f = span.textSpan.screenFrame;
        const p = para.native.screenFrame;
        assert.ok(f.x > p.x && f.x + f.w <= p.x + p.w + 0.5 && f.y >= p.y - 0.5 && f.y + f.h <= p.y + p.h + 0.5, `${JSON.stringify(f)} inside ${JSON.stringify(p)}`);
        assert.ok(f.w > 40 && f.w < 120, `"Jordan Lee" at 16 pt bold is ${f.w} wide`);
        assert.ok(f.h > 15 && f.h < 24, `ascent + descent of a 16 pt font, got ${f.h}`);
      });
      const svgM = await run(platform, 'measure', { visibleOnly: false, match: { testID: 'chart*' } });
      check(`${platform}: a horizontal SVG line (a zero-height view) is on screen, not off screen`, () => {
        const h = svgM.result.joined.find((j) => j.testID === 'chart-hline');
        const chart = svgM.result.joined.find((j) => j.testID === 'chart');
        assert.ok(h, 'chart-hline measured');
        assert.equal(h.status, chart.status, JSON.stringify(h));
      });
      check(`${platform}: SVG shapes report their geometry without the stroke`, () => {
        const chart = svgM.result.joined.find((j) => j.testID === 'chart' && j.native);
        const bar = svgM.result.joined.find((j) => j.testID === 'chart-bar');
        const g = bar.native.geometry;
        assert.ok(g, JSON.stringify(bar.native));
        const o = chart.native.screenFrame;
        for (const [k, v] of [['x', g.x - o.x], ['y', g.y - o.y], ['w', g.w], ['h', g.h]]) {
          assert.ok(Math.abs(v - { x: 10, y: 10, w: 30, h: 40 }[k]) <= 0.5, `${k} ${v}`);
        }
      });
      check(`${platform}: SVG frames are what is drawn: a stroked shape with its stroke, a rotated group's child where it is drawn, text by its glyphs`, () => {
        const o = svgM.result.joined.find((j) => j.testID === 'chart' && j.native).native.screenFrame;
        const rel = (id) => {
          const f = svgM.result.joined.find((j) => j.testID === id).native.screenFrame;
          return { x: f.x - o.x, y: f.y - o.y, w: f.w, h: f.h };
        };
        const bar = rel('chart-bar');  // 10,10 30x40, stroke 2: 9,9 32x42
        for (const [k, v] of [['x', 9], ['y', 9], ['w', 32], ['h', 42]]) assert.ok(Math.abs(bar[k] - v) <= 1, `bar ${k} ${bar[k]}`);
        const dia = rel('chart-diamond');  // a 10x10 square turned 45 degrees about 130,30: 14.1 across
        assert.ok(Math.abs(dia.x + dia.w / 2 - 130) <= 1.5 && Math.abs(dia.y + dia.h / 2 - 30) <= 1.5, JSON.stringify(dia));
        assert.ok(Math.abs(dia.w - 14.1) <= 1.5 && Math.abs(dia.h - 14.1) <= 1.5, JSON.stringify(dia));
        {  // in a 2x viewBox: a 10x10 square turned 45 degrees about its centre (25,12.5 there: 50,25 here), 28.3 across
          const c2 = svgM.result.joined.find((j) => j.testID === 'chart2' && j.native).native.screenFrame;
          const f = svgM.result.joined.find((j) => j.testID === 'chart2-diamond').native.screenFrame;
          const cx = f.x - c2.x + f.w / 2, cy = f.y - c2.y + f.h / 2;
          assert.ok(Math.abs(cx - 50) <= 1.5 && Math.abs(cy - 25) <= 1.5 && Math.abs(f.w - 28.3) <= 2, JSON.stringify({ cx, cy, f }));
        }
        const label = rel('chart-label');  // "Q1" at 10 pt, centred on x 60, baseline 12
        assert.ok(label.w > 5 && label.w < 30 && label.h > 4 && label.h < 16, JSON.stringify(label));
        assert.ok(Math.abs(label.x + label.w / 2 - 60) <= 3 && label.y + label.h <= 15, JSON.stringify(label));
      });
      await run(platform, 'type', { testID: 'field-secret', text: '', clear: true });
      await sleep(300);
      const secretEmpty = await run(platform, 'styles', { visibleOnly: false, match: { testID: 'field-secret' } });
      await run(platform, 'type', { testID: 'field-secret', text: 'x' });
      await sleep(300);
      const secretTyped = await run(platform, 'styles', { visibleOnly: false, match: { testID: 'field-secret' } });
      await run(platform, 'type', { testID: 'field-secret', text: '', clear: true });
      await run(platform, 'blur', {});
      await sleep(800);
      check(`${platform}: an empty field reports and compares its placeholder color`, () => {
        const n = secretEmpty.result.nodes[0];
        const t = n.native.text;
        assert.equal(t.showingPlaceholder, true, JSON.stringify(t));
        assert.equal(t.color, '#9AA1AEFF');
        assert.equal(n.react.text.placeholderColor, '#9AA1AEFF');
        assert.ok(!n.diffs.some((d) => d.prop.startsWith('text.')), JSON.stringify(n.diffs));
        const typed = secretTyped.result.nodes[0].native.text;
        assert.equal(typed.showingPlaceholder, false, JSON.stringify(typed));
        assert.equal(typed.color, typed.textColor);
      });
      await run(platform, 'scroll', { testID: 'main', to: 'start' });
      await sleep(400);
      // tomato: saturated and opaque, so a Display P3 capture would be visibly off.
      const cardStyle = await run(platform, 'styles', { visibleOnly: false, match: { testID: 'box-a' } });
      const cardPng = await run(platform, 'screenshot', { scale: 2, format: 'png' });
      check(`${platform}: screenshot pixels are sRGB and match the rendered background`, () => {
        const n = cardStyle.result.nodes[0];
        const img = decodePng(Buffer.from(cardPng.result.screenshot.image, 'base64'));
        const f = n.screenFrame;
        const sx = img.width / cardPng.result.screenshot.w;
        const px = pixelAt(img, (f.x + f.w / 2) * sx, (f.y + f.h / 2) * sx);
        const d = deltaE(n.native.backgroundColor, px);
        assert.ok(d <= 2.3, `${px} vs ${n.native.backgroundColor}: ΔE ${d}`);
      });
      await run(platform, 'focus', { testID: 'field-name' });
      await sleep(1200);
      const idsKb = await run(platform, 'testids', { visibleOnly: false });
      await run(platform, 'blur', {});
      await sleep(800);
      check(`${platform}: testids lists only the app's ids while the keyboard is up`, () => {
        const extra = idsKb.result.testIDs.filter((e) => e.source === 'native-only').map((e) => `${e.testID} (${e.type})`);
        assert.deepEqual(extra, []);
      });

      const ids = await run(platform, 'testids', { visibleOnly: false });
      check(`${platform}: testids lists every fixture test id once, in screen order`, () => {
        const list = ids.result.testIDs.map((e) => e.testID);
        for (const id of [...Object.keys(EXPECTED), ...Object.keys(STATUS), 'past-edge', 'rotated']) assert.ok(list.includes(id), id);
        assert.equal(ids.result.duplicateTestIDs, undefined);
        // Top to bottom; elements within 1 pt count as one row (ordered left to right).
        const ys = ids.result.testIDs.filter((e) => e.screenFrame).map((e) => e.screenFrame.y);
        ys.forEach((y, i) => assert.ok(i === 0 || y >= ys[i - 1] - 1, `${y} after ${ys[i - 1]}`));
      });

      // A Modal is a window of its own on Android: its text field is typed into, and the screenshot shows it.
      {
        await run(platform, 'tap', { testID: 'modal-open' });
        await sleep(1200);
        // Input length counts UTF-16 units on both platforms (as the selection offsets do).
        const emoji = await run(platform, 'type', { testID: 'modal-field', text: '\u{1F44D}\u{1F3FD}' });
        const typed = await run(platform, 'type', { testID: 'modal-field', text: 'in modal', clear: true });
        const field = await run(platform, 'measure', { visibleOnly: false, match: { testID: 'modal-field' } });
        const box = await run(platform, 'measure', { visibleOnly: false, match: { testID: 'modal-box' } });
        const modalPng = await run(platform, 'screenshot', { scale: 1, format: 'png' });
        await run(platform, 'blur', {});
        await run(platform, 'tap', { testID: 'modal-close' });
        await sleep(1000);
        check(`${platform}: a field in a Modal is typed into, and the screenshot shows the Modal`, () => {
          assert.equal(typed.result.ok, true, JSON.stringify(typed.result));
          assert.equal(emoji.result.input && emoji.result.input.length, 4, JSON.stringify(emoji.result.input));
          assert.equal(typed.result.input && typed.result.input.text, 'in modal');
          assert.ok(field.result.joined.length >= 1);
          const f = box.result.joined[0].native.screenFrame;
          const img = decodePng(Buffer.from(modalPng.result.screenshot.image, 'base64'));
          const sx = img.width / modalPng.result.screenshot.w;
          const px = pixelAt(img, (f.x + f.w / 2) * sx, (f.y + f.h / 2) * sx);
          assert.ok(deltaE('#12A150', px) <= 5, `modal-box pixel ${px}, expected #12A150 (the screen under the Modal instead?)`);
        });
      }

      const shotTree = await run(platform, 'tree', { visibleOnly: false, screenshot: { scale: 1 } });
      const png = await run(platform, 'screenshot', { scale: 1, format: 'png' });
      check(`${platform}: screenshot taken with the tree matches the screen exactly`, () => {
        const shot = shotTree.result.screenshot;
        const s = shotTree.result.native.screen;
        assert.equal(shot.error, undefined);
        assert.equal(shot.w, s.w);
        assert.equal(shot.h, s.h);
        assert.equal(shot.pixelWidth, Math.round(s.w));
        const bytes = Buffer.from(shot.image, 'base64');
        assert.ok(bytes.length > 5000, 'a real image, not a blank frame');
        assert.equal(bytes[0], 0xff, 'JPEG');
        const ink = inkShare(Buffer.from(png.result.screenshot.image, 'base64'));
        assert.ok(ink > 0.2, `the screenshot is blank (${(ink * 100).toFixed(1)}% non-zero bytes)`);
      });

      await run(platform, 'fps', { action: 'start', interval: 250 });
      await new Promise((r) => setTimeout(r, 1500));
      const fps = await run(platform, 'fps', { action: 'stop' });
      const status = await run(platform, 'fps', { action: 'status' });
      check(`${platform}: fps recording counts hardware vsync frames`, () => {
        const rec = fps.result.recording;
        assert.equal(rec.status, 'stopped');
        assert.ok(rec.frames > 10, `${rec.frames} frames`);
        assert.ok(rec.avgFps <= status.result.refreshRate + 1, `${rec.avgFps} fps on a ${status.result.refreshRate} Hz display`);
        assert.ok(rec.samples.length >= 3);
        assert.ok(rec.expiresAt - rec.stoppedAt === 30 * 60 * 1000);
      });

      // Trace recorder: a Reanimated spring + timing recorded inside the worklet (trace.style), the
      // rendered views sampled natively on every frame, interpolate calls captured by the Babel
      // plugin, an Animated native-driver animation seen only on screen, and the cost per call.
      await run(platform, 'trace', { action: 'clear' });
      const started = await run(platform, 'trace', {
        action: 'start', tag: 'anim', max: 6000, watch: { ids: ['anim-*'], props: ['frame', 'opacity', 'transform', 'backgroundColor'] },
      });
      await sleep(300);
      await run(platform, 'tap', { testID: 'anim-run' });
      await sleep(3000);
      await run(platform, 'trace', { action: 'stop', tag: 'anim' });
      const dump = (await run(platform, 'trace', { action: 'dump', tag: 'anim' })).result;
      results[platform].trace = dump;
      await run(platform, 'tap', { testID: 'anim-run' }); // back to rest for the next run
      await sleep(2500);
      const expect = (...texts) => {
        const failed = traceCheck.check(dump, texts).filter((r) => !r.ok);
        assert.equal(failed.length, 0, failed.map((r) => `${r.text}: ${r.detail}`).join('\n'));
      };
      check(`${platform}: trace records the worklet style, the rendered view and frame pacing`, () => {
        assert.equal(started.result.ok, true, JSON.stringify(started.result));
        // Timing is only judged on a device that renders: an emulator under load drops to 30 Hz.
        const health = `device rendering ${dump.frames.avgFps} fps of ${dump.frames.refreshHz} Hz, ${dump.frames.dropped} frames dropped`;
        assert.ok(dump.frames.refreshHz >= 50 && dump.frames.avgFps >= 0.8 * dump.frames.refreshHz, `the device is too slow to judge animation timing (${health}); restart it`);
        assert.ok(dump.frames.count > 60, `${dump.frames.count} frames`);
        assert.ok(dump.lost === 0);
        expect('style:anim-box.translateX: 0 -> 120', 'anim-box.translateX: 0 -> 120', 'curve style:anim-box.translateX spring',
          'style:anim-box.opacity: 0.4 -> 1 in 300..500ms', 'curve style:anim-box.opacity ease-in-out', 'applied anim-box.translateX', 'lag anim-box.translateX <= 4 frames');
        const s = traceCheck.findSeries(dump, 'style:anim-box.translateX');
        assert.equal(s.thread, 'ui', 'worklet styles are recorded on the UI thread');
        assert.ok(s.segments[0].overshoot > 0.05, `spring overshoot ${s.segments[0].overshoot}`);
        assert.ok(dump.marks.some((m) => m.name === 'run' && m.thread === 'js'), 'mark from the JS thread');
        assert.ok(dump.sampler && dump.sampler.ticks > 60, 'the sampler measured itself');
        console.log(`      sampler ${dump.sampler.avgUs} µs avg, ${dump.sampler.maxUs} µs max per frame, ${dump.sampler.ticks} frames`);
        assert.ok(dump.sampler.avgUs < 500, `sampler costs ${dump.sampler.avgUs} µs per frame`);
      });
      check(`${platform}: trace sees a native-driver animation only on screen`, () => {
        expect('view:anim-native.translateX: 0 -> 120 in 200..450ms', 'view:anim-native.opacity: 1 -> 0.3');
        assert.equal(traceCheck.findSeries(dump, 'style:anim-native.translateX'), null);
      });
      check(`${platform}: trace captures interpolations with call sites and extrapolation`, () => {
        const labels = dump.interpolations.map((i) => i.label);
        assert.ok(labels.length >= 3 && labels.every((l) => /^AnimFixtures\.tsx:\d+:\d+$/.test(l)), labels.join(', '));
        const rotate = dump.interpolations.find((i) => i.outputRange.length === 2 && i.outputRange[1] === 15);
        assert.ok(rotate && rotate.extrapolated && rotate.extrapolated.maxBeyondOutput > 0, JSON.stringify(rotate));
        assert.ok(dump.findings.some((f) => f.kind === 'extrapolated' && f.target === rotate.label));
        const color = dump.interpolations.find((i) => typeof i.outputRange[0] === 'string');
        assert.ok(color && color.calls > 10, 'interpolateColor recorded');
      });

      await run(platform, 'tap', { testID: 'trace-bench' });
      let bench = null;
      for (let i = 0; i < 40 && !bench; i++) {
        await sleep(500);
        const m = await run(platform, 'measure', { visibleOnly: false, match: { testID: 'bench-result' } });
        const text = m.result.joined[0] && m.result.joined[0].text;
        if (text && text.startsWith('{')) bench = JSON.parse(text);
      }
      results[platform].bench = bench;
      check(`${platform}: trace calls are cheap on the JS and UI threads`, () => {
        assert.ok(bench, 'bench finished');
        console.log(`      ns/call ${JSON.stringify(bench)}`);
        // Relative to an empty JS function call measured in the same run, so a loaded or slow device
        // does not fail the check (with a 2 µs floor for fast ones).
        const jsBound = Math.max(2000, 20 * bench.jsEmptyFunction);
        const uiBound = Math.max(2000, 20 * (bench.uiEmptyFunction || bench.jsEmptyFunction));
        assert.ok(bench.jsNotRecording < Math.max(1000, 5 * bench.jsEmptyFunction), `idle call ${bench.jsNotRecording} ns vs empty ${bench.jsEmptyFunction} ns`);
        assert.ok(bench.jsNumberByHandle < jsBound, `JS numeric log ${bench.jsNumberByHandle} ns, bound ${jsBound} ns`);
        assert.ok(bench.uiNumberByHandle < uiBound, `UI numeric log ${bench.uiNumberByHandle} ns, bound ${uiBound} ns (empty worklet ${bench.uiEmptyFunction} ns)`);
      });

      // Z-order and native touches (LayerFixtures): bring the fixture into view first.
      const mainM = await run(platform, 'measure', { visibleOnly: false, match: { testID: 'main' } });
      const mainJ = mainM.result.joined.find((j) => j.native && j.native.screenFrame);
      const stageJ = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'z-stage' } })).result.joined[0];
      const offset = (mainJ.native.contentOffset && mainJ.native.contentOffset.y) || 0;
      await run(platform, 'scroll', { testID: 'main', y: Math.max(0, offset + stageJ.native.screenFrame.y - mainJ.native.screenFrame.y - 20) });
      await sleep(600);
      const coveredR = (await run(platform, 'covered', { min: 0 })).result;
      const hiddenFit = (await run(platform, 'fits', { visibleOnly: false, match: { testID: 'z-hidden' } })).result.nodes[0];
      const centerOf = async (id) => {
        const j = (await run(platform, 'measure', { visibleOnly: false, match: { testID: id } })).result.joined.find((x) => x.native);
        const r = j.native.screenVisibleRect;
        return { x: r.x + r.w / 2, y: r.y + r.h / 2 };
      };
      check(`${platform}: covered finds a toast under a header, a hidden element and elevation beating zIndex`, () => {
        const toast = coveredR.nodes.find((n) => n.testID === 'z-toast');
        assert.ok(toast && toast.coverage.opaque >= 0.3, JSON.stringify(toast && toast.coverage));
        assert.equal(toast.coverage.by[0].testID, 'z-header');
        assert.equal(hiddenFit.status, 'covered');
        const zc = coveredR.zConflicts.filter((z) => [z.drawnAbove.testID, z.declaredAbove.testID].includes('z-a'));
        if (platform === 'android') assert.ok(zc.some((z) => z.drawnAbove.testID === 'z-b' && z.declaredAbove.testID === 'z-a'), JSON.stringify(coveredR.zConflicts));
        else assert.equal(zc.length, 0, 'iOS ignores elevation: zIndex decides');
      });
      const scrimAt = await centerOf('z-scrim');
      const scrimL = (await run(platform, 'layers', { at: scrimAt })).result;
      const btnAt = await centerOf('press-card-button');
      const btnL = (await run(platform, 'layers', { at: btnAt })).result;
      const stealAt = await centerOf('steal-card-button');
      const stealL = (await run(platform, 'layers', { at: stealAt })).result;
      check(`${platform}: layers shows the stack and predicts the responder`, () => {
        const top = scrimL.stack.find((v) => v.paints);
        assert.equal(top.testID, 'z-scrim', 'the topmost view that draws something');
        assert.equal(top.takesTouch, false, 'pointerEvents none');
        assert.equal(btnL.touch.receiver.testID, 'press-card-button');
        assert.equal(btnL.touch.receiver.decidedIn, 'bubble');
        assert.ok(btnL.touch.competitors.some((c) => c.testID === 'press-card'));
        assert.equal(stealL.touch.receiver.testID, 'steal-card-button');
        assert.ok(stealL.touch.mayCapture.some((c) => c.testID === 'steal-card'), 'the capturing card is a possible taker');
        assert.ok(!(btnL.touch.mayCapture || []).some((c) => /ScrollView/.test(c.type || '')), 'a ScrollView is not reported as capturing');
      });
      const counts = async () => (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'press-counts' } })).result.joined[0].text;
      const c0 = await counts();
      const down = await run(platform, 'touch', { phase: 'down', ...btnAt });
      await sleep(220);
      const pressedBtn = (await run(platform, 'styles', { visibleOnly: false, match: { testID: 'press-card*' } })).result.nodes;
      await run(platform, 'touch', { phase: 'up', ...btnAt });
      await sleep(500);
      const c1 = await counts();
      await run(platform, 'touch', { phase: 'down', ...stealAt });
      await sleep(150);
      const stealHeld = (await run(platform, 'touchmap', { match: { testID: 'steal-card-button' } })).result.nodes[0];
      const stealResponder = (await run(platform, 'pressstate', {})).result;
      await run(platform, 'touch', { phase: 'up', ...stealAt });
      await sleep(500);
      const c2 = await counts();
      const cardAt = await centerOf('press-card');
      await run(platform, 'touch', { phase: 'down', x: cardAt.x, y: cardAt.y - 20 });
      await sleep(150);
      await run(platform, 'touch', { phase: 'cancel', x: cardAt.x, y: cardAt.y - 20 });
      await sleep(400);
      const c3 = await counts();
      check(`${platform}: native touches reach the right element, show pressed styles, and cancel fires nothing`, () => {
        assert.equal(down.result.ok, true, JSON.stringify(down.result));
        assert.equal(stealHeld.pressState, 'NOT_RESPONDER', 'the captured button never became the responder');
        assert.equal(stealResponder.responderReadable, true, JSON.stringify(stealResponder));
        assert.equal(stealResponder.responder && stealResponder.responder.testID, 'steal-card', `the plain View that captured is named natively: ${JSON.stringify(stealResponder.responder)}`);
        const btn = pressedBtn.find((n) => n.testID === 'press-card-button');
        const card = pressedBtn.find((n) => n.testID === 'press-card');
        assert.equal(btn.native.backgroundColor, '#2A44D0FF', 'the button shows its pressed style while held');
        assert.ok(!(card.native.opacity < 0.99), 'the card is not pressed');
        const n = (t) => (t.match(/\d+/g) || []).map(Number);
        const d = (a, b) => n(b).map((v, i) => v - n(a)[i]).join(',');
        assert.equal(d(c0, c1), '0,1,0,0', `the button got its press: ${c0} -> ${c1}`);
        assert.equal(d(c1, c2), '0,0,1,0', `the capturing card took its button's press: ${c1} -> ${c2}`);
        assert.equal(c3, c2, 'a cancelled touch fires no press');
      });

      const photoCover = (await run(platform, 'covered', { match: { testID: 'under-photo' }, all: true })).result;
      check(`${platform}: a label under an opaque photo is reported hidden (or, where the platform cannot tell, maybe hidden)`, () => {
        const n = (photoCover.nodes || []).find((x) => x.testID === 'under-photo');
        assert.ok(n, JSON.stringify(photoCover));
        const cv = n.coverage;
        if (platform === 'ios') assert.ok(cv.opaque >= 0.99, JSON.stringify(cv));
        else assert.ok(cv.opaque + (cv.unknown || 0) >= 0.99, JSON.stringify(cv));
      });
      const titles = (await run(platform, 'fits', { visibleOnly: false, match: { testID: 'title-*' } })).result.nodes;
      check(`${platform}: text truncation follows the platform's own layout (one line in a tall box; shrink to fit)`, () => {
        const stretched = titles.find((n) => n.testID === 'title-stretched');
        const shrunk = titles.find((n) => n.testID === 'title-shrunk');
        assert.equal(stretched && stretched.verdict, 'truncated', JSON.stringify(stretched));
        const issue = stretched.issues.find((i) => i.kind === 'truncated');
        assert.equal(issue.ellipsized, true, JSON.stringify(issue));
        assert.equal(issue.ellipsisSource, 'native-layout', JSON.stringify(issue));
        assert.notEqual(shrunk && shrunk.verdict, 'truncated', JSON.stringify(shrunk));
      });

      const al = async (target, extra = {}) => (await run(platform, 'align', { target, visibleOnly: false, ...extra })).result;
      const card = await al('al-card', { nodes: ['al-title', 'al-price', 'al-icon', 'al-badge'], axis: 'x' });
      const row = await al('al-row');
      const centred = await al('al-centred');
      const base = await al('al-baseline', { nodes: ['al-b-big', 'al-b-small'], axis: 'y' });
      check(`${platform}: align finds the 1 pt badge offset with its cause, and the 1 pt wider gap`, () => {
        const x = card.axes.x;
        assert.equal(x.shared, 'left', JSON.stringify(x));
        assert.equal(x.aligned, false);
        const badge = x.nodes.find((n) => n.testID === 'al-badge');
        assert.equal(badge.offsets.left.pt, 1, JSON.stringify(badge));
        assert.ok((badge.causes || []).includes('marginLeft 1'), JSON.stringify(badge));
        for (const id of ['al-title', 'al-price', 'al-icon']) assert.equal(x.nodes.find((n) => n.testID === id).offsets.left.verdict, 'ok');
        const g = row.spacing.gapsPx;
        assert.equal(row.spacing.verdict, 'off', JSON.stringify(row.spacing));
        assert.ok(Math.abs(g[2] - g[0] - row.parent.scale) < 0.01, JSON.stringify(row.spacing));
      });
      check(`${platform}: align measures text by its letters (centred text in a stretched box; baselines)`, () => {
        const t = centred.axes.x.nodes.find((n) => n.testID === 'al-c-text');
        assert.match(t.measuredOn, /text lines/, JSON.stringify(t));
        assert.notEqual(t.offsets.center.verdict, 'off', JSON.stringify(t));
        assert.equal(base.axes.y.together.edge, 'baseline', JSON.stringify(base.axes.y));
        assert.notEqual(base.axes.y.together.verdict, 'off', JSON.stringify(base.axes.y));
      });

      // The CLI's press, run as a user would: --at without a test id, and a test id whose middle is a child.
      const { execFileSync } = require('child_process');
      const cli = (...args) => {
        try {
          return { code: 0, out: execFileSync(process.execPath, [path.join(__dirname, '../packages/ui-tree-query-cli/bin/uitq.js'), ...args, '--port', String(PORT), '-d', `${APP},${platform}`], { encoding: 'utf8', env: process.env }) };
        } catch (e) {
          return { code: e.status, out: `${e.stdout || ''}${e.stderr || ''}` };
        }
      };
      // tap, run as a user would: a real touch when a finger reaches the element, the committed
      // onPress when called directly, refusals for a disabled element and a keyboard-dismissing tap.
      // Bring the buttons into view, and put the list back where the checks below expect it.
      const mainOf = async () => (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'main' } })).result.joined.find((e) => e.native && e.native.scroll);
      const main0 = await mainOf();
      const y0 = (main0.native.contentOffset || { y: 0 }).y;
      const btn = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'press-direct' } })).result.joined[0];
      await run(platform, 'scroll', { testID: 'main', y: Math.max(0, y0 + btn.native.screenFrame.y - main0.native.screenFrame.y - 120) });
      await new Promise((r) => setTimeout(r, 400));
      const directText = async () => ((await run(platform, 'measure', { visibleOnly: false, match: { testID: 'press-direct-count' } })).result.joined[0] || {}).text;
      const direct0 = await directText();
      const d1 = cli('tap', 'press-direct', '--direct');
      await new Promise((r) => setTimeout(r, 300));
      const d2 = cli('tap', 'press-direct', '--direct');
      await new Promise((r) => setTimeout(r, 300));
      const direct2 = await directText();
      const touched = cli('tap', 'press-direct', '--json');
      await new Promise((r) => setTimeout(r, 300));
      const direct3 = await directText();
      // perf: what a tap renders and commits, recorded natively; the static node report.
      const perfStart = cli('perf', 'start', 'e2e');
      cli('tap', 'press-direct');
      await new Promise((r) => setTimeout(r, 300));
      cli('tap', 'press-direct');
      await new Promise((r) => setTimeout(r, 300));
      const perfStop = cli('perf', 'stop', '--json');
      const perfNodes = cli('perf', 'nodes', '--json');
      check(`${platform}: perf records each tap's renders, commits and the text it updated; perf nodes counts views`, () => {
        assert.equal(perfStart.code, 0, perfStart.out);
        assert.match(perfStart.out, /React renders, Fabric commits and mounts/);
        const rep = JSON.parse(perfStop.out).result;
        const taps = rep.interactions.filter((i) => i.label === 'tap press-direct');
        assert.equal(taps.length, 2, JSON.stringify(rep.interactions.map((i) => i.label)));
        for (const tp of taps) {
          assert.ok(tp.reactCommits >= 1, JSON.stringify(tp));
          assert.ok((tp.mutations.update || 0) >= 1, JSON.stringify(tp.mutations));
          assert.ok(tp.renders >= 1 && tp.components.some((c) => c.causes.state), JSON.stringify(tp.components));
          assert.ok(tp.screenDoneMs > 0 && tp.screenDoneMs < 2000, String(tp.screenDoneMs));
        }
        const nd = JSON.parse(perfNodes.out).result;
        assert.ok(nd.hosts > 50 && nd.nativeViews > 20 && nd.nativeViews <= nd.hosts, JSON.stringify(nd).slice(0, 300));
      });
      const off = cli('tap', 'press-off');
      await run(platform, 'focus', { testID: 'field-name' });
      await new Promise((r) => setTimeout(r, 800));
      const underKeyboard = cli('tap', 'press-direct');
      await run(platform, 'blur', {});
      await new Promise((r) => setTimeout(r, 800));
      await run(platform, 'scroll', { testID: 'main', y: y0 });
      await new Promise((r) => setTimeout(r, 400));
      check(`${platform}: tap --direct calls the committed onPress (twice adds two), tap touches like a finger`, () => {
        const n = (t) => Number(String(t || '').replace(/\D+/g, ''));
        assert.equal(d1.code, 0, d1.out);
        assert.equal(d2.code, 0, d2.out);
        assert.equal(n(direct2), n(direct0) + 2, `${direct0} → ${direct2}`);
        const j = JSON.parse(touched.out);
        assert.equal(j.result.via, 'touch', touched.out);
        assert.ok(j.platform && j.device, touched.out);
        assert.equal(n(direct3), n(direct2) + 1, `${direct2} → ${direct3}`);
      });
      check(`${platform}: tap refuses a disabled element and a tap that would only close the keyboard`, () => {
        assert.equal(off.code, 1, off.out);
        assert.match(off.out, /is disabled/);
        assert.equal(underKeyboard.code, 1, underKeyboard.out);
        assert.match(underKeyboard.out, /would only close the keyboard/);
      });
      const atPress = cli('press', '--at', `${btnAt.x},${btnAt.y}`, '--cancel');
      // The lift is timed natively: the hold is what was asked, whatever the reads while held cost.
      const timedPress = cli('press', '--at', `${btnAt.x},${btnAt.y}`, '--cancel', '--hold', '200', '--json');
      check(`${platform}: a press is held for the planned time (lifted natively, not after the reads)`, () => {
        const r = JSON.parse(timedPress.out);
        assert.ok(Math.abs(r.up.heldMs - 200) <= 40, `held ${r.up.heldMs} ms`);
      });
      const idPress = cli('press', 'press-card', '--at', `${btnAt.x},${btnAt.y}`, '--cancel');
      // While a trace records, uitq's own reads are stamped into it (to tell its drops from the app's).
      await run(platform, 'trace', { action: 'start', tag: 'reads', max: 5000 });
      await run(platform, 'layers', { at: btnAt });
      await run(platform, 'trace', { action: 'stop', tag: 'reads' });
      const readsDump = (await run(platform, 'trace', { action: 'dump', tag: 'reads' })).result;
      const offscreen = cli('styles', '--testID', 'gesture-*', '--all', '--json');
      const btnLayers = (await run(platform, 'layers', { at: btnAt })).result;
      check(`${platform}: uitq's reads are stamped into running traces, styles --all includes off-screen elements`, () => {
        assert.ok(readsDump.frames.uitqReads >= 1, JSON.stringify(readsDump.frames));
        assert.ok((readsDump.nativeEvents || []).some((e) => e.name === 'uitq' && e.data && e.data.read === 'layers'), JSON.stringify(readsDump.nativeEvents));
        assert.match(offscreen.out, /gesture-pad/, 'an element scrolled away is included');
        if (platform === 'ios') assert.match(String(btnLayers.touch.source), /platform hit test/, JSON.stringify(btnLayers.touch.source));
      });
      check(`${platform}: press --at without a test id reports the touch, with no target verdict`, () => {
        assert.equal(atPress.code, 0, atPress.out);
        assert.doesNotMatch(atPress.out, /undefined|drawn over it|CONFLICT/, atPress.out);
        assert.match(atPress.out, /handled by press-card-button/);
      });
      check(`${platform}: press on an element at a point inside it (its child) is not refused as covered`, () => {
        assert.doesNotMatch(idPress.out, /is under|would press/, idPress.out);
      });

      // hitSlop: 10 pt right of the dot is outside its view but inside its slop.
      const dotM = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'slop-dot' } })).result.joined[0].native.screenVisibleRect;
      const slopAt = { x: dotM.x + dotM.w + 10, y: dotM.y + dotM.h / 2 };
      const slopL = (await run(platform, 'layers', { at: slopAt })).result;
      const slopCount = async () => (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'slop-counts' } })).result.joined[0].text;
      const s0 = await slopCount();
      await run(platform, 'touch', { phase: 'down', ...slopAt });
      await sleep(100);
      await run(platform, 'touch', { phase: 'up', ...slopAt });
      await sleep(400);
      const s1 = await slopCount();
      const tm = (await run(platform, 'touchmap', {})).result.nodes;
      check(`${platform}: hitSlop is predicted like the native touch, disabled is not a conflict`, () => {
        assert.equal(slopL.touch.receiver.testID, 'slop-dot', JSON.stringify(slopL.touch.receiver));
        assert.equal(s1, s0.replace(/dot (\d+)/, (_, n) => `dot ${Number(n) + 1}`), `the native touch reached the dot: ${s0} -> ${s1}`);
        const dis = tm.find((n) => n.testID === 'press-disabled');
        assert.ok(dis && dis.disabled === true, JSON.stringify(dis));
        assert.ok(!tm.some((n) => n.testID === 'z-scrim'), 'pointerEvents none is not a touch target');
      });

      // A trace that watches a view mounted after it started picks it up right away.
      const mountAt = await centerOf('mount-late');
      await run(platform, 'trace', { action: 'start', tag: 'late', watch: { ids: ['late-box'], props: ['frame'] } });
      const t0 = Date.now();
      await sleep(400);
      await run(platform, 'touch', { phase: 'down', ...mountAt });
      await sleep(60);
      const tapAt = Date.now() - t0;
      await run(platform, 'touch', { phase: 'up', ...mountAt });
      await sleep(700);
      await run(platform, 'trace', { action: 'stop', tag: 'late' });
      const lateDump = (await run(platform, 'trace', { action: 'dump', tag: 'late' })).result;
      await run(platform, 'touch', { phase: 'down', ...mountAt });
      await run(platform, 'touch', { phase: 'up', ...mountAt });
      await sleep(400);
      // A new recording of a view that is not mounted now (it was in the previous one): no events.
      await run(platform, 'trace', { action: 'start', tag: 'late-again', watch: { ids: ['late-box'], props: ['frame'] } });
      await sleep(500);
      await run(platform, 'trace', { action: 'stop', tag: 'late-again' });
      const againDump = (await run(platform, 'trace', { action: 'dump', tag: 'late-again' })).result;
      check(`${platform}: a new recording does not report earlier recordings' views as unmounted`, () => {
        assert.deepEqual((againDump.nativeEvents || []).filter((e) => e.name === 'late-box'), []);
      });
      check(`${platform}: a trace picks up a watched view as soon as it mounts`, () => {
        const mounted = (lateDump.nativeEvents || []).find((e) => e.name === 'late-box' && e.data && e.data.event === 'mounted');
        assert.ok(mounted, JSON.stringify(lateDump.nativeEvents));
        assert.ok(mounted.t - tapAt < 250, `mounted at ${mounted.t} ms, tapped at ~${tapAt} ms`);
        assert.ok((lateDump.series || []).some((x) => x.name === 'view:late-box.width'), 'its frame was sampled');
      });

      // Scrolls the main list so an element sits near the top of the screen (fixtures move as the
      // example grows; "the end" is not a fixed place).
      const scrollIntoView = async (id, top = 140) => {
        const main = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'main' } })).result.joined.find((j) => j.native && j.native.scroll);
        const el = (await run(platform, 'measure', { visibleOnly: false, match: { testID: id } })).result.joined.find((j) => j.native);
        const offset = (main.native.contentOffset || { y: 0 }).y;
        await run(platform, 'scroll', { testID: 'main', y: Math.max(0, offset + el.native.screenFrame.y - top) });
        await sleep(600);
      };
      // Gestures, played natively, against what JS receives on the gesture pad.
      await scrollIntoView('gesture-pad');
      const padRect = async () => (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'gesture-pad' } })).result.joined[0].native.screenVisibleRect;
      const padLog = async () => JSON.parse((await run(platform, 'measure', { visibleOnly: false, match: { testID: 'gesture-log' } })).result.joined[0].text);
      const reset = async () => {
        await run(platform, 'tap', { testID: 'gesture-reset' });
        await sleep(200);
      };
      const pad = await padRect();
      const cy = pad.y + pad.h / 2, cx = pad.x + pad.w / 2;
      await reset();
      // Horizontal: on Android the vertical ScrollView around the pad takes any vertical movement
      // past touch slop (onInterceptTouchEvent), as it would from a finger.
      const from = { x: pad.x + 40, y: cy }, to = { x: pad.x + pad.w - 40, y: cy };
      const swipeRes = (await run(platform, 'gesture', gestures.path([from, to], { duration: 300 }))).result;
      await sleep(300);
      const swipeLog = await padLog();
      await reset();
      const pinchRes = (await run(platform, 'gesture', gestures.pinch({ x: cx, y: cy }, { scale: 2, span: 80, duration: 400 }))).result;
      await sleep(300);
      const pinchLog = await padLog();
      await reset();
      const tapRes = (await run(platform, 'gesture', gestures.taps({ x: cx, y: cy }, { count: 2, interval: 120, hold: 60 }))).result;
      await sleep(300);
      const tapLog = await padLog();
      check(`${platform}: a native swipe arrives as planned: path, speed and timing`, () => {
        assert.equal(swipeRes.ok, true, JSON.stringify(swipeRes));
        // A touchscreen's rate (about 120 samples a second), however fast the display draws.
        assert.ok(swipeRes.events >= 0.09 * swipeRes.durationMs, `${swipeRes.events} events in ${swipeRes.durationMs} ms`);
        assert.equal(swipeLog.starts, 1);
        assert.equal(swipeLog.ends, 1);
        assert.ok(swipeLog.moves >= 10, `${swipeLog.moves} moves in 300 ms`);
        assert.ok(Math.abs((swipeLog.lastX - swipeLog.firstX) - (to.x - from.x)) < 1.5, JSON.stringify(swipeLog));
        assert.ok(Math.abs((swipeLog.lastY - swipeLog.firstY) - (to.y - from.y)) < 1.5, JSON.stringify(swipeLog));
        assert.ok(Math.abs((swipeLog.lastT - swipeLog.firstT) - 300) < 20, `took ${swipeLog.lastT - swipeLog.firstT} ms`);
      });
      check(`${platform}: a native pinch is two fingers spreading to twice their distance`, () => {
        assert.equal(pinchRes.ok, true, JSON.stringify(pinchRes));
        assert.equal(pinchLog.maxFingers, 2);
        assert.equal(pinchLog.starts, 2);
        assert.equal(pinchLog.ends, 2);
        assert.ok(Math.abs(pinchLog.firstSpread - 80) < 1.5, JSON.stringify(pinchLog));
        assert.ok(Math.abs(pinchLog.lastSpread / pinchLog.firstSpread - 2) < 0.03, JSON.stringify(pinchLog));
      });
      check(`${platform}: a native double tap is two taps 120 ms apart`, () => {
        assert.equal(tapRes.ok, true, JSON.stringify(tapRes));
        assert.equal(tapLog.starts, 2);
        assert.equal(tapLog.ends, 2);
        assert.ok(tapLog.lastX === tapLog.firstX && tapLog.lastY === tapLog.firstY, `the finger moved: ${JSON.stringify(tapLog)}`);
        assert.ok(tapLog.tapGaps.length === 1 && Math.abs(tapLog.tapGaps[0] - 120) <= 12, JSON.stringify(tapLog));
      });

      // Native recognizers: a double tap selects a word in a text field (both platforms), a pinch
      // zooms a UIScrollView (iOS).
      await scrollIntoView('gesture-words', 200);
      const wordsRect = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'gesture-words' } })).result.joined[0].native.screenVisibleRect;
      // The upper part: the fixture field pinned to the screen's bottom can cover its lower half.
      const wordAt = { x: wordsRect.x + 34, y: wordsRect.y + 12 };
      const wordLayers = (await run(platform, 'layers', { at: wordAt })).result;
      const dblRes = (await run(platform, 'gesture', gestures.taps(wordAt, { count: 2, interval: 100, hold: 40 }))).result;
      await sleep(700);
      const words = (await run(platform, 'fits', { visibleOnly: false, match: { testID: 'gesture-words' } })).result.nodes.find((n) => n.testID === 'gesture-words');
      await run(platform, 'blur', {});
      await sleep(600);
      check(`${platform}: a native double tap selects a word in a text field (the platform's own recognizer)`, () => {
        assert.equal(dblRes.ok, true, JSON.stringify(dblRes));
        assert.equal(wordLayers.touch.hit.testID, 'gesture-words', `the touch lands on ${JSON.stringify(wordLayers.touch.hit)}`);
        const sel = words && words.input && words.input.selection;
        assert.ok(sel && sel.start === 0 && sel.end >= 5, `selection ${JSON.stringify(sel)}`);
      });
      if (platform === 'ios') {
        const zoomOf = async () => (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'gesture-zoom' } })).result.joined.find((j) => j.native && j.native.scroll);
        // Reset remounts the zoom view at 1x (pinching back cannot land exactly on 1x: UIScrollView
        // follows a pinch only past a small threshold). Reset before and after.
        await reset();
        await scrollIntoView('gesture-zoom', 200);
        const z = await zoomOf();
        const zr = z.native.screenVisibleRect;
        const zc = { x: zr.x + zr.w / 2, y: zr.y + zr.h / 2 };
        const zoomFrom = z.native.zoomScale || 1;
        const zoomRes = (await run(platform, 'gesture', gestures.pinch(zc, { scale: 2, span: 120, duration: 400 }))).result;
        await sleep(500);
        const z2 = await zoomOf();
        await reset();
        check(`${platform}: a native pinch zooms a UIScrollView about as far as the fingers spread`, () => {
          assert.equal(zoomRes.ok, true, JSON.stringify(zoomRes));
          assert.ok(Math.abs(zoomFrom - 1) < 0.05, `started at zoom ${zoomFrom}`);
          assert.ok(z2.native.zoomScale > 1.7 && z2.native.zoomScale < 2.3, `zoomScale ${z2.native.zoomScale}`);
        });
      }

      // A watched view inside a sliding Modal: sampled on both platforms (Android: its own window),
      // and on iOS seen moving with the slide (the presentation tree), not jumping to its end.
      await run(platform, 'trace', { action: 'start', tag: 'modal', max: 5000, watch: { ids: ['modal-box'], props: ['frame'] } });
      await sleep(200);
      await run(platform, 'tap', { testID: 'modal-open' });
      await sleep(1200);
      await run(platform, 'trace', { action: 'stop', tag: 'modal' });
      const modalDump = (await run(platform, 'trace', { action: 'dump', tag: 'modal' })).result;
      await run(platform, 'tap', { testID: 'modal-close' });
      await sleep(900);
      check(`${platform}: a trace samples a view inside a sliding Modal${platform === 'ios' ? ', frame by frame' : ''}`, () => {
        const ys = (modalDump.series || []).find((x) => x.name === 'view:modal-box.y');
        assert.ok(ys, `no series for modal-box: ${(modalDump.series || []).map((x) => x.name).join(', ')}`);
        if (platform === 'ios') assert.ok(ys.samples >= 6 && ys.first - ys.last > 200, JSON.stringify(ys));
      });

      await scrollIntoView('al-avatars', 300);
      const stack = (await run(platform, 'covered', { match: { testID: 'al-av-*' }, all: true })).result;
      check(`${platform}: covered recognises an avatar stack (marginLeft -8) as a uniform overlap`, () => {
        const a0 = (stack.nodes || []).find((n) => n.testID === 'al-av-0');
        assert.ok(a0, JSON.stringify(stack.nodes));
        assert.deepEqual(a0.stack, { overlap: 8, count: 3, axis: 'x' }, JSON.stringify(a0));
      });
      // A page sheet: iOS moves it 47 pt down itself; React's rects must follow (no mismatch, no false
      // overflow). Dismissed like a person: dragged down on iOS, the system back on Android.
      await run(platform, 'tap', { testID: 'sheet-open' });
      await sleep(1200);
      const sheetBox = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'sheet-box' } })).result.joined.find((j) => j.native);
      // Only the sheet's own content (the fixtures behind it are squeezed on purpose).
      const sheetSqueezed = ((await run(platform, 'squeezed', { visibleOnly: true })).result.nodes || [])
        .filter((n) => /exceeds|overflow/.test(String(n.verdict)) && (/^sheet/.test(String(n.testID)) || /Modal/.test(String(n.type))));
      const sheetClose = platform === 'ios' ? cli('swipe', 'sheet-body', '--dismiss') : cli('back', '--force');
      await sleep(1200);
      const sheetAfter = (await run(platform, 'measure', { visibleOnly: true, match: { testID: 'sheet-box' } })).result.joined;
      check(`${platform}: a page sheet's React rects follow the platform's offset, and the sheet is dismissed like a person does`, () => {
        assert.ok(sheetBox, 'sheet-box measured');
        assert.equal(sheetBox.mismatch, false, JSON.stringify({ react: sheetBox.react, native: sheetBox.native && sheetBox.native.frame }));
        assert.deepEqual(sheetSqueezed.map((n) => n.testID || n.type), [], 'no false overflow in the sheet');
        assert.equal(sheetClose.code === 0 || sheetClose.code === 1, true, sheetClose.out);
        assert.equal(sheetAfter.length, 0, `still shown after dismissing: ${sheetClose.out}`);
      });

      // Gesture Handler and native controls: the predicted receivers must be what a real tap fires.
      await scrollIntoView('g-tap');
      // A drag on the pan fixture: the platform's own record says the Gesture Handler pan took it.
      {
        const j = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'g-pan' } })).result.joined.find((x) => x.native && x.native.screenVisibleRect);
        const r = j.native.screenVisibleRect;
        const from = { x: r.x + r.w / 2 - 60, y: r.y + r.h / 2 }, to = { x: r.x + r.w / 2 + 60, y: r.y + r.h / 2 };
        const panRes = (await run(platform, 'gesture', gestures.path([from, to], { duration: 300, release: 'hold' }))).result;
        check(`${platform}: a gesture reports who took it (the Gesture Handler pan), from the platform's recognizer states`, () => {
          const pan = (panRes.recognizers || []).find((x) => /gesture handler pan/.test(x.kind));
          assert.ok(pan && pan.took, JSON.stringify(panRes.recognizers));
        });
        await sleep(400);
      }
      const rnghCounts = async () => JSON.parse((await run(platform, 'measure', { visibleOnly: false, match: { testID: 'rngh-counts' } })).result.joined[0].text);
      const expectations = {
        'g-tap': { receiver: 'rngh-tap', also: null, fires: { tap: 1 } },
        'g-pan': { receiver: null, also: null, fires: {}, drag: 'pan' },
        rb: { receiver: 'rb', also: 'rb-card', fires: { rb: 1, card: 1 } },
        inner: { receiver: 'inner', also: 'rngh-tap', fires: { inner: 1, outerTap: 1 } },
        pinpan: { receiver: 'pinpan', also: null, fires: { pinpan: 1 } },
        sw: { receiver: 'sw', also: null, fires: { sw: 'toggled' } },
      };
      const rnghResults = {};
      for (const id of Object.keys(expectations)) {
        const j = (await run(platform, 'measure', { visibleOnly: false, match: { testID: id } })).result.joined.find((x) => x.native && x.native.screenVisibleRect);
        const r = j.native.screenVisibleRect;
        const at = { x: r.x + r.w / 2, y: r.y + r.h / 2 };
        const before = await rnghCounts();
        const touch = (await run(platform, 'layers', { at })).result.touch;
        await run(platform, 'touch', { phase: 'down', ...at });
        await sleep(70);
        await run(platform, 'touch', { phase: 'up', ...at });
        await sleep(600);
        const after = await rnghCounts();
        const fired = Object.fromEntries(Object.keys(after).filter((k) => after[k] !== before[k]).map((k) => [k, typeof after[k] === 'number' ? after[k] - before[k] : 'toggled']));
        rnghResults[id] = { touch, fired };
      }
      const rnghMap = (await run(platform, 'touchmap', {})).result.nodes;
      check(`${platform}: Gesture Handler and native controls: predicted receivers are what a real tap fires`, () => {
        for (const [id, e] of Object.entries(expectations)) {
          const { touch, fired } = rnghResults[id];
          assert.deepEqual(fired, e.fires, `${id}: a real tap fired ${JSON.stringify(fired)}`);
          const rec = touch.receiver;
          // A scroll view "receives" a tap that nothing else takes, and fires nothing: the same outcome.
          if (e.receiver === null) assert.ok(!rec || /ScrollView/.test(String(rec.type)), `${id}: predicted ${JSON.stringify(rec)}, but a tap fires nothing`);
          else assert.ok(rec && (rec.testID === e.receiver || rec.decidedIn === e.receiver), `${id}: predicted ${JSON.stringify(rec)}`);
          const also = touch.alsoFires;
          if (e.also === null) assert.ok(!also, `${id}: predicted a second handler ${JSON.stringify(also)}`);
          else assert.ok(also && (also.testID === e.also || also.decidedIn === e.also), `${id}: predicted second handler ${JSON.stringify(also)}`);
          if (e.drag) assert.ok((touch.dragTakers || []).some((d) => d.gesture === e.drag), `${id}: drag takers ${JSON.stringify(touch.dragTakers)}`);
        }
        assert.ok(rnghMap.some((n) => n.testID === 'rb' && (n.handlers || []).includes('rngh:button')), 'the RectButton is listed by touches');
      });
      await run(platform, 'scroll', { testID: 'main', to: 'start' });

      // Continuous scrolling over content, like a person: up and down without lifting, then a fling.
      const mainOffset = async () => ((await run(platform, 'measure', { visibleOnly: false, match: { testID: 'main' } })).result.joined.find((j) => j.native && j.native.scroll).native.contentOffset || { y: 0 }).y;
      const mainRect = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'main' } })).result.joined.find((j) => j.native && j.native.scroll).native.screenVisibleRect;
      await run(platform, 'scroll', { testID: 'main', y: 1200 });
      await sleep(500);
      // A spot on content without touch handlers: the left gutter, away from the pad.
      const spot = { x: mainRect.x + 8, y: mainRect.y + mainRect.h * 0.5 };
      const o0 = await mainOffset();
      const back = (await run(platform, 'gesture', gestures.moves(spot, 'up 25%, down 25%', mainRect, { repeat: 3, duration: 250 }))).result;
      const o1 = await mainOffset();
      await sleep(800);
      const o2 = await mainOffset();
      const flingPlan = gestures.path([{ x: spot.x, y: mainRect.y + mainRect.h * 0.7 }, { x: spot.x, y: mainRect.y + mainRect.h * 0.4 }], { duration: 120, release: 'fling' });
      const f0 = await mainOffset();
      await run(platform, 'gesture', flingPlan);
      const f1 = await mainOffset();
      await sleep(1500);
      const f2 = await mainOffset();
      await run(platform, 'scroll', { testID: 'main', to: 'start' });
      check(`${platform}: continuous up and down scrolling ends near where it started, and a held release does not fling`, () => {
        assert.equal(back.ok, true, JSON.stringify(back));
        assert.ok(Math.abs(o1 - o0) < 40, `offset ${o0} -> ${o1}`);
        // A fling coasts hundreds of points; Android's scroll view may settle a couple after a held release.
        assert.ok(Math.abs(o2 - o1) < 8, `kept moving after a held release: ${o1} -> ${o2}`);
      });
      const ss = (await run(platform, 'scrollstate', {})).result;
      const mainSS = (ss.scrollers || []).find((x) => x.testID === 'main');
      const mainNow = await mainOffset();
      check(`${platform}: scrollstate reports scroll views natively, with the offset measure reports`, () => {
        assert.ok(mainSS, JSON.stringify(ss));
        assert.ok(Math.abs(mainSS.offset.y - mainNow) < 1, `scrollstate ${mainSS.offset.y} vs measure ${mainNow}`);
      });
      check(`${platform}: a fast swipe released while moving flings the scroll view`, () => {
        assert.ok(f1 - f0 > 100, `the swipe itself moved ${f1 - f0}`);
        assert.ok(f2 - f1 > 30, `after release it moved ${f2 - f1}`);
      });

      // perf across an app restart: the server holds the session; the restarted app resumes it.
      // Needs the device to restart the app on: IOS_UDID (simulator) / ANDROID_SERIAL (emulator).
      const target = platform === 'ios' ? process.env.IOS_UDID : process.env.ANDROID_SERIAL;
      if (target) {
        const { execFileSync: x } = require('child_process');
        const restart = () => {
          if (platform === 'ios') {
            x('xcrun', ['simctl', 'terminate', target, BUNDLE], { stdio: 'ignore' });
            x('xcrun', ['simctl', 'launch', target, BUNDLE], { stdio: 'ignore' });
          } else {
            x('adb', ['-s', target, 'shell', 'am', 'force-stop', BUNDLE], { stdio: 'ignore' });
            x('adb', ['-s', target, 'shell', 'am', 'start', '-n', `${BUNDLE}/.MainActivity`], { stdio: 'ignore' });
          }
        };
        const waitForJs = async () => {
          for (let i = 0; i < 60; i++) {
            await sleep(500);
            try {
              const r = await run(platform, 'testids', {});
              if (r.ok && r.result && !r.result.error && JSON.stringify(r.result).includes('"main"')) return true;
            } catch {
              // Not connected again yet.
            }
          }
          return false;
        };
        // press-direct into view, from the top of the list (the app starts there after a restart).
        const showButton = async () => {
          await run(platform, 'scroll', { testID: 'main', to: 'start' });
          await sleep(400);
          const b = (await run(platform, 'measure', { visibleOnly: false, match: { testID: 'press-direct' } })).result.joined[0];
          const m = await mainOf();
          await run(platform, 'scroll', { testID: 'main', y: Math.max(0, b.native.screenFrame.y - m.native.screenFrame.y - 120) });
          await sleep(400);
        };
        await showButton();
        const rStart = cli('perf', 'start', 'restart');
        const session = (rStart.out.match(/session (p-[0-9a-f-]+)/) || [])[1];
        const tap1 = cli('tap', 'press-direct');
        await sleep(500);
        restart();
        const back = await waitForJs();
        await sleep(1500);
        await showButton();
        const tap2 = cli('tap', 'press-direct');
        await sleep(500);
        const tapBlock = cli('tap', 'block-js');
        await sleep(700);
        const tapJank = cli('tap', 'jank-js');  // 20 x 100 ms, 250 ms apart
        await sleep(5600);
        const rStop = cli('perf', 'stop', '--json');
        const rDump = cli('perf', 'dump', session || 'none', '--json');
        await run(platform, 'scroll', { testID: 'main', to: 'start' });
        check(`${platform}: perf goes on after the app restarts: one session on the server, both taps, the restart said`, () => {
          assert.equal(rStart.code, 0, rStart.out);
          assert.ok(session, rStart.out);
          assert.ok(back, 'the app did not come back');
          assert.equal(tap1.code, 0, tap1.out);
          assert.equal(tap2.code, 0, tap2.out);
          const rep = JSON.parse(rStop.out).result;
          assert.equal(rep.session, session, rStop.out.slice(0, 300));
          assert.ok(!rep.incomplete, JSON.stringify({ pending: rep.pendingOnDevice, missing: rep.missingChunks }));
          const labels = rep.interactions.map((i) => i.label);
          assert.equal(labels.filter((l) => l === 'tap press-direct').length, 2, JSON.stringify(labels));
          assert.ok(labels.indexOf('app restarted, recording resumed') > labels.indexOf('tap press-direct'), JSON.stringify(labels));
          assert.equal((rep.restarts || []).length, 1, JSON.stringify(rep.restarts));
          assert.ok(rep.restarts[0].downMs > 0, JSON.stringify(rep.restarts));
          const after = rep.interactions.filter((i) => i.label === 'tap press-direct').pop();
          assert.ok(after.reactCommits >= 1 && (after.mutations.update || 0) >= 1, JSON.stringify(after));
          // React renders are recorded after the restart too (the recorder is installed once React is).
          assert.ok(after.renders >= 1 && after.components.some((c) => c.causes.state), JSON.stringify(after.components));
          // 300 ms of blocked JS with no commit: the long-task probe saw it.
          assert.equal(tapBlock.code, 0, tapBlock.out);
          const blocked = rep.interactions.filter((i) => i.label === 'tap block-js').pop();
          assert.ok(blocked && blocked.jsBlockedMs >= 200 && blocked.jsBlockedMs <= 450, JSON.stringify(blocked));
          assert.ok((rep.findings || []).some((f) => f.rule === 'js-blocked'), JSON.stringify((rep.findings || []).map((f) => f.rule)));
          // Every one of 20 short stalls is seen (a probe is queued inside each), each close to its 100 ms.
          assert.equal(tapJank.code, 0, tapJank.out);
          const jank = rep.interactions.filter((i) => i.label === 'tap jank-js').pop();
          assert.ok(jank && jank.jsLongTasks >= 19 && jank.jsBlockedMs >= 1500 && jank.jsBlockedMs <= 2200, JSON.stringify(jank));
          const again = JSON.parse(rDump.out).result;  // the stored session, read again
          assert.equal(again.interactions.length, rep.interactions.length);
        });
      } else {
        console.log(`skip  ${platform}: perf across an app restart (set ${platform === 'ios' ? 'IOS_UDID' : 'ANDROID_SERIAL'})`);
      }
    }
    if (results.ios && results.android) {
      check('ios and android agree on every platform-independent verdict', () => {
        const verdicts = (p) => Object.fromEntries(results[p].fits.result.nodes.filter((n) => EXPECTED[n.testID]).map((n) => [n.testID, n.verdict]));
        assert.deepEqual(verdicts('ios'), verdicts('android'));
      });
    }
  } finally {
    if (server) await server.close();
  }
  console.log(failures ? `\n${failures} check(s) failed` : '\nall end-to-end checks passed');
  process.exit(failures ? 1 : 0);
}

main().catch((e) => {
  console.error(e.message);
  process.exit(1);
});
