#!/usr/bin/env bash
# Publishes the packages to GitHub Packages. Runs in the CI workflow. uitq-noop goes first: the
# module depends on the exact noop version published in the same run.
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
# Writes the version straight into package.json. `npm version` would re-resolve the workspace and
# look up the module's pinned noop dependency in the registry before it is published.
setver() { node -e "const f='./$1/package.json',p=require(f);p.version='$2';require('fs').writeFileSync(f,JSON.stringify(p,null,2)+'\n')"; }

NOOP_VERSION=""
for ws in packages/uitq-noop packages/ui-tree-query packages/ui-tree-query-cli; do
  NAME="$(node -p "require('./$ws/package.json').name")"
  VERSION="$(node -p "require('./$ws/package.json').version")"
  if [ "$ws" = packages/ui-tree-query ] && [ -n "$NOOP_VERSION" ]; then
    node -e "const f='./$ws/package.json',p=require(f);p.dependencies['@0xlek/uitq-noop']='$NOOP_VERSION';require('fs').writeFileSync(f,JSON.stringify(p,null,2)+'\n')"
  fi
  # The CLI ships the module and uitq-noop at the exact versions published in this run (uitq run
  # builds apps with them without installing anything into the project).
  if [ "$ws" = packages/ui-tree-query-cli ] && [ -n "$NOOP_VERSION" ] && [ -n "${MODULE_VERSION:-}" ]; then
    node -e "const f='./$ws/package.json',p=require(f);p.dependencies['@0xlek/uitq-noop']='$NOOP_VERSION';p.dependencies['@0xlek/ui-tree-query']='$MODULE_VERSION';require('fs').writeFileSync(f,JSON.stringify(p,null,2)+'\n')"
  fi
  if [ "$CHANNEL" = canary ]; then
    BASE="$VERSION"
    if published "$NAME" "$VERSION"; then BASE="$(node -p "const [a,b,c]='$VERSION'.split('.').map(Number);[a,b,c+1].join('.')")"; fi
    VERSION="$BASE-canary.${GITHUB_RUN_NUMBER:-0}.$(git rev-parse --short=7 HEAD)"
    # An all-digit short sha is a numeric identifier: semver forbids its leading zeros, and npm would
    # publish it without them while the dependency on uitq-noop kept them (an unresolvable version).
    VERSION="$(node -p "'$VERSION'.split('.').map((x) => (/^[0-9]+$/.test(x) ? String(Number(x)) : x)).join('.')")"
    setver "$ws" "$VERSION"
    npm publish -w "$ws" --tag canary "$@"
  else
    if published "$NAME" "$VERSION"; then
      echo "$NAME@$VERSION already published, skipping"
      if [ "$ws" = packages/uitq-noop ]; then NOOP_VERSION="$VERSION"; fi
      if [ "$ws" = packages/ui-tree-query ]; then MODULE_VERSION="$VERSION"; fi
      continue
    fi
    npm publish -w "$ws" --tag latest "$@"
  fi
  if [ "$ws" = packages/uitq-noop ]; then NOOP_VERSION="$VERSION"; fi
  if [ "$ws" = packages/ui-tree-query ]; then MODULE_VERSION="$VERSION"; fi
  echo "published $NAME@$VERSION ($CHANNEL)"
done
