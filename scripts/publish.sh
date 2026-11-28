#!/usr/bin/env bash
# Publishes both packages to GitHub Packages (npm.pkg.github.com).
# Usage: scripts/publish.sh [--dry-run] [patch|minor|major|<x.y.z>]
#   With a version argument, bumps both packages, commits, tags v<version> and pushes.
#   Versions already in the registry are skipped.
# Auth: NODE_AUTH_TOKEN, or the gh CLI token (needs the write:packages scope:
#   gh auth refresh -h github.com -s write:packages,read:packages).
set -euo pipefail
cd "$(dirname "$0")/.."

DRY=""
BUMP=""
for arg in "$@"; do
  case "$arg" in
    --dry-run) DRY="--dry-run" ;;
    -*) echo "unknown option $arg" >&2; exit 2 ;;
    *) BUMP="$arg" ;;
  esac
done

WORKSPACES=(packages/ui-tree-query packages/ui-tree-query-cli)
REGISTRY=https://npm.pkg.github.com

TOKEN="${NODE_AUTH_TOKEN:-$(gh auth token 2>/dev/null || true)}"
if [ -z "$TOKEN" ]; then echo "no token: set NODE_AUTH_TOKEN or log in with gh" >&2; exit 1; fi
if [ -z "${NODE_AUTH_TOKEN:-}" ] && ! gh auth status 2>&1 | grep -q "write:packages"; then
  echo "the gh token lacks write:packages; run: gh auth refresh -h github.com -s write:packages,read:packages" >&2
  exit 1
fi

# Keep the token out of the repo: a throwaway npm user config for this run only.
NPMRC="$(mktemp)"
trap 'rm -f "$NPMRC"' EXIT
printf '@0xlek:registry=%s\n//npm.pkg.github.com/:_authToken=%s\n' "$REGISTRY" "$TOKEN" > "$NPMRC"
export NPM_CONFIG_USERCONFIG="$NPMRC"

if [ -n "$(git status --porcelain)" ]; then echo "working tree not clean; commit first" >&2; exit 1; fi

npm test

if [ -n "$BUMP" ]; then
  for ws in "${WORKSPACES[@]}"; do npm version "$BUMP" -w "$ws" --no-git-tag-version >/dev/null; done
  npm install --package-lock-only --silent
  VERSION="$(node -p "require('./packages/ui-tree-query/package.json').version")"
  if [ -z "$DRY" ]; then
    git add -A
    git commit -m "Release v$VERSION"
    git tag "v$VERSION"
  fi
fi

for ws in "${WORKSPACES[@]}"; do
  NAME="$(node -p "require('./$ws/package.json').name")"
  VERSION="$(node -p "require('./$ws/package.json').version")"
  if npm view "$NAME@$VERSION" version --registry "$REGISTRY" >/dev/null 2>&1; then
    echo "$NAME@$VERSION already published, skipping"
    continue
  fi
  npm publish -w "$ws" $DRY
done

if [ -n "$BUMP" ] && [ -z "$DRY" ]; then git push --follow-tags; fi
if [ -n "$BUMP" ] && [ -n "$DRY" ]; then git checkout -- .; fi
