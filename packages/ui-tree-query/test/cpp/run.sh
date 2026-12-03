#!/usr/bin/env bash
# Builds and runs the C++ unit tests under ASan/UBSan, then (with "fuzz") each libFuzzer target
# for FUZZ_SECONDS. Fuzzing runs in fork mode and does not stop at a finding: every crash, timeout
# and out-of-memory input is saved under $OUT/crashes_<target>/ and the run fails at the end if any exist.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
PKG="$(cd "$HERE/../.." && pwd)"
OUT="${OUT:-$PKG/build/cpp-test}"
CXX="${CXX:-clang++}"
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"
SRC="$PKG/cpp/Json.cpp $PKG/cpp/Perf.cpp $PKG/cpp/PerfAnalyze.cpp $PKG/cpp/PerfWire.cpp $PKG/cpp/PerfSpool.cpp $PKG/cpp/Gesture.cpp $PKG/cpp/Layers.cpp $PKG/cpp/Query.cpp $PKG/cpp/Styles.cpp $PKG/cpp/Fps.cpp $PKG/cpp/Trace.cpp $PKG/cpp/TraceAnalysis.cpp $PKG/cpp/StartupAnalyze.cpp $PKG/cpp/Frames.cpp $PKG/cpp/FramesAnalyze.cpp"
mkdir -p "$OUT"

echo "== unit tests"
$CXX -std=c++20 -g -O1 -Wall -Wextra -Werror $SAN -I"$PKG/cpp" $SRC "$HERE/test_main.cpp" -o "$OUT/unit"

# The fiber walk and actions against a real Hermes on the host (macOS, from the example app's pods;
# HERMES_DESTROOT to point elsewhere). Skipped where no host Hermes is available (Linux CI).
HERMES="${HERMES_DESTROOT:-$PKG/../../example/ios/Pods/hermes-engine/destroot}"
if [ -d "$HERMES/Library/Frameworks/macosx/hermesvm.framework" ]; then
  echo "== jsi tests"
  $CXX -std=c++20 -g -O1 -Wall -Wextra -Werror $SAN -I"$PKG/cpp" -I"$HERMES/include" -I"$HERMES/include/hermes/Public" \
    "$PKG/cpp/FiberWalk.cpp" "$PKG/cpp/PerfJsi.cpp" "$PKG/cpp/Perf.cpp" "$PKG/cpp/PerfAnalyze.cpp" "$PKG/cpp/Json.cpp" "$HERE/jsi_test.cpp" -F"$HERMES/Library/Frameworks/macosx" -framework hermesvm \
    -Wl,-rpath,"$HERMES/Library/Frameworks/macosx" -o "$OUT/jsi"
  "$OUT/jsi"
else
  echo "== jsi tests skipped (no host Hermes at $HERMES)"
fi
"$OUT/unit"

if [ "${1:-}" = "fuzz" ]; then
  FUZZ_CXX="${FUZZ_CXX:-/opt/homebrew/opt/llvm/bin/clang++}"
  SDK=()
  if command -v xcrun >/dev/null; then SDK=(-isysroot "$(xcrun --show-sdk-path)"); fi
  for target in json query fps trace gesture; do
    echo "== fuzz $target (${FUZZ_SECONDS:-60}s)"
    $FUZZ_CXX "${SDK[@]}" -std=c++20 -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
      -I"$PKG/cpp" $SRC "$HERE/fuzz_$target.cpp" -o "$OUT/fuzz_$target"
    mkdir -p "$OUT/corpus_$target" "$OUT/crashes_$target"
    "$OUT/fuzz_$target" "$OUT/corpus_$target" "$HERE/corpus/$target" \
      -fork="${FUZZ_JOBS:-4}" -ignore_crashes=1 -ignore_timeouts=1 -ignore_ooms=1 \
      -dict="$HERE/json.dict" -max_total_time="${FUZZ_SECONDS:-60}" -max_len="${FUZZ_MAX_LEN:-65536}" \
      -rss_limit_mb=2048 -timeout=10 -artifact_prefix="$OUT/crashes_$target/" > "$OUT/fuzz_$target.log" 2>&1 || true
    grep -E "^#[0-9]+: cov|INFO: fuzzed for|DONE" "$OUT/fuzz_$target.log" | tail -2
  done
  found=$(find "$OUT"/crashes_* -type f \( -name 'crash-*' -o -name 'timeout-*' -o -name 'oom-*' -o -name 'leak-*' \) | wc -l | tr -d ' ')
  if [ "$found" != "0" ]; then
    echo "FAIL: $found fuzzer finding(s):"
    find "$OUT"/crashes_* -type f | sed 's/^/  /'
    exit 1
  fi
  echo "fuzzing: no findings"
fi
