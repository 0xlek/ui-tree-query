'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const { SessionStore } = require('../src/sessions');
const { hello, fakeApp, startServer, connectedCount, tmpDir } = require('./helpers');

const chunk = (session, proc, seq, extra = {}) => ({ v: 1, session, tag: 't', proc, seq, t0: 0, t1: 1, wall: Date.now(), marks: [], unmarks: [], renders: [], commits: [], ...extra });

test('the store keeps each chunk once, adopts unknown sessions and resolves prefixes', () => {
  const root = tmpDir();
  const store = new SessionStore(root);
  const a = store.create({ tag: 'x', device: 'ios-1' });
  assert.match(a.id, /^p-\d{8}-\d{6}-[0-9a-f]{4}$/);
  assert.equal(store.put(chunk(a.id, 0, 0)).stored, true);
  assert.equal(store.put(chunk(a.id, 0, 0, { t1: 99 })).duplicate, true);
  assert.equal(JSON.parse(fs.readFileSync(path.join(root, 'sessions', a.id, 'chunks', 'p000000-s0000000000.json'))).t1, 1);  // the first copy stays
  assert.equal(store.active('ios-1').id, a.id);
  store.put(chunk(a.id, 1, 0, { final: true }));
  assert.equal(store.read(a.id).state, 'stopped');
  assert.equal(store.active('ios-1'), null);
  const other = 'p-20260101-000000-beef';
  assert.equal(store.put(chunk(other, 0, 3), { device: 'ios-2' }).meta.state, 'adopted');
  assert.equal(store.find('p-20260101').id, other);
  const lines = store.chunksText(a.id).text.trim().split('\n');
  assert.deepEqual(lines.map((l) => JSON.parse(l).proc), [0, 1]);
  assert.throws(() => store.put({ session: '../x', proc: 0, seq: 0 }));
});

test('chunks are acknowledged after they are stored; a stop whose final chunk never comes is incomplete; a stopped session tells the app to stop', async (t) => {
  const reports = [];
  const { server, port } = await startServer({ analyze: async (text) => { reports.push(text); return { ok: true, tag: 't', interactions: [], findings: [] }; } });
  t.after(() => server.close());
  let session;
  const acks = [];
  const app = await fakeApp(port, hello(), (m) => {
    if (m.type === 'perfAck') return void acks.push(m);
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'perf' && m.params.action === 'start') {
      session = m.params.session;
      return ok({ ok: true, action: 'start', session, renders: true, commits: true });
    }
    if (m.cmd === 'perf' && m.params.action === 'stop') return ok({ ok: true, action: 'stop', wasRecording: true, session });
    if (m.cmd === 'perfflush') return ok({ ok: true, action: 'flush', last: { session, proc: 0, seq: 1 } });
    return ok({});
  });
  t.after(() => app.close());
  await connectedCount(server, 1);
  const start = await server.request(undefined, 'perf', { action: 'start', tag: 't' });
  assert.equal(start.result.session, session);
  const send = (c) => app.send(JSON.stringify({ type: 'perfChunk', chunk: c }));
  send(chunk(session, 0, 0));
  send(chunk(session, 0, 0));  // resent after a lost connection
  // dump while recording: the app is asked to flush, and the report waits for that chunk.
  const dumping = server.request(undefined, 'perf', { action: 'dump' });
  setTimeout(() => send(chunk(session, 0, 1)), 100);
  const dump = await dumping;
  assert.equal(dump.result.chunks, 2);
  assert.equal(dump.result.incomplete, false);
  assert.deepEqual(dump.result.restarts, []);
  assert.equal(dump.result.missingChunks, 0);
  await new Promise((r) => setTimeout(r, 50));
  assert.deepEqual(acks.map((a) => a.seq), [0, 0, 1]);
  assert.ok(acks.every((a) => !a.stop));
  // Stop; the final chunk is still on the device (the app went away).
  server.sessions.waitFor = async () => false;
  const stop = await server.request(undefined, 'perf', { action: 'stop' });
  assert.equal(stop.result.incomplete, true);
  assert.equal(server.sessions.read(session).state, 'stopped');
  // A late chunk of that session: stored, and the app is told to end its recording.
  send(chunk(session, 0, 2, { t0: 0, t1: 1000 }));  // written after the stop, recorded before it
  await new Promise((r) => setTimeout(r, 50));
  assert.equal(acks.at(-1).seq, 2);
  assert.equal(acks.at(-1).stop, true);
  // Offline: list and dump need no app.
  app.close();
  await connectedCount(server, 0);
  const list = await server.request(undefined, 'perf', { action: 'list' });
  assert.equal(list.result.sessions[0].id, session);
  const offline = await server.request(undefined, 'perf', { action: 'dump', session: session.slice(0, 12) });
  assert.equal(offline.result.chunks, 3);
  await assert.rejects(server.request(undefined, 'perf', { action: 'dump', session: 'p-1999' }), /No perf session/);
});

