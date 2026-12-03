'use strict';

// One perf analyzer build for every test (cached by the hash of its sources).
process.env.UITQ_BIN = process.env.UITQ_BIN || require('path').join(require('os').tmpdir(), 'uitq-test-bin');

const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('path');
const fs = require('fs');
const { spawn } = require('child_process');
const net = require('net');
const fc = require('fast-check');
const WebSocket = require('ws');
const { FUZZ, hello, fakeApp, tmpDir, androidRecording } = require('./helpers');

const BIN = path.join(__dirname, '..', 'bin', 'uitq.js');

function uitq(args, { env = {}, timeout = 20000 } = {}) {
  return new Promise((resolve) => {
    const child = spawn(process.execPath, [BIN, ...args], { env: { ...process.env, NO_COLOR: '1', UITQ_HOME: env.UITQ_HOME || tmpDir(), ...env } });
    let stdout = '';
    let stderr = '';
    child.stdout.on('data', (d) => (stdout += d));
    child.stderr.on('data', (d) => (stderr += d));
    const timer = setTimeout(() => child.kill('SIGKILL'), timeout);
    child.on('close', (code) => {
      clearTimeout(timer);
      resolve({ code, stdout, stderr });
    });
  });
}

function freePort() {
  return new Promise((resolve) => {
    const s = net.createServer().listen(0, '127.0.0.1', () => {
      const { port } = s.address();
      s.close(() => resolve(port));
    });
  });
}

/** Starts `uitq serve` and resolves once it prints its banner. */
async function serve(port, home) {
  const child = spawn(process.execPath, [BIN, 'serve', '--port', String(port)], { env: { ...process.env, NO_COLOR: '1', UITQ_HOME: home } });
  let out = '';
  await new Promise((resolve, reject) => {
    child.stdout.on('data', (d) => {
      out += d;
      if (out.includes('Web UI')) resolve();
    });
    child.on('close', () => reject(new Error(`serve exited: ${out}`)));
  });
  return { child, output: () => out };
}

test('help and version', async () => {
  const help = await uitq(['--help']);
  assert.equal(help.code, 0);
  assert.match(help.stdout, /uitq serve/);
  assert.match(help.stdout, /--device <sel>/);
  assert.equal((await uitq([])).code, 0);
  const version = await uitq(['-v']);
  assert.match(version.stdout.trim(), /^\d+\.\d+\.\d+$/);
});

test('argument errors are reported without stack traces', async () => {
  for (const [args, pattern] of [
    [['ping', '--port', 'abc'], /--port must be/],
    [['ping', '--port', '70000'], /--port must be/],
    [['ping', '--tag', 'x'], /--tag must be/],
    [['ping', '--wait=-1'], /--wait must be/],
    [['ping', '--wait', '-1'], /--wait must be a whole number/],
    [['frobnicate'], /Unknown command "frobnicate"/],
    [['forget'], /Usage: uitq forget/],
    [['ping', '--bogus'], /Unknown option '--bogus'/],
  ]) {
    const r = await uitq(args);
    assert.equal(r.code, 1, args.join(' '));
    assert.match(r.stderr, pattern);
    assert.ok(!/\n\s+at /.test(r.stderr), 'no stack trace');
  }
});

test('commands that need a server say how to start one', async () => {
  const port = await freePort();
  const r = await uitq(['devices', '--port', String(port)]);
  assert.equal(r.code, 2, 'no server: nothing could be judged');
  assert.match(r.stderr, /No server on port \d+\. Start one with: uitq serve/);
});

test('serve, list devices, query, forget and prune', async (t) => {
  const port = await freePort();
  const home = tmpDir();
  const server = await serve(port, home);
  t.after(() => server.child.kill());
  const app = await fakeApp(port, hello(), (m) => ({ type: 'response', id: m.id, ok: true, result: { nodes: [{ testID: 'btn', type: 'RCTView', status: 'visible', verdict: 'squeezed', assigned: { w: 95, h: 30 }, issues: [{ kind: 'squeezed', axis: 'width', declared: 150, assigned: 95 }] }] } }));
  await new Promise((r) => setTimeout(r, 100));

  const devices = await uitq(['devices', '--port', String(port)]);
  assert.equal(devices.code, 0, devices.stderr);
  assert.match(devices.stdout, /ios-[0-9a-f]{6}\s+Example\s+com\.example\.app\s+1\.2\.3 \(45\)\s+ios\s+iOS 27\.2\s+iPhone Test sim\s+connected/);
  const id = devices.stdout.match(/ios-[0-9a-f]{6}/)[0];

  const fits = await uitq(['fits', '--port', String(port), '-d', id.slice(0, 7), '--testID', 'btn']);
  assert.equal(fits.code, 0, fits.stderr);
  assert.match(fits.stdout, /btn\s+RCTView\s+visible\s+squeezed\s+95×30\s+width 150 → 95/);

  const json = await uitq(['squeezed', '--port', String(port), '--json']);
  assert.equal(JSON.parse(json.stdout).device, id);

  const ping = await uitq(['ping', '--port', String(port), '-d', 'ios']);
  assert.match(ping.stdout, new RegExp(`pong\\s+${id}\\s+Example`));

  assert.match((await uitq(['forget', id, '--port', String(port)])).stderr, /is connected/);
  app.close();
  await new Promise((r) => setTimeout(r, 150));
  const after = await uitq(['devices', '--port', String(port)]);
  assert.match(after.stdout, /disconnected/);
  assert.match((await uitq(['ping', '--port', String(port), '-d', id])).stderr, /is disconnected, last seen/);
  assert.match((await uitq(['devices', '--prune', '--port', String(port)])).stdout, /Forgot 1 disconnected device\./);
  assert.match(server.output(), /connected\s+ios-[0-9a-f]{6}\s+Example 1\.2\.3/);
});

test('without a server, a query starts one and waits for the app to reconnect', async () => {
  const port = await freePort();
  let stop = false;
  // Mimic the native client: retry the connection until a server appears.
  (async function reconnect() {
    while (!stop) {
      const ws = new WebSocket(`ws://127.0.0.1:${port}`);
      const opened = await new Promise((r) => { ws.on('open', () => r(true)); ws.on('error', () => r(false)); });
      if (opened) {
        ws.send(JSON.stringify(hello()));
        ws.on('message', (d) => ws.send(JSON.stringify({ type: 'response', id: JSON.parse(d).id, ok: true, pong: true })));
        await new Promise((r) => ws.on('close', r));
      }
      await new Promise((r) => setTimeout(r, 100));
    }
  })();
  const r = await uitq(['ping', '--port', String(port), '--wait', '5']);
  stop = true;
  assert.equal(r.code, 0, r.stderr);
  assert.match(r.stdout, /pong\s+ios-[0-9a-f]{6}\s+Example/);
});

