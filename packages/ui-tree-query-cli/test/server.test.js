'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const http = require('http');
const WebSocket = require('ws');
const fc = require('fast-check');
const { parseMessage, validateParams } = require('../src/server');
const { deviceIdOf, sanitizeHello } = require('../src/registry');
const { FUZZ, hello, fakeApp, startServer, connectedCount, api, fixture } = require('./helpers');

const post = (body) => ({ method: 'POST', headers: { 'content-type': 'application/json' }, body: typeof body === 'string' ? body : JSON.stringify(body) });

test('registers an app and answers a command through the API', async (t) => {
  const { server, port, url } = await startServer();
  t.after(() => server.close());
  const app = await fakeApp(port, hello(), (m) => ({ type: 'response', id: m.id, ok: true, result: { cmd: m.cmd, params: m.params } }));
  t.after(() => app.close());
  await connectedCount(server, 1);
  const devices = await api(url, '/api/devices');
  assert.equal(devices.status, 200);
  assert.equal(devices.body[0].state, 'connected');
  assert.equal(devices.body[0].appName, 'Example');
  const res = await api(url, '/api/measure', post({ visibleOnly: false, match: { testID: 'x', tag: 3 } }));
  assert.equal(res.status, 200);
  assert.deepEqual(res.body.result, { cmd: 'measure', params: { visibleOnly: false, match: { testID: 'x', tag: 3 } } });
  assert.equal(res.body.device, devices.body[0].id);
  assert.equal(res.body.app, 'Example');
  assert.ok(Number.isFinite(res.body.ms));
  const viaGet = await api(url, `/api/ping?device=${devices.body[0].id}&params=${encodeURIComponent('{"visibleOnly":true}')}`);
  assert.equal(viaGet.status, 200);
  const withShot = await api(url, '/api/tree', post({ screenshot: true }));
  assert.deepEqual(withShot.body.result.params, { screenshot: {} });
  const shot = await api(url, '/api/screenshot', post({ scale: 2, format: 'png' }));
  assert.deepEqual(shot.body.result, { cmd: 'screenshot', params: { scale: 2, format: 'png' } });
});

test('rejects bad requests with clear errors', async (t) => {
  const { server, port, url } = await startServer();
  t.after(() => server.close());
  const app = await fakeApp(port);
  t.after(() => app.close());
  await connectedCount(server, 1);
  const cases = [
    ['/api/bogus', post({}), 400, /Unknown command/],
    ['/api/tree', post('not json'), 400, /must be JSON/],
    ['/api/tree', post([1]), 400, /JSON object/],
    ['/api/tree', post({ visibleOnly: 'yes' }), 400, /true or false/],
    ['/api/tree', post({ match: { tag: 1.5 } }), 400, /integer/],
    ['/api/tree', post({ match: { testID: 5 } }), 400, /string/],
    ['/api/tree', post({ match: { evil: 'x' } }), 400, /Unknown match field/],
    ['/api/tree?params=%7Bnope', undefined, 400, /must be JSON/],
    ['/api/tree', post('x'.repeat(2 << 20)), 413, /too large/],
    ['/api/tree?device=nope', post({}), 404, /No device matches/],
    ['/api/tree', post({ screenshot: 'yes' }), 400, /true or an object/],
    ['/api/tree', post({ screenshot: { scale: 9 } }), 400, /scale must be a number from 0\.1 to 4/],
    ['/api/tree', post({ screenshot: { format: 'gif' } }), 400, /"jpeg" or "png"/],
    ['/api/tree', post({ screenshot: { dpi: 1 } }), 400, /Unknown screenshot field "dpi"/],
    ['/api/screenshot', post({ quality: 2 }), 400, /params\.quality must be a number/],
    ['/api/fps', post({ action: 'explode' }), 400, /action must be one of/],
    ['/api/fps', post({ action: 'read', id: '../x' }), 400, /recording id/],
    ['/api/fps', post({ action: 'start', interval: 1 }), 400, /from 50 to 10000/],
    ['/api/fps', post({ action: 'start', rate: 1 }), 400, /Unknown fps field "rate"/],
    ['/api/tree', { method: 'PUT' }, 405, /GET or POST/],
    ['/api/devices', { method: 'PUT' }, 405, /GET or DELETE/],
    ['/nope', undefined, 404, /Not found/],
  ];
  for (const [p, init, status, pattern] of cases) {
    const res = await api(url, p, init);
    assert.equal(res.status, status, p);
    assert.match(res.body.error, pattern, p);
  }
});

