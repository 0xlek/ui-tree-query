#!/usr/bin/env bash
# Runs the module's Kotlin instrumented tests on a connected emulator or device.
# Usage: scripts/test-android.sh   (FUZZ=1 for the long fuzz run, FUZZ_SEED=<n> to replay)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
if [ ! -d "$ROOT/example/android" ]; then
  (cd "$ROOT/example" && CI=1 npx expo prebuild --platform android --no-install)
fi
ARGS=(-PreactNativeArchitectures="${ARCH:-arm64-v8a}")
if [ -n "${FUZZ:-}" ]; then ARGS+=(-Pandroid.testInstrumentationRunnerArguments.fuzz=1); fi
if [ -n "${FUZZ_SEED:-}" ]; then ARGS+=(-Pandroid.testInstrumentationRunnerArguments.fuzzSeed="$FUZZ_SEED"); fi
mkdir -p "$ROOT/build"
LOG="$ROOT/build/android-tests.log"
status=0
(cd "$ROOT/example/android" && ./gradlew :0xlek-ui-tree-query:connectedDebugAndroidTest "${ARGS[@]}") > "$LOG" 2>&1 || status=$?
grep -E "Tests on |FAILED|tests completed|BUILD (SUCCESSFUL|FAILED)|^e: |What went wrong" -A2 "$LOG" | head -40 || true
REPORT="$ROOT/packages/ui-tree-query/android/build/reports/androidTests/connected/debug/index.html"
if [ -f "$REPORT" ]; then echo "report: $REPORT"; fi
exit "$status"