test('without a server or app, a query gives up after --wait', async () => {
  const port = await freePort();
  const r = await uitq(['ping', '--port', String(port), '--wait', '1']);
  assert.equal(r.code, 2);  // nothing could be judged
  assert.match(r.stderr, /No matching app connected within 1s/);
});

test('fuzz: arbitrary arguments exit cleanly', async () => {
  const port = await freePort();
  const arg = fc.oneof(
    fc.constantFrom('ping', 'tree', 'measure', 'fits', 'squeezed', 'devices', 'forget', '--json', '--all', '-d', '--tag', '--port', '--wait', '--testID', '-h', '--prune', '--', '-'),
    fc.string({ maxLength: 12 }),
  );
  await fc.assert(
    fc.asyncProperty(fc.array(arg, { maxLength: 6 }), async (args) => {
      if (args.includes('serve')) return;
      // Our port and wait come first: after a generated "--" they would be positional arguments and the
      // command would wait 15 s for an app on the default port.
      const withPort = ['--port', String(port), '--wait', '0', ...args];
      const r = await uitq(withPort, { timeout: 10000 });
      assert.ok(r.code === 0 || r.code === 1 || r.code === 2, `exit ${r.code} for ${JSON.stringify(withPort)}`);
      assert.ok(!/\n\s+at /.test(r.stderr), `stack trace for ${JSON.stringify(withPort)}: ${r.stderr}`);
    }),
    { numRuns: FUZZ ? 300 : 25 },
  );
});

test('a failed or partial React walk is never reported as a pass (exit 2)', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let answer = { error: 'JS thread did not respond in 3s', nodes: [] };
  const app = await fakeApp(port, hello(), (m) => ({ type: 'response', id: m.id, ok: true, result: answer }));
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const positive = /every node fits|Nothing is drawn over|no conflicts|No differences/;
  for (const reply of [{ error: 'JS thread did not respond in 3s', nodes: [] }, { reactError: 'truncated', nodes: [] }, { reactError: 'no-fiber-roots', nodes: [] }]) {
    answer = reply;
    for (const args of [['fits'], ['squeezed'], ['covered'], ['touches'], ['styles', '--diffs'], ['measure']]) {
      const r = await uitq([...args, '--port', String(port)]);
      assert.equal(r.code, 2, `${args.join(' ')} with ${JSON.stringify(reply)}: exit ${r.code}\n${r.stdout}${r.stderr}`);
      assert.doesNotMatch(r.stdout, positive, `${args.join(' ')} printed a pass`);
      assert.match(r.stderr, /could not give a complete answer/);
    }
    const j = await uitq(['fits', '--json', '--port', String(port)]);
    assert.equal(j.code, 2);
    assert.ok(JSON.parse(j.stdout).incomplete, j.stdout);
  }
  // A tap whose read failed first was never sent, and says so.
  answer = { error: 'JS thread did not respond in 3s', nodes: [] };
  const tap = await uitq(['tap', 'row', '--port', String(port)]);
  assert.equal(tap.code, 2, tap.stdout + tap.stderr);
  assert.match(tap.stderr, /did not respond in 3s; the tap was not performed/);
});

test('pinch keeps both fingers on screen, refuses one off screen, and fails when nothing was delivered', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const played = [];
  let events = 40;
  const box = { testID: 'gs-pinch', tag: 7, status: 'visible', native: { screenFrame: { x: 16, y: 300, w: 132, h: 132 }, screenVisibleRect: { x: 16, y: 300, w: 132, h: 132 } } };
  const app = await fakeApp(port, hello({ platform: 'ios', os: 'iOS 27' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'measure') return ok({ screen: { w: 390, h: 844 }, joined: [box] });
    if (m.cmd === 'layers') return ok({ screen: { w: 390, h: 844 } });
    if (m.cmd === 'gesture') { played.push(m.params); return ok({ ok: true, action: 'gesture', durationMs: 500, events, frames: 30 }); }
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  // finance-sample's gs-pinch: the default 180 span at its middle (x 82) put a finger at x -8.
  const r = await uitq(['pinch', 'gs-pinch', '--scale', '2', '--port', String(port)]);
  assert.equal(r.code, 0, r.stdout + r.stderr);
  const xs = played[0].strokes.flatMap((st) => st.points.map((p) => p.x));
  assert.ok(Math.min(...xs) >= 0 && Math.max(...xs) <= 390, JSON.stringify(xs));
  // An explicit point that puts a finger off screen is refused, and nothing is played.
  const off = await uitq(['pinch', '--at', '20,400', '--span', '180', '--port', String(port)]);
  assert.equal(off.code, 1, off.stdout + off.stderr);
  assert.match(off.stderr, /off screen at -70,400/);
  assert.equal(played.length, 1);
  // Played, but the platform delivered no touch event: exit 1, said so.
  events = 0;
  const none = await uitq(['pinch', 'gs-pinch', '--port', String(port)]);
  assert.equal(none.code, 1, none.stdout + none.stderr);
  assert.match(none.stdout, /no touch event was delivered/);
});

test('a read that fails after the action was sent does not say the action was not performed', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let reads = 0;
  const app = await fakeApp(port, hello({ platform: 'ios', os: 'iOS 27' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'measure') return ok(++reads === 1 ? { joined: [] } : { error: 'JS thread did not respond in 3s', nodes: [] });
    if (m.cmd === 'layers') return ok({ screen: { w: 390, h: 844 } });
    if (m.cmd === 'gesture') return ok({ ok: true, action: 'gesture', durationMs: 250, events: 30, frames: 15 });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['swipe', '--from', '300,400', '--to', '100,400', '--port', String(port)]);
  assert.equal(r.code, 2, r.stdout + r.stderr);
  assert.match(r.stderr, /did not respond in 3s/);
  assert.doesNotMatch(r.stderr, /not performed/);
});

test('tap refuses an element a user cannot reach, and reports finger warnings in JSON', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let status = 'offscreen';
  let hit = { tag: 7, testID: 'buy', relation: 'self' };
  const taps = [];
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'measure') return ok({ joined: [{ testID: 'buy', tag: 7, handlers: ['onPress'], status, native: status === 'visible' ? { screenVisibleRect: { x: 0, y: 0, w: 100, h: 40 } } : {} }] });
    if (m.cmd === 'layers') return ok({ touch: { hit, receiver: { tag: 9, testID: 'card', decidedIn: 'bubble', relation: 'ancestor' } } });
    if (m.cmd === 'tap') taps.push(m.params);
    if (m.cmd === 'touchmap') return ok({ nodes: [{ tag: 7, testID: 'buy' }] });
    if (m.cmd === 'tap') return ok({ ok: true, action: 'tap', testID: 'buy' });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const refused = await uitq(['tap', 'buy', '--settle', '0', '--port', String(port)]);
  assert.equal(refused.code, 1, refused.stdout);
  assert.match(refused.stderr, /buy is offscreen .*cannot tap it now/);
  const forced = await uitq(['tap', 'buy', '--force', '--settle', '0', '--json', '--port', String(port)]);
  assert.equal(forced.code, 0, forced.stderr);
  assert.match(JSON.parse(forced.stdout).warning, /called anyway/);
  status = 'visible';
  const warned = await uitq(['tap', 'buy', '--settle', '0', '--json', '--port', String(port)]);
  assert.equal(warned.code, 0, warned.stderr);
  assert.match(JSON.parse(warned.stdout).warning, /would reach card/);
  assert.equal(taps[taps.length - 1].tag, 7, 'the tap fires the copy that was checked');
  // Under a translucent cover (a sheet's backdrop): refused like press, as JSON with --json.
  hit = { tag: 9, testID: 'sheet-backdrop', relation: 'unrelated' };
  const n = taps.length;
  const covered = await uitq(['tap', 'buy', '--settle', '0', '--json', '--port', String(port)]);
  assert.equal(covered.code, 1, covered.stdout + covered.stderr);
  const body = JSON.parse(covered.stdout);
  assert.equal(body.refused, true);
  assert.match(body.reason, /under sheet-backdrop/);
  assert.equal(taps.length, n, 'no onPress was called');
});