test('stop ends a session whose app is closed: by device or by session id, incomplete, and the app ends it when it is back', async (t) => {
  const { server, port } = await startServer({ analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  let session;
  const acks = [];
  const handler = (m) => {
    if (m.type === 'perfAck') return void acks.push(m);
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'perf' && m.params.action === 'start') {
      session = m.params.session;
      return ok({ ok: true, action: 'start', session, renders: true, commits: true });
    }
    if (m.cmd === 'perf' && m.params.action === 'stop') return ok({ ok: true, action: 'stop', wasRecording: false });  // as the app answers when not recording
    return ok({});
  };
  let app = await fakeApp(port, hello(), handler);
  await connectedCount(server, 1);
  const device = (await server.request(undefined, 'perf', { action: 'start' })).device;
  app.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(session, 0, 0) }));
  await new Promise((r) => setTimeout(r, 50));
  app.close();
  await connectedCount(server, 0);
  // By device: the app is gone, the session ends here at once.
  const beforeStop = Date.now();
  await new Promise((r) => setTimeout(r, 20));
  const stop = await server.request(device, 'perf', { action: 'stop' });
  assert.equal(stop.result.wasRecording, true);
  assert.equal(stop.result.incomplete, true);
  assert.equal(stop.result.pendingOnDevice, true);
  assert.equal(stop.result.session, session);
  assert.equal(server.sessions.read(session).state, 'stopped');
  // Again: nothing is recording any more.
  const again = await server.request(device, 'perf', { action: 'stop' });
  assert.equal(again.result.wasRecording, false);
  // The app comes back and sends what it held (a restart): it is told to end its recording.
  app = await fakeApp(port, hello(), handler);
  t.after(() => app.close());
  await connectedCount(server, 1);
  const pending = await server.request(undefined, 'perf', { action: 'dump', session });
  assert.equal(pending.result.pendingOnDevice, true);  // the same answer as the stop gave
  assert.equal(pending.result.running, false);
  // What the old process left is stored; the relaunched process (it resumed on launch) is not.
  app.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(session, 0, 1, { wall: beforeStop }) }));
  app.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(session, 1, 0, { begins: 'restart', wall: Date.now() + 1000 }) }));  // launched after the stop
  await new Promise((r) => setTimeout(r, 50));
  assert.equal(acks.at(-1).stop, true);
  assert.equal(server.sessions.has(session, 0, 1), true);
  assert.equal(server.sessions.has(session, 1, 0), false);
  const after = await server.request(undefined, 'perf', { action: 'dump', session });
  assert.equal(after.result.pendingOnDevice, false);
  assert.equal(after.result.endedWithoutApp, true);
  assert.equal(after.result.incomplete, false);
  // The app is there but no longer records the server's session: stopped at once, nothing pending.
  const lost = server.sessions.create({ tag: 'y', device });
  const t0 = Date.now();
  const ended = await server.request(device, 'perf', { action: 'stop' });
  assert.ok(Date.now() - t0 < 3000);
  assert.equal(ended.result.session, lost.id);
  assert.equal(ended.result.pendingOnDevice, false);
  assert.equal(ended.result.appEnded, true);  // said why
  assert.equal(ended.result.endedWithoutApp, false);
  assert.equal(server.sessions.read(lost.id).state, 'stopped');
  // By session id, with no app at all: a second recording, stopped by its id.
  const other = server.sessions.create({ tag: 'x', device: 'android-gone' });
  const byId = await server.request(undefined, 'perf', { action: 'stop', session: other.id });
  assert.equal(byId.result.session, other.id);
  assert.equal(byId.result.incomplete, true);
  assert.equal(server.sessions.read(other.id).state, 'stopped');
});

