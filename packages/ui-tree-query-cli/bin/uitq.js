#!/usr/bin/env node
'use strict';

const fs = require('fs');
const path = require('path');
const { parseArgs } = require('util');
const { spawn } = require('child_process');
const { createServer } = require('../src/server');
const { query, api } = require('../src/client');
const format = require('../src/format');
const { parseReference, referenceScreen, referenceParents, appFrames, compare, allowNodes, glob } = require('../src/compare');
const { compareStyles, deltaE, flatten: flattenStyle } = require('../src/styles');
const { decodePng, pixelAt } = require('../src/png');
const traceFmt = require('../src/trace');
const { version } = require('../package.json');

const QUERY_COMMANDS = ['ping', 'tree', 'measure', 'fits', 'squeezed', 'testids', 'styles'];
const FPS_ACTIONS = ['status', 'show', 'hide', 'start', 'stop', 'read', 'list'];

const HELP = `uitq ${version} · ui-tree-query CLI

Usage
  uitq serve                   Start the server and web UI
  uitq devices                 List every app and device the server knows, with state
  uitq devices --prune         Forget all disconnected devices
  uitq forget <id>             Forget one disconnected device
  uitq <command> [options]     Query an app

Commands
  ping        Check that the app answers
  tree        React host tree with status and fit verdicts
  measure     React vs native rects, visibility and fit, per node
  fits        Fit verdict for every node
  squeezed    Only nodes that do not fit (--wraps also lists text that wraps). --allow 'glob[=verdict]'
              (repeatable, matches testID or text) counts intended issues instead of listing them;
              with --allow, anything left makes the command exit 1
  styles      Declared (React) vs rendered (native) styles per element: colors, borders, radii,
              shadows, opacity, blend modes, blur / Liquid Glass effects, SVG fills and strokes, text
              font and color. --diffs shows only properties where the two disagree
  pixel       The color on screen: uitq pixel <x> <y>, or uitq pixel --testID <id> (inside its corner)
  testids     Every test id on screen (React and native), top to bottom; --plain prints one id per line
  tap         Press an element like a user would: uitq tap <testID> [--index n]
              (calls the onPress of the element or its nearest pressable ancestor)
  scroll      Scroll a ScrollView: uitq scroll <testID> [--to end|start] [--x n] [--y n] [--animated]
              (onScroll fires on both platforms; Android fires no momentum-end events for it)
  focus       Focus a text field (shows the keyboard): uitq focus <testID>
  type        Type like a keyboard does: uitq type <testID> "text" [--clear] [--submit]
              (--submit presses return 300 ms after typing, once the app has re-rendered)
              (fires onChangeText / onSubmitEditing; prints the field afterwards and whether
              the keyboard covers it)
  blur        Unfocus a field, or with no testID dismiss the keyboard: uitq blur [testID]
  compare     Compare frames with reference rectangles: uitq compare ref.json [--tolerance 1]
              [--align <testID>] [--check xywh] [--ignore 'glob,glob'] [--ignore-within 'glob']
              [--anchor left|any] [--verbose]; --ignore-within also skips everything inside a match;
              exits 1 when anything is off or missing. ref.json maps testID to [x, y, w, h] (e.g. from
              getBoundingClientRect in an HTML design), optionally with "screen": {"w": 390, "h": 844}
              and "parents": {testID: parent testID} (the design's nesting, used by --ignore-within
              and --anchor any; without it, containment is guessed from the rectangles).
              --anchor any accepts x when the element keeps its left, right, centre or proportional
              position on the screen or inside its smallest containing reference element.
              --styles compares the reference's "styles" (colors as ΔE, borders, radii, text, SVG)
              with what the app renders instead of frames (--color-tolerance 2.3)
  screenshot  Save what is on screen: uitq screenshot -o screen.jpg [--scale 2] [--quality 0.8] [--png]
  trace       Record values over time (animations, worklet styles, gestures, rendered views):
                uitq trace start <tag> [--watch 'sheet,backdrop'] [--props frame,opacity,transform,backgroundColor,radius]
                                 [--max ms] [--capacity slots] [--keep first|last] [--no-interpolations]
                uitq trace watch <tag> <testID>...   also sample these views natively on every frame
                uitq trace stop [tag]                stop one recording, or all
                uitq trace dump [tag] [--all] [--raw [--limit n]] [--json]
                                 animations with curve, overshoot, velocity and frame pacing; declared vs
                                 rendered lag; interpolations; findings. Default tag: the latest recording.
                uitq trace check <tag> '<expectation>'...   exits 1 when one fails, e.g.
                                 'sheet.translateY: 600 -> 0 in 200..400ms'  'no-overshoot backdrop.opacity'
                                 'fps sheet.translateY >= 55'  'lag sheet.translateY <= 2 frames'  'no-drops'
                uitq trace list | clear [tag]
              In the app: import { trace } from '@0xlek/ui-tree-query' — trace.start/log/mark/style/watch,
              callable from worklets. Add '@0xlek/ui-tree-query/babel' to babel plugins to record every
              Reanimated interpolate/interpolateColor call with its call site.
  fps         FPS from hardware vsync timestamps:
                uitq fps show | hide         on-screen counter (numbers only)
                uitq fps                     current fps, display refresh rate, recordings
                uitq fps start [--interval ms]   record one sample per interval (default 1000)
                uitq fps stop [--id fps-1]   stop and print the recording (--csv for all samples)
                uitq fps read [--id fps-1]   read a recording; stopped ones are kept for 30 minutes
                uitq fps list

Options
  -p, --port <n>       Port for apps, web UI and API (default 8347)
      --host <addr>    serve: address to bind (default 127.0.0.1, use 0.0.0.0 for devices on your network)
      --open           serve: open the web UI in a browser
  -d, --device <sel>   App to query: id or id prefix (ios-3fa9c1), bundle id, app name, label,
                       platform or device name. Repeat it (or use commas) to narrow:
                       -d finance-sample -d ios -d "iPhone 17e".
                       Optional when exactly one app is connected
      --all            Include hidden and off-screen nodes
      --testID <id>    Only nodes with this testID
      --type <name>    Only nodes of this host type, e.g. RCTText
      --owner <name>   Only nodes rendered by this component
      --text <text>    Only nodes whose text contains this
      --tag <n>        Only the node with this native tag
      --json           Print the raw response
      --wait <s>       Without a running server, wait this long for an app (default 15)
      --prune          devices: forget all disconnected devices
  -o, --out <file>     screenshot: where to write the image (default screenshot-<device>.<ext>)
      --scale <n>      screenshot: pixels per pt/dp, 0.1 to 4 (default 1; the device scale gives full resolution)
      --quality <n>    screenshot: JPEG quality, 0.1 to 1 (default 0.7)
      --png            screenshot: save a PNG instead of a JPEG
      --settle <ms>    tap, scroll: wait this long for the app to re-render before returning (default 300);
                       focus, type, blur: wait at most this long for the keyboard and the field to stop
                       moving before judging whether the keyboard covers it (default 3000; 0 = don't wait);
                       screenshot: wait this long before capturing (default 0)
  -h, --help           Show this help
  -v, --version        Show the version

Without a running "uitq serve", query commands start a temporary server on the
port and wait for the app to reconnect, which takes about two seconds.
Devices are remembered in ~/.uitq/devices.json (set UITQ_HOME to move it).`;