test('tap reaches a run of nested Text through the paragraph that draws it', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const asked = [];
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'measure') return ok({ joined: [{ testID: 'tx-link', tag: 96, handlers: ['onPress'], status: 'flattened', textSpan: { screenFrame: { x: 80, y: 127, w: 86.8, h: 21.5 }, rects: [{ x: 80, y: 127, w: 86.8, h: 21.5 }] } }, { testID: 'bare', tag: 97, status: 'flattened' }] });
    if (m.cmd === 'layers') {
      asked.push(m.params.at);
      return ok({ touch: { hit: { tag: 95, testID: 'tx-outer', relation: 'ancestor' }, receiver: { tag: 96, testID: 'tx-link', decidedIn: 'bubble', relation: 'self' } } });
    }
    return ok({ ok: true });
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['tap', 'tx-link', '--direct', '--settle', '0', '--port', String(port)]);
  assert.equal(r.code, 0, r.stdout + r.stderr);
  assert.deepEqual(asked[0], { x: 80 + 86.8 / 2, y: 127 + 21.5 / 2 });
  // A nested Text without measured runs is still refused.
  const bare = await uitq(['tap', 'bare', '--settle', '0', '--port', String(port)]);
  assert.equal(bare.code, 1, bare.stdout);
  assert.match(bare.stderr, /bare is flattened/);
});

test('covered does not pass an element it could not judge (off screen)', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'covered') return ok({ nodes: [], overlays: [], zConflicts: [] });
    if (m.cmd === 'measure') return ok({ joined: [{ testID: 'price', tag: 3, status: 'offscreen' }] });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['covered', '--testID', 'price', '--port', String(port)]);
  assert.equal(r.code, 2, r.stdout + r.stderr);
  assert.match(r.stdout, /price is offscreen: not on screen, so nothing was judged/);
  assert.doesNotMatch(r.stdout, /Nothing is drawn over/);
});

test('press holds for --hold: the lift is scheduled with the down, not after the reads made while held', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const touches = [];
  let downAt = 0, lifted = null;
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'touch') {
      touches.push(m.params);
      if (m.params.phase === 'down') {
        downAt = Date.now();
        // The platform lifts by itself at down + liftAfterMs.
        lifted = new Promise((r) => setTimeout(() => r(Date.now() - downAt), m.params.liftAfterMs));
        return ok({ ok: true, action: 'touch', phase: 'down' });
      }
      if (m.params.phase === 'await') return lifted.then((heldMs) => ok({ ok: true, action: 'touch', phase: 'up', heldMs }));
      return ok({ ok: true, action: 'touch', phase: m.params.phase, heldMs: Date.now() - downAt });
    }
    // Every read while the finger is down is slow (an emulator under load).
    const slow = (r) => new Promise((res) => setTimeout(() => res(ok(r)), 600));
    if (m.cmd === 'styles') return slow({ nodes: [] });
    if (m.cmd === 'pressstate') return slow({ nodes: [] });
    if (m.cmd === 'layers') return ok({ screen: { w: 400, h: 800 }, touch: { hit: { tag: 7, relation: 'self' }, receiver: { tag: 7, relation: 'self', decidedIn: 'bubble' } }, target: { found: true, tag: 7, count: 1 } });
    if (m.cmd === 'measure') return ok({ joined: [] });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['press', '--at', '100,100', '--hold', '300', '--json', '--port', String(port)]);
  assert.equal(r.code, 0, r.stderr);
  const down = touches.find((x) => x.phase === 'down');
  assert.equal(down.liftAfterMs, 300);
  assert.ok(touches.some((x) => x.phase === 'await'), 'waits for the native lift');
  assert.ok(!touches.some((x) => x.phase === 'up'), 'no lift is sent after the reads');
  const out = JSON.parse(r.stdout);
  assert.ok(Math.abs(out.up.heldMs - 300) < 60, `held ${out.up.heldMs}`);
  assert.ok((out.warnings || []).some((w) => /not observed while held/.test(w)), 'slow reads are reported, not stretched into the hold');
});

test('exit codes: 2 when nothing could be judged (no server), 1 for squeezed findings', async (t) => {
  const port = await freePort();
  const none = await uitq(['squeezed', '--port', String(port), '--wait', '1']);
  assert.equal(none.code, 2, 'no server: could not judge');
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const noApp = await uitq(['squeezed', '--port', String(port), '--wait', '1']);
  assert.equal(noApp.code, 2, 'no app connected: could not judge');
  const app = await fakeApp(port, hello(), (m) => ({ type: 'response', id: m.id, ok: true, result: { nodes: [{ testID: 'btn', type: 'RCTView', status: 'visible', verdict: 'squeezed', assigned: { w: 95, h: 30 }, issues: [{ kind: 'squeezed', axis: 'width', declared: 150, assigned: 95 }] }] } }));
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const found = await uitq(['squeezed', '--port', String(port)]);
  assert.equal(found.code, 1, 'a finding exits 1 without --allow');
});

