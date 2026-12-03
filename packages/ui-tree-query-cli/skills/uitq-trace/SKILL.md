---
name: uitq-trace
description: "Record and check animations in a running React Native app with uitq: animated values over time, curves, durations, overshoot, velocity, frame pacing, stalls, declared vs rendered lag (Reanimated, Animated, gestures). Use when asked whether an animation is right, how long it takes or whether it stutters. Keywords: animation, animated, transition, easing, curve, spring, overshoot, duration, reanimated, gesture animation."
---

# uitq-trace: what did the animation do?

```sh
uitq trace start sheet --watch 'sheet,backdrop'   # sample these views on every frame
uitq tap open-sheet
uitq trace stop sheet
uitq trace dump sheet              # per animation: curve, duration, overshoot, velocity, frame pacing, findings
uitq trace check sheet 'sheet.translateY: 600 -> 0 in 200..400ms' 'no-overshoot backdrop.opacity' 'no-drops'   # exit 1 when one fails
```
