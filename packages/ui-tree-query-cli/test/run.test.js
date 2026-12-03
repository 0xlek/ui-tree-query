'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('crypto');
const fs = require('fs');
const os = require('os');
const path = require('path');

// Every file and link under dir with its content (or link target): a project must not change.
function snapshot(dir) {
  const out = {};
  const walk = (d) => {
    for (const e of fs.readdirSync(d)) {
      const p = path.join(d, e);
      const st = fs.lstatSync(p);
      const rel = path.relative(dir, p);
      if (st.isSymbolicLink()) out[rel] = `-> ${fs.readlinkSync(p)}`;
      else if (st.isDirectory()) walk(p);
      else out[rel] = crypto.createHash('sha1').update(fs.readFileSync(p)).digest('hex') + ` ${st.mtimeMs}`;
    }
  };
  walk(dir);
  return out;
}

function fakeProject() {
  const root = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), 'uitq-run-')));
  const project = path.join(root, 'app');
  fs.mkdirSync(path.join(project, 'src'), { recursive: true });
  fs.mkdirSync(path.join(project, 'node_modules', 'expo'), { recursive: true });
  fs.mkdirSync(path.join(project, 'node_modules', '@expo', 'config'), { recursive: true });
  fs.writeFileSync(path.join(project, 'package.json'), JSON.stringify({ name: 'app', main: 'index.ts', dependencies: { expo: '~58.1.0' } }));
  fs.writeFileSync(path.join(project, 'app.json'), JSON.stringify({ expo: { name: 'app', slug: 'app' } }));
  fs.writeFileSync(path.join(project, 'babel.config.js'), "module.exports = function (api) { api.cache(true); return { presets: ['babel-preset-expo'], plugins: ['x'] }; };\n");
  fs.writeFileSync(path.join(project, 'index.ts'), "import 'expo';\n");
  fs.writeFileSync(path.join(project, 'src', 'App.tsx'), 'export default () => null;\n');
  fs.writeFileSync(path.join(project, 'node_modules', 'expo', 'package.json'), '{"name":"expo"}');
  fs.writeFileSync(path.join(project, 'node_modules', '@expo', 'config', 'package.json'), '{"name":"@expo/config"}');
  return { root, project };
}

