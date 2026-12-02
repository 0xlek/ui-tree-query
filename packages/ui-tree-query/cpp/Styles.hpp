#pragma once

#include "Json.hpp"

#include <optional>
#include <string>
#include <vector>

namespace uitq {

/// Any CSS / React Native color (hex, rgb[a](), hsl[a](), named, transparent, processed ARGB number)
/// as "#RRGGBBAA", or nullopt when it is not a color we can resolve (e.g. PlatformColor objects).
std::optional<std::string> normalizeColor(const Json *v);

/// The styles React declared for a host, normalized to the rendered-style schema (see ios/Styles.swift):
/// backgroundColor, opacity, borderWidths, borderColors, radii, shadow, elevation, text{...}.
/// `textChain` holds the flattened styles of the enclosing Text hosts (outermost first) for inheritance;
/// `w`/`h` are the laid-out size, used to clamp and resolve radii.
/// `props` and `type` add the effect props of blur / glass host views (intensity, tint, glassEffectStyle...).
Json reactStyles(const Json &style, const std::vector<const Json *> &textChain, bool isText, double w, double h,
                 const Json *props = nullptr, const std::string *type = nullptr);

/// Property-level differences between declared and rendered styles: [{prop, react, native}].
/// platform ("ios" / "android", or empty): declared effects that platform never draws are flagged.
Json styleDiffs(const Json &react, const Json &native, bool isText, const std::string &platform = "");

} // namespace uitq
