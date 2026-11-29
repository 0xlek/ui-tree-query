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

const PORT = Number(process.env.PORT || 8347);
// Other apps with the module may be connected too; select by app name and platform together.
const APP = 'ui-tree-query-example';
const platforms = process.argv.slice(2).length ? process.argv.slice(2) : ['ios', 'android'];

// Verdicts that do not depend on screen size.
const EXPECTED = {
  title: 'fits', 'box-a': 'fits', 'box-b': 'fits', 'box-c': 'fits', 'clipped-child': 'fits',
  clipper: 'clipping-content', squeezed: 'truncated', 'shrunk-a': 'squeezed', 'shrunk-b': 'squeezed',
  'overflow-parent': 'overflowing', 'overflow-child': 'fits', wrapping: 'wraps', 'truncated-2': 'truncated',
  'padded-fits': 'wraps', 'padded-cut': 'truncated', 'clip-mode': 'truncated', 'height-cut': 'truncated',
  // scroll content past the edge and nested Text are not layout problems
  'nested-text': 'fits', 'press-me': 'fits', chips: 'fits', 'chip-0': 'fits', 'chip-7': 'fits',
  'field-name': 'fits', 'field-secret': 'fits',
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
        const differs = measure.result.joined.filter((j) => j.testID && !j.testID.startsWith('chart-') && j.react.box && Math.abs(j.react.box.y - j.react.layout.y) > 0.5).map((j) => j.testID);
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

      await run(platform, 'focus', { testID: 'field-bottom' });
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
