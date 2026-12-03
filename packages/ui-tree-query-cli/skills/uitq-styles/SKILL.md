---
name: uitq-styles
description: "Check colors, fonts, borders, radii, shadows, opacity and other styles of a running React Native app with uitq: declared (React) vs what is actually rendered natively, and the color on screen. Use instead of reading colors off a screenshot. Keywords: color, wrong color, font, font size, font weight, border, radius, shadow, opacity, dark mode, style, theme, pixel color."
---

# uitq-styles: is the style right?

```sh
uitq styles --testID button --diffs    # declared vs rendered styles that disagree (colors, borders, radii, text, SVG, blur…)
uitq styles --all                      # every element, off-screen too
uitq pixel --testID button             # the color actually on screen inside the element (what is drawn over it counts)
uitq pixel 120 340                     # the color at a point (pt/dp)
```
- `styles` explains *why* (the declared value vs what the platform drew); `pixel` says what the user sees.
- Dark mode: `xcrun simctl ui <udid> appearance dark` / `adb shell cmd uimode night yes`. Font scale: `xcrun simctl ui <udid> content_size extra-extra-extra-large` / `adb shell settings put system font_scale 1.5`. Query again, then restore the setting.
