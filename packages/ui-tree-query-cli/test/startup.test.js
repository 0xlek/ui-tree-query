'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const analyzer = require('../src/analyzer');
const startup = require('../src/startup');
const format = require('../src/format');

// A launch as the app hands it over (Startup.cpp): steady ms, process start at `base`.
function record(base, { bundle = 600, lastMount = 1900 } = {}) {
  const mounts = [];
  for (let t = base + bundle + 400; t <= base + lastMount; t += 100) mounts.push(t);
  return {
    clock: 'steady-ms', pid: 4242, now: base + lastMount + 2500,
    marks: { processStart: base, applicationCreate: base + 450, activityCreate: base + 550 },
    reactNative: { appStartupStart: base + bundle, initReactRuntimeStart: base + bundle, runJSBundleStart: base + bundle, appStartupEnd: base + bundle + 350 },
    mounts,
  };
}

const lines = (list) => list.map((r) => JSON.stringify(r)).join('\n') + '\n';

test('startup: the analyzer reports milestones, phases and the slowest phase; format says them', async () => {
  const runs = [0, 1, 2, 3].map((k) => ({ run: k, warmup: k === 0, load: 3, record: record(k * 10000, { lastMount: k === 0 ? 2500 : 1900 + k * 10 }) }));
  const report = await analyzer.analyze(lines(runs), { args: ['startup', 1000] });
  assert.equal(report.counted, 3);
  assert.deepEqual(report.milestones.map((m) => m.key), ['processStart', 'applicationCreate', 'activityCreate', 'reactNativeStart', 'appStartupEnd', 'firstMount', 'ready']);
  assert.equal(report.milestones[3].label, 'React Native starts');
  assert.equal(report.milestones.at(-1).at.median, 1900);
  assert.equal(report.slowestPhase.label, "first mount of the app's views → screen ready");
  const text = startup.format({ device: 'android-x', where: 'adb emulator-5556', debug: true, report }, format.c);
  assert.match(text, /3 of 3 runs counted \(\+1 warm-up\) · adb emulator-5556/);
  assert.match(text, /Debug build/);
  assert.match(text, /ready 1900 ms median/);
  assert.match(text, /Slowest: first mount of the app's views → screen ready, 900 ms median \(47% of ready\)/);
});

test('startup: compare says faster beyond the spread, within noise otherwise', async () => {
  const set = (lastMounts) => lastMounts.map((m, k) => ({ run: k + 1, record: record(k * 10000, { lastMount: m }) }));
  const a = await analyzer.analyze(lines(set([1900, 2000, 1800])), { args: ['startup', 1000] });
  const b = await analyzer.analyze(lines(set([1500, 1600, 1400])), { args: ['startup', 1000] });
  const c = await analyzer.analyze(lines(set([2000, 1900, 1800])), { args: ['startup', 1000] });
  const ab = await analyzer.analyze(`${JSON.stringify(a)}\n${JSON.stringify(b)}\n`, { args: ['startup-compare'] });
  assert.equal(ab.verdict, 'faster');
  assert.equal(ab.readyChange, -400);
  assert.match(startup.formatCompare(ab, 'a.json', 'b.json', format.c), /a\.json → b\.json · faster \(ready -400 ms\)/);
  const ac = await analyzer.analyze(`${JSON.stringify(a)}\n${JSON.stringify(c)}\n`, { args: ['startup-compare'] });
  assert.equal(ac.verdict, 'within noise');
});

test('startup: a record is taken once the screen stopped mounting', () => {
  assert.equal(startup.settled({ now: 3000, mounts: [1000, 1500] }, 1000), true);
  assert.equal(startup.settled({ now: 2600, mounts: [1000, 1500] }, 1000), false);
  assert.equal(startup.settled({ now: 9000, mounts: [] }, 1000), false);
  assert.equal(startup.settled(null, 1000), false);
});

test('startup: settled follows React commits (not animation mounts); a fatal error screen fails the run', () => {
  // React last rendered at 1500; an animation mounted frames until 2900.
  assert.equal(startup.settled({ now: 2900, reactCommits: [1000, 1500], mounts: [1010, 1510, 2800, 2900] }, 1000), true);
  assert.equal(startup.settled({ now: 2000, reactCommits: [1000, 1500], mounts: [1010, 1510] }, 1000), false);
  assert.equal(startup.failure({ result: { fatalError: { by: 'LogBox', title: 'Render Error', message: 'boom' } } }), 'Render Error: boom');
  assert.equal(startup.failure({ result: { redBox: { message: 'native crash' } } }), 'RedBox: native crash');
  assert.equal(startup.failure({ result: { ids: [] } }), null);
});

test('startup: settled ignores commits that created no views', () => {
  // Reanimated pushing values to React at 2000-2900: no views created, so settled since 1500.
  assert.equal(startup.settled({ now: 2900, reactCommits: [1000, 1500, 2000, 2900], reactCreated: [5, 40, 0, 0], mounts: [] }, 1000), true);
  assert.equal(startup.settled({ now: 2900, reactCommits: [1000, 1500, 2000, 2900], reactCreated: [5, 40, 0, 3], mounts: [] }, 1000), false);
});

test('analyzer sources: the CLI\'s own copy, unless the module next to it is the same version', () => {
  // In an app's node_modules the module may be older than the CLI: a CLI update must bring its analyzer.
  const fs = require('fs');
  const os = require('os');
  const path = require('path');
  const root = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), 'uitq-src-')));
  const cli = path.join(root, 'cli'), mod = path.join(root, 'ui-tree-query');
  fs.mkdirSync(path.join(cli, 'src'), { recursive: true });
  fs.mkdirSync(path.join(cli, 'native', 'src'), { recursive: true });
  fs.mkdirSync(path.join(mod, 'cpp'), { recursive: true });
  fs.copyFileSync(path.join(__dirname, '..', 'src', 'analyzer.js'), path.join(cli, 'src', 'analyzer.js'));
  for (const f of analyzer.SOURCES) {
    fs.writeFileSync(path.join(cli, 'native', 'src', f), '');
    fs.writeFileSync(path.join(mod, 'cpp', f), '');
  }
  const load = () => {
    delete require.cache[path.join(cli, 'src', 'analyzer.js')];
    return require(path.join(cli, 'src', 'analyzer.js')).sourceDir();
  };
  fs.writeFileSync(path.join(cli, 'package.json'), JSON.stringify({ version: '0.1.0-canary.74.f9d6829' }));
  fs.writeFileSync(path.join(mod, 'package.json'), JSON.stringify({ version: '0.1.0-canary.73.e0cc0cf' }));
  assert.equal(load(), path.join(cli, 'native', 'src'));
  fs.writeFileSync(path.join(mod, 'package.json'), JSON.stringify({ version: '0.1.0-canary.74.f9d6829' }));
  assert.equal(load(), path.join(mod, 'cpp'));
  fs.rmSync(root, { recursive: true, force: true });
});