test('times out, reports disconnects and ignores answers from the wrong socket', async (t) => {
  const { server, port, url } = await startServer({ timeoutMs: 300 });
  t.after(() => server.close());
  const silent = await fakeApp(port, hello(), () => null);
  await connectedCount(server, 1);
  const timedOut = await api(url, '/api/ping', post({}));
  assert.equal(timedOut.status, 504);

  // Another socket answering with the pending id must not complete the request.
  let pendingId = null;
  silent.removeAllListeners('message');
  silent.on('message', (data) => (pendingId = JSON.parse(data.toString()).id));
  const spoofer = new WebSocket(`ws://127.0.0.1:${port}`);
  await new Promise((r) => spoofer.on('open', r));
  const pending = api(url, '/api/ping', post({}));
  while (pendingId === null) await new Promise((r) => setTimeout(r, 10));
  spoofer.send(JSON.stringify({ type: 'response', id: pendingId, ok: true, spoofed: true }));
  silent.send(JSON.stringify({ type: 'response', id: pendingId, ok: true, real: true }));
  const answered = await pending;
  assert.equal(answered.body.real, true);
  spoofer.close();

  const inFlight = api(url, '/api/ping', post({}));
  await new Promise((r) => setTimeout(r, 50));
  silent.close();
  const dropped = await inFlight;
  assert.equal(dropped.body.ok, false);
  assert.match(dropped.body.error, /disconnected before answering/);
  await connectedCount(server, 0);
  const after = await api(url, '/api/ping', post({}));
  assert.equal(after.status, 404);
});

test('a relaunched app replaces its old connection under the same id', async (t) => {
  const { server, port } = await startServer();
  t.after(() => server.close());
  const first = await fakeApp(port, hello({ sessionId: 'a' }));
  await connectedCount(server, 1);
  const closed = new Promise((r) => first.on('close', r));
  const second = await fakeApp(port, hello({ sessionId: 'b' }));
  t.after(() => second.close());
  await closed;
  await new Promise((r) => setTimeout(r, 50));
  const list = server.devices();
  assert.equal(list.length, 1);
  assert.equal(list[0].state, 'connected');
  assert.equal(list[0].sessionId, 'b');
});

test('forget and prune through the API', async (t) => {
  const { server, port, url } = await startServer();
  t.after(() => server.close());
  const a = await fakeApp(port, hello({ deviceId: 'one' }));
  const b = await fakeApp(port, hello({ deviceId: 'two' }));
  t.after(() => b.close());
  await connectedCount(server, 2);
  const [first] = server.devices().filter((d) => d.state === 'connected');
  assert.equal((await api(url, `/api/devices/${first.id}`, { method: 'DELETE' })).status, 409);
  a.close();
  await connectedCount(server, 1);
  const gone = server.devices().find((d) => d.state === 'disconnected');
  assert.equal((await api(url, `/api/devices/${gone.id}`, { method: 'DELETE' })).status, 200);
  assert.equal((await api(url, `/api/devices/${gone.id}`, { method: 'DELETE' })).status, 404);
  assert.deepEqual((await api(url, '/api/devices', { method: 'DELETE' })).body, { removed: 0 });
});

