#!/usr/bin/env bash
# Prod release. Runs in GitHub Actions (.github/workflows/release.yml): it bumps the packages, tests,
# commits, tags, pushes and publishes under "latest". This only starts that workflow and follows it.
# Usage: scripts/release.sh <patch|minor|major|x.y.z> [--no-devices]
#   --no-devices: skip the device suites in Actions (run scripts/ci-devices.sh android|ios here first)
set -euo pipefail
cd "$(dirname "$0")/.."

DEVICES=true
[ "${2:-}" = --no-devices ] && DEVICES=false
[ $# -eq 1 ] || [ "$DEVICES" = false ] || { echo "usage: scripts/release.sh <patch|minor|major|x.y.z> [--no-devices]" >&2; exit 2; }
case "$1" in patch|minor|major) ;; *) [[ "$1" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "bump must be patch, minor, major or x.y.z" >&2; exit 2; } ;; esac
[ -z "$(git status --porcelain --untracked-files=no)" ] || { echo "local changes not on main: push them first (the release is built from origin/main)" >&2; exit 1; }
git fetch -q origin main
[ "$(git rev-parse HEAD)" = "$(git rev-parse origin/main)" ] || echo "note: the release is built from origin/main ($(git rev-parse --short origin/main)), not your HEAD" >&2

gh workflow run Release --ref main -f bump="$1" -f devices="$DEVICES"
sleep 5
RUN="$(gh run list --workflow Release --limit 1 --json databaseId --jq '.[0].databaseId')"
echo "release run $RUN: gh run watch $RUN"
gh run watch "$RUN" --exit-status
