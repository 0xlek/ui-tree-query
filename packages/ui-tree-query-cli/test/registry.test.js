'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const fc = require('fast-check');
const { Registry, sanitizeHello, deviceIdOf } = require('../src/registry');
const { FUZZ, hello, tmpDir } = require('./helpers');

const socket = () => ({ id: Math.random() });

test('sanitizeHello keeps known fields with the right types only', () => {
  const h = sanitizeHello({ ...hello(), platform: 'iOS!', appName: 'x'.repeat(500), emulator: 'yes', protocol: 2.5, extra: { a: 1 }, units: 7 });
  assert.equal(h.platform, 'ios');
  assert.equal(h.appName.length, 200);
  assert.equal(h.emulator, undefined);
  assert.equal(h.protocol, undefined);
  assert.equal(h.units, undefined);
  assert.equal(h.extra, undefined);
  for (const bad of [null, 1, 'x', [], {}, { platform: 'ios' }, { bundleId: 'a' }, { platform: '', bundleId: 'a' }]) {
    assert.equal(sanitizeHello(bad), null, JSON.stringify(bad));
  }
});

test('ids are stable per platform + device + bundle id and differ otherwise', () => {
  const id = deviceIdOf(sanitizeHello(hello()));
  assert.match(id, /^ios-[0-9a-f]{6}$/);
  assert.equal(deviceIdOf(sanitizeHello(hello({ sessionId: 'other', appVersion: '9' }))), id);
  assert.notEqual(deviceIdOf(sanitizeHello(hello({ deviceId: 'DEVICE-2' }))), id);
  assert.notEqual(deviceIdOf(sanitizeHello(hello({ bundleId: 'com.other' }))), id);
  assert.match(deviceIdOf(sanitizeHello(hello({ platform: 'android' }))), /^android-/);
});

test('connect, reconnect, disconnect and list', () => {
  let t = 0;
  const r = new Registry({ persist: false, now: () => `2026-01-01T00:00:0${t++}Z` });
  const s1 = socket();
  const a = r.connect(hello(), s1);
  assert.equal(a.record.state, 'connected');
  assert.equal(a.replaced, null);
  const s2 = socket();
  const b = r.connect(hello({ sessionId: 'session-2', appVersion: '2.0.0' }), s2);
  assert.equal(b.replaced, s1, 'a relaunch replaces the old socket');
  assert.equal(b.record.firstSeenAt, a.record.firstSeenAt);
  assert.equal(r.list().length, 1);
  assert.equal(r.list()[0].appVersion, '2.0.0');
  assert.equal(r.disconnect(s1), null, 'a stale socket closing does not disconnect the device');
  assert.equal(r.disconnect(s2).state, 'disconnected');
  assert.equal(r.list()[0].state, 'disconnected');
  assert.equal(r.connect({ nope: true }, socket()), null);
  assert.ok(!('deviceId' in r.list()[0]), 'raw device ids are not exposed');
});

test('resolve picks devices by id, prefix, bundle id, label, platform and platform:bundleId', () => {
  const r = new Registry({ persist: false });
  r.connect(hello(), socket());
  r.connect(hello({ platform: 'android', deviceId: 'A1', label: 'staging' }), socket());
  const [android, ios] = [r.resolve('android'), r.resolve('ios')];
  assert.equal(r.resolve(ios.id).id, ios.id);
  assert.equal(r.resolve(ios.id.slice(0, 6)).id, ios.id);
  assert.equal(r.resolve('staging').id, android.id);
  assert.equal(r.resolve('ios:com.example.app').id, ios.id);
  assert.throws(() => r.resolve(), (e) => e.status === 409 && /2 apps are connected/.test(e.message));
  assert.throws(() => r.resolve('com.example.app'), (e) => e.status === 409 && /matches 2/.test(e.message));
  assert.throws(() => r.resolve('nope'), (e) => e.status === 404);
  const s = socket();
  const third = r.connect(hello({ deviceId: 'D3', bundleId: 'com.third' }), s).record;
  r.disconnect(s);
  assert.throws(() => r.resolve(third.id), (e) => e.status === 409 && /disconnected/.test(e.message));
  assert.throws(() => new Registry({ persist: false }).resolve(), (e) => e.status === 404);
});