test('streams device changes over server-sent events', async (t) => {
  const { server, port } = await startServer();
  t.after(() => server.close());
  const events = [];
  const req = http.get(`http://127.0.0.1:${port}/api/events`, (res) => {
    res.setEncoding('utf8');
    res.on('data', (chunk) => {
      for (const block of chunk.split('\n\n')) {
        const line = block.split('\n').find((l) => l.startsWith('data: '));
        if (line) events.push(JSON.parse(line.slice(6)));
      }
    });
  });
  t.after(() => req.destroy());
  while (!events.length) await new Promise((r) => setTimeout(r, 10));
  assert.deepEqual(events[0], []);
  const app = await fakeApp(port);
  while (events.length < 2) await new Promise((r) => setTimeout(r, 10));
  assert.equal(events[1][0].state, 'connected');
  app.close();
  while (events.length < 3) await new Promise((r) => setTimeout(r, 10));
  assert.equal(events[2][0].state, 'disconnected');
});

test('serves the web UI', async (t) => {
  const { server, url } = await startServer();
  t.after(() => server.close());
  for (const [p, type] of [['/', 'text/html'], ['/app.js', 'text/javascript'], ['/style.css', 'text/css']]) {
    const res = await fetch(url + p);
    assert.equal(res.status, 200);
    assert.match(res.headers.get('content-type'), new RegExp(type));
  }
  assert.equal((await fetch(url + '/../package.json')).status, 404);
});

test('parseMessage and validateParams handle anything', () => {
  assert.equal(parseMessage('[1]'), null);
  assert.equal(parseMessage(Buffer.from('{"a":1}')).a, 1);
  assert.deepEqual(validateParams(undefined), {});
  fc.assert(
    fc.property(fc.oneof(fc.string(), fc.uint8Array().map((a) => Buffer.from(a))), (data) => {
      const m = parseMessage(data);
      assert.ok(m === null || (typeof m === 'object' && !Array.isArray(m)));
    }),
    { numRuns: FUZZ ? 20000 : 500 },
  );
  fc.assert(
    fc.property(fc.anything({ withBigInt: true }), (params) => {
      try {
        const v = validateParams(params);
        assert.equal(typeof v, 'object');
      } catch (e) {
        assert.equal(e.status, 400);
      }
    }),
    { numRuns: FUZZ ? 20000 : 500 },
  );
});

test('tap and scroll parameters are validated', () => {
  assert.deepEqual(validateParams({ testID: 'go' }, 'tap'), { testID: 'go' });
  assert.deepEqual(validateParams({ testID: 'list', to: 'start' }, 'scroll'), { testID: 'list', to: 'start', x: 0, y: 0 });
  assert.deepEqual(validateParams({ testID: 'list', y: 400, animated: true, index: 1 }, 'scroll'), { testID: 'list', y: 400, animated: true, index: 1 });
  assert.deepEqual(validateParams({ wraps: true }, 'squeezed'), { wraps: true });
  for (const [p, cmd] of [[{}, 'tap'], [{ testID: '' }, 'tap'], [{ testID: 'a', y: 1 }, 'tap'], [{ testID: 'a', to: 'middle' }, 'scroll'],
    [{ testID: 'a', x: Infinity }, 'scroll'], [{ testID: 'a', index: -1 }, 'tap'], [{ testID: 'x'.repeat(300) }, 'tap'], [{ wraps: 'yes' }, 'squeezed']]) {
    assert.throws(() => validateParams(p, cmd), (e) => e.status === 400, JSON.stringify(p));
  }
  fc.assert(
    fc.property(fc.anything({ withBigInt: true }), fc.constantFrom('tap', 'scroll'), (params, cmd) => {
      try {
        const v = validateParams(params, cmd);
        assert.equal(typeof v.testID, 'string');
      } catch (e) {
        assert.equal(e.status, 400);
      }
    }),
    { numRuns: FUZZ ? 20000 : 500 },
  );
});

