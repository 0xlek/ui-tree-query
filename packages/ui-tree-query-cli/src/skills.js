'use strict';

// `uitq skills`: installs the skills shipped in this package (skills/<name>/SKILL.md) for coding agents,
// so they query the app through uitq instead of taking screenshots. Every agent reads the same SKILL.md
// format (YAML front matter with name and description, then Markdown); only the folders differ.

const fs = require('fs');
const os = require('os');
const path = require('path');

const SOURCE = path.join(__dirname, '..', 'skills');
const MARKER = '.uitq-skill';  // in each installed skill folder: ours to replace or remove

/** Where each agent reads skills, for the user (all projects) or one project. */
function targets(agent, scope, projectDir = process.cwd()) {
  const home = os.homedir();
  const config = process.env.XDG_CONFIG_HOME || path.join(home, '.config');
  const user = {
    // Claude Code reads its configuration from CLAUDE_CONFIG_DIR when that is set.
    claude: path.join(process.env.CLAUDE_CONFIG_DIR || path.join(home, '.claude'), 'skills'),
    opencode: path.join(config, 'opencode', 'skills'),
    codex: path.join(home, '.agents', 'skills'),
  };
  const project = {
    claude: path.join(projectDir, '.claude', 'skills'),
    opencode: path.join(projectDir, '.opencode', 'skills'),
    codex: path.join(projectDir, '.agents', 'skills'),
  };
  return (scope === 'project' ? project : user)[agent];
}

const AGENTS = ['claude', 'opencode', 'codex'];
const NAMES = { claude: 'Claude Code', opencode: 'OpenCode', codex: 'Codex' };

function parseAgents(list) {
  if (list === undefined) return AGENTS;
  const out = [...new Set(String(list).split(',').map((s) => s.trim().toLowerCase()).filter(Boolean))];
  if (!out.length) throw new Error(`--agent names no agent: use ${AGENTS.join(', ')} or all`);
  for (const a of out) {
    if (a !== 'all' && !AGENTS.includes(a)) throw new Error(`Unknown agent "${a}": use ${AGENTS.join(', ')} or all`);
  }
  return out.includes('all') ? AGENTS : out;
}

/** The skills this package ships. */
function available() {
  return fs.readdirSync(SOURCE, { withFileTypes: true })
    .filter((e) => e.isDirectory() && fs.existsSync(path.join(SOURCE, e.name, 'SKILL.md')))
    .map((e) => e.name)
    .sort();
}

/**
 * Copies every skill into each agent's folder. A folder of the same name that uitq did not write is
 * left alone (reported as a conflict) unless `force`. Skills uitq installed before and no longer ships
 * are removed. Returns [{agent, dir, installed, skipped, removed}].
 */
function install({ agents, scope = 'user', projectDir = process.cwd(), force = false, version = '' }) {
  const names = available();
  return agents.map((agent) => {
    const dir = targets(agent, scope, projectDir);
    const installed = [];
    const skipped = [];
    try {
      fs.mkdirSync(dir, { recursive: true });
      sweep(dir);
      for (const name of names) {
        const to = path.join(dir, name);
        // lstat: a dangling link or a plain file of that name also counts as someone else's.
        const there = (() => { try { return fs.lstatSync(to); } catch { return null; } })();
        if (there && !(there.isDirectory() && fs.existsSync(path.join(to, MARKER))) && !force) {
          skipped.push(name);
          continue;
        }
        // Copied beside it with the marker, then swapped in: a copy that fails leaves nothing half-owned.
        const fresh = path.join(dir, `.${name}.uitq-new-${process.pid}`);
        fs.rmSync(fresh, { recursive: true, force: true });
        fs.cpSync(path.join(SOURCE, name), fresh, { recursive: true });
        fs.writeFileSync(path.join(fresh, MARKER), `${version}\n`);
        fs.rmSync(to, { recursive: true, force: true });
        fs.renameSync(fresh, to);
        installed.push(name);
      }
      const removed = ours(dir).filter((n) => !names.includes(n));
      for (const n of removed) fs.rmSync(path.join(dir, n), { recursive: true, force: true });
      return { agent, dir, installed, skipped, removed };
    } catch (e) {
      return { agent, dir, installed, skipped, removed: [], error: e.message };
    }
  });
}

/** Folders in `dir` that uitq installed: real directories (not links to one) holding the marker. */
function ours(dir) {
  if (!fs.existsSync(dir)) return [];
  return fs.readdirSync(dir).filter((n) => {
    if (n.startsWith('.')) return false;  // a copy being swapped in
    try {
      return fs.lstatSync(path.join(dir, n)).isDirectory() && fs.lstatSync(path.join(dir, n, MARKER)).isFile();
    } catch {
      return false;
    }
  }).sort();
}

/** Copies left by an install that died (its process is gone); another live install's are left alone. */
function sweep(dir) {
  for (const n of fs.readdirSync(dir)) {
    const m = /^\..+\.uitq-new-(\d+)$/.exec(n);
    if (!m) continue;
    const pid = Number(m[1]);
    let alive = pid === process.pid;
    if (!alive) {
      try {
        process.kill(pid, 0);
        alive = true;
      } catch (e) {
        alive = e.code === 'EPERM';
      }
    }
    if (!alive) fs.rmSync(path.join(dir, n), { recursive: true, force: true });
  }
}

function remove({ agents, scope = 'user', projectDir = process.cwd() }) {
  return agents.map((agent) => {
    const dir = targets(agent, scope, projectDir);
    try {
      const removed = ours(dir);
      for (const n of removed) fs.rmSync(path.join(dir, n), { recursive: true, force: true });
      return { agent, dir, removed };
    } catch (e) {
      return { agent, dir, removed: [], error: e.message };
    }
  });
}

function list({ agents, scope = 'user', projectDir = process.cwd() }) {
  return agents.map((agent) => {
    const dir = targets(agent, scope, projectDir);
    try {
      return {
        agent,
        dir,
        installed: ours(dir).map((n) => ({ name: n, version: fs.readFileSync(path.join(dir, n, MARKER), 'utf8').trim() })),
      };
    } catch (e) {
      return { agent, dir, installed: [], error: e.message };
    }
  });
}

module.exports = { install, remove, list, available, parseAgents, targets, AGENTS, NAMES, MARKER };
