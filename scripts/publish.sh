#!/usr/bin/env bash
# Publishes both packages to GitHub Packages, skipping versions already in the registry.
# Runs in the CI workflow on a v* tag; locally only for --dry-run checks.
# Usage: NODE_AUTH_TOKEN=<token with write:packages> scripts/publish.sh [--dry-run]
set -euo pipefail
cd "$(dirname "$0")/.."

REGISTRY=https://npm.pkg.github.com
if [ -z "${NODE_AUTH_TOKEN:-}" ]; then echo "NODE_AUTH_TOKEN is not set" >&2; exit 1; fi

NPMRC="$(mktemp)"
trap 'rm -f "$NPMRC"' EXIT
printf '@0xlek:registry=%s\n//npm.pkg.github.com/:_authToken=%s\n' "$REGISTRY" "$NODE_AUTH_TOKEN" > "$NPMRC"
export NPM_CONFIG_USERCONFIG="$NPMRC"

for ws in packages/ui-tree-query packages/ui-tree-query-cli; do
  NAME="$(node -p "require('./$ws/package.json').name")"
  VERSION="$(node -p "require('./$ws/package.json').version")"
  if npm view "$NAME@$VERSION" version --registry "$REGISTRY" >/dev/null 2>&1; then
    echo "$NAME@$VERSION already published, skipping"
    continue
  fi
  npm publish -w "$ws" "$@"
done
