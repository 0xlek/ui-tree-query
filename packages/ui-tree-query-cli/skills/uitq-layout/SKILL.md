---
name: uitq-layout
description: "Check layout and text fit in a running React Native app with uitq: truncated or cut-off text, overflow, squeezed elements, text behind the keyboard, invisible text, wrong sizes, element positions. Use instead of a screenshot whenever asked whether something fits, is cut off, overflows, is visible or has the right size. Keywords: truncated, cut off, ellipsis, overflow, fits, squeezed, layout bug, size, position, visible, offscreen."
---

# uitq-layout: does it fit?

Use this, not a screenshot, to judge layout. One call finds every intent-free problem:
```sh
uitq check                         # text that does not fit, hidden elements, unreachable or unnamed touchables; exit 1 on any
uitq check --testID 'card-*'       # only part of the screen
uitq check --allow 'promo-*=truncated'   # an intended issue is counted, not reported
```
Details per element:
```sh
uitq squeezed                      # only what does not fit (truncated, squeezed, letters cut, overflowing); --wraps adds wrapping text
uitq measure --testID price        # React vs native rect, status (visible/clipped/covered/offscreen/keyboard…), fit verdict
uitq tree                          # the whole host tree with status and fit verdicts
uitq testids                       # every testID on screen, top to bottom, with frame and status
```
- Status `offscreen` means scrolled away: scroll it into view (`uitq-act`) before judging.
- After a change, run `uitq check` again. Exit 0 means no intent-free problem among what is on screen now: it does not judge off-screen elements (scroll to them), wrapping text (`uitq squeezed --wraps`), or whether the design is right (`uitq-align`, `uitq-styles`). Exit 2: nothing matched, no match is on screen, or the app could not answer; not a pass.
