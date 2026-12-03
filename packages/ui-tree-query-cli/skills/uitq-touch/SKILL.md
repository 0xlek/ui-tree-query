---
name: uitq-touch
description: "Find what covers what and whether a finger can reach each element in a running React Native app with uitq: overlapping views, elements hidden under headers / sheets / toasts, touches going to the wrong element, zIndex problems, accessibility role and label of touchables. Use instead of looking at a screenshot to decide if something is covered or tappable. Keywords: covered, overlap, hidden behind, z-index, can't tap, not tappable, touch target, hit area, accessibility, a11y, label."
---

# uitq-touch: covered? reachable?

```sh
uitq covered                       # elements something is drawn over, full-screen overlays, zIndex that does not win; exit 1 when hidden
uitq layers ov-target              # what is under that element's middle, top first, and who takes a touch there
uitq layers --at 200,400
uitq touches                       # every touchable: does a finger at its middle reach it? conflicts, missing a11y role or name
uitq touches --verify              # presses each natively (cancelled) to confirm
```
- `uitq check` (see `uitq-layout`) includes the covered and touch checks in one call.
