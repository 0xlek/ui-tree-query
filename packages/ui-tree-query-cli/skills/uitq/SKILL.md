---
name: uitq
description: "Inspect, test and drive a running React Native / Expo app with uitq instead of screenshots. Use in React Native or Expo projects whenever checking how a screen looks, lays out or behaves, verifying a UI change, or when tempted to take an iOS simulator / Android emulator screenshot (xcrun simctl io, adb screencap) of the app: ask uitq instead. Not for native-only (Swift, Kotlin) or Flutter apps. Keywords: react native, expo, simulator, emulator, app screen, UI check, verify UI, screenshot."
---

# uitq: look at the app through its UI tree, not through pixels

**Rule: do not take raw screenshots** (`xcrun simctl io … screenshot`, `adb exec-out screencap`, screen-capture tools) to judge a React Native app. A picture makes you guess: whether text is cut, which element is under a finger, why something re-renders. uitq answers those directly, with element names and numbers. Use a picture only for what has no query (a gradient, an illustration), and then take one of the element (`uitq-screenshot`), not of the whole screen.

Exceptions:
- The user asks for a screenshot: take it with `uitq screenshot` (see `uitq-screenshot`).
- uitq cannot reach the app (`uitq devices` shows nothing connected; a release build, or the module is not in the app and `uitq run` cannot be used): say so, then fall back to a screenshot and name what you could not check.

## Setup (once)
- The app must run with uitq inside. Zero-trace, nothing written to the project: `uitq run ios|android [--target <sim/avd>] [--metro-port <free port>]` (keeps running; Metro). Or the module is installed in the app already.
- `uitq serve` starts the server (queries start a temporary one by themselves).
- `uitq devices`: which apps are connected. With several, pick one: `-d <id|label|ios|android>`.

## Pick the tool by the question
| The question | Skill |
| --- | --- |
| Does text fit? Is anything cut, overflowing, squeezed, behind the keyboard? | `uitq-layout` |
| Do elements line up? Does it match the design / Figma? | `uitq-align` |
| Is the color / font / border / radius right? | `uitq-styles` |
| Is something covered? Can a finger reach it? Accessibility of touchables? | `uitq-touch` |
| Tap, type, scroll, swipe, navigate, go back | `uitq-act` |
| Why is it slow, what re-renders? | `uitq-perf` |
| Is scrolling or an animation smooth? Jank, dropped frames | `uitq-frames` |
| Animation curve, timing, overshoot | `uitq-trace` |
| How long does the app take to start? | `uitq-startup` |
| I really need to see pixels | `uitq-screenshot` |

## Reading the answers
- Every command takes `--json` (for parsing). Elements are named by testID; add testIDs to the app when there are none.
- Exit codes: `0` OK · `1` problems found, a check failed, or an action was refused because a user could not do it (`--force` overrides) · `2` incomplete or nothing matched (not a pass).
- A refusal is usually a real finding (the element is covered, off screen, under the keyboard): report it, do not force it.
