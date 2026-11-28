'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('path');
const { spawn } = require('child_process');
const net = require('net');
const fc = require('fast-check');
const WebSocket = require('ws');
const { FUZZ, hello, fakeApp, tmpDir } = require('./helpers');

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
  assert.equal(r.code, 1);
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
  assert.equal(r.code, 1);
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
      assert.ok(r.code === 0 || r.code === 1, `exit ${r.code} for ${JSON.stringify(withPort)}`);
      assert.ok(!/\n\s+at /.test(r.stderr), `stack trace for ${JSON.stringify(withPort)}: ${r.stderr}`);
    }),
    { numRuns: FUZZ ? 300 : 25 },
  );
});
