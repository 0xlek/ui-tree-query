'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { execFileSync } = require('child_process');
const skills = require('../src/skills');

const SRC = path.join(__dirname, '..', 'skills');

test('skills: each has front matter with its folder name and a quoted description with keywords', () => {
  const names = skills.available();
  assert.ok(names.includes('uitq') && names.length >= 10);
  for (const n of names) {
    const text = fs.readFileSync(path.join(SRC, n, 'SKILL.md'), 'utf8');
    const m = /^---\nname: (.+)\ndescription: (".*")\n---\n/.exec(text);
    assert.ok(m, `${n}: front matter`);
    assert.equal(m[1], n);
    const desc = JSON.parse(m[2]);
    assert.ok(desc.length > 80 && desc.length < 1024, `${n}: description length`);
    assert.match(desc, /Keywords: /, `${n}: keywords to match`);
  }
  // The core skill forbids raw screenshots and routes to every tool skill.
  const core = fs.readFileSync(path.join(SRC, 'uitq', 'SKILL.md'), 'utf8');
  assert.match(core, /do not take raw screenshots/);
  for (const n of names.filter((x) => x !== 'uitq')) assert.ok(core.includes(`\`${n}\``), `core routes to ${n}`);
});

test('skills: every uitq command they show exists in the CLI', () => {
  const help = execFileSync(process.execPath, [path.join(__dirname, '..', 'bin', 'uitq.js'), '--help'], { encoding: 'utf8' });
  const known = new Set([...help.matchAll(/^ {2}(?:uitq )?([a-z]+)\b/gm)].map((m) => m[1]));
  const cliSource = fs.readFileSync(path.join(__dirname, '..', 'bin', 'uitq.js'), 'utf8');
  const options = new Set([...cliSource.matchAll(/^ {6}'?([a-zA-Z][a-zA-Z-]*)'?: \{ type: '(?:string|boolean)'/gm)].map((m) => m[1]));
  for (const n of skills.available()) {
    const text = fs.readFileSync(path.join(SRC, n, 'SKILL.md'), 'utf8');
    // Commands in code: fenced blocks and inline code spans.
    const code = [...text.matchAll(/```[a-z]*\n([\s\S]*?)```/g)].map((m) => m[1]).join('\n') + '\n' + [...text.matchAll(/`([^`\n]+)`/g)].map((m) => m[1]).join('\n');
    const commands = code.split('\n').map((l) => l.replace(/\s#.*$/, '')).join('\n');  // comments are prose
    for (const m of commands.matchAll(/(?:^|[\s|&;(])uitq ([a-z]+)/g)) {
      assert.ok(known.has(m[1]), `${n} shows "uitq ${m[1]}", which the CLI does not have`);
    }
    // Every flag they show is an option the CLI parses.
    for (const m of commands.matchAll(/(?:^|\s)--([a-zA-Z][a-zA-Z-]*)/g)) {
      assert.ok(options.has(m[1]), `${n} shows --${m[1]}, which the CLI does not parse`);
    }
  }
});

// HOME does not move os.homedir() on Windows: the real profile would be written to.
test('skills: install, list and remove per agent; a same-named skill uitq did not write is kept', { skip: process.platform === 'win32' }, () => {
  const home = fs.mkdtempSync(path.join(os.tmpdir(), 'uitq-skills-'));
  // Everything the targets read is pointed into the temp home, and restored after.
  const keys = ['HOME', 'XDG_CONFIG_HOME', 'CLAUDE_CONFIG_DIR'];
  const prev = Object.fromEntries(keys.map((k) => [k, process.env[k]]));
  process.env.HOME = home;
  delete process.env.XDG_CONFIG_HOME;
  delete process.env.CLAUDE_CONFIG_DIR;
  try {
    const mine = path.join(home, '.claude', 'skills', 'uitq-perf');
    fs.mkdirSync(mine, { recursive: true });
    fs.writeFileSync(path.join(mine, 'SKILL.md'), 'my own');
    const res = skills.install({ agents: skills.AGENTS, version: '9.9.9' });
    assert.deepEqual(res.map((r) => r.agent), ['claude', 'opencode', 'codex']);
    assert.equal(res[0].dir, path.join(home, '.claude', 'skills'));
    assert.equal(res[1].dir, path.join(home, '.config', 'opencode', 'skills'));
    assert.equal(res[2].dir, path.join(home, '.agents', 'skills'));
    assert.deepEqual(res[0].skipped, ['uitq-perf']);
    assert.equal(fs.readFileSync(path.join(mine, 'SKILL.md'), 'utf8'), 'my own');
    assert.ok(fs.existsSync(path.join(home, '.agents', 'skills', 'uitq-frames', 'SKILL.md')));
    assert.equal(skills.list({ agents: ['codex'] })[0].installed[0].version, '9.9.9');
    // A skill uitq no longer ships goes on the next install; remove takes only uitq's.
    fs.mkdirSync(path.join(home, '.agents', 'skills', 'uitq-old'));
    fs.writeFileSync(path.join(home, '.agents', 'skills', 'uitq-old', skills.MARKER), '0.0.1\n');
    assert.deepEqual(skills.install({ agents: ['codex'] })[0].removed, ['uitq-old']);
    skills.remove({ agents: ['claude'] });
    assert.deepEqual(fs.readdirSync(path.join(home, '.claude', 'skills')), ['uitq-perf']);
    // Project scope.
    const proj = path.join(home, 'app');
    skills.install({ agents: ['opencode'], scope: 'project', projectDir: proj });
    assert.ok(fs.existsSync(path.join(proj, '.opencode', 'skills', 'uitq', 'SKILL.md')));
    assert.throws(() => skills.parseAgents('cursor'), /Unknown agent "cursor"/);
    assert.throws(() => skills.parseAgents(','), /names no agent/);
    assert.deepEqual(skills.parseAgents('all,claude'), skills.AGENTS);
    assert.throws(() => skills.parseAgents('all,cursor'), /Unknown agent "cursor"/);
    // A user's own link to a uitq skill is not uitq's: not listed, not removed. A dead install's copy is swept.
    fs.symlinkSync(path.join(home, '.claude', 'skills', 'uitq'), path.join(home, '.claude', 'skills', 'my-alias'));
    fs.mkdirSync(path.join(home, '.claude', 'skills', '.uitq.uitq-new-999999'));
    assert.ok(!skills.list({ agents: ['claude'] })[0].installed.some((i) => i.name === 'my-alias' || i.name.startsWith('.')));
    skills.install({ agents: ['claude'] });
    assert.ok(fs.existsSync(path.join(home, '.claude', 'skills', 'my-alias')));
    assert.ok(!fs.existsSync(path.join(home, '.claude', 'skills', '.uitq.uitq-new-999999')));
    // A plain file of a skill's name is someone else's; --force replaces it.
    const agentsDir = path.join(home, '.agents', 'skills');
    fs.rmSync(path.join(agentsDir, 'uitq-act'), { recursive: true });
    fs.writeFileSync(path.join(agentsDir, 'uitq-act'), 'a file');
    assert.deepEqual(skills.install({ agents: ['codex'] })[0].skipped, ['uitq-act']);
    assert.deepEqual(skills.install({ agents: ['codex'], force: true })[0].skipped, []);
    assert.ok(fs.statSync(path.join(agentsDir, 'uitq-act')).isDirectory());
    assert.deepEqual(fs.readdirSync(agentsDir).filter((e) => e.includes('uitq-new')), []);  // no copy left beside
    // XDG_CONFIG_HOME and CLAUDE_CONFIG_DIR move OpenCode's and Claude Code's folders.
    process.env.XDG_CONFIG_HOME = path.join(home, 'xdg');
    process.env.CLAUDE_CONFIG_DIR = path.join(home, 'claude-cfg');
    assert.equal(skills.targets('opencode', 'user'), path.join(home, 'xdg', 'opencode', 'skills'));
    assert.equal(skills.targets('claude', 'user'), path.join(home, 'claude-cfg', 'skills'));
    delete process.env.CLAUDE_CONFIG_DIR;
    // One agent's folder that cannot be made does not stop the others.
    fs.rmSync(path.join(home, '.agents'), { recursive: true, force: true });
    fs.symlinkSync(path.join(home, 'missing'), path.join(home, '.agents'));
    const r = skills.install({ agents: ['codex', 'claude'] });
    assert.ok(r[0].error);
    assert.ok(r[1].installed.length > 0);
  } finally {
    for (const k of keys) {
      if (prev[k] === undefined) delete process.env[k];
      else process.env[k] = prev[k];
    }
    fs.rmSync(home, { recursive: true, force: true });
  }
});

test('skills: the CLI lists by default, exits 1 when one is not installed, refuses a missing --project', { skip: process.platform === 'win32' }, () => {
  const home = fs.mkdtempSync(path.join(os.tmpdir(), 'uitq-skills-cli-'));
  const bin = path.join(__dirname, '..', 'bin', 'uitq.js');
  const run = (args) => {
    try {
      return { code: 0, out: execFileSync(process.execPath, [bin, ...args], { encoding: 'utf8', env: { ...process.env, HOME: home, XDG_CONFIG_HOME: '', CLAUDE_CONFIG_DIR: '' }, stdio: 'pipe' }) };
    } catch (e) {
      return { code: e.status, out: String(e.stdout) + String(e.stderr) };
    }
  };
  try {
    assert.match(run(['skills']).out, /none installed/);
    fs.mkdirSync(path.join(home, '.claude', 'skills', 'uitq'), { recursive: true });
    const r = run(['skills', 'install', '--agent', 'claude', '--json']);
    assert.equal(r.code, 1);
    assert.deepEqual(JSON.parse(r.out)[0].skipped, ['uitq']);
    assert.equal(run(['skills', 'install', '--project', path.join(home, 'nope')]).code, 1);
    assert.match(run(['skills', 'install', '--project', path.join(home, 'nope')]).out, /is not a directory/);
  } finally {
    fs.rmSync(home, { recursive: true, force: true });
  }
});
