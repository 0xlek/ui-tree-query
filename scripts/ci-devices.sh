#!/usr/bin/env bash
# The device suites, as CI runs them on one simulator or emulator:
#   1. the stress fixture built and launched with `uitq run` (the zero-trace path), checked by
#      scripts/test-fixtures.js (29 checks on Android, 28 on iOS);
#   2. the module's native unit tests: Kotlin instrumented (scripts/test-android.sh) or Swift
#      (scripts/test-ios.sh).
# Usage: scripts/ci-devices.sh android [serial]   (an emulator or device already running)
#        scripts/ci-devices.sh ios [udid]         (a booted simulator; the first booted one by default)
# Logs go to build/ci/. Exit 1 when a suite fails.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PLATFORM="${1:-}"
case "$PLATFORM" in android|ios) ;; *) echo "usage: scripts/ci-devices.sh android|ios [device]" >&2; exit 2 ;; esac
LOGS="$ROOT/build/ci"
mkdir -p "$LOGS"
UITQ="node $ROOT/packages/ui-tree-query-cli/bin/uitq.js"
PORT="${PORT:-8347}"
METRO=8110
export UITQ_HOME="${UITQ_HOME:-$ROOT/build/ci/uitq-home}"
PIDS=()
cleanup() { for p in "${PIDS[@]:-}"; do [ -n "$p" ] && kill "$p" 2>/dev/null; done; }
trap cleanup EXIT

if [ "$PLATFORM" = android ]; then
  TARGET="${2:-$(adb devices | awk 'NR>1 && $2=="device" {print $1; exit}')}"
else
  TARGET="${2:-$(xcrun simctl list devices booted -j | node -e 'const d=JSON.parse(require("fs").readFileSync(0));for(const l of Object.values(d.devices))for(const x of l)if(x.state==="Booted"){console.log(x.udid);process.exit(0)}process.exit(1)')}"
fi
[ -n "$TARGET" ] || { echo "no $PLATFORM device or simulator is running" >&2; exit 2; }
echo "== $PLATFORM on $TARGET"

$UITQ serve --port "$PORT" > "$LOGS/server.log" 2>&1 &
PIDS+=($!)

(cd "$ROOT/fixtures/stress" && npm ci --no-audit --no-fund > "$LOGS/fixture-npm.log" 2>&1) || { echo "fixture npm ci failed"; tail -20 "$LOGS/fixture-npm.log"; exit 1; }

# `uitq run` keeps running (it serves Metro): in the background, until it says the app launched.
(cd "$ROOT/fixtures/stress" && $UITQ run "$PLATFORM" --target "$TARGET" --metro-port "$METRO" --port "$PORT" --label stress > "$LOGS/run.log" 2>&1) &
PIDS+=($!)
RUN_PID=$!
for _ in $(seq 1 360); do
  grep -q "uitq run: launched" "$LOGS/run.log" 2>/dev/null && break
  if ! kill -0 "$RUN_PID" 2>/dev/null; then echo "uitq run ended before the app launched:"; tail -40 "$LOGS/run.log"; exit 1; fi
  sleep 5
done
grep -q "uitq run: launched" "$LOGS/run.log" || { echo "the app did not launch within 30 minutes:"; tail -40 "$LOGS/run.log"; exit 1; }
grep "uitq run: launched" "$LOGS/run.log"

status=0
echo "== stress fixture"
(cd "$ROOT" && PORT="$PORT" node scripts/test-fixtures.js "$PLATFORM") 2>&1 | tee "$LOGS/fixtures.log"
[ "${PIPESTATUS[0]}" -eq 0 ] || status=1

echo "== native unit tests"
if [ "$PLATFORM" = android ]; then
  ARCH="$(adb -s "$TARGET" shell getprop ro.product.cpu.abi | tr -d '\r')" ANDROID_SERIAL="$TARGET" "$ROOT/scripts/test-android.sh" 2>&1 | tee "$LOGS/native.log"
else
  "$ROOT/scripts/test-ios.sh" "$TARGET" 2>&1 | tee "$LOGS/native.log"
fi
[ "${PIPESTATUS[0]}" -eq 0 ] || status=1

exit "$status"
