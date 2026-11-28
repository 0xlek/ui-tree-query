#!/usr/bin/env bash
# Publishes both packages to GitHub Packages. Runs in the CI workflow.
# Usage: NODE_AUTH_TOKEN=<token with write:packages> scripts/publish.sh <canary|prod> [--dry-run]
#   canary: <next>-canary.<run>.<sha> under the "canary" dist-tag, where <next> is the package.json
#           version, or its next patch once that version is already released.
#   prod:   the package.json version under "latest"; versions already in the registry are skipped.
set -euo pipefail
cd "$(dirname "$0")/.."

CHANNEL="${1:-}"
shift || true
case "$CHANNEL" in canary|prod) ;; *) echo "usage: scripts/publish.sh <canary|prod> [--dry-run]" >&2; exit 2 ;; esac
REGISTRY=https://npm.pkg.github.com
if [ -z "${NODE_AUTH_TOKEN:-}" ]; then echo "NODE_AUTH_TOKEN is not set" >&2; exit 1; fi

NPMRC="$(mktemp)"
trap 'rm -f "$NPMRC"' EXIT
printf '@0xlek:registry=%s\n//npm.pkg.github.com/:_authToken=%s\n' "$REGISTRY" "$NODE_AUTH_TOKEN" > "$NPMRC"
export NPM_CONFIG_USERCONFIG="$NPMRC"

published() { npm view "$1@$2" version --registry "$REGISTRY" >/dev/null 2>&1; }

for ws in packages/ui-tree-query packages/ui-tree-query-cli; do
  NAME="$(node -p "require('./$ws/package.json').name")"
  VERSION="$(node -p "require('./$ws/package.json').version")"
  if [ "$CHANNEL" = canary ]; then
    BASE="$VERSION"
    if published "$NAME" "$VERSION"; then BASE="$(node -p "const [a,b,c]='$VERSION'.split('.').map(Number);[a,b,c+1].join('.')")"; fi
    VERSION="$BASE-canary.${GITHUB_RUN_NUMBER:-0}.$(git rev-parse --short=7 HEAD)"
    npm version "$VERSION" -w "$ws" --no-git-tag-version --allow-same-version >/dev/null
    npm publish -w "$ws" --tag canary "$@"
  else
    if published "$NAME" "$VERSION"; then echo "$NAME@$VERSION already published, skipping"; continue; fi
    npm publish -w "$ws" --tag latest "$@"
  fi
  echo "published $NAME@$VERSION ($CHANNEL)"
done
