#!/usr/bin/env bash
# Prod release: bumps the packages, commits, tags v<version> and pushes; CI tests and publishes the tag.
# Usage: scripts/release.sh <patch|minor|major|x.y.z>
#        scripts/release.sh --current   (tag and push the current version as is)
set -euo pipefail
cd "$(dirname "$0")/.."

[ $# -eq 1 ] || { echo "usage: scripts/release.sh <patch|minor|major|x.y.z|--current>" >&2; exit 2; }
[ -z "$(git status --porcelain)" ] || { echo "working tree not clean; commit first" >&2; exit 1; }
[ "$(git rev-parse --abbrev-ref HEAD)" = main ] || { echo "release from main" >&2; exit 1; }

npm test

if [ "$1" != "--current" ]; then
  # Versions are written straight into package.json, all at once: the module pins the noop package
  # at the same version, and `npm version` would re-resolve the workspace in between.
  node -e "
    const fs = require('fs'), bump = '$1';
    const cur = require('./packages/ui-tree-query/package.json').version.split('-')[0].split('.').map(Number);
    const next = bump === 'major' ? [cur[0] + 1, 0, 0] : bump === 'minor' ? [cur[0], cur[1] + 1, 0] : bump === 'patch' ? [cur[0], cur[1], cur[2] + 1] : null;
    const v = next ? next.join('.') : bump;
    if (!/^\d+\.\d+\.\d+$/.test(v)) { console.error('version must be major, minor, patch or x.y.z'); process.exit(1); }
    for (const ws of ['uitq-noop', 'ui-tree-query', 'ui-tree-query-cli']) {
      const f = './packages/' + ws + '/package.json', p = require(f);
      p.version = v;
      // Every package of this repository that another depends on moves with it (the CLI depends on both).
      for (const dep of ['@0xlek/uitq-noop', '@0xlek/ui-tree-query']) {
        if (p.dependencies && p.dependencies[dep]) p.dependencies[dep] = v;
      }
      fs.writeFileSync(f, JSON.stringify(p, null, 2) + '\n');
    }"
  npm install --package-lock-only --ignore-scripts >/dev/null
  npm install --package-lock-only --silent
  # The workspace packages must resolve to the workspace: one from the registry means a version that
  # did not move with the others, and CI (no registry token at install) cannot fetch it.
  if grep -q '"resolved": "https://npm.pkg.github.com/download/@0xlek/' package-lock.json; then
    echo "package-lock.json resolves an @0xlek package from the registry: a workspace version did not move" >&2
    git checkout -- package-lock.json packages/*/package.json
    exit 1
  fi
fi
VERSION="$(node -p "require('./packages/ui-tree-query/package.json').version")"
if [ "$1" != "--current" ]; then
  git add -A
  git commit -m "Release v$VERSION"
fi
git tag "v$VERSION"
git push origin main "v$VERSION"
echo "pushed v$VERSION; publishing runs in GitHub Actions"