test('an app that connects without resuming the session recording here: list, status and stop say the app ended it', async (t) => {
  let running = false;
  const { server, port } = await startServer({ perfCheckMs: 30, analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  const handler = (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'perf' && m.params.action === 'start') return ok({ ok: true, action: 'start', session: m.params.session, renders: true, commits: true });
    if (m.cmd === 'perf' && m.params.action === 'status') return ok({ ok: true, running });
    if (m.cmd === 'perf' && m.params.action === 'stop') return ok({ ok: true, action: 'stop', wasRecording: false });
    return ok({});
  };
  let app = await fakeApp(port, hello(), handler);
  await connectedCount(server, 1);
  running = true;
  const started = await server.request(undefined, 'perf', { action: 'start' });
  const id = started.result.session;
  app.close();
  await connectedCount(server, 0);
  // Relaunched with its storage cleared: it does not record any more.
  running = false;
  app = await fakeApp(port, hello(), handler);
  t.after(() => app.close());
  await connectedCount(server, 1);
  await new Promise((r) => setTimeout(r, 150));
  assert.equal(server.sessions.read(id).appEnded, true);
  const list = await server.request(undefined, 'perf', { action: 'list' });
  assert.equal(list.result.sessions.find((x) => x.id === id).appEnded, true);
  const status = await server.request(started.device, 'perf', { action: 'status' });
  assert.equal(status.result.appEnded, true);
  const stop = await server.request(started.device, 'perf', { action: 'stop' });
  assert.equal(stop.result.appEnded, true);
  assert.equal(stop.result.pendingOnDevice, false);
});

test('an app that drops while asked whether it records is not taken for one that ended the session; a later answer clears it', async (t) => {
  let mode = 'record';
  let asked = 0;
  const { server, port } = await startServer({ perfCheckMs: 30, analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  let session;
  let ws;
  const handler = (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'perf' && m.params.action === 'start') return ok({ ok: true, action: 'start', session: (session = m.params.session), renders: true, commits: true });
    if (m.cmd === 'perf' && m.params.action === 'status') {
      if (mode === 'drop') {
        asked++;
        return void ws.terminate();  // gone before it answers
      }
      return ok({ ok: true, running: true, session });
    }
    return ok({});
  };
  ws = await fakeApp(port, hello(), handler);
  await connectedCount(server, 1);
  const started = await server.request(undefined, 'perf', { action: 'start' });
  ws.close();
  await connectedCount(server, 0);
  mode = 'drop';
  ws = await fakeApp(port, hello(), handler);
  await new Promise((r) => setTimeout(r, 200));
  assert.ok(asked >= 1);  // it was asked, and dropped
  assert.notEqual(server.sessions.read(session).appEnded, true);
  // Marked ended once (say the storage was cleared), then seen recording again: cleared.
  server.sessions.update(session, { appEnded: true });
  mode = 'record';
  ws = await fakeApp(port, hello(), handler);
  t.after(() => ws.close());
  await connectedCount(server, 1);
  await new Promise((r) => setTimeout(r, 200));
  assert.equal(server.sessions.read(session).appEnded, false);
  assert.ok(started.result.session);
});

test('appEnded: not concluded while a stop waits, and cleared by a stop the app answers as recording', async (t) => {
  const { server, port } = await startServer({ perfCheckMs: 30, analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  let session;
  let app;
  const handler = (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'perf' && m.params.action === 'start') return ok({ ok: true, action: 'start', session: (session = m.params.session) });
    if (m.cmd === 'perf' && m.params.action === 'status') return ok({ ok: true, running: false });  // as after it was told to stop
    if (m.cmd === 'perf' && m.params.action === 'stop') {
      setTimeout(() => app.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(session, 0, 0, { final: true }) })), 20);
      return ok({ ok: true, action: 'stop', wasRecording: true, session });
    }
    return ok({});
  };
  app = await fakeApp(port, hello(), handler);
  t.after(() => app.close());
  await connectedCount(server, 1);
  const started = await server.request(undefined, 'perf', { action: 'start' });
  // While a stop waits for the final chunk, the app says it does not record: not "ended by the app".
  server.sessions.update(session, { state: 'stopping' });
  const status = await server.request(started.device, 'perf', { action: 'status' });
  assert.equal(status.result.appEnded, undefined);
  assert.notEqual(server.sessions.read(session).appEnded, true);
  // A stale mark, then a stop the app answers as still recording: cleared.
  server.sessions.update(session, { state: 'recording', appEnded: true });
  const stop = await server.request(started.device, 'perf', { action: 'stop' });
  assert.equal(stop.result.appEnded, false);
});

