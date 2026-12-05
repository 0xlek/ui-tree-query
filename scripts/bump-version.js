#!/usr/bin/env node
'use strict';

// Moves the three packages to the next version together: uitq-noop, the module and the CLI, and every
// dependency between them (the module pins uitq-noop; the CLI depends on both). Then refreshes the lock
// file and refuses one that resolves a workspace package from the registry (a version that did not
// move; CI cannot fetch it without a token). Prints the new version.
// Usage: node scripts/bump-version.js <patch|minor|major|x.y.z>

const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const root = path.join(__dirname, '..');
const bump = process.argv[2];
const read = (ws) => JSON.parse(fs.readFileSync(path.join(root, 'packages', ws, 'package.json'), 'utf8'));
const cur = read('ui-tree-query').version.split('-')[0].split('.').map(Number);
const next = bump === 'major' ? [cur[0] + 1, 0, 0] : bump === 'minor' ? [cur[0], cur[1] + 1, 0] : bump === 'patch' ? [cur[0], cur[1], cur[2] + 1] : null;
const v = next ? next.join('.') : bump;
if (!/^\d+\.\d+\.\d+$/.test(v || '')) {
  console.error('usage: node scripts/bump-version.js <patch|minor|major|x.y.z>');
  process.exit(2);
}
for (const ws of ['uitq-noop', 'ui-tree-query', 'ui-tree-query-cli']) {
  const p = read(ws);
  p.version = v;
  for (const dep of ['@0xlek/uitq-noop', '@0xlek/ui-tree-query']) {
    if (p.dependencies && p.dependencies[dep]) p.dependencies[dep] = v;
  }
  fs.writeFileSync(path.join(root, 'packages', ws, 'package.json'), `${JSON.stringify(p, null, 2)}\n`);
}
const npm = (args) => execFileSync('npm', args, { cwd: root, stdio: ['ignore', 'ignore', 'inherit'] });
npm(['install', '--package-lock-only', '--ignore-scripts']);
npm(['install', '--package-lock-only', '--silent']);
if (fs.readFileSync(path.join(root, 'package-lock.json'), 'utf8').includes('"resolved": "https://npm.pkg.github.com/download/@0xlek/')) {
  console.error('package-lock.json resolves an @0xlek package from the registry: a workspace version did not move');
  process.exit(1);
}
console.log(v);
