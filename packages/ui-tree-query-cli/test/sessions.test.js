'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const { SessionStore } = require('../src/sessions');
const { hello, fakeApp, startServer, connectedCount, tmpDir } = require('./helpers');

const chunk = (session, proc, seq, extra = {}) => ({ v: 1, session, tag: 't', proc, seq, t0: 0, t1: 1, wall: 1, marks: [], unmarks: [], renders: [], commits: [], ...extra });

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
  send(chunk(session, 0, 2));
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
  app.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(session, 0, 1) }));
  app.send(JSON.stringify({ type: 'perfChunk', chunk: chunk(session, 1, 0, { begins: 'restart' }) }));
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
  assert.equal(server.sessions.read(lost.id).state, 'stopped');
  // By session id, with no app at all: a second recording, stopped by its id.
  const other = server.sessions.create({ tag: 'x', device: 'android-gone' });
  const byId = await server.request(undefined, 'perf', { action: 'stop', session: other.id });
  assert.equal(byId.result.session, other.id);
  assert.equal(byId.result.incomplete, true);
  assert.equal(server.sessions.read(other.id).state, 'stopped');
});
