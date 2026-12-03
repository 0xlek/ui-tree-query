---
name: uitq-screenshot
description: "Take a picture of specific elements of a running React Native app with uitq, only when pixels are really needed (a gradient, an image, an illustration) and no uitq query answers the question. Element pictures at device resolution: as the user sees it, or the view drawn alone. Use instead of a whole-screen simulator/emulator screenshot. Keywords: screenshot, picture, image, how it looks, visual check, snapshot, capture."
---

# uitq-screenshot: when pixels are really needed

First ask whether a query answers it: fit → `uitq-layout`, color → `uitq-styles`, covered → `uitq-touch`, alignment → `uitq-align`. Those name the element and give numbers; a picture does not.

When you do need to see it, picture the element, not the whole screen:
```sh
uitq screenshot --testID avatar -o avatar.png          # the screen cropped to it, as the user sees it (covers too); says what covers it
uitq screenshot --testID avatar --alone -o raw.png     # its own view drawn by itself (transparent around): its exact pixels
uitq screenshot --testID 'card-*' --pad 8 -o cards/    # one file per match
```
- Exit 2: a match is not on screen (scroll it into view) or, with `--alone`, has no view of its own.
- Whole screen only as a last resort: `uitq screenshot -o screen.png --png`.