test('nav opens a deep link and waits until the route and screens settle; back says when nothing went back', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let opened = null, x = 390, focused = ['(tabs)', 'index'];
  const app = await fakeApp(port, hello({ platform: 'android', os: 'Android 17' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'open') { opened = m.params.url; focused = ['budgets']; return ok({ ok: true, action: 'open' }); }
    if (m.cmd === 'route') return ok({ ok: true, found: true, focused, navigators: [{ type: 'stack', index: 0, routes: [{ name: focused[0] }] }] });
    // The pushed screen slides in over a few polls, then rests.
    if (m.cmd === 'screens') { x = Math.max(0, x - 150); return ok({ ok: true, screens: [{ tag: 2, frame: { x, y: 0, w: 390, h: 844 }, animating: x > 0 }] }); }
    if (m.cmd === 'back') return ok({ ok: true, action: 'back' });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['nav', 'financesample://budgets', '--json', '--port', String(port)]);
  assert.equal(r.code, 0, r.stdout + r.stderr);
  const body = JSON.parse(r.stdout).result;
  assert.equal(opened, 'financesample://budgets');
  assert.deepEqual(body.before, ['(tabs)', 'index']);
  assert.deepEqual(body.after, ['budgets']);
  assert.equal(body.settled, true);
  // The fake's stack has one screen: back is refused (on Android it would leave the app).
  const b = await uitq(['back', '--port', String(port)]);
  assert.equal(b.code, 1, b.stdout + b.stderr);
  assert.match(b.stderr, /nothing to go back to .*leave the app/);
  // --force sends it; the route does not change, which is said.
  const f = await uitq(['back', '--force', '--port', String(port)]);
  assert.equal(f.code, 1, f.stdout + f.stderr);
  assert.match(f.stdout, /nothing went back/);
  // swipe --back is the same named gesture.
  const sb = await uitq(['swipe', '--back', '--port', String(port)]);
  assert.match(sb.stderr, /nothing to go back to/);
  const bad = await uitq(['nav', 'budgets', '--port', String(port)]);
  assert.equal(bad.code, 1);
  assert.match(bad.stderr, /Usage: uitq nav <deep link>/);
});

test('check lists every invariant problem in one call and exits 1; --allow accepts them', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const app = await fakeApp(port, hello({ platform: 'ios', os: 'iOS 26' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'squeezed') return ok({ nodes: [{ testID: 'home-greeting-name', type: 'RCTText', verdict: 'truncated', fit: { verdict: 'truncated', issues: [{ kind: 'truncated' }] } },
                                                 { testID: 'dm-native-text', type: 'RCTText', fit: { verdict: 'invisible-text', issues: [{ kind: 'invisible-text', why: 'its color is fully transparent (#000D3000)' }] } }] });
    if (m.cmd === 'covered') return ok({ nodes: [{ text: 'Blue Bottle', type: 'RCTText', coverage: { opaque: 0.62, by: [{ testID: 'add-money-sheet', opaque: true, share: 0.62 }] } },
                                                 { testID: 'chip-2', type: 'RCTView', stack: { overlap: 8, count: 3, axis: 'x' }, coverage: { opaque: 0.2, by: [{ testID: 'chip-1', opaque: true }] } }],
                                         overlays: [] });
    if (m.cmd === 'touchmap') return ok({ nodes: [{ testID: 'pay', tag: 5, role: 'button', label: 'Pay', touch: { hit: { tag: 9, testID: 'scrim' }, receiver: null } },
                                                  { testID: 'ok', tag: 6, role: 'button', label: 'OK', touch: { hit: { tag: 6 }, receiver: { tag: 6, decidedIn: 'JS' } } }] });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['check', '--port', String(port)]);
  assert.equal(r.code, 1, r.stdout + r.stderr);
  assert.match(r.stdout, /check · 4 problems/);
  assert.match(r.stdout, /truncated\s+home-greeting-name/);
  assert.match(r.stdout, /invisible-text\s+dm-native-text\s+nobody can read it: its color is fully transparent/);
  assert.match(r.stdout, /covered\s+"Blue Bottle"\s+62% hidden under add-money-sheet/);
  assert.match(r.stdout, /touch\s+pay\s+the touch lands on scrim, which has no handlers/);
  assert.doesNotMatch(r.stdout, /chip-2|\bok\b/);
  const a = await uitq(['check', '--port', String(port), '--allow', 'home-*', '--allow', 'dm-*', '--allow', 'Blue*', '--allow', 'pay=touch']);
  assert.equal(a.code, 0, a.stdout + a.stderr);
  assert.match(a.stdout, /no problems[\s\S]*4 allowed by --allow/);
});

