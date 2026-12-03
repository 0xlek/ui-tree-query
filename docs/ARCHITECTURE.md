# Architecture

uitq has three parts: a native module inside the app (debug builds only), a server on the developer's machine, and the `uitq` CLI. The app connects to the server over a WebSocket. The CLI asks the server, which forwards each command to the app and returns its reply.

```
 app (debug build)                                   developer machine
┌──────────────────────────────────────┐   ws    ┌──────────────────────────────┐
│ Swift / Kotlin client                │◀──────▶│ server (src/server.js)        │◀── uitq CLI
│  native view tree, touches, sampler  │ hello,  │  registry, sessions, web UI   │◀── web UI
│ C++ core (cpp/)                      │ command │  analyzer (uitq-analyze, C++) │◀── HTTP API
│  React walk (JSI + Fabric), queries, │ replies │                               │
│  layers, styles, trace, perf, startup│ chunks  │                               │
└──────────────────────────────────────┘         └──────────────────────────────┘
```

## Principles

- Logic lives in C++ (shared by both platforms) or in Swift/Kotlin where only the platform knows. App JS does almost nothing; the React walk runs over JSI from native.
- The app records raw data and hands it over. Analysis that can wait runs on the host: the perf, startup and frames analyzers are C++ compiled into `uitq-analyze` on first use. Recording stays cheap, and a CLI update alone ships analyzer fixes.
- Verdicts rest on ground truth. Every rule was checked against screenshots, pixels, app counters, logcat or adb input; see `fixtures/stress/EXPECTED.md`.
- Refuse rather than pretend. An action a user could not do (an element covered, off screen, behind the keyboard) is refused with the reason and exit code 1. `--force` overrides.

## In the app: `packages/ui-tree-query`

### C++ core (`cpp/`)

| File | Role |
| --- | --- |
| `ReactWalk.cpp`, `FiberWalk.cpp` | JSI walk of React's fiber tree (types, props, owners, handlers, text). Each host's layout comes from Fabric's committed shadow tree (`computeRelativeLayoutMetrics`), with the content origin offset (scroll views, bottom-sheet cards) and RTL. |
| `Query.cpp` | Joins the React tree and the native tree. Gives each element a status (visible, clipped, covered, hidden, invisible, zero-size, keyboard, offscreen, flattened, detached), fit verdicts (truncated, squeezed, letters-cut, invisible-text, overflowing, under-keyboard, …), covered / layers / touchmap, align, the RedBox and LogBox fatal screen. Pure: JSON in, JSON out. |
| `Layers.cpp` | Paint order and coverage: what is drawn over what, rounded clips, Android touch order. |
| `Styles.cpp` | Declared vs rendered styles, and effects a platform does not draw. |
| `Trace*.cpp` | The trace recorder (JSI host functions into a lock-free buffer) and its analysis: curves, overshoot, stalls, lag. |
| `Perf*.cpp` | perf recording: React renders through the DevTools hook and Fabric commit/mount hooks; chunks spooled to app storage and streamed to the server. `PerfAnalyze.cpp` holds the findings. |
| `Frames.cpp`, `FramesAnalyze.cpp` | `frames`: raw per-frame rows in the app (iOS display link, Android FrameMetrics); percentiles, janky frames, missed vsyncs and stages in the analyzer. |
| `Startup.cpp`, `StartupAnalyze.cpp` | Startup: raw launch timestamps in the app; milestones, phases, ready, the rank test and compare in the analyzer. |
| `Gesture.cpp` | Gesture planning (strokes, easing, sampling) for the native players. |

### Platform code

- iOS (`ios/*.swift`):
  - `NativeTree`: the UIKit tree, presentation layers and text layout;
  - `TouchInjector` and `GesturePlayer`: UITouch/IOHID events, a private API;
  - `TextInputs`, `TraceSampler` (CADisplayLink), `FpsMeter`, `Screenshot`;
  - `UiTreeQueryClient`: the WebSocket client and its command dispatch.
- Android (`android/.../*.kt` + `src/main/cpp/UiTreeQueryJni.cpp`): the same roles, with MotionEvent injection, the Choreographer and FrameMetrics (`FrameTimes`). `UiTreeQueryPackage` holds the lifecycle hooks (startup marks) and the client's start.
- The release builds have none of this: iOS links the pod into Debug only; Android `release` uses `src/noop`; `@0xlek/uitq-noop` stands in for the JS API.

## On the machine: `packages/ui-tree-query-cli`

- `bin/uitq.js`: the CLI. Commands, refusals, settle logic and output.
- `src/server.js`: HTTP API (`/api/<command>`), WebSocket for apps, device registry (`registry.js`) and perf sessions (`sessions.js`), stored in `UITQ_HOME` (default `~/.uitq`).
- `src/analyzer.js`: compiles and runs `uitq-analyze` (perf, startup and frames) from the CLI's own `native/src` copy, or this repository's `cpp/` when the versions match.
- `src/run.js`: `uitq run`. It builds the shadow project, prebuilds when the config or module changes, and launches per platform.
- `src/format.js`, `layers.js`, `perf.js`, `trace.js`, `startup.js`, `frames.js`: the text output.
- `web/`: the web UI (canvas view of the tree with verdicts).

## Protocol

1. The app connects to the server and sends `hello`: platform, bundle id, app name and version, device and OS, units, label.
2. The server keys the device by platform, device id and bundle id, and tracks state across reconnects and restarts.
3. Commands are `{cmd, params, id}`; replies are `{type: "response", id, ok, result}`.
4. perf chunks stream as `perfChunk`. The server acknowledges each one, and the app keeps unacknowledged chunks on disk.
5. The server validates every command's parameters, rejecting unknown fields.
