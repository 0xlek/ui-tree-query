---
name: uitq-perf
description: "Find why a React Native screen is slow with uitq: which components re-render and why (props, state, context, parent), wasted renders, unstable props, context fan-out, slow Fabric commits, animations on the JS thread, JS thread blocked. Use when asked about performance, lag, re-renders or slow interactions. Keywords: slow, performance, perf, re-render, rerender, wasted render, memo, lag, sluggish, JS thread, React profiler."
---

# uitq-perf: what renders, and why

```sh
uitq perf start                    # record React renders and Fabric commits
uitq tap add-item                  # every uitq action becomes an interaction in the report
uitq nav myapp://list
uitq perf stop                     # the report: per interaction, renders with causes, commits, findings (exit 1 with warnings)
uitq perf nodes                    # why each View is native, removable wrappers, deep chains
```
- Findings name the component and the numbers: state-too-high, wasted-render, unstable-prop, context-fan-out, animation-on-js, slow-commit, views-recreated…
- Fix, record again, compare the counts.