test('check with a --testID that matches nothing, or an app that cannot answer, is not a pass (exit 2)', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let fail = false;
  const app = await fakeApp(port, hello(), (m) => {
    if (fail && m.cmd === 'squeezed') return { type: 'response', id: m.id, ok: false, error: 'JS runtime not available' };
    const joined = m.params && m.params.match && m.params.match.testID === 'footer' ? [{ testID: 'footer', status: 'offscreen' }] : [];
    return { type: 'response', id: m.id, ok: true, result: m.cmd === 'measure' ? { joined } : { nodes: [] } };
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const none = await uitq(['check', '--testID', 'typo-*', '--port', String(port)]);
  assert.equal(none.code, 2, none.stdout + none.stderr);
  assert.match(none.stderr, /No element with testID "typo-\*" on this screen: nothing was checked/);
  const away = await uitq(['check', '--testID', 'footer', '--port', String(port)]);
  assert.equal(away.code, 2, away.stdout + away.stderr);
  assert.match(away.stderr, /matches 1 element, none on screen \(offscreen\): nothing was checked/);
  fail = true;
  const broken = await uitq(['check', '--port', String(port)]);
  assert.equal(broken.code, 2, broken.stdout + broken.stderr);
});

test('check says elements under the same open sheet in one line', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const under = (id) => ({ testID: id, type: 'RCTView', coverage: { opaque: 1, by: [{ near: 'add-money-sheet', type: 'RCTView', opaque: true, share: 1 }] } });
  const app = await fakeApp(port, hello({ platform: 'ios', os: 'iOS 26' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'squeezed') return ok({ nodes: [] });
    if (m.cmd === 'covered') return ok({ nodes: ['a', 'b', 'c', 'd', 'e', 'f'].map(under), overlays: [{ type: 'RCTView', near: 'add-money-sheet', transparent: true, coversScreen: 1 }] });
    if (m.cmd === 'touchmap') return ok({ nodes: ['s-1', 's-2', 's-3', 's-4', 's-5'].map((id, k) => ({ testID: id, tag: 20 + k, label: id, touch: { hit: { tag: 20 + k }, receiver: { tag: 20 + k, decidedIn: 'JS' } } })) });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['check', '--port', String(port)]);
  assert.equal(r.code, 1, r.stdout + r.stderr);
  assert.match(r.stdout, /check · 3 problems\b/);
  assert.match(r.stdout, /a11y\s+5 elements\s+no accessibilityRole: s-1, s-2, s-3, s-4 and 1 more/);
  assert.match(r.stdout, /touch-blocker\s+RCTView near add-money-sheet\s+draws nothing over 100% of the screen/);
  assert.match(r.stdout, /covered\s+6 elements\s+hidden under RCTView near add-money-sheet: a, b, c, d and 2 more/);
  const a = await uitq(['check', '--port', String(port), '--allow', 'a', '--allow', 'b', '--allow', 'c', '--allow', 's-*']);
  assert.match(a.stdout, /check · 4 problems[\s\S]*8 allowed/);
});

test('iOS back refuses while a sheet is shown, even where the stack under it could go back', async (t) => {
  // finance-sample: the Add money sheet left over Budgets took the edge swipe.
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let sent = false;
  const app = await fakeApp(port, hello({ platform: 'ios', os: 'iOS 26' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'route') return ok({ ok: true, found: true, focused: ['budgets'], navigators: [{ type: 'stack', index: 1, routes: [{ name: '(tabs)' }, { name: 'budgets' }] }] });
    if (m.cmd === 'screens') return ok({ ok: true, screens: [] });
    if (m.cmd === 'measure') return ok({ joined: [{ type: 'BottomSheetView', modalContent: 'add-money-sheet', tag: 9, status: 'visible', modal: true }] });
    if (m.cmd === 'gesture' || m.cmd === 'back') sent = true;
    return ok({ ok: true });
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['back', '--port', String(port)]);
  assert.notEqual(r.code, 0);
  assert.match(r.stdout + r.stderr, /add-money-sheet is a sheet shown over budgets/);
  assert.equal(sent, false);
});

test('nav warns about a modal left over from the previous screen', async (t) => {
  // finance-sample: the Add money sheet stayed open over Budgets after a push.
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let focused = ['(tabs)', 'index'];
  const app = await fakeApp(port, hello({ platform: 'android', os: 'Android 17' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'open') { focused = ['budgets']; return ok({ ok: true, action: 'open' }); }
    if (m.cmd === 'route') return ok({ ok: true, found: true, focused, navigators: [{ type: 'stack', index: focused[0] === 'budgets' ? 1 : 0, routes: [{ name: '(tabs)' }, { name: 'budgets' }] }] });
    if (m.cmd === 'screens') return ok({ ok: true, screens: [] });
    if (m.cmd === 'measure') return ok({ joined: [{ type: 'BottomSheetView', modalContent: 'add-money-sheet', tag: 9, status: 'visible', modal: true }] });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['nav', 'financesample://budgets', '--port', String(port)]);
  assert.equal(r.code, 0, r.stdout + r.stderr);
  assert.match(r.stdout, /still shown over budgets: add-money-sheet \(left over from \(tabs\) › index\)/);
});

test('back that closes a sheet without changing the route says what it closed; iOS points a sheet to --dismiss', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let open = true, sheetHost = false;
  const app = await fakeApp(port, hello({ platform: 'android', os: 'Android 17' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'route') return ok({ ok: true, found: true, focused: ['home'], navigators: [{ type: 'stack', index: 0, routes: [{ name: 'home' }] }] });
    if (m.cmd === 'screens') return ok({ ok: true, screens: [] });
    const host = sheetHost ? { type: 'BottomSheetView', tag: 9, status: 'visible', modal: true } : { type: 'ModalHostView', tag: 9, status: 'visible' };
    if (m.cmd === 'measure') return ok({ joined: [{ testID: 'home-title', status: 'visible' }, ...(open ? [host, { testID: 'budget-sheet', status: 'visible' }] : [])] });
    if (m.cmd === 'back') { open = false; return ok({ ok: true, action: 'back' }); }
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const b = await uitq(['back', '--port', String(port)]);
  assert.equal(b.code, 0, b.stdout + b.stderr);
  assert.match(b.stdout, /the route stayed; closed: budget-sheet/);
  const j = await uitq(['back', '--force', '--json', '--port', String(port)]);
  assert.equal(j.code, 1, j.stdout + j.stderr);
  assert.equal(JSON.parse(j.stdout).result.closed, undefined);
  // A library's modal (a modal bottom sheet: BottomSheetView with modal) takes Back too, on the first screen.
  sheetHost = true;
  open = true;
  const bs = await uitq(['back', '--port', String(port)]);
  assert.equal(bs.code, 0, bs.stdout + bs.stderr);
  assert.match(bs.stdout, /closed: budget-sheet/);
});

test('press on an element of a screen that is not shown says to navigate there, not to scroll', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'measure') return ok({ joined: [{ testID: 'tab-profile', tag: 3, status: 'detached', native: { screenFrame: { x: 0, y: 700, w: 80, h: 40 } } }] });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['press', 'tab-profile', '--port', String(port)]);
  assert.equal(r.code, 1, r.stdout + r.stderr);
  assert.match(r.stderr, /Navigate to its screen first/);
  assert.doesNotMatch(r.stderr, /Scroll it into view/);
});

test('measure of a test id that does not exist exits 2; squeezed with visible matches that fit gives no visibility hint', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    const want = m.params && m.params.match && m.params.match.testID;
    if (m.cmd === 'measure') return ok({ joined: want === 'title' ? [{ testID: 'title', tag: 3, status: 'visible' }] : [] });
    if (m.cmd === 'squeezed') return ok({ nodes: [] });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['measure', '--testID', 'no-such-id', '--port', String(port)]);
  assert.equal(r.code, 2, r.stdout + r.stderr);
  const sq = await uitq(['squeezed', '--testID', 'no-such-id', '--port', String(port)]);
  assert.equal(sq.code, 2, sq.stdout + sq.stderr);
  assert.doesNotMatch(sq.stdout, /every node fits/);
  assert.match(sq.stdout, /No matches/);
  const s = await uitq(['squeezed', '--testID', 'title', '--port', String(port)]);
  assert.equal(s.code, 0, s.stdout + s.stderr);
  assert.doesNotMatch(s.stdout, /No visible matches/);
});

