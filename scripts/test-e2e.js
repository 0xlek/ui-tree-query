#!/usr/bin/env node
'use strict';
// End-to-end check against the example app running on real simulators/emulators: every layer
// (native snapshot, JS walker, C++ core, server) together. Uses a running `uitq serve` on PORT,
// or starts a server itself and waits for the apps to reconnect.
// Usage: node scripts/test-e2e.js [ios] [android]     (default: both)

const assert = require('assert/strict');
const zlib = require('zlib');

/** Share of pixels that are not near-black in an 8- or 16-bit RGB/RGBA PNG; a blank frame is close to 0. */
function inkShare(png) {
  const width = png.readUInt32BE(16);
  const height = png.readUInt32BE(20);
  const bps = png[24] / 8; // bytes per sample
  const channels = png[25] === 6 ? 4 : png[25] === 2 ? 3 : 0;
  if ((bps !== 1 && bps !== 2) || !channels) throw new Error(`unsupported PNG (bit depth ${png[24]}, colour type ${png[25]})`);
  const bpp = channels * bps;
  const idat = [];
  for (let i = 8; i + 8 <= png.length;) {
    const len = png.readUInt32BE(i);
    if (png.toString('ascii', i + 4, i + 8) === 'IDAT') idat.push(png.subarray(i + 8, i + 8 + len));
    i += 12 + len;
  }
  const raw = zlib.inflateSync(Buffer.concat(idat));
  const stride = width * bpp;
  const prev = Buffer.alloc(stride);
  const row = Buffer.alloc(stride);
  let ink = 0;
  for (let y = 0; y < height; y++) {
    const off = y * (stride + 1);
    const filter = raw[off];
    for (let x = 0; x < stride; x++) {
      const a = x >= bpp ? row[x - bpp] : 0;
      const b = prev[x];
      const c = x >= bpp ? prev[x - bpp] : 0;
      let v = raw[off + 1 + x];
      if (filter === 1) v += a;
      else if (filter === 2) v += b;
      else if (filter === 3) v += (a + b) >> 1;
      else if (filter === 4) {
        const pa = Math.abs(b - c), pb = Math.abs(a - c), pc = Math.abs(a + b - 2 * c);
        v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
      }
      row[x] = v & 0xff;
    }
    // High byte of each of R, G, B.
    for (let x = 0; x < stride; x += bpp) if (row[x] > 16 || row[x + bps] > 16 || row[x + 2 * bps] > 16) ink++;
    row.copy(prev);
  }
  return ink / (width * height);
}
const path = require('path');
const { query, api, NoServer } = require(path.join(__dirname, '../packages/ui-tree-query-cli/src/client'));
const { createServer } = require(path.join(__dirname, '../packages/ui-tree-query-cli/src/server'));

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
        const differs = measure.result.joined.filter((j) => j.testID && j.react.box && Math.abs(j.react.box.y - j.react.layout.y) > 0.5).map((j) => j.testID);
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

      const ids = await run(platform, 'testids', { visibleOnly: false });
      check(`${platform}: testids lists every fixture test id once, in screen order`, () => {
        const list = ids.result.testIDs.map((e) => e.testID);
        for (const id of [...Object.keys(EXPECTED), ...Object.keys(STATUS), 'past-edge', 'rotated']) assert.ok(list.includes(id), id);
        assert.equal(ids.result.duplicateTestIDs, undefined);
        const ys = ids.result.testIDs.filter((e) => e.screenFrame).map((e) => e.screenFrame.y);
        assert.deepEqual(ys, [...ys].sort((a, b) => a - b));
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
