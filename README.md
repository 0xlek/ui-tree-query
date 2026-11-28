# ui-tree-query

UI tree query native module

## Install (GitHub Packages)

Both packages are published to the private GitHub npm registry. Point the `@0xlek` scope at it and authenticate with a token that has `read:packages`:

```sh
echo "@0xlek:registry=https://npm.pkg.github.com" >> .npmrc
npm config set //npm.pkg.github.com/:_authToken "$(gh auth token)"
```

App (dev builds only):

```sh
npx expo install @0xlek/ui-tree-query          # or @0xlek/ui-tree-query@canary
```

```json
{ "expo": { "plugins": [["@0xlek/ui-tree-query", { "url": "ws://192.168.1.10:8347", "label": "my-app" }]] } }
```

CLI and server:

```sh
npm install -g @0xlek/ui-tree-query-cli
uitq serve
```

## Tracing animations and values

`trace` records values over time into a preallocated native buffer, read back with `uitq trace`. Every function is a JSI host function, so it works on the JS thread and inside worklets on the UI thread. A call only reads a clock and copies values; with no matching recording running it returns immediately. All analysis happens when the recording is dumped. In release builds every function is a no-op.

```tsx
import { trace } from '@0xlek/ui-tree-query';

trace.start('open-sheet', { watch: { ids: ['sheet', 'backdrop'] } }); // or: uitq trace start open-sheet --watch sheet,backdrop
trace.mark('open-sheet', 'press');
trace.log('open-sheet', 'progress', p);           // numbers, strings, booleans or objects

const style = useAnimatedStyle(() =>
  trace.style('open-sheet', 'sheet', {             // records what the worklet returns, returns it unchanged
    transform: [{ translateY: interpolate(y.value, [0, 1], [600, 0]) }],
  })
);
```

- `watch` samples the listed views on every frame from what is on screen (iOS presentation layer, Android view transform): frame, opacity, transform, and on request `backgroundColor` and `radius`. It sees every kind of animation: Reanimated, the Animated native driver, LayoutAnimation and Core Animation (whose animations are reported with key path, timing and spring parameters). It stores a sample only when a value changes.
- To record every Reanimated `interpolate` / `interpolateColor` call with its call site, add the Babel plugin (dev builds only):

  ```js
  plugins: ['@0xlek/ui-tree-query/babel']
  ```

```sh
uitq trace dump open-sheet       # animations: curve, overshoot, velocity, fps and dropped frames;
                                 # declared vs rendered lag; interpolations; findings
uitq trace check open-sheet 'sheet.translateY: 600 -> 0 in 200..400ms' 'no-overshoot backdrop.opacity' \
  'fps sheet.translateY >= 55' 'lag sheet.translateY <= 2 frames' 'no-drops'
```

## Layers and touches

```sh
uitq covered                       # what is drawn over what: hidden shares, overlays, zIndex that loses (e.g. to elevation)
uitq layers <testID> | --at x,y    # everything under a point, top first, and who a touch there reaches
uitq press <testID> [--hold ms] [--drag x,y] [--cancel]   # a real native touch; pressed styles while held, changes after
uitq touches [--verify]            # every pressable: does a touch at its middle reach it, or does a parent take it?
```

- Paint order comes from the native view tree: window level, subview order and `zPosition` on iOS; Z (elevation, translationZ) and drawing order (`zIndex`) on Android. An element hidden entirely by opaque views drawn over it has the status `covered`.
- `press` sends real touches: `MotionEvent`s on Android, and on iOS a `UITouch` / `UIEvent` through `UIApplication.sendEvent` (private UIKit API; the module is debug-only). React Native's responder system, Gesture Handler and native scrolling see them like a finger.
- Conflicts are proven with Pressability's own state while the touch is held, for example a card with a capture handler that takes its button's press.

## Release

Publishing runs in GitHub Actions (`.github/workflows/ci.yml`) after the tests pass.

- Canary (test releases): every push to `main`, or a manual run on any branch, publishes `<next>-canary.<run>.<sha>` under the `canary` dist-tag. Install with `@0xlek/ui-tree-query@canary` and `@0xlek/ui-tree-query-cli@canary`.
- Prod: pushing a `v*` tag publishes the package.json version under `latest`.

```sh
npm run release -- patch     # prod: bump both packages, commit, tag, push
npm run release -- --current # prod: tag and push the current version
gh workflow run CI --ref <branch>  # canary from any branch
```