test('a stop while the app is closed keeps what a later process recorded before the stop, and only that', async (t) => {
  const { server, port } = await startServer({ analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  let session;
  const acks = [];
  const handler = (m) => {
    if (m.type === 'perfAck') return void acks.push(m);
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'perf' && m.params.action === 'start') return ok({ ok: true, action: 'start', session: (session = m.params.session) });
    return ok({});
  };
  let app = await fakeApp(port, hello(), handler);
  await connectedCount(server, 1);
  const device = (await server.request(undefined, 'perf', { action: 'start' })).device;
  app.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(session, 0, 0) }));
  await new Promise((r) => setTimeout(r, 50));
  app.close();
  await connectedCount(server, 0);
  // Meanwhile the app restarted (process 1), recorded its launch, and closed before sending it.
  const launched = Date.now();
  await new Promise((r) => setTimeout(r, 30));
  await server.request(device, 'perf', { action: 'stop' });
  await new Promise((r) => setTimeout(r, 30));
  app = await fakeApp(port, hello(), handler);
  t.after(() => app.close());
  await connectedCount(server, 1);
  const send = (c) => app.send(JSON.stringify({ type: 'perfChunk', chunk: c }));
  send(chunk(session, 1, 0, { begins: 'restart', t0: 0, t1: 400, wall: launched + 10 }));
  send(chunk(session, 1, 1, { t0: 400, t1: 500, wall: launched + 20 }));
  send(chunk(session, 2, 0, { begins: 'restart', t0: 0, t1: 10, wall: Date.now() + 20 }));  // launched after the stop
  await new Promise((r) => setTimeout(r, 100));
  assert.equal(server.sessions.has(session, 1, 0), true);
  assert.equal(server.sessions.has(session, 1, 1), true);
  assert.equal(server.sessions.has(session, 2, 0), false);
  const dump = await server.request(undefined, 'perf', { action: 'dump', session });
  assert.equal(dump.result.chunks, 3);
  assert.equal(dump.result.endedWithoutApp, true);
  assert.equal(acks.filter((a) => a.proc === 2).every((a) => a.stop), true);
});

