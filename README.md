# ui-tree-query (uitq)

uitq lets a person or an AI agent check a running React Native app without screenshots or reading the code. It answers questions such as:

- Does this text fit?
- Is this button reachable by a finger, or covered?
- Do these elements line up?
- What did this tap re-render?
- How fast is startup, and what holds it back?

It is an Expo native module for debug builds plus a CLI, a local server and a web UI. It reads the app's React fiber tree, the Fabric shadow tree and the native view tree inside the app, and drives the app with real native touches.

- Supported: Expo SDK 58 / React Native 0.88, New Architecture (Fabric) only, iOS simulators and devices, Android emulators and devices. Debug builds only: release builds contain a no-op.
- Packages: `@0xlek/ui-tree-query` (the module), `@0xlek/ui-tree-query-cli` (the `uitq` CLI and server) and `@0xlek/uitq-noop` (the release stand-in). They are always published together at one version.
- Docs: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) explains how it works; [docs/TESTING.md](docs/TESTING.md) covers the test suites, the regression fixture and the QA guide.

## Quick start: zero-trace (`uitq run`)

`uitq run` builds and launches a debug build of an Expo project with uitq inside, without writing anything to the project. `git status` is unchanged, and a normal `expo run` or release build has no uitq.

```sh
echo "@0xlek:registry=https://npm.pkg.github.com" >> ~/.npmrc
npm config set //npm.pkg.github.com/:_authToken "$(gh auth token)"    # a token with read:packages
npm install -g @0xlek/ui-tree-query-cli@canary

uitq serve &                                   # server, web UI at http://127.0.0.1:8347
cd my-expo-app
uitq run ios      [--target <simulator UDID or name>] [--metro-port 8090]
uitq run android  [--target <AVD name or adb serial>] [--metro-port 8091]
uitq tree                                      # the app is connected: query it
```

- It builds in a shadow project under `~/.uitq/run/<hash>/`. That folder links to the project's files and holds generated `package.json`, app config and Metro config, plus a copy of the module. Metro runs on the real project, so Fast Refresh follows your edits.
- iOS simulators build, install and launch with `simctl`. Android goes through Gradle; `adb reverse` carries Metro and the server, and is kept up across USB reconnects. Other devices go through `expo run`.
- `--metro-port` must be free: `uitq run` refuses a port another Metro already uses.

## Skills for coding agents

```sh
uitq skills install                 # Claude Code, OpenCode and Codex, for every project (user scope)
uitq skills install --agent claude --scope project   # only this project, only Claude Code
uitq skills list | remove
```

