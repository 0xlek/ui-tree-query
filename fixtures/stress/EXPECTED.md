> In this repository the fixture app's scheme is `uitqstress` (`uitqstress://stress?m=<mode>`), built with `uitq run` (see docs/TESTING.md). Checks automated so far are in scripts/test-fixtures.js. Device sizes below are the ones the values were taken on; the script checks positions relative to each mode's root.

# uitq regression fixtures: handover from finance-sample (lib-test) to lib

These are the stress screens written during the 2026-12-02 hunt (rounds 1–17, canaries 36–75), with their expected values. The full evidence and history is in ../UITQ-HUNT5-REPORT.md and the *.txt files next to it.

## How the screens work

- Route: `<scheme>://stress?m=<mode>` (src/app/stress.tsx → src/screens/StressScreen.tsx). Each mode is a component in src/stress/.
- The top bar has `stress-mode`, `stress-reset` (clears counters), `stress-renders` (logs render counters to the console), and `stress-rtl` (forceRTL toggle plus DevSettings.reload, dev-only).
- Ground truth:
  - every onPress calls `hit(name)`, and the `stress-hits` Text shows the counters ("a:1 b:2", or "-" when empty);
  - `countRender(name)` counts renders outside React, logged as `[stress] renders {...}`.
- Devices used:
  - iOS: iPhone 17e simulator, 390×844, scale 3;
  - Android: Pixel 9 Pro emulator, 426.7×952 dp.
  - The stress body's origin is y 111 on iOS and y 116 on Android, below the bar and the hits line.
- Dependencies: react-native-reanimated 4.7, react-native-gesture-handler 3.3, react-native-svg 15.16, @swmansion/react-native-bottom-sheet 1.1.0 (sheet mode). RN 0.88.1, Expo SDK 58.
- AddMoneySheet.tsx and wallet.ts are a real-feature case: a ModalBottomSheet in a root BottomSheetProvider, plus a store.

## Expected values per mode

Each line is "what → expected (the bug it guards)". Coordinates are screen pt/dp unless noted.

### geo (Geo.tsx): transforms, zero-size, overlays
- geo-rot, 100×40 rotated 45° → visual 40.5,+10.5 99×99, relative to geo-root.
- geo-scale ×2 → 175,+15 100×100.
- geo-skew → 28.5 103.1×40.
- geo-nest-child → 277.5,+25 25×10.
- geo-clipped → status clipped, visible 30 of 60 wide.
- geo-edge (rotateY 90), geo-scale0 and geo-zero → status zero-size, and tap refuses with "Give it a size first" (J).
- geo-ghost (opacity 0, over geo-under):
  - iOS: hidden; tap geo-under → under:1.
  - Android: status invisible; tap geo-under refuses (under geo-ghost); tap geo-ghost → ghost:1 with an "invisible" warning (A).
- geo-neg-a → covered 50 %; check gives no ancestor overflow lines; geo-root "overflowing right +1730" (iOS) / +1693.3 (Android) for geo-away only (canary.67).
- RTL: geo taps match the counters.

### text (Texts.tsx): nested runs, emoji, RTL, long text
- tap tx-link → a real finger at the span (≈123,138 on iOS), "taken by tx-link", link:1 (D).
- tx-deep-run → deepRun:1.
- tx-long1 → truncated; tx-long → wraps, 29 lines (iOS).
- tx-fit (adjustsFontSizeToFit, 30 pt) → fits, text.fontSize 30 → about 12–13 (E).
- align tx-rtl-box --expect right → ok.

### list (Lists.tsx): 3000-row FlatList, churn, deep nesting
- scroll ls-list --to end → max 131342 (iOS) / 131231 (Android); tap ls-row-2999 → row2999:1.
- deep (400 levels) → tap ls-deep-leaf at x 200 → deepLeaf:1. perf nodes: Deep has 402 elements and 10 native views.
- perf fling: "Lists ×N (mounted ×N)" with N = rows created = creates / 2 (G).

### overlay (Overlays.tsx): RN Modal, veil, box-none
- RN Modal open:
  - tap md-ok → mdOk:1; md-close → mdClose:1 (C);
  - tap ov-target → refuses;
  - covered → "Overlay md-backdrop … takes the touches".
- The veil (pointerEvents none) lets ov-target be tapped; box-none passes ov-target2 and ov-floating.

### anim (Anims.tsx): loops, burst, layout animations, jank
- an-loop-toggle (an infinite withRepeat), then an-burst (40 bars, 500 ms) 3 s later. perf → the burst has 33–34 commits, about 32–33 shared; the loop keeps the rest (B).
- an-jank: 20 × 100 ms JS busy-waits, 250 ms apart.
  - trace → stall warnings on an-js.opacity (V);
  - perf js-blocked → about 1800 ms in 20 long tasks on both platforms (W, canary.52+);
  - the `[stress] renders` counter has "stall":20.
- RN loops: an-native 60 fps, an-js about 40 fps during jank. trace on Android: no "30 → 30" entries (I).

### storm (Storm.tsx): setState storms, context, Suspense, error boundary, crash
- st-sync / st-async / st-micro / st-tick → render counts equal the `[stress] renders` counters (iOS run: Counter 138, Consumer 1200, Bystander 0).
- st-arm (the error boundary opens LogBox) → perf shows 1 commit and 3 renders (Boundary, Counter, Storm), with no LogBox commits or creates (H, canary.45+).
- st-crash → an uncaught render error. st-suspend / st-lazy-on → fallback, then content.

### keys (Keys.tsx) and ty (Typing.tsx): inputs
- type ky-bottom with --software-keyboard on the iOS simulator → "100% behind the keyboard"; check → under-keyboard (5).
- ty-max (maxLength 5), type "abcdefgh" → "abcde" (R).
- ty-multi --submit → "two\n" (S).
- ty-emoji "a👨‍👩‍👧b🇺🇸é" → len 15.
- ty-num "12a3" is not filtered.