async function main() {
  const { values: o, positionals } = parseArgs({
    allowPositionals: true,
    options: {
      port: { type: 'string', short: 'p', default: process.env.UI_TREE_QUERY_PORT || '8347' },
      host: { type: 'string', default: '127.0.0.1' },
      open: { type: 'boolean', default: false },
      device: { type: 'string', short: 'd', multiple: true },
      all: { type: 'boolean', default: false },
      testID: { type: 'string' },
      type: { type: 'string' },
      owner: { type: 'string' },
      text: { type: 'string' },
      tag: { type: 'string' },
      json: { type: 'boolean', default: false },
      wait: { type: 'string', default: '15' },
      prune: { type: 'boolean', default: false },
      out: { type: 'string', short: 'o' },
      scale: { type: 'string' },
      quality: { type: 'string' },
      png: { type: 'boolean', default: false },
      plain: { type: 'boolean', default: false },
      csv: { type: 'boolean', default: false },
      id: { type: 'string' },
      interval: { type: 'string' },
      wraps: { type: 'boolean', default: false },
      index: { type: 'string' },
      to: { type: 'string' },
      x: { type: 'string' },
      y: { type: 'string' },
      animated: { type: 'boolean', default: false },
      settle: { type: 'string', default: '300' },
      clear: { type: 'boolean', default: false },
      submit: { type: 'boolean', default: false },
      tolerance: { type: 'string', default: '1' },
      align: { type: 'string' },
      check: { type: 'string', default: 'xywh' },
      verbose: { type: 'boolean', default: false },
      ignore: { type: 'string', multiple: true },
      'ignore-within': { type: 'string', multiple: true },
      allow: { type: 'string', multiple: true },
      anchor: { type: 'string', default: 'left' },
      'ref-width': { type: 'string' },
      diffs: { type: 'boolean', default: false },
      styles: { type: 'boolean', default: false },
      'color-tolerance': { type: 'string', default: '2.3' },
      watch: { type: 'string', multiple: true },
      props: { type: 'string' },
      max: { type: 'string' },
      capacity: { type: 'string' },
      keep: { type: 'string' },
      'no-interpolations': { type: 'boolean', default: false },
      raw: { type: 'boolean', default: false },
      limit: { type: 'string' },
      help: { type: 'boolean', short: 'h', default: false },
      version: { type: 'boolean', short: 'v', default: false },
    },
  });
  const cmd = positionals[0];
  const device = o.device && o.device.length ? o.device.join(',') : undefined;
  if (!/^\d+$/.test(o.port) || Number(o.port) < 1 || Number(o.port) > 65535) throw new Error('--port must be a number from 1 to 65535');
  const port = Number(o.port);
  if (o.version) return console.log(version);
  if (o.help || !cmd) return console.log(HELP);

  if (cmd === 'serve') return serve({ port, host: o.host, open: o.open });

  if (cmd === 'devices') {
    if (o.prune) {
      const { removed } = await api({ port, method: 'DELETE', path: '/api/devices' });
      return console.log(`Forgot ${removed} disconnected device${removed === 1 ? '' : 's'}.`);
    }
    const list = await api({ port, path: '/api/devices' });
    return console.log(o.json ? JSON.stringify(list, null, 2) : format.devices(list));
  }

  if (cmd === 'forget') {
    if (!positionals[1]) throw new Error('Usage: uitq forget <id>');
    await api({ port, method: 'DELETE', path: `/api/devices/${encodeURIComponent(positionals[1])}` });
    return console.log(`Forgot ${positionals[1]}.`);
  }

  if (!/^\d+$/.test(o.wait)) throw new Error('--wait must be a whole number of seconds');

  if (cmd === 'screenshot') {
    const params = {};
    for (const k of ['scale', 'quality']) {
      if (o[k] === undefined) continue;
      if (!/^\d*\.?\d+$/.test(o[k])) throw new Error(`--${k} must be a number`);
      params[k] = Number(o[k]);
    }
    if (o.png) params.format = 'png';
    // --settle defaults to 300 for tap/scroll; for screenshot only an explicit value waits.
    if (process.argv.some((a) => a === '--settle' || a.startsWith('--settle='))) {
      await new Promise((r) => setTimeout(r, Math.min(wholeNumber(o.settle, '--settle'), 10000)));
    }
    const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    const shot = res && res.result && res.result.screenshot;
    if (res.ok === false || !shot || typeof shot.image !== 'string' || !shot.image) {
      throw new Error((shot && shot.error) || res.error || 'The app returned no image');
    }
    const ext = shot.format === 'png' ? 'png' : 'jpg';
    const file = path.resolve(o.out || `screenshot-${String(res.device).replace(/[^a-z0-9-]/gi, '')}.${ext}`);
    fs.writeFileSync(file, Buffer.from(shot.image, 'base64'));
    return console.log(`${file}  ${shot.pixelWidth}×${shot.pixelHeight}px · screen ${shot.w}×${shot.h} at ${shot.scale}x · ${res.device}`);
  }

  if (cmd === 'fps') {
    const action = positionals[1] || 'status';
    if (!FPS_ACTIONS.includes(action)) throw new Error(`Unknown fps action "${action}". Use one of: ${FPS_ACTIONS.join(', ')}`);
    const params = { action };
    if (o.id) params.id = o.id;
    if (o.interval !== undefined) {
      if (!/^\d+$/.test(o.interval)) throw new Error('--interval must be a whole number of milliseconds');
      params.interval = Number(o.interval);
    }
    const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    const out = format.fps(res, { csv: o.csv });
    if (res.result && res.result.error) throw new Error(res.result.error);
    return console.log(out);
  }

  if (cmd === 'trace') {
    const action = positionals[1] || 'list';
    const ACTIONS = ['start', 'stop', 'list', 'dump', 'check', 'clear', 'watch'];
    if (!ACTIONS.includes(action)) throw new Error(`Unknown trace action "${action}". Use one of: ${ACTIONS.join(', ')}`);
    const params = { action: action === 'check' ? 'dump' : action };
    const tag = positionals[2];
    if (tag) params.tag = tag;
    const list = (v) => v.flatMap((x) => x.split(',')).map((x) => x.trim()).filter(Boolean);
    const props = o.props ? list([o.props]) : undefined;
    if (action === 'start') {
      if (!tag) throw new Error('Usage: uitq trace start <tag> [--watch <testIDs>] [--props frame,opacity,transform] [--max ms] [--capacity n] [--keep last]');
      if (o.max !== undefined) params.max = wholeNumber(o.max, '--max');
      if (o.capacity !== undefined) params.capacity = wholeNumber(o.capacity, '--capacity');
      if (o.keep !== undefined) params.keep = o.keep;
      if (o['no-interpolations']) params.interpolations = false;
      if (o.watch) params.watch = { ids: list(o.watch), ...(props ? { props } : {}) };
    }
    if (action === 'watch') {
      const ids = list([...positionals.slice(3), ...(o.watch || [])]);
      if (!tag || !ids.length) throw new Error('Usage: uitq trace watch <tag> <testID>... [--props frame,opacity,transform,backgroundColor,radius]');
      params.ids = ids;
      if (props) params.props = props;
    }
    if (action === 'dump' && o.raw) {
      params.raw = true;
      if (o.limit !== undefined) params.limit = wholeNumber(o.limit, '--limit');
    }
    const expectations = action === 'check' ? positionals.slice(3) : [];
    if (action === 'check' && !expectations.length) {
      throw new Error(`Usage: uitq trace check <tag> '<expectation>'...\nExpectations:\n  ${traceFmt.GRAMMAR.join('\n  ')}`);
    }
    const parsed = expectations.map((e) => traceFmt.parseExpectation(e));
    const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    const result = res.result || {};
    if (res.ok === false || result.ok === false) throw new Error(result.error || res.error || 'trace failed');
    if (action === 'check') {
      const rows = parsed.map((e) => traceFmt.evaluate(result, e));
      if (o.json) console.log(JSON.stringify(rows, null, 2));
      else for (const r of rows) console.log(`${r.ok ? format.c.green('pass') : format.c.red('FAIL')}  ${r.text}  ${format.c.dim(r.detail)}`);
      if (rows.some((r) => !r.ok)) process.exitCode = 1;
      return;
    }
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    if (action === 'dump') return console.log(traceFmt.summary(result, format.c, { all: o.all }));
    if (action === 'stop') {
      const stopped = result.stopped || [];
      if (!stopped.length) return console.log('No running trace recording' + (tag ? ` "${tag}"` : '') + '.');
      return console.log(traceFmt.list({ recordings: stopped }, format.c) + `\nRead it with: uitq trace dump ${stopped.length === 1 ? stopped[0].tag : '<tag>'}`);
    }
    if (action === 'clear') return console.log(`Cleared ${result.cleared} recording${result.cleared === 1 ? '' : 's'}.`);
    if (action === 'start' || action === 'watch') return console.log(traceFmt.list({ recordings: [result] }, format.c));
    return console.log(traceFmt.list(result, format.c));
  }

  if (cmd === 'tap' || cmd === 'scroll') {
    const testID = positionals[1] || o.testID;
    if (!testID) throw new Error(`Usage: uitq ${cmd} <testID>`);
    const params = { testID };
    if (o.index !== undefined) params.index = wholeNumber(o.index, '--index');
    if (cmd === 'scroll') {
      if (o.to !== undefined) {
        if (o.to !== 'end' && o.to !== 'start') throw new Error('--to must be "end" or "start"');
        params.to = o.to;
      }
      for (const k of ['x', 'y']) {
        if (o[k] === undefined) continue;
        if (!/^-?\d*\.?\d+$/.test(o[k])) throw new Error(`--${k} must be a number`);
        params[k] = Number(o[k]);
      }
      if (o.animated) params.animated = true;
    }
    const settle = wholeNumber(o.settle, '--settle');
    const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    if (o.json) return console.log(JSON.stringify(res, null, 2));
    if (res.ok === false) throw new Error(res.error || 'The app returned an error');
    if (!res.result || res.result.ok !== true) throw new Error((res.result && res.result.error) || `${cmd} failed`);
    if (settle) await new Promise((r) => setTimeout(r, Math.min(settle, 10000)));
    let position;
    if (cmd === 'scroll') {
      // Read back where the ScrollView really is: requests past the content are clamped by the platform.
      const m = await query({ port, device: res.device, cmd: 'measure', params: { visibleOnly: false, match: { testID } }, waitMs: Number(o.wait) * 1000 });
      const j = m.result && Array.isArray(m.result.joined) ? m.result.joined.find((e) => e.native && e.native.scroll) : null;
      if (j) {
        const n = j.native;
        const f = n.frame || {};
        const size = n.contentSize || {};
        position = {
          offset: n.contentOffset || { x: 0, y: 0 },
          max: { x: Math.max(0, (size.w || 0) - (f.w || 0)), y: Math.max(0, (size.h || 0) - (f.h || 0)) },
          requested: params.to ? undefined : { x: params.x, y: params.y },
        };
      }
    }
    return console.log(format.action(res, position));
  }

  if (cmd === 'focus' || cmd === 'type' || cmd === 'blur') {
    const testID = positionals[1] || o.testID;
    if (!testID && cmd !== 'blur') throw new Error(cmd === 'type' ? 'Usage: uitq type <testID> "text" [--clear] [--submit]' : `Usage: uitq ${cmd} <testID>`);
    const params = {};
    if (testID) params.testID = testID;
    if (o.index !== undefined) params.index = wholeNumber(o.index, '--index');
    if (cmd === 'type') {
      if (positionals[2] === undefined && !o.clear) throw new Error('Usage: uitq type <testID> "text" [--clear] [--submit]');
      params.text = positionals[2] ?? '';
      if (o.clear) params.clear = true;
      if (o.submit) params.submit = true;
    }
    // Keyboards animate in and out, and the app may scroll the field into view after them. The result
    // is read once the keyboard rect and the field's frame stop changing (up to --settle ms, default 3000).
    const settle = process.argv.some((a) => a === '--settle' || a.startsWith('--settle=')) ? wholeNumber(o.settle, '--settle') : 3000;
    // Like a person: type, let the app re-render, then press return. Pressing return in the same native
    // turn would let onSubmitEditing see state from before the typed text.
    const submitLater = cmd === 'type' && params.submit && (params.text || params.clear);
    if (submitLater) delete params.submit;
    let res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
    if (submitLater && res.result && res.result.ok === true) {
      await new Promise((r) => setTimeout(r, 300));
      res = await query({ port, device: res.device, cmd, params: { testID, ...(params.index !== undefined ? { index: params.index } : {}), text: '', submit: true }, waitMs: Number(o.wait) * 1000 });
    }
    if (o.json && !settle) return console.log(JSON.stringify(res, null, 2));
    if (res.ok === false) throw new Error(res.error || 'The app returned an error');
    if (!res.result || res.result.ok !== true) throw new Error((res.result && res.result.error) || `${cmd} failed`);
    const read = async () => {
      const f = await query({ port, device: res.device, cmd: 'fits', params: { visibleOnly: false, ...(testID ? { match: { testID } } : {}) }, waitMs: Number(o.wait) * 1000 });
      const n = testID && f.result && Array.isArray(f.result.nodes) ? f.result.nodes.find((x) => x.input) || f.result.nodes[0] : null;
      return {
        keyboard: f.result ? f.result.keyboard : undefined,
        input: n && n.input,
        issue: n && Array.isArray(n.issues) ? n.issues.find((i) => i.kind === 'under-keyboard') : undefined,
        // What has to stop moving: the keyboard and the field's on-screen frame. Compared as numbers in a
        // fixed order (iOS serializes object keys in no particular order).
        key: (() => {
          const kb = (f.result && f.result.keyboard) || {};
          const fr = (n && (n.screenFrame || n.frame)) || {};
          return [kb.x, kb.y, kb.w, kb.h, fr.x, fr.y, fr.w, fr.h].map((v) => (typeof v === 'number' ? Math.round(v * 10) / 10 : null)).join(',') +
            `|${!!(n && n.input && n.input.focused)}`;
        })(),
      };
    };
    let after;
    let settledMs;
    if (settle) {
      // Poll every 100 ms; settled after 3 identical reads (200 ms without movement), never before 300 ms.
      const start = Date.now();
      const limit = Math.min(settle, 10000);
      let last = null;
      let same = 0;
      await new Promise((r) => setTimeout(r, Math.min(300, limit)));
      for (;;) {
        after = await read();
        same = last !== null && after.key === last ? same + 1 : 0;
        last = after.key;
        if (same >= 2) { settledMs = Date.now() - start; break; }
        if (Date.now() - start >= limit) break;
        await new Promise((r) => setTimeout(r, 100));
      }
      if (settledMs === undefined) after.unsettled = limit;
      else after.settledMs = settledMs;
    } else if (testID) {
      after = await read();
    }
    if (after) delete after.key;
    if (!testID && after) {
      delete after.input;
      delete after.issue;
    }
    if (o.json) return console.log(JSON.stringify({ ...res, after }, null, 2));
    return console.log(format.action(res, after));
  }

  if (cmd === 'compare') {
    if (!positionals[1]) throw new Error('Usage: uitq compare <reference.json>');
    let data;
    try {
      data = JSON.parse(fs.readFileSync(positionals[1], 'utf8'));
    } catch (e) {
      throw new Error(`Cannot read ${positionals[1]}: ${e.message}`);
    }
    if (o.styles) {
      if (!data || typeof data.styles !== 'object' || !data.styles) throw new Error(`${positionals[1]} has no "styles"; regenerate it with styles`);
      if (!/^\d*\.?\d+$/.test(o['color-tolerance'])) throw new Error('--color-tolerance must be a number');
      const skip = (o.ignore || []).flatMap((s) => s.split(',')).map((s) => s.trim()).filter(Boolean).map(glob);
      const res = await query({ port, device, cmd: 'styles', params: { visibleOnly: false }, waitMs: Number(o.wait) * 1000 });
      if (res.ok === false) throw new Error(res.error || 'The app returned an error');
      const rows = compareStyles(data.styles, res.result && res.result.nodes, { colorTolerance: Number(o['color-tolerance']), only: (id) => !skip.some((re) => re.test(id)) });
      if (o.json) console.log(JSON.stringify({ device: res.device, rows }, null, 2));
      else console.log(format.compareStyles(res, rows, { all: o.verbose }));
      if (rows.some((r) => r.status !== 'ok')) process.exitCode = 1;
      return;
    }
    const reference = parseReference(data);
    if (!/^\d*\.?\d+$/.test(o.tolerance)) throw new Error('--tolerance must be a number');
    if (!/^[xywh]+$/.test(o.check)) throw new Error('--check takes any of the letters x, y, w, h');
    const res = await query({ port, device, cmd: 'measure', params: { visibleOnly: false }, waitMs: Number(o.wait) * 1000 });
    if (res.ok === false) throw new Error(res.error || 'The app returned an error');
    if (o.anchor !== 'left' && o.anchor !== 'any') throw new Error('--anchor must be "left" or "any"');
    let refScreen = referenceScreen(data);
    if (o['ref-width'] !== undefined) {
      if (!/^\d*\.?\d+$/.test(o['ref-width'])) throw new Error('--ref-width must be a number');
      refScreen = { w: Number(o['ref-width']), h: refScreen ? refScreen.h : 0 };
    }
    const list = (v) => (v || []).flatMap((s) => s.split(',')).map((s) => s.trim()).filter(Boolean);
    const ignore = list(o.ignore);
    const ignoreWithin = list(o['ignore-within']);
    const report = compare(reference, appFrames(res.result), {
      tolerance: Number(o.tolerance), align: o.align, check: o.check, ignore, ignoreWithin, anchor: o.anchor, parents: referenceParents(data), refScreen, appScreen: res.result && res.result.screen,
    });
    if (o.json) console.log(JSON.stringify({ device: res.device, ...report }, null, 2));
    else console.log(format.compare(res, report, { all: o.verbose }));
    if (report.rows.some((r) => r.status !== 'ok' && r.status !== 'unmeasurable')) process.exitCode = 1;
    return;
  }

  if (cmd === 'pixel') {
    let x;
    let y;
    let node;
    if (o.testID) {
      const s = await query({ port, device, cmd: 'styles', params: { visibleOnly: false, match: { testID: o.testID } }, waitMs: Number(o.wait) * 1000 });
      node = s.result && Array.isArray(s.result.nodes) ? s.result.nodes.find((n) => n.screenFrame) : null;
      if (!node) throw new Error(`No element with testID "${o.testID}" and a native view`);
      if (node.status && node.status !== 'visible' && node.status !== 'clipped') {
        throw new Error(`"${o.testID}" is ${node.status}${node.status === 'offscreen' ? ' (scroll it into view first)' : node.status === 'keyboard' ? ' (behind the keyboard; run uitq blur)' : ''}, so the screen does not show it`);
      }
      // Inside the top-left corner of the part that is on screen, past the border and the corner arc:
      // usually the element's own background. The visible rect excludes what a scroll view clips.
      const f = node.screenVisibleRect && node.screenVisibleRect.w > 0 && node.screenVisibleRect.h > 0 ? node.screenVisibleRect : node.screenFrame;
      const st = flattenStyle(node.native);
      const inset = Math.max(st['borderWidths.left'] || 0, st['borderWidths.top'] || 0, (st['radii.topLeft'] || 0) * 0.3) + 2;
      x = f.x + Math.min(inset, f.w / 2);
      y = f.y + Math.min(inset, f.h / 2);
    } else {
      if (!/^-?\d*\.?\d+$/.test(positionals[1] || '') || !/^-?\d*\.?\d+$/.test(positionals[2] || '')) throw new Error('Usage: uitq pixel <x> <y>  or  uitq pixel --testID <id>');
      x = Number(positionals[1]);
      y = Number(positionals[2]);
    }
    const scale = 3;
    const res = await query({ port, device, cmd: 'screenshot', params: { scale, format: 'png' }, waitMs: Number(o.wait) * 1000 });
    const shot = res.result && res.result.screenshot;
    if (!shot || !shot.image) throw new Error((shot && shot.error) || 'The app returned no image');
    if (!(x >= 0 && y >= 0 && x < shot.w && y < shot.h)) {
      throw new Error(`${Math.round(x * 10) / 10},${Math.round(y * 10) / 10} is outside the ${shot.w}×${shot.h} screen`);
    }
    const img = decodePng(Buffer.from(shot.image, 'base64'));
    const color = pixelAt(img, x * (img.width / shot.w), y * (img.height / shot.h));
    const out = { device: res.device, x: Math.round(x * 10) / 10, y: Math.round(y * 10) / 10, color };
    if (node) {
      const bg = flattenStyle(node.native).backgroundColor;
      out.testID = o.testID;
      if (bg) {
        out.backgroundColor = bg;
        out.deltaE = Math.round(deltaE(bg, color) * 100) / 100;
      }
    }
    if (o.json) return console.log(JSON.stringify(out, null, 2));
    let why = '';
    if (node && out.deltaE > 2.3) {
      // Name the rendered reasons the screen differs from the element's own background.
      const st = flattenStyle(node.native);
      const reasons = [];
      if (typeof st.effectiveOpacity === 'number' && st.effectiveOpacity < 1) reasons.push(`opacity ${st.effectiveOpacity} mixes it with what is behind`);
      if (st.blendMode) reasons.push(`blend mode ${st.blendMode}`);
      if (st['effect.kind']) reasons.push(`${st['effect.kind']} effect`);
      if (st.gradient || st['gradient.colors']) reasons.push('gradient');
      why = format.c.yellow(` (${reasons.length ? reasons.join('; ') : 'something is drawn over it'})`);
      out.reasons = reasons;
    }
    const vs = out.backgroundColor ? ` · native backgroundColor ${format.value(out.backgroundColor)} · ΔE ${out.deltaE}${why}` : '';
    return console.log(`${res.device} · ${format.value(color)} at ${out.x},${out.y}${node ? ` in ${o.testID}` : ''}${vs}`);
  }

  if (!QUERY_COMMANDS.includes(cmd)) throw new Error(`Unknown command "${cmd}". Run uitq --help`);
  const params = { visibleOnly: !o.all };
  if (o.wraps) params.wraps = true;
  if (o.diffs && cmd === 'styles') params.diffsOnly = true;
  const match = {};
  for (const k of ['testID', 'type', 'owner', 'text']) if (o[k]) match[k] = o[k];
  if (o.tag) {
    if (!/^\d+$/.test(o.tag)) throw new Error('--tag must be a whole number');
    match.tag = Number(o.tag);
  }
  if (Object.keys(match).length) params.match = match;
  // Asking for one exact test id means "that element", wherever it is: scrolled away, behind the
  // keyboard or hidden. Its status says which. Globs and unfiltered queries stay visible-only.
  if ((cmd === 'measure' || cmd === 'styles') && typeof match.testID === 'string' && !match.testID.includes('*')) params.visibleOnly = false;

  const res = await query({ port, device, cmd, params, waitMs: Number(o.wait) * 1000 });
  let allowed = 0;
  if (o.allow && (cmd === 'fits' || cmd === 'squeezed') && res.result && Array.isArray(res.result.nodes)) {
    ({ kept: res.result.nodes, allowed } = allowNodes(res.result.nodes, o.allow));
    if (cmd === 'squeezed' && res.result.nodes.length) process.exitCode = 1;
  }
  if (o.json) return console.log(JSON.stringify(allowed ? { ...res, allowed } : res, null, 2));
  if (res.ok === false) throw new Error(res.error || 'The app returned an error');
  console.log(cmd === 'testids' ? format.testids(res, { plain: o.plain }) : cmd === 'styles' ? format.styles(res, { diffsOnly: o.diffs }) : format[cmd](res));
  if (allowed) console.log(format.c.dim(`${allowed} allowed by --allow`));
  if (params.match && cmd !== 'ping') {
    const list = res.result && (res.result.joined || res.result.nodes || res.result.testIDs || res.result.react);
    if (Array.isArray(list) && !list.length && !allowed) console.log(format.c.yellow(await emptyHint({ port, device: res.device, cmd, params })));
  }
}

