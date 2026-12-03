---
name: uitq-align
description: "Check alignment, spacing and match to a design in a running React Native app with uitq, in device pixels. Use instead of eyeballing a screenshot when asked whether elements line up, are centered, evenly spaced, or match a design / Figma / mockup. Keywords: aligned, misaligned, centered, spacing, gap, padding, margin, pixel perfect, design, Figma, mockup, compare."
---

# uitq-align: does it line up, does it match the design?

```sh
uitq align row                         # the children of "row": cross-axis alignment and the gaps between them
uitq align card --nodes 'title,price' --expect left   # these against the parent's content box
uitq align header --axis y --expect center
```
- Offsets are measured in device pixels from the parent's content box; text by its letters, not its line box. 1 px of pixel-grid rounding is reported as "rounding", not an error. Exit 1 when something is off.

Against a design:
```sh
uitq compare ref.json                  # ref.json: {"testID": [x, y, w, h], ...} (e.g. from the HTML/Figma design), exit 1 when off or missing
uitq compare ref.json --styles         # colors (ΔE), borders, radii, text against the design's "styles"
```