test('uitq run builds a shadow project and writes nothing to the project', async () => {
  const { root, project } = fakeProject();
  const prevHome = process.env.UITQ_HOME;
  process.env.UITQ_HOME = path.join(root, 'home');
  try {
    const run = require('../src/run');
    assert.equal(run.findProject(path.join(project, 'src')), project);
    const before = snapshot(project);
    const shadow = run.prepare(project, { iosUrl: 'ws://localhost:8348', androidUrl: 'ws://localhost:8348', label: 'x' });
    assert.deepEqual(snapshot(project), before, 'the project is unchanged');
    assert.ok(shadow.startsWith(path.join(root, 'home', 'run')));
    // The project's own entries are links; configs are generated wrappers.
    assert.equal(fs.readlinkSync(path.join(shadow, 'src')), path.join(project, 'src'));
    assert.equal(fs.readlinkSync(path.join(shadow, 'index.ts')), path.join(project, 'index.ts'));
    assert.ok(!fs.lstatSync(path.join(shadow, 'package.json')).isSymbolicLink());
    assert.equal(JSON.parse(fs.readFileSync(path.join(shadow, 'package.json'), 'utf8')).dependencies['@0xlek/ui-tree-query'], require('../../ui-tree-query/package.json').version);
    const appConfig = fs.readFileSync(path.join(shadow, 'app.config.js'), 'utf8');
    assert.match(appConfig, /getConfig\(".*\/app"/);
    assert.ok(appConfig.includes(`['@0xlek/ui-tree-query', {"iosUrl":"ws://localhost:8348","androidUrl":"ws://localhost:8348","label":"x"}]`));
    // No babel config in the shadow; Metro is rooted in the project, the shadow a watch folder, and the
    // babel plugin comes from a transformer wrapper.
    assert.ok(!fs.existsSync(path.join(shadow, 'babel.config.js')));
    const metro = fs.readFileSync(path.join(shadow, 'metro.config.js'), 'utf8');
    assert.match(metro, /projectRoot: project, watchFolders: \[\.\.\.new Set\(\[\.\.\.\(config\.watchFolders \|\| \[\]\), path\.join\(shadow, 'node_modules', '@0xlek'\)\]\)\]/);
    assert.match(metro, /babelTransformerPath = wrapper/);
    assert.match(metro, /'@0xlek\/ui-tree-query': path\.join\(shadow, 'node_modules', '@0xlek', 'ui-tree-query'\)/);
    // node_modules: the project's packages linked, the module and uitq-noop copied (not linked).
    assert.equal(fs.readlinkSync(path.join(shadow, 'node_modules', 'expo')), path.join(project, 'node_modules', 'expo'));
    assert.equal(fs.readlinkSync(path.join(shadow, 'node_modules', '@expo', 'config')), path.join(project, 'node_modules', '@expo', 'config'));
    const mod = path.join(shadow, 'node_modules', '@0xlek', 'ui-tree-query');
    assert.ok(!fs.lstatSync(mod).isSymbolicLink());
    assert.ok(fs.existsSync(path.join(mod, 'app.plugin.js')));
    assert.ok(fs.existsSync(path.join(mod, 'cpp', 'Query.cpp')));
    assert.ok(!fs.existsSync(path.join(mod, 'node_modules')));
    // Again: still nothing written, and a removed project entry's link goes.
    fs.rmSync(path.join(project, 'index.ts'));
    const again = snapshot(project);
    run.prepare(project, {});
    assert.deepEqual(snapshot(project), again);
    assert.ok(!fs.existsSync(path.join(shadow, 'index.ts')));
    // The module is swapped in whole: no copy left beside it.
    assert.deepEqual(fs.readdirSync(path.join(shadow, 'node_modules', '@0xlek')).filter((e) => e.includes('.uitq-')), []);
    // A live uitq run with another module build on this shadow: refused, nothing replaced under it.
    const other = require('child_process').spawn(process.execPath, ['-e', 'setTimeout(() => {}, 20000)', 'uitq', 'run', 'test']);
    try {
      fs.writeFileSync(path.join(shadow, '.uitq-sessions', String(other.pid)), JSON.stringify({ version: '0.0.1-other', stamp: 'another build' }));
      assert.throws(() => run.prepare(project, {}), /another uitq run \(process \d+, CLI 0\.0\.1-other\)/);
      assert.ok(!fs.existsSync(path.join(shadow, '.uitq-sessions', String(process.pid))), 'a refused run leaves no claim');
    } finally {
      other.kill();
    }
    // A dead run, or a pid now used by another program, is cleared; so are its temp copies.
    fs.writeFileSync(path.join(shadow, '.uitq-sessions', String(other.pid)), JSON.stringify({ version: '0.0.1-other', stamp: 'x' }));
    fs.writeFileSync(path.join(shadow, '.uitq-sessions', String(process.ppid)), JSON.stringify({ version: '0.0.1-other', stamp: 'x' }));
    fs.mkdirSync(path.join(shadow, '.uitq-tmp', 'new-999999'), { recursive: true });
    await new Promise((r) => setTimeout(r, 200));
    run.prepare(project, {});
    assert.deepEqual(fs.readdirSync(path.join(shadow, '.uitq-sessions')), [String(process.pid)]);
    assert.ok(!fs.existsSync(path.join(shadow, '.uitq-tmp', 'new-999999')));
  } finally {
    if (prevHome === undefined) delete process.env.UITQ_HOME;
    else process.env.UITQ_HOME = prevHome;
    fs.rmSync(root, { recursive: true, force: true });
  }
});