test('back on an iOS presented sheet pulls it down instead of the edge swipe; a full-screen modal is refused', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let open = true, presentation = 'pageSheet', gesture = null;
  const app = await fakeApp(port, hello({ platform: 'ios', os: 'iOS 27' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    const focused = open ? ['send'] : ['(tabs)', 'index'];
    if (m.cmd === 'route') return ok({ ok: true, found: true, focused, navigators: [{ type: 'stack', index: open ? 1 : 0, routes: [{ name: '(tabs)' }, ...(open ? [{ name: 'send' }] : [])] }] });
    if (m.cmd === 'screens') return ok({ ok: true, screens: [{ tag: 1, frame: { x: 0, y: 0, w: 390, h: 844 } }, ...(open ? [{ tag: 2, frame: { x: 0, y: 59, w: 390, h: 785 }, presented: true, presentation, dismissible: presentation !== 'fullScreen' }] : [])] });
    if (m.cmd === 'measure') return ok({ joined: [] });
    if (m.cmd === 'layers') return ok({ screen: { w: 390, h: 844 } });
    if (m.cmd === 'gesture') { gesture = m.params; open = false; return ok({ ok: true, action: 'gesture', durationMs: 250, events: 30, frames: 15 }); }
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const b = await uitq(['back', '--port', String(port)]);
  assert.equal(b.code, 0, b.stdout + b.stderr);
  assert.match(b.stdout, /send → .*index.*pulled the sheet down/);
  const first = gesture.strokes[0].points;
  assert.ok(first[0].x > 100 && first[0].y > 59 && first[first.length - 1].y > first[0].y, 'a drag down from the sheet top, not an edge swipe');
  open = true;
  presentation = 'fullScreen';
  const f = await uitq(['back', '--port', String(port)]);
  assert.equal(f.code, 1, f.stdout + f.stderr);
  assert.match(f.stderr, /presented by UIKit as fullScreen.*no system gesture closes it/);
});

test('a gesture during which the app threw exits 1; one during which it only logged exits 0', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let reads = 0, kind = 'thrown';
  const app = await fakeApp(port, hello({ platform: 'ios', os: 'iOS 27' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'measure') {
      reads++;
      const jsErrors = reads % 2 === 0 ? [{ seq: 1, run: 1, message: 'boom', fatal: kind === 'thrown', kind }] : [];
      return ok({ joined: [], jsErrors });
    }
    if (m.cmd === 'layers') return ok({ screen: { w: 390, h: 844 } });
    if (m.cmd === 'gesture') return ok({ ok: true, action: 'gesture', durationMs: 250, events: 30, frames: 15 });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const thrown = await uitq(['swipe', '--from', '300,400', '--to', '100,400', '--port', String(port)]);
  assert.equal(thrown.code, 1, thrown.stdout + thrown.stderr);
  assert.match(thrown.stdout, /threw a JS error during it \(fatal\): boom/);
  kind = 'logged';
  const logged = await uitq(['swipe', '--from', '300,400', '--to', '100,400', '--port', String(port)]);
  assert.equal(logged.code, 0, logged.stdout + logged.stderr);
  assert.match(logged.stdout, /logged an error/);
});

test('perf start, stop prints the report (exit 1 with warnings), nodes prints why views are native', async (t) => {
  const port = await freePort();
  const home = tmpDir();
  const server = await serve(port, home);
  t.after(() => server.child.kill());
  const seen = [];
  let session = null;
  const acks = [];
  // What the app records, as the chunks its C++ core writes: a tap, a row rendered three times by its
  // parent with nothing changed, one commit that reached the screen 60 ms after the tap.
  const chunk = (seq, extra) => ({ v: 1, session, tag: 'p', proc: 0, seq, t0: 0, t1: 200, wall: Date.now(), marks: [], unmarks: [], renders: [], commits: [], ...extra });
  const first = () => chunk(0, {
    begins: 'start',
    marks: [[100, 'tap press-me', 1]],
    renders: [110, 120, 130].map((t) => ({ t, sf: 1, w: 0.2, r: [{ y: 'Row', o: 'List', k: 0, c: 16, h: [2] }] })),
    commits: [{ t0: 111, t1: 112, mt: 160, sf: 1, src: 1, af: 1, cl: 0, n: 3, m: [[16, 5, -1, 'Paragraph', 1]], tc: [5], tq: [5] }],
  });
  let ws;
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.type === 'perfAck') {
      acks.push(m.seq);
      return null;
    }
    if (m.cmd === 'perf') {
      seen.push(m.params.action);
      if (m.params.action === 'start') {
        session = m.params.session;
        setTimeout(() => ws.send(JSON.stringify({ type: 'perfChunk', chunk: first() })), 20);
        return ok({ ok: true, action: 'start', session, renders: true, commits: true });
      }
      if (m.params.action === 'stop') {
        setTimeout(() => ws.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(1, { t0: 200, t1: 2000, final: true, stopT: 2000 }) })), 50);
        return ok({ ok: true, action: 'stop', wasRecording: true, session });
      }
    }
    if (m.cmd === 'perfnodes') return ok({ hosts: 10, nativeViews: 5, views: 9, viewsFlattened: 4, viewsForTestIDOnly: 2, removable: [{ tag: 11, owner: 'Card', reason: 'collapsable={false}' }], chains: [{ length: 5, owner: 'List', tag: 21 }], byOwner: [{ owner: 'List', hosts: 6, nativeViews: 2 }] });
    return ok({});
  });
  ws = app;
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const s = await uitq(['perf', 'start', 'p', '--port', String(port)]);
  assert.equal(s.code, 0, s.stdout + s.stderr);
  assert.match(s.stdout, /React renders, Fabric commits and mounts/);
  assert.match(s.stdout, /session p-\d{8}-\d{6}-[0-9a-f]{4}/);
  // The server compiles the analyzer on first use (slow on a CI runner): more than the usual 20 s.
  const st = await uitq(['perf', 'stop', '--port', String(port)], { timeout: 90000 });
  assert.equal(st.code, 1, st.stdout + st.stderr);
  assert.deepEqual(seen, ['start', 'stop']);
  assert.deepEqual(acks, [0, 1]);  // each chunk acknowledged once it was stored
  assert.match(st.stdout, /tap press-me .*screen done 60 ms after it/);
  assert.match(st.stdout, /Row \(from List\) ×3 \(parent ×3\)/);
  assert.match(st.stdout, /warning wasted-render: one Row rendered 3 times/);
  // Stored by the server: listed and reported again with the app gone.
  app.close();
  await new Promise((r) => setTimeout(r, 100));
  const ls = await uitq(['perf', 'list', '--port', String(port)]);
  assert.equal(ls.code, 0, ls.stdout + ls.stderr);
  assert.match(ls.stdout, new RegExp(`${session} .*stopped`));
  const again = await uitq(['perf', 'dump', session.slice(0, 18), '--port', String(port)]);
  assert.equal(again.code, 1, again.stdout + again.stderr);
  assert.match(again.stdout, /warning wasted-render: one Row rendered 3 times/);
  assert.ok(fs.existsSync(path.join(home, 'perf', 'sessions', session, 'chunks', 'p000000-s0000000001.json')));
  const app2 = await fakeApp(port, hello(), (m) => (m.cmd === 'perfnodes' ? { type: 'response', id: m.id, ok: true, result: { hosts: 10, nativeViews: 5, views: 9, viewsFlattened: 4, viewsForTestIDOnly: 2, removable: [{ tag: 11, owner: 'Card', reason: 'collapsable={false}' }], chains: [{ length: 5, owner: 'List', tag: 21 }], byOwner: [{ owner: 'List', hosts: 6, nativeViews: 2 }] } } : null));
  t.after(() => app2.close());
  await new Promise((r) => setTimeout(r, 100));
  const nd = await uitq(['perf', 'nodes', '--port', String(port)]);
  assert.equal(nd.code, 0, nd.stdout + nd.stderr);
  assert.match(nd.stdout, /10 host elements .*→ 5 native views/);
  assert.match(nd.stdout, /#11 in Card: collapsable=\{false\}/);
  assert.match(nd.stdout, /5 deep from #21 in List/);
});