test('focus, type and blur parameters are validated', () => {
  assert.deepEqual(validateParams({ testID: 'name', text: 'Bo', clear: true, submit: true }, 'type'), { testID: 'name', text: 'Bo', clear: true, submit: true });
  assert.deepEqual(validateParams({ testID: 'name', text: '' }, 'type'), { testID: 'name', text: '' });
  assert.deepEqual(validateParams({}, 'blur'), {});
  assert.deepEqual(validateParams({ testID: 'n', index: 1 }, 'focus'), { testID: 'n', index: 1 });
  for (const [p, cmd] of [[{ testID: 'n' }, 'type'], [{ testID: 'n', text: 5 }, 'type'], [{ testID: 'n', text: 'x'.repeat(10001) }, 'type'], [{ testID: 'n', text: 'a', clear: 'y' }, 'type'],
    [{}, 'focus'], [{ testID: 'n', text: 'a' }, 'focus'], [{ testID: '' }, 'blur']]) {
    assert.throws(() => validateParams(p, cmd), (e) => e.status === 400, `${cmd} ${JSON.stringify(p)}`);
  }
  fc.assert(
    fc.property(fc.anything({ withBigInt: true }), fc.constantFrom('focus', 'type', 'blur'), (params, cmd) => {
      try {
        assert.equal(typeof validateParams(params, cmd), 'object');
      } catch (e) {
        assert.equal(e.status, 400);
      }
    }),
    { numRuns: FUZZ ? 20000 : 500 },
  );
});

test('fuzz: garbage frames from apps never break the server', async (t) => {
  const { server, port, url } = await startServer({ timeoutMs: 500 });
  t.after(() => server.close());
  const frame = fc.oneof(
    fc.string(),
    fc.json(),
    fc.uint8Array({ maxLength: 512 }).map((a) => Buffer.from(a)),
    fc.record({ type: fc.constantFrom('hello', 'response', 'other'), id: fc.anything(), platform: fc.anything(), bundleId: fc.anything(), ok: fc.anything() }).map((o) => JSON.stringify(o)),
  );
  await fc.assert(
    fc.asyncProperty(fc.array(frame, { maxLength: 20 }), async (frames) => {
      const ws = new WebSocket(`ws://127.0.0.1:${port}`);
      await new Promise((r, j) => { ws.on('open', r); ws.on('error', j); });
      for (const f of frames) ws.send(f);
      await new Promise((r) => setTimeout(r, 5));
      ws.close();
    }),
    { numRuns: FUZZ ? 1000 : 40 },
  );
  // The server still works for a well-behaved app afterwards.
  const good = hello({ deviceId: 'after-fuzz' });
  const app = await fakeApp(port, good);
  t.after(() => app.close());
  const id = deviceIdOf(sanitizeHello(good));
  while (!server.devices().some((d) => d.id === id && d.state === 'connected')) await new Promise((r) => setTimeout(r, 10));
  const res = await api(url, `/api/ping?device=${id}`, post({}));
  assert.equal(res.status, 200);
  assert.equal(res.body.pong, true);
});

test('fuzz: arbitrary HTTP requests get JSON errors, never crash', async (t) => {
  const { server, url } = await startServer();
  t.after(() => server.close());
  await fc.assert(
    fc.asyncProperty(
      fc.constantFrom('GET', 'POST', 'DELETE', 'PUT', 'PATCH'),
      fc.oneof(fc.constantFrom('/api/tree', '/api/devices', '/api/devices/x', '/api/events?x', '/api/', '/'), fc.webPath()),
      fc.oneof(fc.string(), fc.json()),
      async (method, p, body) => {
        if (p.startsWith('/api/events')) return;
        const res = await fetch(url + p, { method, body: method === 'GET' ? undefined : body });
        assert.ok(res.status < 600);
        if (p.startsWith('/api')) {
          const ct = res.headers.get('content-type') || '';
          assert.match(ct, /json/);
          await res.json();
        } else {
          await res.arrayBuffer();
        }
      },
    ),
    { numRuns: FUZZ ? 2000 : 60 },
  );
});

test('fixtures are real responses', () => {
  assert.ok(fixture('ios-measure.json').result.joined.length > 10);
});
