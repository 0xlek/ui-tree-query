'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fc = require('fast-check');
const plugin = require('../../app.plugin.js');

const FUZZ = !!process.env.FUZZ;
const manifest = () => ({ manifest: { application: [{ $: { 'android:name': '.MainApplication' } }] } });
const metaData = (m) => Object.fromEntries((m.manifest.application[0]['meta-data'] || []).map((x) => [x.$['android:name'], x.$['android:value']]));

test('accepts no options', () => {
  assert.deepEqual(plugin.resolveOptions(undefined), { ios: {}, android: {} });
  assert.deepEqual(plugin.resolveOptions(null), { ios: {}, android: {} });
});

test('url applies to both platforms; platform urls override it; label is trimmed', () => {
  const r = plugin.resolveOptions({ url: 'ws://10.0.0.5:8347', androidUrl: 'wss://host:1', label: '  staging  ' });
  assert.deepEqual(r.ios, { url: 'ws://10.0.0.5:8347', label: 'staging' });
  assert.deepEqual(r.android, { url: 'wss://host:1', label: 'staging' });
});

test('rejects bad options with a clear message', () => {
  for (const [opts, pattern] of [
    ['ws://x', /must be an object/],
    [[], /must be an object/],
    [{ host: 'x' }, /unknown option "host"/],
    [{ url: 'http://x' }, /ws:\/\/ or wss:\/\//],
    [{ url: 5 }, /ws:\/\/ or wss:\/\//],
    [{ iosUrl: 'ws://' }, /ws:\/\/ or wss:\/\//],
    [{ label: '' }, /non-empty/],
    [{ label: '   ' }, /non-empty/],
    [{ label: 'x'.repeat(65) }, /at most 64/],
    [{ label: 3 }, /non-empty/],
  ]) {
    assert.throws(() => plugin.resolveOptions(opts), pattern, JSON.stringify(opts));
  }
});

test('writes Info.plist keys', () => {
  assert.deepEqual(plugin.applyInfoPlist({ A: 1 }, { url: 'ws://h:1', label: 'qa' }), { A: 1, UiTreeQueryURL: 'ws://h:1', UiTreeQueryLabel: 'qa' });
  assert.deepEqual(plugin.applyInfoPlist({ A: 1 }, {}), { A: 1 });
});

test('writes AndroidManifest meta-data', () => {
  const m = plugin.applyManifest(manifest(), { url: 'ws://h:1', label: 'qa' });
  assert.deepEqual(metaData(m), { 'expo.modules.uitreequery.URL': 'ws://h:1', 'expo.modules.uitreequery.LABEL': 'qa' });
  assert.deepEqual(metaData(plugin.applyManifest(manifest(), {})), {});
});

test('the plugin only adds mods it needs', () => {
  const config = plugin({ name: 'app', slug: 'app' }, { label: 'qa' });
  assert.ok(config.mods && config.mods.ios && config.mods.android);
  const untouched = plugin({ name: 'app', slug: 'app' }, {});
  assert.equal(untouched.mods, undefined);
});

test('fuzz: any options either resolve to strings or throw a plugin error', () => {
  const key = fc.constantFrom('url', 'iosUrl', 'androidUrl', 'label', 'other', '__proto__', 'constructor');
  fc.assert(
    fc.property(fc.oneof(fc.anything(), fc.dictionary(key, fc.oneof(fc.anything(), fc.webUrl().map((u) => u.replace(/^https?/, 'ws')), fc.string()))), (opts) => {
      let r;
      try {
        r = plugin.resolveOptions(opts);
      } catch (e) {
        assert.ok(e instanceof Error && e.message.startsWith('ui-tree-query:'), String(e));
        return;
      }
      for (const side of [r.ios, r.android]) {
        for (const v of Object.values(side)) assert.ok(v === undefined || typeof v === 'string');
        if (side.url) assert.match(side.url, /^wss?:\/\//);
        if (side.label) assert.ok(side.label.length <= 64 && side.label === side.label.trim());
      }
    }),
    { numRuns: FUZZ ? 20000 : 500 },
  );
});