test('a perf start the app never answers leaves no session behind', async (t) => {
  const { server, port } = await startServer({ analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  let app;
  const handler = (m) => {
    if (m.cmd === 'perf' && m.params.action === 'start') {
      if (m.params.tag === 'drop') return void app.terminate();  // gone before it answers
      return undefined;  // never answers: the server times out
    }
    return { type: 'response', id: m.id, ok: true, result: {} };
  };
  app = await fakeApp(port, hello(), handler);
  await connectedCount(server, 1);
  await assert.rejects(server.request(undefined, 'perf', { action: 'start', tag: 'slow' }), /did not answer/);
  assert.equal(server.sessions.list().length, 0);
  const res = await server.request(undefined, 'perf', { action: 'start', tag: 'drop' }).catch((e) => e);
  assert.ok(res instanceof Error || (res && res.ok === false), 'a start the app dropped is not a success');
  assert.equal(server.sessions.list().length, 0);
});

test('a new start ends the session it replaces as ended by the app, not as still on the device', async (t) => {
  const { server, port } = await startServer({ analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  const app = await fakeApp(port, hello(), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'perf' && m.params.action === 'start') return ok({ ok: true, action: 'start', session: m.params.session });
    return ok({});
  });
  t.after(() => app.close());
  await connectedCount(server, 1);
  const a = (await server.request(undefined, 'perf', { action: 'start', tag: 'a' })).result.session;
  await server.request(undefined, 'perf', { action: 'start', tag: 'b', force: true });
  const dump = await server.request(undefined, 'perf', { action: 'dump', session: a });
  assert.equal(dump.result.state, 'stopped');
  assert.equal(dump.result.pendingOnDevice, false);
  assert.equal(dump.result.incomplete, false);
  assert.equal(dump.result.appEnded, true);
});

test('a stop with nothing received yet: chunks arriving long after it are judged by when they were recorded, not by their delay', async (t) => {
  const { server, port } = await startServer({ analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  let session;
  const handler = (m) => {
    if (m.type === 'perfAck') return undefined;
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'perf' && m.params.action === 'start') return ok({ ok: true, action: 'start', session: (session = m.params.session) });
    return ok({});
  };
  let app = await fakeApp(port, hello(), handler);
  await connectedCount(server, 1);
  const device = (await server.request(undefined, 'perf', { action: 'start' })).device;
  app.close();  // killed before its first chunk went out
  await connectedCount(server, 0);
  const stopped = Date.now();
  await server.request(device, 'perf', { action: 'stop' });
  // Back much later (as if minutes passed): what both processes recorded before the stop arrives now.
  app = await fakeApp(port, hello(), handler);
  t.after(() => app.close());
  await connectedCount(server, 1);
  const send = (c) => app.send(JSON.stringify({ type: 'perfChunk', chunk: c }));
  send(chunk(session, 0, 0, { t0: 0, t1: 300, wall: stopped - 600000 }));
  send(chunk(session, 1, 0, { begins: 'restart', t0: 0, t1: 300, wall: stopped - 2000 }));
  await new Promise((r) => setTimeout(r, 80));
  assert.equal(server.sessions.has(session, 0, 0), true);
  assert.equal(server.sessions.has(session, 1, 0), true);
  assert.notEqual(server.sessions.read(session).drained, true);
});

test('a session stopped by an older server (stoppedProc, no stop time) still keeps later processes out', async (t) => {
  const { server, port } = await startServer({ analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  const meta = server.sessions.create({ tag: 'old', device: 'ios-x' });
  server.sessions.update(meta.id, { state: 'stopped', stoppedAt: new Date().toISOString(), stoppedProc: 0 });
  const app = await fakeApp(port, hello(), () => undefined);
  t.after(() => app.close());
  await connectedCount(server, 1);
  app.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(meta.id, 1, 0, { begins: 'restart' }) }));
  await new Promise((r) => setTimeout(r, 80));
  assert.equal(server.sessions.has(meta.id, 1, 0), false);
  assert.equal(server.sessions.read(meta.id).drained, true);
});

test('a start whose answer never comes keeps the chunks the app already sent for it', async (t) => {
  const { server, port } = await startServer({ analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  let app;
  app = await fakeApp(port, hello(), (m) => {
    if (m.cmd === 'perf' && m.params.action === 'start') {
      app.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(m.params.session, 0, 0) }));  // it started, but its answer is lost
      return undefined;
    }
    return undefined;
  });
  t.after(() => app.close());
  await connectedCount(server, 1);
  await assert.rejects(server.request(undefined, 'perf', { action: 'start' }), /did not answer/);
  const kept = server.sessions.list();
  assert.equal(kept.length, 1);
  assert.equal(kept[0].state, 'adopted');
  assert.equal(server.sessions.has(kept[0].id, 0, 0), true);
});

test('perf stop by a selector that matches several closed apps stops the one seen last', async (t) => {
  const { server, port } = await startServer({ analyze: async () => ({ ok: true, tag: 't', interactions: [], findings: [] }) });
  t.after(() => server.close());
  // An old device of the same app, gone long ago.
  const old = await fakeApp(port, hello({ deviceId: 'old-sim' }));
  await connectedCount(server, 1);
  old.close();
  await connectedCount(server, 0);
  await new Promise((r) => setTimeout(r, 20));
  let session;
  const app = await fakeApp(port, hello({ deviceId: 'new-sim' }), (m) => {
    const ok = (result) => ({ type: 'response', id: m.id, ok: true, result });
    if (m.cmd === 'perf' && m.params.action === 'start') return ok({ ok: true, action: 'start', session: (session = m.params.session) });
    return ok({});
  });
  await connectedCount(server, 1);
  const started = await server.request(undefined, 'perf', { action: 'start' });
  app.close();
  await connectedCount(server, 0);
  const stop = await server.request('Example,ios', 'perf', { action: 'stop' });
  assert.equal(stop.result.session, session);
  assert.equal(stop.device, started.device);
});
