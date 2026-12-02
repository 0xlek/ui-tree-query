# Testing

## Automated suites

| Suite | Command | What it covers |
| --- | --- | --- |
| C++ core | `npm test` (runs `packages/ui-tree-query/test/cpp/run.sh`) | About 190 tests under ASan/UBSan: queries and verdicts, layers, styles, trace, perf wire and analysis, startup analysis. A JSI walk runs against a host Hermes when one is available. `npm run fuzz` adds the libFuzzer targets. |
| CLI and server | `npm test` (`packages/ui-tree-query-cli`) | About 160 tests: every command against a fake app, the server API and its validation, formatting, the startup analyzer, the `uitq run` shadow project (nothing written to the project). |
| Swift | `scripts/test-ios.sh <simulator UDID>` | NativeTree, styles, text inputs (in the example app). |
| Kotlin | `ANDROID_SERIAL=<serial> scripts/test-android.sh` | NativeTree (including skew), styles, text inputs (instrumented). |
| e2e | `PORT=<server port> IOS_UDID=<udid> ANDROID_SERIAL=<serial> node scripts/test-e2e.js [ios\|android]` | The example app on a simulator or emulator: verdicts, statuses, touch, gestures, text input, SVG, perf, trace. |
| Regression fixture | `PORT=<server port> node scripts/test-fixtures.js ios\|android [mode …]` | `fixtures/stress` built with `uitq run`. It checks the expected values in `fixtures/stress/EXPECTED.md`, each tagged with the bug it guards. |

CI (`.github/workflows/ci.yml`) runs `npm test` on Linux for every push and pull request. The device suites run on a Mac with a simulator and an emulator.

## Running the regression fixture

You need `uitq`: either install the published CLI (see the README's quick start, including the `~/.npmrc` registry line), or use this repository's after `npm ci` at the root (`node packages/ui-tree-query-cli/bin/uitq.js`, version 0.1.0). The test script uses the repository's CLI; set `UITQ_CLI=$(which uitq)` to test an installed one instead.

```sh
npm ci                                            # at the repository root (the script needs the CLI's dependencies)
(cd fixtures/stress && npm ci)

# terminal 1: the server (one per machine; for a second one, give it its own UITQ_HOME, e.g. UITQ_HOME=~/.uitq-qa)
uitq serve --port 8348

# terminal 2 and 3: each `uitq run` keeps running (it serves Metro) until Ctrl+C
cd fixtures/stress && uitq run ios     --target <simulator UDID> --metro-port 8094 --port 8348 --label stress
cd fixtures/stress && uitq run android --target <AVD name>       --metro-port 8110 --port 8348 --label stress

# terminal 4, once both printed "uitq run: launched …"
PORT=8348 node scripts/test-fixtures.js ios
PORT=8348 node scripts/test-fixtures.js android
```

Expected: every check passes (29 on Android, 28 on iOS) on a freshly launched app. On iOS, a second run in the same app prints "26 passed, 0 failed, modes skipped: sheet": the sheet mode's 2 checks did not run because of the library's remount crash (see below). Relaunch the app to run them.

- The fixture app has no uitq in its `package.json`. `uitq run` injects it, which also exercises the zero-trace path.
- Start from a freshly launched app (relaunch it between full runs).
  - On iOS, the bottom-sheet library crashes when its screen mounts a second time (its bug AB, a RedBox). The sheet mode then reports SKIP, not FAIL. Run it first after a relaunch with `… test-fixtures.js ios sheet`.
- Warning toasts are off in the fixture (`LogBox.ignoreAllLogs`); fatal errors still show. They cover the bottom rows, and uitq rightly refuses taps under them. For the LogBox cases, run it with `EXPO_PUBLIC_LOGBOX=1 uitq run …`.
- Ground truth: every button calls `hit(name)`, and the `stress-hits` text shows the counters. A tap that uitq reports must also move the app's own counter.
- `EXPECTED.md` lists all checks, including ones not yet automated: perf counts, startup cases, dark mode, font scale, RTL, the iOS remount crash.

## QA guide

Work from `fixtures/stress/EXPECTED.md`: open a mode with `uitq nav uitqstress://stress?m=<mode>` and check each line on iOS and Android.

What to look for:

- **A wrong answer stated with confidence.** This is the worst failure. A verdict, a frame or a "tapped" has to match what the screen and the app's counters show. Check with `uitq screenshot`, `uitq pixel`, the hits counter, `adb shell input tap` or a real finger.
- **A refusal that should not happen, or an action that should have been refused.** Compare with what a person could do on the device.
- **Exit codes and `--json`.** Agents parse them: 0 OK, 1 problems or refused, 2 incomplete.
- **Wording.** Every problem line should name the element and the reason.
- **Zero-trace.** `git status --porcelain --ignored` must be the same before and after `uitq run`, and a plain `expo run` must contain no uitq.

Useful setup commands:

- Dark mode: `xcrun simctl ui <udid> appearance dark` / `adb shell cmd uimode night yes`.
- Font scale: `xcrun simctl ui <udid> content_size extra-extra-extra-large` / `adb shell settings put system font_scale 1.5`.
- RTL: the fixture's `stress-rtl` button.
- Software keyboard on a simulator with a hardware keyboard: `uitq focus <id> --software-keyboard`.
- Restore each setting afterwards.