test('frames start and stop: the report from the app raw rows; --max-janky exits 1 above it, -o saves them', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const seen = [];
  const app = await fakeApp(port, hello(), (m) => {
    if (m.cmd !== 'frames') return { type: 'response', id: m.id, ok: true, result: {} };
    seen.push(m.params);
    const empty = { ...androidRecording(), id: 'frames-2', frames: [], frameCount: 0 };
    const result = m.params.action === 'start' ? { recording: { id: 'frames-1', status: 'recording', durationMs: 0, frameCount: 0 } }
      : m.params.id === 'frames-9' ? { error: 'no such recording (stopped recordings are kept for 30 minutes)' }
        : m.params.id === 'frames-2' ? { recording: empty }
          : m.params.id === 'frames-3' ? { recording: { ...androidRecording(), id: 'frames-3', truncated: true } } : { recording: androidRecording(), windows: 2, windowsUnreachable: 0 };
    return { type: 'response', id: m.id, ok: true, platform: 'android', result };
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const s = await uitq(['frames', 'start', '--port', String(port)]);
  assert.equal(s.code, 0, s.stdout + s.stderr);
  assert.match(s.stdout, /frames-1 recording/);
  const out = path.join(tmpDir(), 'f.json');
  const st = await uitq(['frames', 'stop', '--max-janky', '2', '-o', out, '--port', String(port)], { timeout: 90000 });
  assert.equal(st.code, 1, st.stdout + st.stderr);
  assert.match(st.stdout, /3 janky \(3%\)/);
  assert.equal(JSON.parse(fs.readFileSync(out, 'utf8')).report.janky, 3);
  const ok = await uitq(['frames', 'read', '--id', 'frames-1', '--max-janky', '5', '--json', '--port', String(port)], { timeout: 90000 });
  assert.equal(ok.code, 0, ok.stdout + ok.stderr);
  const j = JSON.parse(ok.stdout);
  assert.equal(j.passed, true);
  assert.equal(j.recording.frames, undefined);  // raw rows stay out of --json (use -o or --csv)
  assert.deepEqual(seen.map((p) => p.action), ['start', 'stop', 'read']);
  assert.match(st.stdout, /2 windows recorded/);
  // Nothing to judge: no frame drawn is exit 2 with --max-janky, not a pass.
  const none = await uitq(['frames', 'read', '--id', 'frames-2', '--max-janky', '5', '--port', String(port)], { timeout: 90000 });
  assert.equal(none.code, 2, none.stdout + none.stderr);
  assert.match(none.stdout, /nothing to judge/i);
  // Frames missing and under the limit: not a pass (they could have been janky).
  const cut = await uitq(['frames', 'read', '--id', 'frames-3', '--max-janky', '50', '--json', '--port', String(port)], { timeout: 90000 });
  assert.equal(cut.code, 2, cut.stdout + cut.stderr);
  assert.equal(JSON.parse(cut.stdout).passed, null);
  const cutText = await uitq(['frames', 'read', '--id', 'frames-3', '--max-janky', '50', '--port', String(port)], { timeout: 90000 });
  assert.match(cutText.stdout, /Not judged against --max-janky 50%/);
  const missing = await uitq(['frames', 'read', '--id', 'frames-9', '--port', String(port)]);
  assert.equal(missing.code, 2, missing.stdout + missing.stderr);
  const both = await uitq(['frames', 'stop', '--csv', '--json', '--port', String(port)]);
  assert.equal(both.code, 1);
  assert.match(both.stderr, /--csv prints the raw rows only/);
  const bad = await uitq(['frames', 'stop', '--max-janky', 'lots', '--port', String(port)]);
  assert.equal(bad.code, 1);
  assert.match(bad.stderr, /--max-janky must be a percentage/);
});

test('screenshot --testID: one picture per match, seen or alone; one not on screen exits 2', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const png = 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==';
  const asked = [];
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'measure') {
      return ok({ joined: [
        { tag: 11, testID: 'card', status: 'visible', native: { screenFrame: { x: 10, y: 20, w: 100, h: 40 } } },
        { tag: 12, testID: 'card', status: 'offscreen', native: { screenFrame: { x: 10, y: 2000, w: 100, h: 40 } } },
      ] });
    }
    if (m.cmd === 'screenshot') {
      asked.push(m.params);
      return ok({ screenshot: { format: 'png', image: png, w: 100, h: 40, scale: 3, pixelWidth: 300, pixelHeight: 120, rect: m.params.rect } });
    }
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const dir = tmpDir();
  const r = await uitq(['screenshot', '--testID', 'card', '-o', `${dir}/`, '--port', String(port)]);
  assert.equal(r.code, 2, r.stdout + r.stderr);  // the second card is not on screen
  assert.match(r.stdout, /card #11 .*card\.png {2}300×120px · 100×40 at 10,20 at 3x · seen/);
  assert.match(r.stdout, /card #12 {2}no picture: not on screen \(scrolled away\)/);
  assert.ok(fs.existsSync(path.join(dir, 'card.png')));
  assert.deepEqual(asked[0], { format: 'png', rect: { x: 10, y: 20, w: 100, h: 40 } });
  const a = await uitq(['screenshot', '--testID', 'card', '--index', '0', '--alone', '-o', path.join(dir, 'a.png'), '--port', String(port)]);
  assert.equal(a.code, 0, a.stdout + a.stderr);
  assert.deepEqual(asked[1], { format: 'png', tag: 11 });
  const j = await uitq(['screenshot', '--testID', 'card', '--index', '0', '--json', '-o', `${dir}/j/`, '--port', String(port)]);
  assert.equal(JSON.parse(j.stdout).shots[0].note, null);  // always there, null when there is nothing to say
  const none = await uitq(['screenshot', '--testID', 'nope-*', '--index', '5', '--port', String(port)]);
  assert.equal(none.code, 2);
});

test('scroll --to end --animated waits for the scroll to stop, and goes on to a grown end as the same action', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let mode = 'animating';
  let reads = 0;
  const scrolls = [];
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'scroll') {
      scrolls.push(m.params);
      reads = 0;
      return ok({ ok: true, action: 'scroll', testID: 'list', type: 'RCTScrollView' });
    }
    if (m.cmd === 'measure') {
      reads++;
      // animating: still moving for two reads after the command returns, then at the end (367).
      // growing: stopped at 367 while the content grew to 600 (until the second scroll reaches it).
      const y = mode === 'animating' ? [100, 250, 367, 367][Math.min(reads - 1, 3)] : scrolls.length > 1 ? 600 : 367;
      const h = mode === 'animating' ? 767 : 1000;
      return ok({ joined: [{ testID: 'list', native: { scroll: true, frame: { x: 0, y: 0, w: 390, h: 400 }, contentSize: { w: 390, h }, contentOffset: { x: 0, y } } }] });
    }
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const a = await uitq(['scroll', 'list', '--to', 'end', '--animated', '--port', String(port)]);
  assert.equal(a.code, 0, a.stdout + a.stderr);
  assert.equal(scrolls.length, 1, 'a scroll still moving is not sent again');
  assert.match(a.stdout, /now at 0,367 of max 0,367/);
  assert.doesNotMatch(a.stdout + a.stderr, /stopped short/);
  mode = 'growing';
  scrolls.length = 0;
  const b = await uitq(['scroll', 'list', '--to', 'end', '--animated', '--port', String(port)]);
  assert.equal(b.code, 0, b.stdout + b.stderr);
  assert.equal(scrolls.length, 2);
  assert.equal(scrolls[0].again, undefined);
  assert.equal(scrolls[1].again, true, 'the second scroll is the same action: not marked again in a recording');
  assert.match(b.stdout, /now at 0,600 of max 0,600/);
});