test('several selector terms must all match', () => {
  const r = new Registry({ persist: false });
  const appIos = r.connect(hello({ label: 'finance' }), socket()).record;
  const appAndroid = r.connect(hello({ platform: 'android', deviceId: 'A1', label: 'finance' }), socket()).record;
  r.connect(hello({ deviceId: 'D2', bundleId: 'com.example.other', appName: 'Other' }), socket());
  assert.throws(() => r.resolve('ios'), (e) => e.status === 409 && /matches 2/.test(e.message));
  assert.throws(() => r.resolve('finance'), (e) => e.status === 409);
  assert.equal(r.resolve('finance,ios').id, appIos.id);
  assert.equal(r.resolve(' finance , android ').id, appAndroid.id);
  assert.equal(r.resolve('Other').bundleId, 'com.example.other');
  assert.throws(() => r.resolve('finance,Other'), (e) => e.status === 404);
  assert.throws(() => r.resolve(','), (e) => e.status === 400);
  const seventeen = r.connect(hello({ deviceId: 'D17', label: 'finance', deviceName: 'iPhone 17e' }), socket()).record;
  assert.throws(() => r.resolve('finance,ios'), (e) => e.status === 409);
  assert.equal(r.resolve('finance,ios,iphone 17E').id, seventeen.id, 'device names match without case');
  assert.throws(() => r.resolve('finance,iPhone 99'), (e) => e.status === 404 && !/zsh/.test(e.message));
  assert.throws(() => r.resolve('finance -d ios'), (e) => /zsh/.test(e.message));
});

test('forget and prune only remove disconnected devices', () => {
  const r = new Registry({ persist: false });
  const s = socket();
  const id = r.connect(hello(), s).record.id;
  assert.throws(() => r.forget(id), (e) => e.status === 409);
  r.disconnect(s);
  r.forget(id);
  assert.equal(r.list().length, 0);
  assert.throws(() => r.forget(id), (e) => e.status === 404);
  const s2 = socket();
  r.connect(hello({ deviceId: 'x' }), s2);
  r.connect(hello({ deviceId: 'y' }), socket());
  r.disconnect(s2);
  assert.equal(r.prune(), 1);
  assert.equal(r.list().length, 1);
});

test('persists across restarts and marks loaded devices disconnected', async () => {
  const storePath = path.join(tmpDir(), 'nested', 'devices.json');
  const a = new Registry({ storePath });
  a.connect(hello(), socket());
  await new Promise((r) => setTimeout(r, 120));
  const b = new Registry({ storePath });
  b.load();
  assert.equal(b.list().length, 1);
  assert.equal(b.list()[0].state, 'disconnected');
  assert.equal(b.list()[0].appName, 'Example');
});

test('ignores corrupt or tampered store files', () => {
  const dir = tmpDir();
  const storePath = path.join(dir, 'devices.json');
  for (const content of ['not json', '{}', '[1,2]', JSON.stringify([{ ...hello(), id: 'ios-000000' }]), JSON.stringify([{ id: 5 }])]) {
    fs.writeFileSync(storePath, content);
    const r = new Registry({ storePath });
    r.load();
    assert.equal(r.list().length, 0, content);
  }
  const missing = new Registry({ storePath: path.join(dir, 'missing.json') });
  missing.load();
  assert.equal(missing.list().length, 0);
});

test('fuzz: sanitizeHello and connect accept anything without throwing', () => {
  const r = new Registry({ persist: false });
  fc.assert(
    fc.property(fc.oneof(fc.anything({ withBigInt: true, withNullPrototype: true }), fc.record({ platform: fc.string(), bundleId: fc.string(), deviceId: fc.anything(), appName: fc.anything(), emulator: fc.anything() })), (msg) => {
      const h = sanitizeHello(msg);
      if (h === null) return;
      assert.match(h.platform, /^[a-z0-9]+$/);
      for (const [k, v] of Object.entries(h)) {
        if (k === 'emulator') assert.equal(typeof v, 'boolean');
        else if (k === 'protocol') assert.ok(Number.isInteger(v));
        else assert.ok(typeof v === 'string' && v.length <= 200);
      }
      const result = r.connect(msg, socket());
      assert.match(result.record.id, /^[a-z0-9]+-[0-9a-f]{6}$/);
    }),
    { numRuns: FUZZ ? 20000 : 500 },
  );
});

test('fuzz: loading arbitrary store contents never throws', () => {
  const storePath = path.join(tmpDir(), 'devices.json');
  fc.assert(
    fc.property(fc.oneof(fc.string(), fc.json(), fc.array(fc.record({ id: fc.string(), platform: fc.string(), bundleId: fc.string(), lastSeenAt: fc.anything() }))), (content) => {
      fs.writeFileSync(storePath, typeof content === 'string' ? content : JSON.stringify(content));
      const r = new Registry({ storePath });
      r.load();
      for (const d of r.list()) assert.equal(d.state, 'disconnected');
    }),
    { numRuns: FUZZ ? 3000 : 200 },
  );
});

test('a selector matching only disconnected apps names the one seen last, not an older one of the same app', () => {
  const reg = new Registry({ persist: false });
  reg.records.set('android-old', { id: 'android-old', platform: 'android', label: 'stress', appName: 'uitq stress', state: 'disconnected', lastSeenAt: '2026-12-03T09:56:28.520Z' });
  reg.records.set('android-new', { id: 'android-new', platform: 'android', label: 'stress', appName: 'uitq stress', state: 'disconnected', lastSeenAt: '2026-12-03T15:59:02.000Z' });
  assert.throws(() => reg.resolve('stress,android'), /android-new \(uitq stress\) is disconnected, last seen 2026-12-03T15:59/);
});