### gest (Gestures.tsx): RNGH
- pinch gs-pinch --scale 2 → both fingers on screen; pinchEnd recorded. A finger off screen → refused, exit 1 (K).
- Single vs double tap → single:1, double:1.
- gs-hpan: a vertical swipe scrolls gs-scroll; a horizontal one gives hpan:1.
- gs-both (simultaneous pinch and pan) → bothPinch:1 and bothPan:1.
- press gs-long --hold 800 → long:1, with the "held … goes to gs-long (longPress)" wording.

### vis (Visuals.tsx): SVG, clip, styles
- The SVG is 200×100 with viewBox 100×50. Relative to vs-svg-box:
  - vs-rect → +16,+26 68×48 (with the stroke);
  - vs-circle → +108,+18 64×64;
  - vs-diamond → +85.9,+35.9 28.3×28.3;
  - vs-svgtext → about 47.5×10.2 (L).
- vs-corner → clipped, about 13.5 % drawn (M).
- styles:
  - iOS vs-blur → "≠ filter";
  - Android vs-shadow → 5 × "≠ … not drawn on Android" (N);
  - vs-op-child effectiveOpacity 0.2;
  - Android vs-hidden-text → "≠ text.color #00000000 → #000000FF".

### memo (MemoCtx.tsx), cx (Concurrent.tsx): perf patterns
- memo, mc-run (10 ticks) → MemoCtx 11, ThemeUser 55, InlineCard 11, StableCard 0. Only "unstable-prop: memo(InlineCard)", and no wasted-render for it (O).
- cx, 3 bumps, a transition and typing → Concurrent 7, Ticker 7, Reader 84, Heavy 2. A single line "context-fan-out … 13 consumers … Seen in 5 interactions" (X).

### lay (Layouts.tsx): align, compare
- align ly-grid → spacing 45 px ×4, exit 0 (P).
- ly-center → ly-c-2 +1 pt (iOS/Android LTR), −1 pt in RTL.
- In RTL, ly-g-0 → x 284 (iOS) / 320.7 (Android).
- compare ../lay-ref.json --align ly-grid → only ly-b-1 off (planted x-5).

### scr (Scrolls.tsx): nested and horizontal scroll, snap, inverted
- scroll sc-h --to end → 1000 = max. A fling snaps to multiples of 130.
- RTL: --to start shows cards 0–2, --to end shows 7–9 (AF).
- Inverted sc-inv: --to end shows rows 49, 48, 47.

### z (ZOrder.tsx): elevation vs zIndex
- Android: tap z-a refuses (z-b takes the touch despite z-a's elevation) (Q).
- iOS: z-b is on top. z-c (zIndex 2) beats z-d → c:1.

### tf (TextFit.tsx): text verdicts
- tf-tight (lineHeight 12, fontSize 24) → letters-cut (T).
- tf-mid / tf-head → ellipsis middle / head, on iOS too (U).
- tf-row2 → overflowing right +95.3 (iOS) / +99.3 (Android).

### stk (Sticky.tsx): sticky header, toast
- stk-header measures 12,126.7 366×29 (RN moves its style onto a wrapper).
- After scroll --y 200, tap stk-row-4 and the row under the toast both refuse; stk-row-5 → row5:1.

### sheet (Sheets.tsx): SWM bottom sheet (inline and modal)
- Inline detents [0, 200, '60%']: the 60 % top is at 390.6 (iOS host 111..810) / 440.8 (Android).
- check at every detent lists no BottomSheet* internals (canary.66). BottomSheetView has originOffset [0,359] (iOS, Add money) / [0,477] (Android).
- Modal open:
  - check → "touch-blocker … around sm-content";
  - a real press on the scrim closes it (modalIdx0:1), and the row isn't pressed.
- iOS remount crash, a library bug: detents mixing points and %, then open, back, open → RedBox "Invalid bottom sheet detent …". uitq names it "A React Native RedBox … is over the app" (AB).
- Android `back` with the modal open → "the route stayed; closed: …", exit 0. With it closed on the root → refuses, nothing sent (AC).

### ax (A11y.tsx): a11y-hidden, font scale
- iOS hides ax-h-btn and ax-aria from screen readers; Android hides ax-n-btn and ax-aria. measure/touches say "a11y hidden from screen readers (…)", with reason "aria-hidden" for ax-aria (AD).
- iOS XXXL: ax-scaled → 21.65 "(system text size ×1.35)"; ax-capped → 19.2 "(… ×1.35, capped at ×1.2 by maxFontSizeMultiplier)".
- Android 1.5: 23 (×1.44, nonlinear) and 19.33 (capped).

### dm (DarkMode.tsx): appearance, invisible text
- Android dark → dm-input text.color #000000FF, matching the pixels (AE).
- dm-native-text (PlatformColor textColorPrimary on Android) → invisible-text, alpha 0.
- dm-same (#FFFFFF) and dm-near (#FAFAFA) on #FFFFFF → invisible-text; dm-far (#F0F0F0) → fits.
- iOS keeps light mode in a dark device (userInterfaceStyle light).

## Startup cases (STARTUP/)

- Baseline ready is about 2.3–2.5 s on both platforms in a debug build, with a run spread under 100 ms on a healthy host.
- A 500 ms busy-wait in the root layout's first render → compare "slower +500", phase "first mount → main content committed", p = 0.008.
- A throw in Home's render → every run "failed: Render Error", none counted.
- A timer re-render every 300 ms → "No run settled", with the milestones kept.
- Budgets with --quiet 1500 → main content about 1.5 s after the first mount.