The skills make an agent query the app through uitq instead of taking screenshots. A core `uitq` skill states the rule and routes each question to a tool skill. Each tool skill is a small `SKILL.md` whose description carries the keywords it matches: `uitq-layout` (truncated, cut off, overflow), `uitq-align`, `uitq-styles`, `uitq-touch` (covered, can't tap, a11y), `uitq-act` (tap, type, navigate), `uitq-perf`, `uitq-frames` (jank), `uitq-trace`, `uitq-startup` and `uitq-screenshot` (element pictures, only when pixels are needed). They go to `~/.claude/skills`, `~/.config/opencode/skills` and `~/.agents/skills` (Codex), or the project's `.claude/skills`, `.opencode/skills` and `.agents/skills`. A same-named skill that uitq did not write is left alone unless `--force`.

## Manual install (in the project)

```sh
npx expo install @0xlek/ui-tree-query          # or @0xlek/ui-tree-query@canary
```

```json
{ "expo": { "plugins": [["@0xlek/ui-tree-query", { "url": "ws://192.168.1.10:8347", "label": "my-app" }]] } }
```

```js
// babel.config.js: records Reanimated interpolations in dev; points imports at uitq-noop in production
plugins: ['@0xlek/ui-tree-query/babel']
```

- Defaults: iOS simulators reach `ws://localhost:8347` and Android emulators `ws://10.0.2.2:8347`.
- Android over USB: run `adb reverse tcp:8347 tcp:8347` and set `androidUrl: ws://localhost:8347`.
- Other devices: `uitq serve --host 0.0.0.0` and the Mac's LAN address in `url`.
- pnpm: the module declares no peer dependencies (the app's own expo, react-native and Reanimated are used), so use `node-linker=hoisted` (Expo's recommended pnpm setting) for Metro to find them from the module.
- Production builds carry no uitq: iOS links the pod only into Debug, Android release gets an empty module class, and the babel plugin points JS imports at `@0xlek/uitq-noop`.

## What it does

| Area | Commands |
| --- | --- |
| Layout and fit | `tree`, `measure`, `fits`, `squeezed`, `check`, `align`, `compare` (frames or `--styles` against a design), `styles`, `pixel`, `testids`, `screenshot` (the screen, or elements: as seen, or `--alone`) |
| Overlap and touch | `covered`, `layers`, `touches [--verify]` |
| Acting like a user | `tap`, `press`, `swipe`, `pinch`, `gesture`, `scroll`, `type` / `focus` / `blur`, `nav`, `back`, `route` |
| Performance | `perf start/stop/dump/nodes` (renders, commits, causes, findings), `trace` (animation curves and stalls), `frames` (per-frame timing and janky frames, like `dumpsys gfxinfo`), `fps`, `startup` (cold launch phases, `--compare`) |
| Build | `run ios\|android` (zero-trace debug build) |

Run `uitq --help` for every flag. Some example commands:

```sh
uitq check                                    # every intent-free problem on screen, exit 1 on any
uitq measure --testID 'card-*'                # React vs native rects, status, fit verdict
uitq tap add-money-confirm                    # a real finger; refuses when a user could not reach it
uitq press row-3 --hold 800                   # who takes the touch, pressed styles, what changed
uitq perf start && uitq tap refresh && uitq perf stop
uitq startup --runs 5 --out a.json && uitq startup --compare a.json b.json
uitq frames start && uitq swipe --from 200,700 --to 200,200 && uitq frames stop --max-janky 5
uitq screenshot --testID 'card-*' --pad 8 -o cards/   # each card as the user sees it
uitq screenshot --testID avatar --alone -o avatar.png  # the view's own pixels, transparent around
```

### Output contract

- Every query command takes `--json`.
- Exit codes:
  - `0` OK;
  - `1` problems found, a check failed, or the action was refused (a user could not do it, so uitq does not fake it; `--force` overrides);
  - `2` incomplete (the app could not answer in full, nothing matched, or part of a recording is still on the device).
- Text output is meant for people and agents alike: one problem per line, with the element and the reason.

## Repository layout

```
packages/ui-tree-query        Expo module: cpp/ (shared C++ core), ios/ (Swift), android/ (Kotlin + JNI), js/
packages/ui-tree-query-cli    uitq CLI (bin/uitq.js), server and web UI (src/, web/), analyzer entry (native/)
packages/uitq-noop            release-build stand-in with the same JS API
example/                      e2e app (layout, text, touch and gesture fixtures), scripts/test-e2e.js
fixtures/stress/              regression fixture: 20 stress modes, expected values in EXPECTED.md,
                              run with uitq run (zero-trace), checked by scripts/test-fixtures.js
scripts/                      test, e2e, fixture, release and publish scripts
```

## Development

```sh
npm ci
npm test                                       # C++ core (ASan/UBSan) + CLI + config plugin
scripts/test-ios.sh <simulator UDID>           # Swift unit tests in the example app
ANDROID_SERIAL=<serial> scripts/test-android.sh   # Kotlin instrumented tests
PORT=8347 node scripts/test-e2e.js [ios|android]  # e2e against the running example app
PORT=8347 node scripts/test-fixtures.js ios|android   # regression fixture (see docs/TESTING.md)
```

## Known limitations

- Debug builds only. `startup` numbers are relative (Metro bundle, unoptimised JS); compare runs on the same host. Timings move with host load; counts and causes do not.
- `startup`:
  - iOS needs a simulator of this Mac; Android works on emulators and USB devices;
  - when a screen waits on a fetch longer than `--quiet`, raise `--quiet`.
- Third-party native widgets: geometry, cover and fit are verified for the SWM bottom sheet. Android touch predictions for library scrims can be wrong, but observed touches (`press`, `touches --verify`) are authoritative.
- `swipe` doesn't name a library's own native pan gesture.
- `frames`: on iOS a frame is the interval between display link callbacks on the main thread, so idle vsyncs count and stalls in the render server are not seen. Android needs 8.0 (API 26); a dialog's window is found by reflection (best effort).
- iOS private APIs are used for touch injection (UITouch/IOHID) and `--software-keyboard` (UIKeyboardImpl). The module is debug-only, but a new iOS version can break them.
- `uitq run`:
  - a bare project's committed `ios/` / `android/` is copied into the shadow once and not refreshed;
  - physical iOS devices go through `expo run` (not verified on every setup).
- `compare` has no RTL mirroring of an LTR reference.

## Release

Everything runs in GitHub Actions.

- Canary: every push to `main` (or `gh workflow run CI --ref <branch>`) publishes `<next>-canary.<run>.<sha>` under the `canary` tag (`.github/workflows/ci.yml`).
- Prod: `npm run release -- patch` (or `minor`, `major`, `x.y.z`) starts the Release workflow (`.github/workflows/release.yml`) and follows it. The workflow bumps the three packages together, runs the tests, commits "Release vX.Y.Z", tags, pushes and publishes under `latest`. The same from anywhere: `gh workflow run Release -f bump=patch`.

See [CHANGELOG.md](CHANGELOG.md).
