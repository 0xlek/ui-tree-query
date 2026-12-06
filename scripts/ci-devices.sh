#!/usr/bin/env bash
# The device suites, as CI runs them on one simulator or emulator:
#   1. the stress fixture built and launched with `uitq run` (the zero-trace path), checked by
#      scripts/test-fixtures.js (29 checks on Android, 28 on iOS);
#   2. the module's native unit tests: Kotlin instrumented (scripts/test-android.sh) or Swift
#      (scripts/test-ios.sh).
# Usage: scripts/ci-devices.sh android-build [abi]  (no device: builds both APKs first, so the emulator
#                                                    does not share the runner's CPUs with Gradle)
#        scripts/ci-devices.sh android [serial]   (an emulator or device already running)
#        scripts/ci-devices.sh ios [udid]         (a booted simulator; the first booted one by default)
# Logs go to build/ci/. Exit 1 when a suite fails.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PLATFORM="${1:-}"
case "$PLATFORM" in android|android-build|ios) ;; *) echo "usage: scripts/ci-devices.sh android-build|android|ios [device]" >&2; exit 2 ;; esac
LOGS="$ROOT/build/ci/$PLATFORM"   # per platform: Android and iOS can run at once
mkdir -p "$LOGS"
UITQ="node $ROOT/packages/ui-tree-query-cli/bin/uitq.js"
PORT="${PORT:-8347}"
METRO="${METRO:-$([ "$PLATFORM" = ios ] && echo 8111 || echo 8110)}"
export UITQ_HOME="${UITQ_HOME:-$ROOT/build/ci/uitq-home}"
PIDS=()
cleanup() { for p in "${PIDS[@]:-}"; do [ -n "$p" ] && kill "$p" 2>/dev/null; done; }
trap cleanup EXIT

# Phase limits (minutes): a phase over its limit is stopped and fails the run, saying which.
LAUNCH_MIN="${LAUNCH_MIN:-15}"     # fixture prebuild, build, install, launch
FIXTURE_MIN="${FIXTURE_MIN:-10}"   # the fixture suite
NATIVE_MIN="${NATIVE_MIN:-12}"     # Kotlin / Swift unit tests
BUILD_MIN="${BUILD_MIN:-20}"       # each APK build (android-build)

# Runs a command with a time limit (macOS has no `timeout`): exit 124 when it ran out.
limit() {
  local minutes="$1"; shift
  "$@" &
  local pid=$!
  # The watchdog writes nowhere: its sleep must not hold a caller's `| tee` open after the command ends.
  ( sleep $((minutes * 60)); kill -TERM "$pid"; sleep 10; kill -KILL "$pid" ) >/dev/null 2>&1 &
  local watchdog=$!
  wait "$pid"
  local code=$?
  if kill -0 "$watchdog" 2>/dev/null; then
    pkill -P "$watchdog" 2>/dev/null
    kill "$watchdog" 2>/dev/null
    wait "$watchdog" 2>/dev/null
  else
    code=124
  fi
  return "$code"
}

if [ "$PLATFORM" = android-build ]; then
  ABI="${2:-x86_64}"
  (cd "$ROOT/fixtures/stress" && npm ci --no-audit --no-fund > "$LOGS/fixture-npm.log" 2>&1) || { echo "fixture npm ci failed"; tail -20 "$LOGS/fixture-npm.log"; exit 1; }
  # Output goes to the job log too (and to a file): a slow or stuck build shows where it is.
  echo "== fixture APK ($ABI)"
  (cd "$ROOT/fixtures/stress" && limit "$BUILD_MIN" $UITQ run android --build-only --abi "$ABI" --metro-port "$METRO" --port "$PORT" --label stress) 2>&1 | tee "$LOGS/build.log"
  code="${PIPESTATUS[0]}"
  [ "$code" -eq 0 ] || { [ "$code" -eq 124 ] && echo "the fixture build ran over $BUILD_MIN minutes"; echo "the fixture did not build"; exit 1; }
  echo "== instrumented test APK ($ABI)"
  [ -d "$ROOT/example/android" ] || (cd "$ROOT/example" && CI=1 npx expo prebuild --platform android --no-install) 2>&1 | tee "$LOGS/example-prebuild.log"
  (cd "$ROOT/example/android" && limit "$BUILD_MIN" ./gradlew :0xlek-ui-tree-query:assembleDebugAndroidTest -PreactNativeArchitectures="$ABI") 2>&1 | tee "$LOGS/build-tests.log"
  code="${PIPESTATUS[0]}"
  [ "$code" -eq 0 ] || { [ "$code" -eq 124 ] && echo "the test APK build ran over $BUILD_MIN minutes"; echo "the instrumented tests did not build"; exit 1; }
  exit 0
fi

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
for _ in $(seq 1 $((LAUNCH_MIN * 12))); do
  grep -q "uitq run: launched" "$LOGS/run.log" 2>/dev/null && break
  if ! kill -0 "$RUN_PID" 2>/dev/null; then echo "uitq run ended before the app launched:"; tail -40 "$LOGS/run.log"; exit 1; fi
  sleep 5
done
grep -q "uitq run: launched" "$LOGS/run.log" || { echo "the app did not launch within $LAUNCH_MIN minutes:"; tail -40 "$LOGS/run.log"; exit 1; }
grep "uitq run: launched" "$LOGS/run.log"

status=0
echo "== stress fixture"
(cd "$ROOT" && PORT="$PORT" limit "$FIXTURE_MIN" node scripts/test-fixtures.js "$PLATFORM") 2>&1 | tee "$LOGS/fixtures.log"
code="${PIPESTATUS[0]}"
[ "$code" -eq 124 ] && echo "the fixture suite ran over $FIXTURE_MIN minutes"
[ "$code" -eq 0 ] || status=1

echo "== native unit tests"
if [ "$PLATFORM" = android ]; then
  ARCH="$(adb -s "$TARGET" shell getprop ro.product.cpu.abi | tr -d '\r')" ANDROID_SERIAL="$TARGET" limit "$NATIVE_MIN" "$ROOT/scripts/test-android.sh" 2>&1 | tee "$LOGS/native.log"
else
  limit "$NATIVE_MIN" "$ROOT/scripts/test-ios.sh" "$TARGET" 2>&1 | tee "$LOGS/native.log"
fi
code="${PIPESTATUS[0]}"
[ "$code" -eq 124 ] && echo "the native unit tests ran over $NATIVE_MIN minutes"
[ "$code" -eq 0 ] || status=1

exit "$status"