/** Why a filtered query came back empty: an unsupported pattern, or matches that are off screen. */
async function emptyHint({ port, device, cmd, params }) {
  const t = params.match.testID;
  if (typeof t === 'string' && /[[\]{}]/.test(t)) return `No matches. --testID supports * (any run) and ? (one character), not [ ] { }.`;
  if (params.visibleOnly === false) return 'No matches, including hidden and off-screen nodes.';
  try {
    const all = await query({ port, device, cmd: 'measure', params: { ...params, visibleOnly: false }, waitMs: 5000 });
    const found = (all.result && all.result.joined) || [];
    if (found.length) {
      const by = {};
      for (const j of found) by[j.status] = (by[j.status] || 0) + 1;
      return `No visible matches; ${Object.entries(by).map(([s, n]) => `${n} ${s}`).join(', ')}. Add --all to include them.`;
    }
  } catch {}
  return 'No matches, including hidden and off-screen nodes.';
}

function wholeNumber(v, flag) {
  if (!/^\d+$/.test(v)) throw new Error(`${flag} must be a whole number`);
  return Number(v);
}

async function serve({ port, host, open }) {
  const { c } = format;
  const server = createServer({ port, host, log: (line) => console.log(`${c.dim(new Date().toLocaleTimeString())} ${line}`) });
  try {
    await server.listen();
  } catch (e) {
    if (e.code === 'EADDRINUSE') throw new Error(`Port ${port} is already in use. Is another uitq serve running?`);
    throw e;
  }
  const local = `http://localhost:${port}`;
  console.log(`${c.bold('uitq')} ${version}
  Web UI        ${c.cyan(local)}
  API           ${local}/api/<command>?device=<key>
  Apps connect  ws://localhost:${port} (iOS simulator)  ws://10.0.2.2:${port} (Android emulator)${host === '127.0.0.1' ? c.dim('\n                Physical devices need --host 0.0.0.0 and the module url set to this machine') : ''}
`);
  if (open) {
    const opener = process.platform === 'darwin' ? 'open' : process.platform === 'win32' ? 'start' : 'xdg-open';
    spawn(opener, [local], { stdio: 'ignore', detached: true, shell: process.platform === 'win32' }).unref();
  }
  const stop = async () => {
    await server.close();
    process.exit(0);
  };
  process.on('SIGINT', stop);
  process.on('SIGTERM', stop);
}

process.stdout.on('error', (e) => {
  if (e.code === 'EPIPE') process.exit(0);
});

main().catch((e) => {
  console.error(format.c.red(e.message));
  process.exit(1);
});
