# Changelog

User-visible changes of @0xlek/ui-tree-query and @0xlek/ui-tree-query-cli, newest first. IDs refer to
the canary.21 audit (A = bug, B = feature, C = gestures).

## Unreleased

- The module and uitq-noop declare no peer dependencies (GitHub Packages drops `peerDependenciesMeta`,
  so optional peers were installed anyway): a global install of the CLI no longer pulls in expo and
  React Native. Apps use their own; with pnpm, `node-linker=hoisted`.
- A selector that matches only disconnected apps names the one seen last.
- `uitq startup` launches the app again when a relaunch did not connect, so it is not left closed.
- The fixture suite waits for the app to connect and show its first screen after `uitq run`.
- `uitq skills install|list|remove [--agent claude,opencode,codex|all] [--scope user|project]`: skills
  for Claude Code, OpenCode and Codex that make an agent query the app through uitq instead of taking
  screenshots. A core skill with the rule and one small skill per tool, each matched by its keywords.
- `uitq screenshot --testID <id or glob>`: a picture of each matching element at the device's
  resolution. By default the screen cropped to it, as the user sees it (what covers it too; `--pad`
  for context); `--alone` draws its own native view by itself (PNG, transparent around) for a close
  look at its pixels. Says when an element is covered, clipped or under the keyboard; exit 2 for one
  that cannot be pictured (not on screen, or flattened into its parent with `--alone`).
- A command that reaches the app after the server stopped waiting for it, because the app was in the
  background (iOS hands over queued messages on return), is dropped instead of run late: a tap no
  longer lands seconds after the CLI said "did not answer". Commands carry their send time; a clock
  that moved is learned again.
