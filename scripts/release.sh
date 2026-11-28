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
  for ws in packages/uitq-noop packages/ui-tree-query packages/ui-tree-query-cli; do npm version "$1" -w "$ws" --no-git-tag-version >/dev/null; done
  # The module depends on the noop package of the same version.
  node -e "const f='./packages/ui-tree-query/package.json',p=require(f);p.dependencies['@0xlek/uitq-noop']=require('./packages/uitq-noop/package.json').version;require('fs').writeFileSync(f,JSON.stringify(p,null,2)+'\n')"
  npm install --package-lock-only --silent
fi
VERSION="$(node -p "require('./packages/ui-tree-query/package.json').version")"
if [ "$1" != "--current" ]; then
  git add -A
  git commit -m "Release v$VERSION"
fi
git tag "v$VERSION"
git push origin main "v$VERSION"
echo "pushed v$VERSION; publishing runs in GitHub Actions"
