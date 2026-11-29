# Changelog

User-visible changes of @0xlek/ui-tree-query and @0xlek/ui-tree-query-cli, newest first. IDs refer to
the canary.21 audit (A = bug, B = feature, C = gestures).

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