test('scroll on to a grown end works with a server older than the CLI (no "again")', async (t) => {
  const http = require('http');
  const sent = [];
  const server = http.createServer((req, res) => {
    let body = '';
    req.on('data', (d) => (body += d));
    req.on('end', () => {
      const params = JSON.parse(body || '{}');
      const reply = (code, o) => { res.writeHead(code, { 'Content-Type': 'application/json' }); res.end(JSON.stringify(o)); };
      const app = { device: 'ios-abcdef', app: { name: 'Example' } };
      if (req.url.startsWith('/api/scroll')) {
        if ('again' in params) return reply(400, { error: 'Unknown scroll field "again"' });
        sent.push(params);
        return reply(200, { ...app, ok: true, result: { ok: true, action: 'scroll', testID: 'list' } });
      }
      if (req.url.startsWith('/api/measure')) {
        const y = sent.length > 1 ? 600 : 367;
        return reply(200, { ...app, ok: true, result: { joined: [{ testID: 'list', native: { scroll: true, frame: { w: 390, h: 400 }, contentSize: { w: 390, h: 1000 }, contentOffset: { x: 0, y } } }] } });
      }
      reply(404, { error: 'not found' });
    });
  });
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  t.after(() => server.close());
  const r = await uitq(['scroll', 'list', '--to', 'end', '--port', String(server.address().port)]);
  assert.equal(r.code, 0, r.stdout + r.stderr);
  assert.equal(sent.length, 2);
  assert.match(r.stdout, /now at 0,600 of max 0,600/);
});

test('tap refuses an element under the LogBox toast container, which takes the touches', async (t) => {
  // fair-toucan (Pixel 9): the toast is drawn at y 826, its SafeAreaView takes touches from y 760 to 903.
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let touched = false;
  const app = await fakeApp(port, hello({ platform: 'android', os: 'Android 17' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    const vis = { screenVisibleRect: { x: 0, y: 860, w: 411, h: 40 }, screenFrame: { x: 0, y: 860, w: 411, h: 40 } };
    if (m.cmd === 'screens') return ok({ ok: true, screens: [] });
    if (m.cmd === 'measure') return ok({ joined: [{ testID: 'ls-row-2999', tag: 9, status: 'visible', handlers: ['onClick'], native: vis }] });
    if (m.cmd === 'layers') {
      // As on the Pixel 9: the toast's container is box-none (no touches of its own) and still blocks.
      return ok({ stack: [{ type: 'RCTSafeAreaView', tag: 70, devOverlay: 'React Native LogBox toast (dev only)', takesTouch: false, pointerEvents: 'box-none' },
                          { testID: 'ls-row-2999', tag: 9, takesTouch: true }],
                  touch: { hit: { testID: 'ls-row-2999', relation: 'self' }, receiver: { testID: 'ls-row-2999', relation: 'self' } } });
    }
    if (m.cmd === 'touch') touched = true;
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['tap', 'ls-row-2999', '--port', String(port)]);
  assert.equal(r.code, 1, r.stdout + r.stderr);
  assert.match(r.stderr, /under React Native LogBox toast \(dev only\), which takes touches there \(its container is wider than the toast\)/);
  assert.equal(touched, false);
});

test('on iOS the LogBox toast container (box-none) does not keep tap from an element outside the toast', async (t) => {
  // fair-toucan (iPhone): stk-row-18, above the toast but inside its container, gets the tap.
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  const app = await fakeApp(port, hello({ platform: 'ios', os: 'iOS 27' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    const vis = { screenVisibleRect: { x: 0, y: 790, w: 430, h: 40 }, screenFrame: { x: 0, y: 790, w: 430, h: 40 } };
    if (m.cmd === 'screens') return ok({ ok: true, screens: [] });
    if (m.cmd === 'measure') return ok({ joined: [{ testID: 'stk-row-18', tag: 9, status: 'visible', handlers: ['onClick'], native: vis }] });
    if (m.cmd === 'layers') {
      return ok({ stack: [{ type: 'RCTSafeAreaView', tag: 70, devOverlay: 'React Native LogBox toast (dev only)', takesTouch: false, pointerEvents: 'box-none' },
                          { testID: 'stk-row-18', tag: 9, takesTouch: true }],
                  touch: { hit: { testID: 'stk-row-18', relation: 'self' }, receiver: { testID: 'stk-row-18', relation: 'self' } } });
    }
    return ok({ ok: true });
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['tap', 'stk-row-18', '--port', String(port)]);
  assert.doesNotMatch(r.stdout + r.stderr, /LogBox toast/);
});

test('tap refuses when only a scroll view would take the touch, and reads again an element still mounting', async (t) => {
  const port = await freePort();
  const server = await serve(port, tmpDir());
  t.after(() => server.child.kill());
  let measures = 0;
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    const id = m.params && m.params.match && m.params.match.testID;
    const vis = { screenVisibleRect: { x: 0, y: 100, w: 200, h: 40 }, screenFrame: { x: 0, y: 100, w: 200, h: 40 } };
    if (m.cmd === 'screens') return ok({ ok: true, screens: [] });
    if (m.cmd === 'measure' && id === 'txn-1') return ok({ joined: [{ testID: 'txn-1', tag: 5, status: 'visible', native: vis }] });
    if (m.cmd === 'measure' && id === 'btn') {
      measures++;
      return ok({ joined: [{ testID: 'btn', tag: 6, status: measures < 2 ? 'not-mounted' : 'visible', handlers: ['onClick'], native: measures < 2 ? {} : vis }] });
    }
    if (m.cmd === 'layers') {
      const self = m.params.target === 'btn';
      return ok({ touch: { hit: { testID: m.params.target, relation: 'self' }, receiver: self ? { testID: 'btn', type: 'RCTView', relation: 'self' } : { testID: 'activity-list', type: 'RCTScrollView', relation: 'ancestor' } } });
    }
    if (m.cmd === 'touch') return ok({ ok: true });
    return ok({});
  });
  t.after(() => app.close());
  await new Promise((r) => setTimeout(r, 100));
  const r = await uitq(['tap', 'txn-1', '--port', String(port)]);
  assert.equal(r.code, 1, r.stdout + r.stderr);
  assert.match(r.stderr, /no onPress handler.*which scrolls/);
  const b = await uitq(['tap', 'btn', '--port', String(port)]);
  assert.equal(b.code, 0, b.stdout + b.stderr);
  assert.ok(measures >= 2, `measured ${measures} times`);
  assert.match(b.stdout, /a finger at/);
});