- `uitq run`: a second run of one project with another module build (another CLI version, or this
  repository's sources since changed) is refused while the first is live, instead of replacing the
  module under its Metro; the module copy is swapped in whole; Ctrl+C or a kill releases the claim
  and stops Metro.
- `uitq frames start|stop|read|list`: per-frame timing. Android records FrameMetrics from the
  activity's and its dialogs' windows, from before a dialog's first frame (the data behind `dumpsys
  gfxinfo`: the same frame count; frame time = TOTAL_DURATION; janky = done
  after the deadline; under load gfxinfo can differ, as it forgives frames triple buffering
  absorbs); iOS records the display link. The report: frame time p50/p90/p95/p99/max, janky frames,
  missed vsyncs, hitch ms per second, the slowest janky frames and, on Android, the stage they spend
  most in. `--max-janky <percent>` exits 1 above it; `-o` saves the raw rows and the report; `--csv`
  prints the rows. The app records raw rows only; the analyzer (`uitq-analyze frames`) judges them.
  Exit 2 when there is no frame to judge with `--max-janky`, or when frames are missing (the frame
  cap, frames Android could not report, a dialog window that could not be recorded). A stage is named
  only when it holds at least a quarter of the janky frames' time.
  Under the limit with frames missing, `--max-janky` is not judged (`passed: null`, exit 2). On iOS
  only a return from the background is a pause; a main-thread hang, however long, is one long frame.

## 0.1.0-canary.85

- `uitq run`: Metro watches only the module's copy in the shadow, not the whole shadow. Two runs of
  one project (iOS and Android) share it, and the other platform's build writing there made Metro
  refresh the app mid-test; its "Refreshing…" window then took the touches.
- The fixture installs with plain `npm ci` (react-dom pinned to react's 19.3.0); lock files point at
  registry.npmjs.org.
- docs/TESTING.md: where `uitq` comes from, separate terminals for the long-running commands, the
  root `npm ci`, UITQ_HOME for a second server, the expected counts. `UITQ_CLI` runs the suite with
  an installed CLI.
- Regression suite, second batch: vis (SVG geometry, rounded clip, styles), scr, stk, ax, dm, gest,
  sheet (29 checks on Android, 28 on iOS). A mode that opens under a crash screen is reported once;
  the bottom-sheet library's own iOS remount crash (bug AB) is a SKIP with the reason.
- The fixture runs without LogBox warning toasts (fatal errors still show; EXPO_PUBLIC_LOGBOX=1 for
  the LogBox cases).

## 0.1.0-canary.83

- Android: a view skewed by React Native (skewX / skewY, applied through View.setAnimationMatrix) is
  measured where it is drawn: geo-skew 103.1 wide, not its unskewed 80. Frames, "transformed" and the
  trace sampler use the same matrix as React Native's own touch targeting.
- iOS: the app reconnects within seconds after the server restarts; a connect attempt that does not
  open in 5 s starts over (it could wait for URLSession's 60 s timeout on a device).
- `uitq run` refuses a Metro port that is already in use (it launched the app against another
  project's Metro); a module copy is refreshed when its files change, not only its version.
- `tap` LogBox refusal wording: "is under X, which takes touches there …" (no repeated name).
- Regression fixture in the repository: fixtures/stress (20 stress modes, expected values in
  EXPECTED.md), built with `uitq run`, checked by scripts/test-fixtures.js (first batch: geo, text,
  list, overlay, z, tf, ty, lay on both platforms).
- Docs: README (zero-trace quick start, commands, output contract, limitations), docs/ARCHITECTURE.md,
  docs/TESTING.md (suites, fixture, QA guide).

## 0.1.0-canary.81

- `tap` under the LogBox toast says why per case: the toast itself takes the finger ("a finger at its
  middle would press … instead"), or on Android its wider box-none container's band does.

## 0.1.0-canary.80

- `uitq run android` sets adb reverse for Metro and the server again every 5 s while it runs: adb drops
  them when a USB device reconnects, and the app then lost Metro and the server. Host-only.

## 0.1.0-canary.79

- `uitq run`: Metro is rooted in the real project (the shadow is a watch folder for the module's copy,
  which resolves through extraNodeModules; the babel plugin comes from a transformer wrapper). An Expo
  Router app showed "Unmatched Route": its require.context found no routes through the shadow's
  symlinked src/. Verified on the default template (src/app) on iOS and Android: routes render, Fast
  Refresh follows edits, git status unchanged. Host-only.
- `tap` on Android refuses an element in the LogBox toast container's band even though the container is
  box-none: no touch there reaches the app (Pixel 9 and an emulator, by adb input tap). iOS unchanged.

## 0.1.0-canary.78

- `styles` explains fonts the system text size made smaller too ("system text size ×0.82"); only
  sizes above default were explained.
- `squeezed` (and `check`) leave out React Native's dev overlay: the LogBox toast's message and views
  are not the app's layout.

## 0.1.0-canary.77

- `tap` refuses an element under React Native's LogBox toast whose container takes the touches (wider
  than the toast drawn); it reported the tap as taken by the element (seen on a Pixel 9).
- `press --hold` past the long-press delay is judged against the long-press taker: no false CONFLICT
  when the long press fired, and no "held 800 ms instead of 800 ms".
- `styles --diffs` with nothing different says so (exit 0) instead of "No matches" (exit 2).
- A capped font scale is said to the nearest 0.05 (pixel rounding read 1.2 as 1.21 on a Pixel 9).
- Help: startup runs on Android USB devices too; the server banner names the adb reverse route.

## 0.1.0-canary.76

- `uitq run ios|android`: builds and launches a debug build of an Expo project with uitq inside,
  without writing anything to the project. It builds in a shadow project under ~/.uitq/run/: links to
  the project's entries, generated package.json / app config / babel / Metro wrappers that add the
  module, its config plugin and its babel plugin, the project's packages linked and the module copied.
  Metro serves from the shadow and watches the project (Fast Refresh follows edits). iOS simulators:
  build, simctl install and launch (no "Open in?" prompt); Android: Gradle install, adb reverse for
  Metro and the server, the local-network permission granted to the debug build; other devices use
  `expo run`. Native folders are regenerated when the config or the module changes.
- The CLI depends on the module and uitq-noop at its exact version (published together).

## 0.1.0-canary.75

- The analyzer is built from the CLI's own sources unless the module next to it is the same version:
  in an app, a CLI update alone now brings its analyzer fixes (it used the installed, older module's).
- `uitq startup --compare`: with four runs or more on each side, "slower" / "faster" also needs a
  rank test (Mann-Whitney, p < 0.05) on the runs' ready; the output shows p. Host-only.

## 0.1.0-canary.74

- `uitq startup --compare`: a change counts only beyond twice the runs' spread and at least 5 % of
  the before value (a tight set against a noisier one gave a false "slower" for identical code). It
  shows each set's host load and warns when they differ a lot. Host-only: no app rebuild needed.

## 0.1.0-canary.73

- `uitq startup`: the app counts the views each React commit creates.
  - Ready follows the commits that created views. A commit that only updates props (Reanimated
    pushing animated values back to React) no longer keeps the screen from settling.
  - New milestone "main content committed (most views created)": of the commits up to ready, the one
    that created the most views. In an Expo Router app the first commit is the router's shell, so a
    slow root layout or screen now shows in "first mount → main content committed". The milestone is
    left out when it is React's first commit.

## 0.1.0-canary.72

- "near" names only views that draw or take touches by the same rule as `layers` (a parent's
  pointerEvents none counts): React Native's DebuggingOverlay is no longer "near" a sibling.

## 0.1.0-canary.71

- `uitq startup`:
  - Ready follows React's renders, not every mount: an animation's frames (native or JS-driven) no
    longer keep the screen from settling.
  - New milestones: "JS bundle starts" (Metro's __BUNDLE_START_TIME__) and "first React render
    committed"; "first mount" is the first mount of the app's views (after React's first commit,
    not the empty root's), so a slow first render is blamed on its own phase.
  - React Native's start, runtime and bundle markers (logged together) are one fixed milestone,
    "React Native starts", with the same label in every report.
  - A run that ends on a fatal error screen (LogBox's inspector, the RedBox) fails and is not counted;
    `--compare` says so and exits 1.
  - Runs that never settle keep their milestones (ready is left out).
  - Outliers and "within noise" have a floor of 2 % of the median.
- Every query says `fatalError` {title, message} when React Native's LogBox inspector is open.
- `invisible-text` compares only with an opaque background directly under the text: white on a
  translucent dark panel (LogBox) is readable.

## 0.1.0-canary.70

- `scroll --to start|end` on a horizontal scroll view laid out right to left follows the reading
  direction (its start is the right edge); React Native's scrollTo(0) / scrollToEnd are physical there.
  `measure` says `rtl` for such scroll views.
- The native walk no longer reads a node's tag through a pointer that setting its layout could move
  (it could lose `originOffset` and `rtl`).
- `check` names a touch-blocking overlay like a cover ("RCTView near add-money-sheet"); "near" is no
  longer given to views that draw nothing and take no touches (React Native's debugging overlay, a
  pointerEvents none container).

## 0.1.0-canary.69

- `uitq startup`: cold-launches the app --runs times (plus a warm-up run) on a simulator or emulator
  and times each launch from the process start: native launch (app delegate, didFinishLaunching,
  app active; Application/Activity onCreate and resume), React Native's start, runtime and bundle
  markers, first mount, and ready (the last mount before --quiet ms without one). The app only
  records raw timestamps (Startup.cpp); the analyzer (StartupAnalyze.cpp, in uitq-analyze) gives
  median / mean / p90 / min / max per milestone and phase, the slowest phase, and outlier runs
  (slower than the rest, or a much busier host). Raw runs and the report are saved (--out).
- `uitq startup --compare before.json after.json`: per milestone and phase, how the medians moved,
  dimmed where within the runs' own spread; exit 1 when ready got slower.

## 0.1.0-canary.68

- A cover without a test id and nothing with one inside it (a sheet's card or scrim) is named by the
  first test id inside its parent or grandparent: "RCTView near add-money-sheet".

## 0.1.0-canary.67

- An overflow is said once, at the innermost host whose child sits outside it: its ancestors no
  longer repeat it. A host that clips still says what it cuts off, however deep.
- A cover without a test id is named by the first test id inside it ("RCTView around
  add-money-sheet") in covered, layers, touches and check.
- `check` groups the same a11y gap on 4 or more elements into one line.

## 0.1.0-canary.66

- A host that moves its children itself (a bottom sheet's card at its detent or parked below the
  screen, read from the shadow tree's content origin offset): its content is where the host put it,
  so neither it nor its ancestors are "overflowing" or "exceeds-screen". Replaces canary.65's
  native-offset guess, which never matched (React's layout already includes the offset).
- `check` says elements under the same thing (an open sheet) in one line.
- nav/back name an open library sheet by the first test id inside it.
- iOS `back` refuses while a sheet is shown, also where the stack under it could go back.
- `focus`/`type` say the keyboard once.
- `measure` shows `originOffset` for hosts that move their children.

## 0.1.0-canary.65

- `uitq check`: the intent-free checks in one call, problems only, exit 1 on any (text that does not
  fit or is behind the keyboard, invisible text, elements hidden under others, a transparent overlay
  taking touches, touchables a tap misses, touchables without an a11y role or name or hidden from
  screen readers); `--allow glob[=kind]` accepts known ones.
- New verdict `invisible-text`: text drawn fully transparent, or in the colour of the opaque
  background under it.
- `nav` and `back` say when a modal or an open library sheet is still shown over the new screen.
- `focus` / `type --software-keyboard` (iOS simulator): shows the software keyboard even with a
  hardware keyboard connected, so keyboard coverage can be judged.
- A library's native view that its library moves itself (a bottom sheet's surface at a detent) is
  placed where it is drawn: no "overflowing" or "exceeds-screen" for it and its ancestors.

## 0.1.0-canary.64

- Android: a text input's text color is the one drawn: React Native's color span on the typed text,
  not the view's theme text color (a dark theme reported white text that is drawn black).

## 0.1.0-canary.63

- iOS: the system text size is read as React Native scales text by it (its own size-category table:
  ×1.353 at XXXL), so a font capped by maxFontSizeMultiplier is said as capped on iOS too.

## 0.1.0-canary.62

- An element hidden by aria-hidden is said as "aria-hidden" (what the code declares), not the
  platform prop React Native maps it to; the walk keeps aria-hidden from the components around a view.
- `styles`: a font capped below the system text size says both ("system text size ×1.35, capped at
  ×1.2 by maxFontSizeMultiplier").

## 0.1.0-canary.61

- Elements hidden from screen readers (aria-hidden; accessibilityElementsHidden on iOS;
  importantForAccessibility no-hide-descendants or no on Android; inherited from ancestors) are said:
  `measure` shows "a11y hidden from screen readers (…)", and `touches` flags a pressable element a
  screen-reader user cannot reach.
- `styles` notes a font size the system text size setting scaled ("system text size ×1.35"), so it
  is not taken for a mismatch; snapshots carry the system `fontScale`.

## 0.1.0-canary.60

- back (Android): a library modal kept mounted while closed (index 0) is not taken for one that is
  shown: canary.58 sent Back on the first screen with a closed modal sheet mounted, which put the
  app in the background. Back with nothing to close on the first screen is refused again.
- iOS: a view's background is read from React Native's own background layer only, not from a
  subview's layer (a closed bottom sheet's scrim at alpha 0 made its host a 35 % overlay on every
  screen).

## 0.1.0-canary.59

- covered: a transparent touch-catching overlay is the view a finger in the middle of the screen
  reaches, not a large container around it (an inline bottom sheet's host around its card was
  listed as one; it takes touches only where the card is).

## 0.1.0-canary.58

- back (Android): a library's modal (an element with `modal`, such as a modal bottom sheet) takes
  Back as a Modal does: back closes it instead of refusing as "would leave the app". `measure`
  reports such elements with `modal: true`.

## 0.1.0-canary.57

- covered (iOS): a transparent layer that takes the touches is an overlay when it spans most of the
  screen (60 %), not all of it: a modal sheet's scrim spans the app's body between its header and
  the home indicator (83 % of a phone screen), and was missed.

## 0.1.0-canary.56

- Android: canary.55's `intercept` touch takers are taken back (any library container overriding
  onInterceptTouchEvent, such as react-native-safe-area-context's, was listed as taking drags it
  never takes).
- covered (iOS): what takes a finger in the middle of the screen comes from UIKit's own hit test, so
  a library's full-screen host that takes the touches natively (a modal bottom sheet's scrim) is
  listed as an overlay.

## 0.1.0-canary.55

- covered: a library container that takes touches itself is an overlay when it spans the screen over
  the app (a modal bottom sheet's host and its scrim), on both platforms. Android reports such
  containers (they intercept touches before their children) as a native touch taker, `intercept`;
  libraries under com.swmansion other than Gesture Handler, Reanimated and Screens are no longer
  left out of native touch takers.

## 0.1.0-canary.54

Fixes from the bottom-sheet round (@swmansion/react-native-bottom-sheet).
- covered: a full-screen layer that draws nothing but takes the touches over the app (a modal
  sheet's transparent scrim) is listed as an overlay: "draws nothing, but takes the touches".
- covered (Android): a view drawing only a shadow (a sheet's card shadow host spanning the screen)
  no longer "may hide" everything under it.
- A native RedBox (a fatal native error in development) is named in measure, covered, layers and
  the other reads, with its first text.

## 0.1.0-canary.53

Fixes from a review of the C++ core.
- covered: shares are of what shows of an element; an image filling its round avatar under an
  opaque sheet is "covered" (its cut-off corners no longer cap the share at 78 %).
- touches: hitSlop stops at the edge of a clipping container (a scroll view); a container with
  user interaction off (iOS: a screen mid-transition) takes its subviews out of touches.
- trace: a single dropped frame is "frame-dropped", not a stall (integer rounding).
- testids: the reading order is stable (rows, then left to right) for elements a fraction of a
  point apart.
- perf: a render record sharing its commit's time is paired with it; a context fan-out seen in
  several interactions is said once ("Seen in N interactions").
- Text cut for output never splits a character (emoji, CJK, Cyrillic); a query that fails returns
  an error instead of reaching the app.

## 0.1.0-canary.52

- perf's JS long-task probe: on iOS it runs on a user-interactive timer (a utility thread's sleeps
  ran long, so about half of short stalls had no probe queued in them and were missed), and on both
  platforms every 16 ms, so a stall reads close to its length (20 stalls of 100 ms: 20, ~1840 ms).

## 0.1.0-canary.51

- `styles` prints why a declared value is not drawn ("not drawn on Android (use elevation or
  boxShadow)") in the native column, instead of "—".

## 0.1.0-canary.50

### perf
- JS long tasks: while perf records, a probe queues a tiny job on the JS thread every 25 ms and
  notes how late it runs (uitq's own reads left out). Each interaction reports `jsBlockedMs` and
  `jsLongTasks`, and a `js-blocked` finding names a blocked JS thread ("the JS thread was blocked for
  2000 ms in 20 long tasks during tap an-jank"), even when no commit shows it.

## 0.1.0-canary.49

- Android SVG: a shape inside a transformed group in a scaled SVG (viewBox) is placed where it is
  drawn: react-native-svg's own transform composes the group's rotation on the wrong side, so the
  frame is computed from the viewBox and each element's own transform instead.
- `styles` on Android flags each iOS-only shadow property on its own line (canary.46 counted the
  difference but marked no line).

## 0.1.0-canary.48

Fixes from the hunt5 rounds 4-11.

### perf
- A memoized component re-rendered by unstable props gets the unstable-prop finding only, not also
  "wrap it in React.memo".

### align
- A wrapping parent (flexWrap wrap) is judged line by line: cross-axis alignment within each flex
  line, gaps between neighbours on a line.

### touches (Android)
- A touch goes by child order and zIndex, as React Native's hit test does, not by elevation (which
  draws a view on top without giving it the touch).

### type
- iOS: the field's delegate is asked first, as a keyboard does, so maxLength holds.
- Android: --submit on a multiline field presses Enter (a new line, or a submit when the field
  says so).
- Typed text is shown with its control characters escaped ("one\n").

### text
- iOS: head and middle ellipses are reported (TextKit names only tail ones).
- New verdict `letters-cut`: a lineHeight well below the fontSize cuts the letters at the line box.

### trace
- A rendered value that is not a position or size (opacity, scale, colors) is no longer judged on
  the pixel grid, so a JS-driven opacity that freezes while frames keep coming is reported as a
  stall.

## 0.1.0-canary.47

Review fixes for canary.46.
- `styles` also checks a `filter` written as a CSS string ("blur(6px) brightness(1.2)").
- A child that fills its rounded container (an image in a round avatar) takes the rounded shape as
  its own: it is not reported "clipped".

## 0.1.0-canary.46

Fixes from the hunt5 round 3 (visuals).

### SVG (Android)
- An SVG element's frame is what is drawn, as on iOS: a stroked shape includes its stroke, a shape
  inside a transformed group (a rotated <G>) is where it is drawn, and text is its glyphs, not the
  whole canvas.

### clipping
- A container's rounded corners (overflow hidden with borderRadius) clip what shows of its
  children: `measure` reports such a child "clipped" with the share of it drawn, and `layers` /
  `covered` no longer place it where its container cuts it off.

### styles
- Declared effects the platform never draws are flagged: `filter` functions iOS does not draw (blur,
  contrast, ...), and shadow* props on Android without an elevation or boxShadow beside them.

## 0.1.0-canary.45

### perf
- LogBox's toast is left out by its own views: the recorder names them, and the report drops their
  changes from every commit (and commits that change nothing else). canary.44 matched the toast's
  record to a commit by time, which after an app restart could take the app's own first commit,
  and all the app's later commits with it. Surfaces and view tags count per app process (they are
  reused after a restart).

### route
- A navigator whose state carries no type (expo-router's bundled React Navigation) is named by the
  view that draws it (NativeStackView: `stack`).

### gestures
- `pinch` prints its scale rounded to three places.

## 0.1.0-canary.44

### perf
- LogBox's toast moving in after it mounts (a commit changing only the toast's views) is left out
  with the commit that created it: "screen done" no longer waits for it.

## 0.1.0-canary.43

### gestures
- `pinch` keeps both fingers on screen: its default span moves along the element (or shrinks) when
  a finger would start off screen, and a gesture with a finger off screen (an explicit --at or
  --span) is refused. A gesture the platform delivered no touch event for exits 1 and says so.
- `press` names a Gesture Handler long press as what a held press goes to ("held 800 ms, it goes
  to gs-long (longPress)"), not as "a drag".

### route
- expo-router's root navigator is named by its type (`stack`), from the navigator view's full state,
  not "unknown".

## 0.1.0-canary.42

### perf
- LogBox, again: its surface is found from its root on every commit (canary.41 looked for it only
  where a commit changed, and LogBox's changes are deep inside), and a commit where only LogBox's
  toast rendered in the app's own root is left out with its mutations.

## 0.1.0-canary.41

### perf
- A list's spacer (an empty View VirtualizedList remounts as it scrolls) is no longer counted as
  one more row mount per commit.
- React Native's LogBox inspector surface (a root of its own, in dev) is left out: its commits and
  mutations no longer land in the action that raised the error.

### covered
- An overlay whose middle holds its own content in React's tree (a transparent Modal's backdrop
  around its card) takes the touches: no longer "lets touches through" when Fabric does not nest
  the card's native view inside the backdrop's.

## 0.1.0-canary.40

### touches
- `layers` (and `tap`'s check of where a finger lands) measures the text under its point, so a
  finger on a run of nested Text finds the run on the device too: canary.38 knew the run only
  where text was measured (`measure`), and `tap tx-link` fell back to calling onPress directly.

## 0.1.0-canary.39

More fixes from the hunt5 corner-case drive.

### perf
- A new animation started beside an endless loop (40 bars growing while an icon spins) shares the
  loop's frames: its first values, unmeasured beside the spinning view, no longer ride into the
  loop, which used to keep all of them (iOS). A frame the loop draws late, held up by the new
  action's touch and going on its way, stays the loop's: the loop no longer ends at the new
  action's mark (Android).
- A Fast Refresh (a hot update of the app's code) is its own window, "app code refreshed (Fast
  Refresh)": its commits are no longer counted in the last action, and its findings read "after a
  Fast Refresh".
- A list's new rows (FlatList windowing: React Native's cells holding only React Native's
  components from renderItem) count as mounts of the app component whose renderItem made them,
  instead of "0 component renders".
- React Native's dev-only LogBox (its inspector opening over the app on an error) is not counted as
  the app's renders.

### trace
- Values that do not change on screen (float noise such as scaleX 1.0000001 on Android) are no
  longer listed as animations, and a rotating view's frame (its bounding box, growing and shrinking
  with the angle) is reported as `follows-rotation`, not as a spring.

## 0.1.0-canary.38

Fixes from the hunt5 corner-case drive.

### touches and status
- Android: a transparent Modal's views were snapshotted twice (React Native's Modal host reports its
  dialog's views as its own children), so a card seemed to cover its own buttons: `tap` refused
  them and `covered` listed the backdrop twice. Views are now walked once, where they are drawn.
- `tap` and `press` reach a run of nested Text (`<Text onPress>` inside a paragraph) at its first
  line, and `layers` names the innermost run under the point as the touch target, as React
  Native's text hit test does.
- A view with no area on screen (scaled to 0, a 0x0 box, turned edge-on with rotateY) has status
  `zero-size`: no longer "visible" (iOS edge-on) or "offscreen (scrolled away)". `tap` refuses it.

### text (iOS)
- Text that shrinks to fit (adjustsFontSizeToFit) is measured at the size React Native draws: it
  fits on its line instead of "wraps", and `styles` gives the shrunk font size, as on Android.

## 0.1.0-canary.37

### touches (Android)
- A transparent view (opacity 0) still takes touches on Android, and uitq now knows it: `layers`
  lists it in the stack (paints nothing, takes the touch), `tap` refuses an element under it (a
  finger would press the transparent view), and its status is `invisible` instead of `hidden`, so
  `tap` on it goes ahead with a warning. iOS is unchanged: its hit testing skips such views.

## 0.1.0-canary.35

### perf
- A staggered animation (rows starting one after another) whose next row starts in a frame it shares
  with the next action's running animation stays the earlier action's: its later frames are no longer
  shared (Android, when Reanimated's push of values to React lands early in a second swipe).

## 0.1.0-canary.34

Fixes from the canary.33 drive.

### perf
- A view both animations move (a container the new action resizes while an earlier spring moves it
  sideways) goes back to the earlier animation when its steps go the earlier one's way again: an
  earlier animation's tail is no longer shared for the rest of its frames (a tap during a swipe's
  settle gave the tap 110 commits).
- Reanimated pushing every running animation's values to React (one commit, nothing measured) no
  longer hands the earlier animation's views to the new action; a view an animation updates only now
  and then (unmeasured) goes with the frame's measured moves.
- Reversals: the turn counts in the first two frames after the new action's own React commit, not
  only within 60 ms (frames come late on a busy device). A view that has swung back and forth slowly
  by itself (a settling spring) is not taken as sent back there.
- The names of the views on screen are taken from the first React commit when recording resumes
  before the app has rendered anything (after a restart or reload).

## 0.1.0-canary.33

### perf
- Views whose component never renders while recording are named by it: when recording begins (or
  resumes after a restart or reload) the app notes the app components on screen and the views each
  renders itself (React Native's and libraries' own components passed through), so a finding says
  "MonthCard's View" instead of a bare "View". Sent once, under a chunk key of its own ("names"),
  which an older analyzer ignores.

## 0.1.0-canary.32

Fixes from the canary.30 drive.

### perf
- An animation an action's own React commit set going stays that action's when it starts after the
  next action's mark: a staggered start (rows animating one after another with a delay), or an
  animation that waits for its layout or for a slow render. Frames carrying only those views are no
  longer given to the next action, alone or shared. A frame that moves other views than a running
  animation is moving (a drag beside it) is a new animation, not that one's.
- Reversals: views that turn back in the first frames after the new action's own React commit are
  that action's, even when the old animation draws one more frame first. A move with no direction (a
  rotation) goes with the views turning back. A view neither animation knows, changed unmeasured,
  goes with the frame's measured moves instead of making it shared.
- animation-tail: a view that never moved visibly in the interaction (updated every frame while a
  scroll bounce or a scale moved it, neither measured) has no tail.
- Views with no recorded component are named by the view they were updated in too ("View inside X"),
  not only by the one they were inserted into.
- Findings after a restart or reload read "after the app restarted" (was "during app restarted,
  recording resumed").

### CLI
- `scroll --to end --animated` waits for the scroll to stop before deciding the end was not reached;
  going on to an end that grew is the same interaction in a perf recording (the scroll is sent with
  `again`, which the app does not mark). A server older than the CLI is sent the scroll as before.

## 0.1.0-canary.31

Fixes from a review of canary.30.

- A read that fails after an action was sent (a gesture's read of the screen afterwards) no longer
  says the action was not performed: that is said only when nothing but reads had been sent.
- animation-tail: another View changing unmeasured in the same frames (fading in) ends the tail; only
  the settling view's own unmeasured changes and non-View ones (a label's text style) ride along.
- A JS error's second line starting with "at" or "in" is kept: only indented lines end the message
  as its stack.

## 0.1.0-canary.30

Fixes from the canary.29 drive.

### perf
- Two animations at once: an earlier animation that was drawing frames right up to a new action's
  mark keeps them when the action's touch delays the next frame (Android gave a second swipe the
  first one's whole tail, with no shared frames).
- An animation sent back by a new action (details opened, then closed mid-flight) is the action's
  alone, not shared: a size change has a direction now (dw/dh per View update, wire elements 8 and 9),
  so a height that opens and then closes turns too, and a view whose first step after the action's
  own React commit turns back is the action's even when the new animation starts at rest. What
  changes in the same frame unmeasured or by a fraction of a point goes with it.
- A React render that began before an action (its commit came after the mark on a slow device) is
  the earlier action's work: React's own render time dates it.
- animation-tail fires when the spring also drives something not measured (a radius, a color, a
  text style), named by the views it moves; a change with nothing measured (a fade) never is.
- state-too-high skips a library's own providers whatever their name (expo-router's
  RoutingQueueProvider, its navigator's Content): a subject must be written by the app or create the
  app's components. The memo-candidates these findings were hiding (a tab bar's icons) are back.
- A view only moved to another parent (Android reports a remove and an insert when a wrapper's
  flattening changes) is not counted as changing what is shown: iOS and Android give the same
  state-too-high list.
- Findings at launch read "before the first action", not "during before the first action"; a
  finding seen at launch and in actions is said with an action's example.
- A view no recorded component reported (an animated wrapper's view) is named by the view around it
  ("View inside MonthCard") instead of a bare "View".

### actions and gestures
- A JS error's text is formatted as the console prints it (React's warnings are format strings:
  "%s" placeholders filled in) and keeps its lines up to the stack (the component name of React's
  key warning).
- A gesture during which the app threw a JS error exits 1 (logged errors are only printed).
- An action whose read failed first (a busy JS thread) says the action was not performed.

## 0.1.0-canary.29

Fixes from the canary.28 drive.

### perf
- Overlapping actions:
  - An animation is the views its frames updated in its last 50 ms. A new action no longer takes the
    frames of an animation that started just before it (one frame was not enough to count as running).
  - Its frames stay its own while the new action's commits delay them.
  - A gesture started during an earlier swipe's animation keeps its own drag frames.
  - A commit carrying both interactions' animations (Reanimated updates all of them at once) counts for
    both. Each counts the updates of its own views; `sharedCommits` says how many.
- New animation-tail (info): an animation that kept running for at least 0.5 s after it stopped
  visibly moving, each frame moving its views by under a quarter of a point (an underdamped spring
  with a tiny rest threshold). The app now records how far each View update moved it (its frame and
  transform; an update that changed something else, a color or opacity, is not measured).
- A spring started again on the same view by a new action (its earlier frames moved it by a fraction
  of a point, the new ones by far more) is the new action's animation.
- layout-thrash and animation-tail name deep views by the component that renders them: an animated
  bar inside a row is the row's. The app records each component's own views below its outermost
  ones.
- state-too-high counts a component as changing what is shown only when its own views changed, not
  a container around another component's view. The same action now gives the same finding on iOS
  and Android.
- A session the app ended on its side: the app connects without resuming it (its storage was
  cleared, or another server started a recording). The server asks the app when it connects.
  `perf list` shows "app ended", `perf status` says so, and the stop report gives the reason
  (`appEnded`).
- `endedWithoutApp` and `appEnded` are always in the report JSON.

- Overlapping actions: a render that changed nothing on screen is the action's that caused it (each
  React commit is paired with its own render record); an animation restarted or reversed mid-flight by
  a new action is that action's (the app records which way each View moved); a view a new action's
  animation takes over leaves the earlier one.
- animation-tail fires only when every quarter second of the tail moves the view under half a point
  (slow progress bars, marquees and ease-outs are seen, not flagged), on the longest unbroken run.
- layout-thrash, slow-commit and clone-without-effect: one finding per interaction (the worst commit,
  with how many did the same), instead of one per commit.
- `perf stop` with the app closed keeps what a later app process recorded before the stop, and only
  that (judged by when each chunk was recorded); a start the app never answers leaves no session.
- A chunk the device could not store counts as one missing chunk, not two; a chunk the server never
  acknowledges is sent again after 15 s; a reload is told from a reconnect by a mark on the runtime.

### server
- Commands are `POST /api/<command>` with a JSON body only (`GET ?params=` is gone). Requests and app
  connections from another site (Origin, Sec-Fetch-Site) or for another host name (DNS rebinding) are
  refused with 403: a web page open in the browser can no longer drive the app. A GET of a command
  answers 405; the device selector stays in the query (`?device=`).
- A `touch` await waits up to 30 s plus the timeout (`press --hold` up to 30 s works); requests to a
  connection the app replaced fail at once; long non-ASCII bodies are decoded whole; a selector that
  matches only closed apps picks the one seen last.

### actions
- tap/scroll/route that time out on a busy JS thread are not performed later (a retry pressed twice).
- Two fingers landing at the same moment (raw `gesture` strokes) go down before they lift.
- Android: type/focus/blur and screenshots include React Native Modals (windows of their own).
- iOS: `open`/`nav` only opens the app's own URL schemes, as on Android. Input length counts UTF-16
  units on both platforms. A press replaced by another touch says so, and does not cancel that touch.
- Trace dumps are decoded and analysed off the main thread and without the recorder's lock.
- `uitq compare` measures the copy of a testID that is shown.
- Gestures (swipe, drag, pinch, gesture) report a JS error the app raised while they ran (what
  LogBox shows as a red screen or a toast), thrown and logged ones told apart and each reported once.
  Reads return the app's last JS errors (`jsErrors`), recorded natively from ErrorUtils' handler and
  console.error.
- Android: a gesture can start while the previous one's screen is still settling (the player is
  freed when the fingers lift, as on iOS). Before, it was refused with "a gesture is already playing".

## 0.1.0-canary.28

Fixes from the canary.27 drive.

### perf
- Interactions: a React commit an animation wrapper started counts as the animation's even when no
  recorded component rendered (Reanimated pushing values on iOS). Native commits continue an earlier
  interaction only while its frames are running, so a new native-only action (a swipe, a drag) keeps
  its own frames after an animation's lone late push. A run of animation commits that starts after
  a new action (a gesture driving a Reanimated animation through React) is that action's. Two
  animations running at once (a tap's row animation and the next swipe's drag) are told apart by
  the views each one updates.
- `perf stop` when the app is there but no longer records the session ends it at once, with nothing
  said to be left on the device (it waited 10 s, then reported the session as incomplete forever).
- `perf nodes`: react-native-svg elements count toward the app component around them, and route
  components are named without the route file suffix.
- Reload: the teardown is found also when the platform updates the root in the same commit (iOS).
  No views-recreated finding on a reload or restart (the new runtime reuses view tags).
- `perf stop` with the app closed: the report no longer says "still recording"; stop and dump agree
  (`pendingOnDevice`, `incomplete`). When the app comes back, what the old process left is stored,
  and the relaunched process is not recorded into the stopped session; the report then says the
  app's last moments before it closed (not yet written) are lost (`endedWithoutApp`).
- unstable-prop only for library components apps write themselves (Stack.Screen, GestureDetector,
  Tabs, ...), never between library internals; the cost it names follows the prop (a gesture is
  attached again; screen options render the navigator again).
- layout-thrash gives the transform advice for every animation commit, including React commits
  Reanimated starts, and names the component around each changed view when known, most first.
- New memo-candidate (info): a component rendered several times with the same props, only because
  its parent rendered, with components inside it, changing nothing: React.memo would skip it.
- views-recreated: views added to a screen that was already leaving (a load finishing during back)
  are said to be that, with the fix (cancel in the effect's cleanup, or skip when unfocused).
- react-native-svg elements and react-navigation names (NavigationX, XNavigator, XNavigatorContent,
  ScreenStackX) count as library components. Route components are named without expo-router's
  route file suffix ("BudgetsScreen", not "BudgetsScreen(./budgets.tsx)").

## 0.1.0-canary.27

Fixes from the canary.26 drive.

### perf
- Interactions: an animation still running from an earlier action stays with that action only until
  the new action's own work begins (a React commit not started by an animation wrapper). React
  commits that Reanimated or Animated start (an animation's final values pushed to React, also late)
  stay with the animation's interaction. A restart or reload ends everything before it. The app
  records which components started each React commit (`origins`).
- `perf stop` works with the app closed or unreachable, and `perf stop <session>` stops a session by
  id: the session ends on the server (incomplete, exit 2), and the app ends its recording when it
  sends what it still holds.
- A reload starts at the old screen's teardown (its deletes belong to the reload), and its downtime is
  the time until the new JS rendered. After a restart, times include the time the app was gone.
- The report JSON always has `restarts`, `missingChunks`, `pendingOnDevice` and `incomplete`.
- Navigation library internals (react-navigation, react-native-screens, react-freeze) are never a
  wasted-render subject. New unstable-prop case: an app component giving a library component a new
  object or function on each render (inline `Stack.Screen options`, a gesture built in render).
- Advice: layout-thrash names the views whose props changed and, for animation commits, says to
  animate a transform; views-recreated tells a placeholder replaced by content from a remount;
  state-too-high names the props the component creates anew (memo alone would not help).
- `perf nodes`: the host and native-view totals leave out screens not shown, like the View counts;
  the `--json` testID-only list is complete (the text shows 30, all with `--all`).

## 0.1.0-canary.26

Fixes from the canary.25 drive.

### Status
- A View that must be a native view by Fabric's rule (a test id, a background, a border, opacity,
  a transform, clipping, handlers, ...) is never "flattened": without its view it is still
  mounting, detached, or (in a list with removeClippedSubviews) scrolled away, so such a row reads
  `offscreen`.

### perf
- slow-commit fires above two frames from commit to screen (one frame is the wait for the next
  frame) and says it measures commit to screen, not frame time; a warning above 100 ms, info below.
- Work that continues without a break (under 50 ms) from the previous interaction stays with it: an
  animation's tail is no longer charged to the next action.
- Navigation libraries' components (react-navigation, expo-router, react-native-screens) are never a
  finding's subject.
- A component counts as having changed what is shown when its content changed (a view created,
  removed, or given new props or state, or anything inside it), not a layout shift from elsewhere.
- Render times are labelled "with children" (React's actualDuration), with the component's own time
  (selfBaseDuration) beside it.
- A second `perf start` refuses while a recording runs (`--force` replaces it). `perf stop` with
  nothing recording no longer claims the app reloaded.
- The iOS back swipe and sheet pull-down are labelled "back" in the report.
- `perf nodes`:
  - React Native's own Views (a ScrollView's content container) are never "removable";
  - React contexts (ScrollViewContext, RootTagContext) are not owners;
  - elements of screens not shown are left out (counted as `notShown`);
  - it prints why the native Views are native (counts per reason) and lists the Views native only
    for their testID.

### perf sessions are stored by the server
- `uitq perf start` registers a session on the server (`p-YYYYMMDD-HHMMSS-xxxx`, printed by start).
  The app streams what it records: every few hundred ms a background thread converts the commits
  that reached the screen and writes a chunk to the app's storage (iOS Application Support, excluded
  from backups; Android noBackupFilesDir). The client sends chunks one at a time, and deletes each
  once the server stored it under `UITQ_HOME/perf/sessions/<id>/`. Unsent chunks are sent again on
  the next connection.
- Recording survives app restarts and JS reloads: the running session is stored on the device, and
  the restarted app resumes it. The report opens an interaction "app restarted, recording resumed"
  (or "app reloaded") and says how long nothing was recorded.
- Reports are computed by the server from the stored chunks, by an analyzer program built from the
  same C++ rules the first time it is needed (cached under `UITQ_HOME/bin`; needs a C++ compiler:
  Xcode's command line tools). `perf dump [session]` works with the app closed; `perf list` and
  `perf rm <session>` manage stored sessions.
- `perf stop` waits up to 10 s for the app's last chunk. When part of the recording is still on the
  device it prints what it has, says so, and exits 2 (`incomplete` in JSON). A session the server
  ended while the app was away is stopped by the app on its next chunk.
- Commits are converted as they reach the screen, not at stop: their trees are released within
  seconds, and the 400-commit limit per recording is gone (it now caps commits waiting for a mount).
- JSON: `session`, `state`, `chunks`, `restarts[]`, `missingChunks`, `pendingOnDevice`, `incomplete`.
  `perf dump` on the app is gone (the server answers it).

### Other
- `back` names the sheet's presentation as UIKit's style (`presentationOf: "UIKit"` in JSON).

## 0.1.0-canary.25

### New: `uitq perf`
What the app renders and commits while uitq interacts with it, and what to change.
- `uitq perf start [tag]`, interact (tap, press, swipe, pinch, gesture, nav, back, scroll, focus,
  type and blur each start an interaction), then
  `uitq perf stop` for the report (exit 1 with warnings); `perf dump [--all] [--json]` at any
  time; `perf mark <label>` names an interaction yourself.
- Recorded natively:
  - React renders, from React's commit callback, on the JS thread. Only subtrees that changed are
    read, by pointer comparison: which components rendered and why (mounted, props with the changed
    keys, state, context, parent), their views, and React's render time when the build profiles.
    React Native's own components (an exact list) are attributed to the app component around them;
    React.memo is one render, marked as memo; "from" names the app component that wrote the element
    (React's dev owner, past React Native's own, such as a list's CellRenderer). A commit's walk is capped (5000 fibers): the report says when it was.
  - Fabric commits and mounts, from UIManager hooks: times, source (React or native), layout
    nodes recomputed; commits that fail are dropped. When recording stops, off the app's threads,
    each commit is diffed against the one before it (calculateShadowViewMutations: what changed in
    that commit, which can differ from what one mount of several commits applied), existing nodes
    cloned are counted, each commit is joined to the mount that showed its tree, and the trees are
    released. A reload while recording is reported, with the commits recorded before it; the old
    runtime's trees are kept for the rest of the app's life rather than released after their
    runtime is gone (also when the runtime dies while they are converted). A dump while the
    conversion still runs says so.
- Per interaction: commits, renders, mutations by type, how long until the screen finished
  updating (commits that changed something), the slowest commit, commit to screen without uitq's
  own JS-thread time, and the components that rendered with "N of M views updated" (a view counts
  as updated when it or anything inside it changed).
- Findings, each with its numbers:
  - state-too-high: one state change rendered many components, few of which changed anything;
  - wasted-render;
  - unstable-prop (a memo component re-rendered for new function / object identities);
  - context-fan-out;
  - animation-on-js (one instance setting its own state 20+ times a second);
  - clone-without-effect;
  - layout-thrash;
  - slow-commit (over one frame from commit to screen);
  - commits-before-mount;
  - views-recreated.
  Rules judge one instance (a component and its first view), not all components of a name;
  components without views of their own are not judged by them. The
  same finding about the same component in several interactions is said once, with the number of
  interactions.
- `uitq perf nodes`:
  - host elements (shadow nodes) against native views, and Views flattened by Fabric;
  - Views native only for their testID;
  - why each View is native, by Fabric's own rule (ViewShadowNode, with Android's traits and the
    event handlers that set its event bits);
  - wrappers native only because of collapsable={false} or removeClippedSubviews (one child,
    drawing nothing, no testID, not an Animated component);
  - chains of single-child elements;
  - host elements by the app component that renders them.
- An action that fails (scroll on a missing id, a focus on a missing field) takes its interaction
  back. Gesture and touch commands accept a `label` (the interaction's name). The server accepts `perf`
  and `perfnodes`.

### Fixes from the canary.24 drive
- An element read right after its screen loads:
  - Inside a fading-in parent it reads `hidden`; one whose view is not created yet (Android mounts
    a commit a moment after React) reads `not-mounted`, no longer `detached`.
  - `detached` now means a react-native-screens screen on the way has no view (RNSScreen,
    RNSModalScreen, RNSStackScreen, tab and split screens). A row a list removed because it is
    scrolled away (removeClippedSubviews) reads `offscreen`.
  - `press`, `swipe` and `tap` read such an element again (not-mounted: 3 × 150 ms; hidden: once)
    before refusing. In
    canary.24 the re-read checked a field measure never returned, so it never ran.
- `tap` on an element with no onPress whose touch only reaches a scroll view refuses ("no onPress
  handler ... which scrolls"), as before canary.24, instead of claiming it tapped.
- `nav` / `back` wait for a screen transition in progress before reading the route they start
  from (Android printed the screen before a push as the one it left).
- Android settle JSON scroll rows carry the testID; `back --json` says `how: "pulled the sheet
  down"` with the sheet's presentation.

## 0.1.0-canary.24

Reads no longer run a script in the app, gestures finish at human speed, and the canary.23 drive's
misjudgments are fixed at their cause.

### Native React walk
- The fiber walk is C++ through JSI (cpp/FiberWalk.cpp), called on the JS thread with no eval'd
  script, no JSON.stringify, no string handed through Swift / Kotlin and no parse: the result goes
  straight into the core. It still calls a few engine built-ins (Object.keys, Object.isFrozen,
  getOwnPropertyDescriptor for unfrozen objects, Array.from) and installs the commit hook once.
  Measured on the example app: 0.7-3 ms of JS-thread time per read.
- Layout comes from Fabric's committed shadow trees (the revision JS sees), computed as
  nativeFabricUIManager.getBoundingClientRect does, with and without transforms, in one pass over
  each tree off the JS thread (cpp/ReactWalk.cpp). The trees are released as soon as they are read.
  A tree whose root does not match its surface (this build's view of Fabric's types does not match
  the app's React Native) is not read: `layoutError`.
- Props are copied as before: own enumerable keys only (an inherited accessor is never called),
  strings cut at 2000 UTF-16 units in the engine, and a cyclic fiber graph is walked once per fiber.
- Each command reads only what it needs: Pressability state only for `pressstate` and `touches`;
  `pressstate` copies no props and no handlers.
- `jsMs` in traces is the walk's own time on the JS thread, not the wait for the thread (which is
  the app's), so a busy app is no longer blamed on uitq.
- The modules link Fabric: iOS through install_modules_dependencies; Android links
  `ReactAndroid::reactnative` and `fbjni` with React Native's own compile flags.
- The walk and the actions are unit-tested against a real Hermes on the host
  (test/cpp/jsi_test.cpp, run by test/cpp/run.sh when the example's pods are installed).

### Actions
- `tap` touches the element natively (a 90 ms tap at its middle: hit testing, Pressability and
  gesture handlers, as for a person) when a finger there reaches it; JSON `result.via: "touch"`
  with `receiver` and `at` (no `handler` / `depth`). `--force`, `--direct`, a finger that would
  reach something else, or a capture handler on the way call onPress directly, as before ("onPress
  of ..., called directly"); the output says which.
- `tap` refuses a disabled element ("is disabled", exit 1), and, with the keyboard up, a tap inside
  a ScrollView whose keyboardShouldPersistTaps is "never" (a finger there only closes the keyboard).
- The direct onPress call uses the fiber React committed last, found from the root (a Fabric node's
  instance handle can be the older alternate, holding a stale onPress closure).
- `tap`, `scroll` and `route` run natively (C++ through JSI). `route` params are what JSON.stringify
  gives (all keys, dates as text), dropped over 500 characters, as before. An onPress that throws
  reports its message, not its stack.
- The bundled walker and actions scripts are gone (js/ui-tree-query-walker.js,
  js/ui-tree-query-actions.js).

### Gestures
- `swipe`, `pinch`, `gesture` and `press --taps` make one read before and one after: the device
  itself waits after the fingers lift until nothing on screen moves (a per-frame fingerprint of
  every view's presented geometry, opacity and scroll offset; text inputs' insides are left out, so
  a blinking caret does not count), for 130 ms of quiet or 3 s at most, and reads the scroll views
  at release and at rest. A held 200 ms swipe now returns in about 0.7 s (was 1.1 s or more, and
  several seconds on a slow emulator); a fling returns when its content stops. Gesture JSON:
  `settle {still, ms, scrollAtRelease, scrollAfter}`; `dragTakers` is empty (the platform's
  recorded `recognizers` say who took it). The server accepts `settle` on `gesture`.
- iOS reads Gesture Handler's hitSlop again: the ivar encoding carries field names
  ({RNGHHitSlop="top"d...}), which the reader did not expect. `touches` names the left-out part.

### Navigation
- iOS `back` on a presented route (modal / formSheet / page sheet) pulls the sheet down, as a
  person closes it, and says so; one no gesture closes (full-screen modal, gestures off) is refused
  with that reason. `screens` reports `presented`, `presentation` and `dismissible`. "the first
  screen" is said only when there is nothing to go back to.

### Verdicts
- `fits` / `squeezed` for a test id that does not exist print "No matches ..." (exit 2), not
  "every node fits".
- An element inside a transparent parent (a screen fading in) is `hidden`, not `offscreen`, and a
  gesture or press on it reads again for a moment before refusing.

### Traces
- iOS: a watched view leaving the window is handed to its sliding react-native-screens screen
  before the sampler drops it, so a pop's slide-out is recorded (`drawn-by-screen`, then the
  series to the screen's edge).
- The JSI recorder reads strings straight from the engine (no std::string per call, surrogate
  pairs across chunks kept, lone surrogates as U+FFFD) and enumerates objects without a PropNameID
  per key.
- `trace.animated` logs plain numbers through the fast path and does nothing while no recording
  runs. Its values are stamped when JS handles them; `trace.watch` records what is drawn.

## 0.1.0-canary.23

Fixes from the canary.22 test drive (numbers are the report's "where uitq misjudged" items).

### Gestures
- 5: iOS flings carry the speed they were played at again (a 1333 pt/s fling coasted 0, 113 or
  177 pt; now the same distance every run). The finger is sampled on the digitizer's own clock only
  (multiples of 1/sampleHz, no extra sample at each frame's time, which jitter put a fraction of a
  millisecond after the previous one), and each iOS HID event carries its sample's time instead of
  the time it was sent. Touch event rates now read the true sampling rate (about 132/s for 150 ms at
  120 Hz, with the down and up).
- 1: `swipe`, `pinch`, `gesture` and `press --taps` read the screen until it holds still (up to 3 s)
  before saying what changed, so a pager snapping to the next page reports the new text, not the
  half-way state. JSON `changes.still` is false when it was still moving.
- 2: Gesture Handler `hitSlop` is read on both platforms. A drag that starts outside a handler's
  hit area is not given to it ("a drag starting there goes to ..."), and `touches` no longer says a
  pan whose hitSlop leaves out the left edge competes with the back swipe; it names the left-out part.
  touchmap JSON: `dragHosts[].hitSlop`, `hitRect`.
- 2: when the platform recorded who took a gesture, that is printed instead of the layout's guess.
- 3: Android reports a Gesture Handler handler that only began (touched, never recognised) as
  `began`, not `active`, and no longer repeats the previous gesture's state for a handler this one
  never reached. Two taps over a pan no longer read "taken by gesture handler pan".

### Actions
- 4: `back` that closes a sheet or Modal without changing the route says what closed
  ("the route stayed; closed: budget-sheet") and exits 0. JSON `closed`.
- 4: with a Modal open over the first screen, Android `back` is sent (the back key closes it); on
  iOS it refuses and points to `swipe <sheet> --dismiss` (a page sheet closes by a swipe down).
- 10: `press` (and `swipe` / `pinch` on an element) on an element of a screen that is not shown
  says to navigate there, like `tap`, and exits 1.

### Verdicts
- 6: iOS reports text cut at the bottom when its line is taller than what is left of a pinned
  box ("needs h 42, has 34"), as Android does.
- 12: Android SVG lines get the height (or width) of their stroke, not one pixel.
- 9: `press` compares styles per native view: two copies of a test id no longer print "X → -" for
  every element.
- 11: `squeezed --testID` with matches on screen that all fit no longer says "No visible matches".
- 13: `measure` / `fits` / `squeezed` / `styles` of a test id that does not exist exit 2, like
  `tap` and `press`.
- A15: the LogBox toast's icon, text and close button count as the toast; `covered` prints one
  toast row per element.

### Traces
- 7: no `first-seen-moving` for a view sampled from the frame it appeared in (a pushed screen at
  its start position).
- 8 (iOS): when a watched view leaves the window while its react-native-screens screen is still
  on screen (a pop slides a snapshot), the screen is sampled in its place until it leaves, so the
  slide-out is recorded in the same series. Event `drawn-by-screen` marks the switch.

## 0.1.0-canary.22

### Verdicts and actions
- A1: inline style and prop objects (`style={[s.x, {fontSize: 11}]}`, `accessibilityState={{disabled}}`)
  are read again in dev builds. React Native's dev freeze turns their keys into getters, which the
  walker skipped. Fixes false "squeezed 12 → 11", style diffs and the missed `disabled` (NOT_RESPONDER
  conflict) on first mount.
- A2: `press` lifts the finger natively at down + `--hold`; reads made while held no longer stretch
  the hold. The default hold is 200 ms (was 80 ms, which became 250–1290 ms). Output and `--json` get
  `warnings` when the hold ran long or the pressed state was not observed while held.
- A5: `tap` refuses (exit 1, `--force` to override) when something else is drawn over the element's
  middle and would take the touch (a sheet backdrop), as `press` does.
- A9: `tap`, `press`, `swipe` and `pinch` choose among elements with the same test id the same way:
  all copies in tree order for `--index`; without it, the only one on screen (said on stderr), or an
  error listing each copy's status. `tap` fires exactly the copy it checked.

### Frames and status
- A3: new status `detached` for elements of a screen that is not shown (inactive tab, screen under a
  pushed one). `fits`/`squeezed` give verdict `not-judged` for them; `tap` refuses with "navigate there
  first". An element out of view where the keyboard is reads `keyboard`.
- A4: React rects inside containers the platform moves (iOS page sheet `RNSModalScreen`, screens,
  `RCTModalHostView`) include the container's native offset (`nativeOffset` on the container). No more
  "overflowing top +47" / mismatch in page sheets.
- A6: Android SVG shapes with a zero-height (or zero-width) view get their painted pixel row, so a
  horizontal line is visible, as on iOS.
- A12: "truncated" names the width only when the text is wider than its box; otherwise the height.

### Gestures
- A7/C2: `swipe`, `pinch`, `gesture` and `press --taps` print what changed: test ids that appeared or
  disappeared, text that changed, whether the screen changed, a scroll view that is gone, and the
  element a drag starting there goes to ("it took this one, not the scroll view"). The frame line is
  printed only when the frame changed (scale only for pinch). JSON: `changes`, `dragTakers`,
  `scroll[].gone`, `frame.gone`.
- A11/C3: fingers are reported at 120 Hz between frames, each sample at its own time and place,
  whatever the display's frame rate (was one move per frame). The summary prints the rate
  ("72 touch events (160/s)").
- Gestures adapt to the display: the finger is sampled at twice the screen's refresh rate (120 to
  240 Hz: 120 at 60 Hz, 240 on 120 Hz screens), read on the device when the gesture starts; iOS asks
  its display link for the screen's full rate. The summary says "display 60 Hz, finger sampled at
  120 Hz"; gesture JSON has `refreshHz` and `sampleHz`. On iPhones above 60 Hz the app needs
  `CADisableMinimumFrameDurationOnPhone` in Info.plist for frames (not samples) above 60.
- While content flings, `swipe` reads only the scroll views under the finger (no full view-tree
  walk) and those reads are stamped in running traces, so their cost is not blamed on the app.
- C1: gestures report who took them, from the platform's own recognizer states recorded while the
  fingers moved: Gesture Handler handlers on the views under the first finger (both platforms), plus
  scroll, zoom and the back swipe on iOS ("taken by gesture handler pan on ... (active → ended)",
  "did not take it: scroll on main (failed)"). Gesture JSON: `recognizers`.
- C6: a gesture uitq plays writes its finger timeline into running traces: event `gesture` with
  phase down / up / cancel, finger, planned time, position and, on lift, the release velocity (pt/s).
- C4: `touches` lists drag gestures (Gesture Handler pans, pinches) with their activation and fail
  offsets, named by the test id inside a detector, with the scroll view or iOS back swipe they compete
  with. touchmap JSON: `dragHosts`.
- A16: a scroll view that ended where it started after a bounce no longer reads "did not move · kept
  moving".

### Traces
- A8: the iOS sampler picks up a new view one frame after a change (was three) and samples it at once
  when it has a presentation layer. The view lifetime event is `left-window` (was `unmounted`).
  New findings `first-seen-moving` and `removed-while-moving`.
- A16: `trace start --watch` records backgroundColor by default too; help states the default.

### Output and exit codes
- A10: `tree` keeps its indentation and prints a Text's test id and text together.
- A13: messages name the command you ran (`touches`, not `touchmap`); one not-found wording
  ("No element has testID ..."); advice matches the status (scroll, close the keyboard, navigate).
- A14: exit 0 clean, 1 findings or a refusal, 2 nothing could be judged: no server, no or several
  apps, a disconnect, no answer, an element that does not exist. `squeezed` exits 1 on findings
  without `--allow` too.
- A15/B3: the LogBox toast is named "React Native LogBox toast (dev only)": left out of `touches` rows,
  one banner in `touches` and `covered`, named in coverers, receivers and atReason.
- A16: `fps` on an idle app prints "idle" instead of "0 fps". `touches --json` is
  `{device, ok, result: {rows, dragHosts, devOverlay}}`; the top-level `rows` stays for older scripts.
- `covered --testID <glob>` lists matches it could not judge (`skipped` in JSON).
- `scroll --to end` goes again once when it stopped short, and says so if it still did.
- `tap` makes two reads instead of three; `layers`, `touches` and `covered` skip text measurement.

### New
- B1: `uitq route` prints the current route (React Navigation / expo-router) and each navigator's
  stack; `uitq nav <deep link>` opens a deep link like the system; `uitq back` goes back like a person
  (iOS edge swipe, Android back key to the top window, so a Modal closes too). Both wait until the
  route and screen positions settle (`--within`, default 5000 ms; exit 1 when not settled or nothing
  went back). `back` refuses at the first screen (it would leave the app on Android) unless
  `--force`. `tap --settled` waits the same way; a tap during a screen transition waits for it first.
- C5: `swipe --back` (the system back gesture, as `uitq back`) and `swipe <sheet> --dismiss` (grab a
  sheet near its top and fling it down).
- A4 extended: React Native's `Modal` (Fabric `ModalHostView`): its content takes the presented
  sheet's offset, and the placeholder no longer "overflows" around content drawn in another window.
- B2: `covered` recognises an intentional stack (avatars with marginLeft -8): an element covered only
  by its siblings, which overlap their neighbours by the same amount, reads "uniform overlap 8 pt ×3
  along x with its siblings" (JSON `stack`); still a finding, accepted with `--allow`.
- B2: `uitq align <parent> [--nodes ...] [--axis x|y|both] [--expect ...]`: alignment of elements
  inside a parent in device pixels, text measured by its letters (line extent, cap height to
  baseline), rounding told from misalignment, spacing between children. Native text metrics gain
  `lineBoxes`, `font` and (Android) `fontPadding`; Android rects keep full precision.
