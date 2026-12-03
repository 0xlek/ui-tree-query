---
name: uitq-frames
description: "Measure smoothness of a running React Native app with uitq: per-frame timing, janky frames, dropped / missed frames, hitches, fps during scrolling and animations (the data behind dumpsys gfxinfo on Android, the display link on iOS). Use when asked whether scrolling or an animation is smooth or janky. Keywords: jank, janky, smooth, stutter, dropped frames, fps, frame rate, hitch, gfxinfo, 60fps, 120hz."
---

# uitq-frames: is it smooth?

```sh
uitq frames start
uitq swipe --from 200,700 --to 200,200     # the interaction to measure (repeat a few times)
uitq frames stop --max-janky 5     # p50/p90/p99 frame time, janky %, missed vsyncs, hitch ms/s, slowest frames; exit 1 over 5%
```
- Android names the stage janky frames spend most in (draw, layout, animation = React Native mounts, gpu…).
- `uitq fps` gives a simple frames-per-second counter; `frames` is the precise one.
- Debug builds are slower than release: compare runs with each other.
