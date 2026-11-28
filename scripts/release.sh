#!/usr/bin/env bash
# Prod release: bumps both packages, commits, tags v<version> and pushes; CI tests and publishes the tag.
# Usage: scripts/release.sh <patch|minor|major|x.y.z>
#        scripts/release.sh --current   (tag and push the current version as is)
set -euo pipefail
cd "$(dirname "$0")/.."

[ $# -eq 1 ] || { echo "usage: scripts/release.sh <patch|minor|major|x.y.z|--current>" >&2; exit 2; }
[ -z "$(git status --porcelain)" ] || { echo "working tree not clean; commit first" >&2; exit 1; }
[ "$(git rev-parse --abbrev-ref HEAD)" = main ] || { echo "release from main" >&2; exit 1; }

npm test

if [ "$1" != "--current" ]; then
  for ws in packages/ui-tree-query packages/ui-tree-query-cli; do npm version "$1" -w "$ws" --no-git-tag-version >/dev/null; done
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
