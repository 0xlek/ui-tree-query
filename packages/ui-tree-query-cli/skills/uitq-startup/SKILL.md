---
name: uitq-startup
description: "Measure cold start / launch time of a React Native app with uitq: native launch, React Native start, JS bundle, first render, main content, ready; median and p90 over several runs, the slowest phase, and before/after comparison. Use when asked how long the app takes to start or whether a change made startup faster. Keywords: startup, start time, launch time, cold start, TTI, time to interactive, boot, splash."
---

# uitq-startup: how long until ready?

```sh
uitq startup --runs 5 --out before.json     # relaunches the app cold; milestones and phases, median / p90, slowest phase
uitq startup --runs 5 --out after.json
uitq startup --compare before.json after.json   # faster / slower beyond the runs' own spread
```
- Debug builds load JS from Metro: compare runs with each other, not with production numbers.
- iOS: simulators only (it relaunches the app). Android: emulators and USB devices (`--serial` picks one).
