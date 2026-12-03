---
name: uitq-act
description: "Drive a running React Native app like a person with uitq: tap, long-press, type, scroll, swipe, pinch, navigate to a screen by deep link, go back. Real native touches that a user could do; refused (with the reason) when a user could not. Use instead of adb input / simctl / coordinates taken from a screenshot. Keywords: tap, click, press, long press, type, input text, scroll, swipe, fling, pinch, navigate, open screen, deep link, go back, route."
---

# uitq-act: act like a user

```sh
uitq tap save-button               # a native touch; refused when a user could not reach it (covered, off screen, under the keyboard)
uitq press row-3 --hold 800        # long press: who took the touch, pressed styles, what changed
uitq type email "a@b.co" --submit  # types like a keyboard (onChangeText), says whether the keyboard covers the field
uitq focus email                   # shows the keyboard; uitq blur hides it
uitq scroll list --to end          # or --y 400, --dy -200
uitq swipe --from 200,700 --to 200,200     # a human-speed fling; or: uitq swipe sheet --dismiss
uitq nav myapp://settings          # deep link, waits until navigation settles
uitq back                          # edge swipe (iOS) / system back (Android)
uitq route                         # the current route and stacks
```
- A refusal (exit 1) names the reason: fix the app or report it. `--force` does what a user could not (`tap --force` calls the handler directly; `press`/`back --force` send the touch anyway): use it only to get past a known, reported problem.
- After acting, check the result with a query (`uitq-layout`, `uitq measure`), not with a screenshot.
