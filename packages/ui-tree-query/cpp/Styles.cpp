#include "Styles.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace uitq {
namespace {

struct Rgba {
  double r = 0, g = 0, b = 0, a = 1;  // 0..255 for rgb, 0..1 for alpha
};

// CSS named colors (CSS Color Module Level 4), sorted for binary search.
const struct {
  const char *name;
  uint32_t rgb;
} kNamed[] = {
    {"aliceblue", 0xF0F8FF}, {"antiquewhite", 0xFAEBD7}, {"aqua", 0x00FFFF}, {"aquamarine", 0x7FFFD4}, {"azure", 0xF0FFFF},
    {"beige", 0xF5F5DC}, {"bisque", 0xFFE4C4}, {"black", 0x000000}, {"blanchedalmond", 0xFFEBCD}, {"blue", 0x0000FF},
    {"blueviolet", 0x8A2BE2}, {"brown", 0xA52A2A}, {"burlywood", 0xDEB887}, {"cadetblue", 0x5F9EA0}, {"chartreuse", 0x7FFF00},
    {"chocolate", 0xD2691E}, {"coral", 0xFF7F50}, {"cornflowerblue", 0x6495ED}, {"cornsilk", 0xFFF8DC}, {"crimson", 0xDC143C},
    {"cyan", 0x00FFFF}, {"darkblue", 0x00008B}, {"darkcyan", 0x008B8B}, {"darkgoldenrod", 0xB8860B}, {"darkgray", 0xA9A9A9},
    {"darkgreen", 0x006400}, {"darkgrey", 0xA9A9A9}, {"darkkhaki", 0xBDB76B}, {"darkmagenta", 0x8B008B}, {"darkolivegreen", 0x556B2F},
    {"darkorange", 0xFF8C00}, {"darkorchid", 0x9932CC}, {"darkred", 0x8B0000}, {"darksalmon", 0xE9967A}, {"darkseagreen", 0x8FBC8F},
    {"darkslateblue", 0x483D8B}, {"darkslategray", 0x2F4F4F}, {"darkslategrey", 0x2F4F4F}, {"darkturquoise", 0x00CED1}, {"darkviolet", 0x9400D3},
    {"deeppink", 0xFF1493}, {"deepskyblue", 0x00BFFF}, {"dimgray", 0x696969}, {"dimgrey", 0x696969}, {"dodgerblue", 0x1E90FF},
    {"firebrick", 0xB22222}, {"floralwhite", 0xFFFAF0}, {"forestgreen", 0x228B22}, {"fuchsia", 0xFF00FF}, {"gainsboro", 0xDCDCDC},
    {"ghostwhite", 0xF8F8FF}, {"gold", 0xFFD700}, {"goldenrod", 0xDAA520}, {"gray", 0x808080}, {"green", 0x008000},
    {"greenyellow", 0xADFF2F}, {"grey", 0x808080}, {"honeydew", 0xF0FFF0}, {"hotpink", 0xFF69B4}, {"indianred", 0xCD5C5C},
    {"indigo", 0x4B0082}, {"ivory", 0xFFFFF0}, {"khaki", 0xF0E68C}, {"lavender", 0xE6E6FA}, {"lavenderblush", 0xFFF0F5},
    {"lawngreen", 0x7CFC00}, {"lemonchiffon", 0xFFFACD}, {"lightblue", 0xADD8E6}, {"lightcoral", 0xF08080}, {"lightcyan", 0xE0FFFF},
    {"lightgoldenrodyellow", 0xFAFAD2}, {"lightgray", 0xD3D3D3}, {"lightgreen", 0x90EE90}, {"lightgrey", 0xD3D3D3}, {"lightpink", 0xFFB6C1},
    {"lightsalmon", 0xFFA07A}, {"lightseagreen", 0x20B2AA}, {"lightskyblue", 0x87CEFA}, {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xB0C4DE}, {"lightyellow", 0xFFFFE0}, {"lime", 0x00FF00}, {"limegreen", 0x32CD32}, {"linen", 0xFAF0E6},
    {"magenta", 0xFF00FF}, {"maroon", 0x800000}, {"mediumaquamarine", 0x66CDAA}, {"mediumblue", 0x0000CD}, {"mediumorchid", 0xBA55D3},
    {"mediumpurple", 0x9370DB}, {"mediumseagreen", 0x3CB371}, {"mediumslateblue", 0x7B68EE}, {"mediumspringgreen", 0x00FA9A}, {"mediumturquoise", 0x48D1CC},
    {"mediumvioletred", 0xC71585}, {"midnightblue", 0x191970}, {"mintcream", 0xF5FFFA}, {"mistyrose", 0xFFE4E1}, {"moccasin", 0xFFE4B5},
    {"navajowhite", 0xFFDEAD}, {"navy", 0x000080}, {"oldlace", 0xFDF5E6}, {"olive", 0x808000}, {"olivedrab", 0x6B8E23},
    {"orange", 0xFFA500}, {"orangered", 0xFF4500}, {"orchid", 0xDA70D6}, {"palegoldenrod", 0xEEE8AA}, {"palegreen", 0x98FB98},
    {"paleturquoise", 0xAFEEEE}, {"palevioletred", 0xDB7093}, {"papayawhip", 0xFFEFD5}, {"peachpuff", 0xFFDAB9}, {"peru", 0xCD853F},
    {"pink", 0xFFC0CB}, {"plum", 0xDDA0DD}, {"powderblue", 0xB0E0E6}, {"purple", 0x800080}, {"rebeccapurple", 0x663399},
    {"red", 0xFF0000}, {"rosybrown", 0xBC8F8F}, {"royalblue", 0x4169E1}, {"saddlebrown", 0x8B4513}, {"salmon", 0xFA8072},
    {"sandybrown", 0xF4A460}, {"seagreen", 0x2E8B57}, {"seashell", 0xFFF5EE}, {"sienna", 0xA0522D}, {"silver", 0xC0C0C0},
    {"skyblue", 0x87CEEB}, {"slateblue", 0x6A5ACD}, {"slategray", 0x708090}, {"slategrey", 0x708090}, {"snow", 0xFFFAFA},
    {"springgreen", 0x00FF7F}, {"steelblue", 0x4682B4}, {"tan", 0xD2B48C}, {"teal", 0x008080}, {"thistle", 0xD8BFD8},
    {"tomato", 0xFF6347}, {"turquoise", 0x40E0D0}, {"violet", 0xEE82EE}, {"wheat", 0xF5DEB3}, {"white", 0xFFFFFF},
    {"whitesmoke", 0xF5F5F5}, {"yellow", 0xFFFF00}, {"yellowgreen", 0x9ACD32},
};

const std::string *str(const Json *j) { return j && j->isStr() ? &j->s : nullptr; }
std::optional<double> num(const Json *j) {
  if (j && j->isNum() && std::isfinite(j->n)) return j->n;
  return std::nullopt;
}
double clamp(double v, double lo, double hi) { return std::min(std::max(v, lo), hi); }

int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// "12", "12.5", "50%" (scaled by pct), with surrounding spaces; returns nullopt on anything else.
std::optional<double> component(const std::string &t, double pct) {
  std::string s;
  for (char c : t) if (!std::isspace(static_cast<unsigned char>(c))) s += c;
  if (s.empty() || s.size() > 32) return std::nullopt;
  bool percent = s.back() == '%';
  if (percent) s.pop_back();
  if (s.empty()) return std::nullopt;
  for (char c : s) {
    if (!(std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '+' || c == 'e')) return std::nullopt;
  }
  char *end = nullptr;
  double v = std::strtod(s.c_str(), &end);
  if (!end || *end != '\0' || !std::isfinite(v)) return std::nullopt;
  return percent ? v / 100.0 * pct : v;
}

double hue(double p, double q, double t) {
  if (t < 0) t += 1;
  if (t > 1) t -= 1;
  if (t < 1.0 / 6) return p + (q - p) * 6 * t;
  if (t < 0.5) return q;
  if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
  return p;
}

std::optional<Rgba> parseFunction(const std::string &s) {
  auto open = s.find('(');
  if (open == std::string::npos || s.back() != ')') return std::nullopt;
  std::string fn = s.substr(0, open);
  std::string body = s.substr(open + 1, s.size() - open - 2);
  // Both "r, g, b, a" and "r g b / a".
  for (char &c : body) if (c == ',' || c == '/') c = ' ';
  std::vector<std::string> parts;
  std::string cur;
  for (char c : body) {
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!cur.empty()) parts.push_back(cur), cur.clear();
    } else {
      cur += c;
    }
  }
  if (!cur.empty()) parts.push_back(cur);
  if (parts.size() < 3 || parts.size() > 4) return std::nullopt;
  Rgba c;
  if (parts.size() == 4) {
    auto a = component(parts[3], 1);
    if (!a) return std::nullopt;
    c.a = clamp(*a, 0, 1);
  }
  if (fn == "rgb" || fn == "rgba") {
    auto r = component(parts[0], 255), g = component(parts[1], 255), b = component(parts[2], 255);
    if (!r || !g || !b) return std::nullopt;
    c.r = clamp(*r, 0, 255), c.g = clamp(*g, 0, 255), c.b = clamp(*b, 0, 255);
    return c;
  }
  if (fn == "hsl" || fn == "hsla") {
    std::string h0 = parts[0];
    if (h0.size() > 3 && h0.compare(h0.size() - 3, 3, "deg") == 0) h0.resize(h0.size() - 3);
    auto h = component(h0, 360), sat = component(parts[1], 1), l = component(parts[2], 1);
    if (!h || !sat || !l) return std::nullopt;
    double hh = std::fmod(std::fmod(*h, 360) + 360, 360) / 360, ss = clamp(*sat, 0, 1), ll = clamp(*l, 0, 1);
    double q = ll < 0.5 ? ll * (1 + ss) : ll + ss - ll * ss, p = 2 * ll - q;
    c.r = hue(p, q, hh + 1.0 / 3) * 255, c.g = hue(p, q, hh) * 255, c.b = hue(p, q, hh - 1.0 / 3) * 255;
    return c;
  }
  return std::nullopt;
}

std::optional<Rgba> parse(const Json *v) {
  if (auto n = num(v)) {
    // React Native's processed colors: unsigned 0xAARRGGBB.
    if (*n < -2147483648.0 || *n > 4294967295.0) return std::nullopt;
    uint32_t u = static_cast<uint32_t>(static_cast<int64_t>(*n));
    return Rgba{double((u >> 16) & 255), double((u >> 8) & 255), double(u & 255), ((u >> 24) & 255) / 255.0};
  }
  auto raw = str(v);
  if (!raw || raw->empty() || raw->size() > 64) return std::nullopt;
  std::string s;
  for (char c : *raw) s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  size_t start = 0;
  while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) start++;
  s = s.substr(start);
  if (s == "transparent") return Rgba{0, 0, 0, 0};
  if (!s.empty() && s[0] == '#') {
    std::string h = s.substr(1);
    for (char c : h) if (hexDigit(c) < 0) return std::nullopt;
    auto pair = [&](size_t i) { return double(hexDigit(h[i]) * 16 + hexDigit(h[i + 1])); };
    auto single = [&](size_t i) { return double(hexDigit(h[i]) * 17); };
    switch (h.size()) {
      case 3: return Rgba{single(0), single(1), single(2), 1};
      case 4: return Rgba{single(0), single(1), single(2), single(3) / 255};
      case 6: return Rgba{pair(0), pair(2), pair(4), 1};
      case 8: return Rgba{pair(0), pair(2), pair(4), pair(6) / 255};
      default: return std::nullopt;
    }
  }
  if (s.find('(') != std::string::npos) return parseFunction(s);
  size_t lo = 0, hi = sizeof(kNamed) / sizeof(kNamed[0]);
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    int c = std::strcmp(kNamed[mid].name, s.c_str());
    if (c == 0) return Rgba{double((kNamed[mid].rgb >> 16) & 255), double((kNamed[mid].rgb >> 8) & 255), double(kNamed[mid].rgb & 255), 1};
    if (c < 0) lo = mid + 1;
    else hi = mid;
  }
  return std::nullopt;
}

std::string hex(const Rgba &c) {
  auto byte = [](double v) { return static_cast<int>(std::lround(clamp(v, 0, 255))); };
  char b[16];
  std::snprintf(b, sizeof b, "#%02X%02X%02X%02X", byte(c.r), byte(c.g), byte(c.b), byte(c.a * 255));
  return b;
}

// Largest channel difference between two #RRGGBBAA strings (0..255), or 999 when unparsable.
int colorDistance(const Json *a, const Json *b) {
  auto x = str(a), y = str(b);
  if (!x || !y || x->size() != 9 || y->size() != 9) return 999;
  int worst = 0;
  for (size_t i = 1; i < 9; i += 2) {
    int dx = hexDigit(std::tolower((*x)[i])) * 16 + hexDigit(std::tolower((*x)[i + 1]));
    int dy = hexDigit(std::tolower((*y)[i])) * 16 + hexDigit(std::tolower((*y)[i + 1]));
    if (dx < 0 || dy < 0) return 999;
    worst = std::max(worst, std::abs(dx - dy));
  }
  return worst;
}

double r2(double v) { return std::round(v * 100) / 100; }

std::optional<int> cssWeight(const Json *v) {
  if (auto n = num(v)) return static_cast<int>(clamp(std::round(*n / 100) * 100, 100, 900));
  auto s = str(v);
  if (!s) return std::nullopt;
  if (*s == "normal") return 400;
  if (*s == "bold") return 700;
  if (s->size() == 3 && std::isdigit(static_cast<unsigned char>((*s)[0])) && (*s)[1] == '0' && (*s)[2] == '0') return ((*s)[0] - '0') * 100;
  return std::nullopt;
}

// react-native-svg brushes: processed {type, payload} objects (0 solid, 1 reference, 2 currentColor),
// raw color strings, "none", or url(#id).
std::optional<Json> svgBrush(const Json *v) {
  if (!v) return std::nullopt;
  if (v->isObj()) {
    auto t = num(v->get("type"));
    if (t && *t == 0) {
      if (auto c = parse(v->get("payload"))) return Json::string(hex(*c));
    } else if (t && *t == 1) {
      if (auto id = str(v->get("payload")); id) return Json::string("url(#" + *id + ")");
    } else if (t && *t == 2) {
      return Json::string("currentColor");
    }
    return std::nullopt;
  }
  if (auto s = str(v)) {
    if (*s == "none") return Json();
    if (s->rfind("url(", 0) == 0) return Json::string(*s);
    if (*s == "currentColor") return Json::string(*s);
  }
  if (auto c = parse(v)) return Json::string(hex(*c));
  return std::nullopt;
}

const char *const kSides[] = {"top", "right", "bottom", "left"};
const char *const kCorners[] = {"topLeft", "topRight", "bottomRight", "bottomLeft"};

}  // namespace

std::optional<std::string> normalizeColor(const Json *v) {
  auto c = parse(v);
  if (!c) return std::nullopt;
  return hex(*c);
}

Json reactStyles(const Json &style, const std::vector<const Json *> &textChain, bool isText, double w, double h,
                 const Json *props, const std::string *type) {
  Json out = Json::object();
  auto get = [&](const char *k) { return style.get(k); };

  if (auto bg = parse(get("backgroundColor")); bg && bg->a > 0) out.set("backgroundColor", Json::string(hex(*bg)));
  if (auto o = num(get("opacity")); o && *o < 1) out.set("opacity", Json::number(r2(clamp(*o, 0, 1))));

  // Borders: per side, then the shorthand; start/end map to left/right (left-to-right layouts).
  const char *widthKeys[4][2] = {{"borderTopWidth", nullptr}, {"borderRightWidth", "borderEndWidth"}, {"borderBottomWidth", nullptr}, {"borderLeftWidth", "borderStartWidth"}};
  const char *colorKeys[4][2] = {{"borderTopColor", nullptr}, {"borderRightColor", "borderEndColor"}, {"borderBottomColor", nullptr}, {"borderLeftColor", "borderStartColor"}};
  double widths[4] = {0, 0, 0, 0};
  bool anyBorder = false;
  for (int i = 0; i < 4; i++) {
    auto v = num(get(widthKeys[i][0]));
    if (!v && widthKeys[i][1]) v = num(get(widthKeys[i][1]));
    if (!v) v = num(get("borderWidth"));
    widths[i] = v ? std::max(0.0, *v) : 0;
    anyBorder = anyBorder || widths[i] > 0;
  }
  if (anyBorder) {
    Json ws = Json::object(), cs = Json::object();
    for (int i = 0; i < 4; i++) {
      ws.set(kSides[i], Json::number(r2(widths[i])));
      if (widths[i] <= 0) continue;
      auto c = parse(get(colorKeys[i][0]));
      if (!c && colorKeys[i][1]) c = parse(get(colorKeys[i][1]));
      if (!c) c = parse(get("borderColor"));
      cs.set(kSides[i], Json::string(c ? hex(*c) : "#000000FF"));  // React Native's default border color
    }
    out.set("borderWidths", std::move(ws));
    out.set("borderColors", std::move(cs));
  }

  // Radii, clamped to half the shorter side as both platforms draw them; % is of the shorter side.
  const char *radiusKeys[4][2] = {{"borderTopLeftRadius", "borderTopStartRadius"}, {"borderTopRightRadius", "borderTopEndRadius"},
                                  {"borderBottomRightRadius", "borderBottomEndRadius"}, {"borderBottomLeftRadius", "borderBottomStartRadius"}};
  double shorter = w > 0 && h > 0 ? std::min(w, h) : 0;
  auto radius = [&](const Json *v) -> std::optional<double> {
    if (auto n = num(v)) return std::max(0.0, *n);
    if (auto s = str(v); s && shorter > 0) {
      if (auto p = component(*s, shorter)) return std::max(0.0, *p);
    }
    return std::nullopt;
  };
  double radii[4] = {0, 0, 0, 0};
  bool anyRadius = false;
  for (int i = 0; i < 4; i++) {
    auto v = radius(get(radiusKeys[i][0]));
    if (!v) v = radius(get(radiusKeys[i][1]));
    if (!v) v = radius(get("borderRadius"));
    radii[i] = v ? (shorter > 0 ? std::min(*v, shorter / 2) : *v) : 0;
    anyRadius = anyRadius || radii[i] > 0;
  }
  if (anyRadius) {
    Json rs = Json::object();
    for (int i = 0; i < 4; i++) rs.set(kCorners[i], Json::number(r2(radii[i])));
    out.set("radii", std::move(rs));
  }

  if (auto so = num(get("shadowOpacity")); so && *so > 0) {
    Json sh = Json::object();
    auto sc = parse(get("shadowColor"));
    sh.set("color", Json::string(sc ? hex(*sc) : "#000000FF"));
    sh.set("opacity", Json::number(r2(clamp(*so, 0, 1))));
    sh.set("radius", Json::number(r2(num(get("shadowRadius")).value_or(3))));  // RN's default shadowRadius
    const Json *off = get("shadowOffset");
    sh.set("offsetX", Json::number(r2(off ? num(off->get("width")).value_or(0) : 0)));
    sh.set("offsetY", Json::number(r2(off ? num(off->get("height")).value_or(-3) : -3)));  // RN's default offset
    out.set("shadow", std::move(sh));
  }
  if (auto e = num(get("elevation")); e && *e > 0) out.set("elevation", Json::number(r2(*e)));
  if (auto bs = get("boxShadow")) out.set("boxShadow", *bs);
  if (auto bi = get("experimental_backgroundImage")) out.set("backgroundImage", *bi);
  if (auto f = get("filter")) out.set("filter", *f);
  if (auto m = str(get("mixBlendMode")); m && *m != "normal") out.set("blendMode", Json::string(*m));
  if (auto i = str(get("isolation"))) out.set("isolation", Json::string(*i));
  // react-native-svg elements (and SVG-based charts) take their look from props.
  if (props && type && type->rfind("RNSVG", 0) == 0) {
    Json svg = Json::object();
    svg.set("element", Json::string(*type));
    for (const char *k : {"fill", "stroke"}) {
      if (auto b = svgBrush(props->get(k))) svg.set(k, *b);
    }
    for (const char *k : {"fillOpacity", "strokeOpacity", "opacity"}) {
      if (auto v = num(props->get(k))) svg.set(k, Json::number(r2(*v)));
    }

    if (auto sw = props->get("strokeWidth")) {
      if (auto n = num(sw)) svg.set("strokeWidth", Json::number(r2(*n)));
      else if (auto s = str(sw)) {
        if (auto p = component(*s, 0); p && s->find('%') == std::string::npos) svg.set("strokeWidth", Json::number(r2(*p)));
      }
    }
    // Dashes: an array of numbers, or a string of numbers separated by spaces or commas.
    if (auto da = props->get("strokeDasharray")) {
      Json dashes = Json::array();
      if (da->isArr()) {
        // react-native-svg passes the processed lengths, numbers or numeric strings.
        for (auto &v : da->a) {
          if (auto n = num(&v)) dashes.push(Json::number(r2(*n)));
          else if (v.isStr()) dashes.push(Json::number(r2(std::atof(v.s.c_str()))));
        }
      } else if (auto s = str(da)) {
        std::string cur;
        for (char c : *s + " ") {
          if (c == ' ' || c == ',') {
            if (!cur.empty()) dashes.push(Json::number(r2(std::atof(cur.c_str()))));
            cur.clear();
          } else {
            cur += c;
          }
        }
      }
      if (!dashes.a.empty()) svg.set("strokeDasharray", std::move(dashes));
    }
    if (auto v = num(props->get("strokeDashoffset"))) svg.set("strokeDashoffset", Json::number(r2(*v)));
    for (const char *k : {"d", "x", "y", "width", "height", "r", "rx", "ry", "cx", "cy", "x1", "y1", "x2", "y2", "points", "viewBox"}) {
      if (auto v = props->get(k)) svg.set(k, *v);
    }
    out.set("svg", std::move(svg));
  }
  // Blur and Liquid Glass views (expo-blur, expo-glass-effect, community blur views) take their look
  // from props, not style.
  if (props && type) {
    std::string lower;
    for (char c : *type) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.find("blur") != std::string::npos || lower.find("glass") != std::string::npos || lower.find("visualeffect") != std::string::npos) {
      Json fx = Json::object();
      for (const char *k : {"intensity", "tint", "blurType", "blurAmount", "blurRadius", "glassEffectStyle", "isInteractive", "tintColor",
                            "experimentalBlurMethod", "blurReductionFactor", "spacing", "reducedTransparencyFallbackColor"}) {
        if (auto v = props->get(k)) fx.set(k, *v);
      }
      fx.set("view", Json::string(*type));
      out.set("effect", std::move(fx));
    }
  }

  if (isText) {
    // Text styles inherit through nested Text: outer first, the host's own style last.
    auto pick = [&](const char *k) -> const Json * {
      if (auto v = style.get(k)) return v;
      for (auto it = textChain.rbegin(); it != textChain.rend(); ++it) {
        if (*it) {
          if (auto v = (*it)->get(k)) return v;
        }
      }
      return nullptr;
    };
    Json t = Json::object();
    if (auto c = parse(pick("color"))) t.set("color", Json::string(hex(*c)));
    if (auto v = num(pick("fontSize"))) t.set("fontSize", Json::number(r2(*v)));
    if (auto v = cssWeight(pick("fontWeight"))) t.set("fontWeight", Json::number(*v));
    if (auto v = str(pick("fontFamily"))) t.set("fontFamily", Json::string(*v));
    if (auto v = str(pick("fontStyle"))) t.set("italic", Json::boolean(*v == "italic"));
    if (auto v = num(pick("lineHeight"))) t.set("lineHeight", Json::number(r2(*v)));
    if (auto v = num(pick("letterSpacing"))) t.set("letterSpacing", Json::number(r2(*v)));
    if (auto v = str(pick("textAlign")); v && *v != "auto") t.set("align", Json::string(*v));
    if (auto v = str(pick("textDecorationLine"))) {
      t.set("underline", Json::boolean(v->find("underline") != std::string::npos));
      t.set("strikethrough", Json::boolean(v->find("line-through") != std::string::npos));
    }
    // An empty text input draws its placeholder instead, in this color.
    if (props && type && type->find("TextInput") != std::string::npos) {
      if (auto c = parse(props->get("placeholderTextColor"))) t.set("placeholderColor", Json::string(hex(*c)));
    }
    if (!t.o.empty()) out.set("text", std::move(t));
  }
  return out;
}

Json styleDiffs(const Json &react, const Json &native, bool isText, const std::string &platform) {
  Json diffs = Json::array();
  auto add = [&](const std::string &prop, const Json *r, const Json *n) {
    Json d = Json::object();
    d.set("prop", Json::string(prop));
    d.set("react", r ? *r : Json());
    d.set("native", n ? *n : Json());
    diffs.push(std::move(d));
  };
  auto numOr = [](const Json *j, double fallback) { return num(j).value_or(fallback); };

  if (auto rb = react.get("backgroundColor")) {
    auto nb = native.get("backgroundColor");
    if (colorDistance(rb, nb) > 2) add("backgroundColor", rb, nb);
  }
  // SVG elements carry opacity as a prop; iOS also mirrors it into the view's alpha, Android does not.
  // It is compared in the svg block instead.
  if (!react.get("svg")) {
    double r = numOr(react.get("opacity"), 1), n = numOr(native.get("opacity"), 1);
    if (std::fabs(r - n) > 0.01) {
      Json rj = Json::number(r), nj = Json::number(n);
      add("opacity", &rj, &nj);
    }
  }

  // Non-uniform borders / radii are drawn into an extra layer or mask on iOS; their values are not
  // readable there, so they are not compared.
  // Borders / radii are compared when the platform reported them (iOS reads them back from its border
  // image and background layer); a shape it could not read is skipped rather than flagged.
  bool drawnElsewhere = native.get("borderLayer") || native.get("maskedShape");
  bool bordersUnreadable = drawnElsewhere && !native.get("borderWidths");
  bool radiiUnreadable = drawnElsewhere && !native.get("radii");
  {
    const Json *rw = react.get("borderWidths"), *nw = native.get("borderWidths");
    const Json *rc = react.get("borderColors"), *nc = native.get("borderColors");
    for (const char *side : kSides) {
      if (bordersUnreadable) break;
      double a = rw ? numOr(rw->get(side), 0) : 0, b = nw ? numOr(nw->get(side), 0) : 0;
      if (std::fabs(a - b) > 0.5) {
        Json aj = Json::number(a), bj = Json::number(b);
        add(std::string("borderWidths.") + side, &aj, &bj);
      } else if (a > 0 && b > 0 && rc && nc && colorDistance(rc->get(side), nc->get(side)) > 2) {
        add(std::string("borderColors.") + side, rc->get(side), nc->get(side));
      }
    }
    const Json *rr = react.get("radii"), *nr = native.get("radii");
    for (const char *corner : kCorners) {
      if (radiiUnreadable) break;
      double a = rr ? numOr(rr->get(corner), 0) : 0, b = nr ? numOr(nr->get(corner), 0) : 0;
      if (std::fabs(a - b) > 0.5) {
        Json aj = Json::number(a), bj = Json::number(b);
        add(std::string("radii.") + corner, &aj, &bj);
      }
    }
  }

  // Shadows only where both sides have them: each platform renders only its own shadow props.
  if (auto rs = react.get("shadow"); rs && native.get("shadow")) {
    const Json &ns = *native.get("shadow");
    if (colorDistance(rs->get("color"), ns.get("color")) > 2) add("shadow.color", rs->get("color"), ns.get("color"));
    for (auto [k, tol] : {std::pair<const char *, double>{"opacity", 0.02}, {"radius", 0.5}, {"offsetX", 0.5}, {"offsetY", 0.5}}) {
      if (std::fabs(numOr(rs->get(k), 0) - numOr(ns.get(k), 0)) > tol) add(std::string("shadow.") + k, rs->get(k), ns.get(k));
    }
  }
  // Declared, and never drawn on this platform: Android draws no shadow* props (an elevation or a
  // boxShadow beside them is the cross-platform way, and is not flagged); iOS draws only brightness
  // and opacity filters (not blur, contrast, ...).
  if (platform == "android" && react.get("shadow") && !native.get("shadow") && !react.get("elevation") && !react.get("boxShadow")) {
    // One line per shadow property (styles prints them so), each declared and not drawn.
    Json none = Json::string("not drawn on Android (use elevation or boxShadow)");
    for (auto &kv : react.get("shadow")->o) add("shadow." + kv.first, &kv.second, &none);
  }
  if (auto f = react.get("filter"); platform == "ios" && f && (f->isArr() || f->isStr())) {
    // An array of {name: value}, or a CSS string ("blur(6px) brightness(1.2)").
    std::vector<std::string> names;
    if (f->isArr()) {
      for (auto &fn : f->a) names.push_back(fn.isObj() && !fn.o.empty() ? fn.o.begin()->first : fn.isStr() ? fn.s.substr(0, fn.s.find('(')) : "");
    } else {
      for (size_t at = 0; at < f->s.size();) {
        size_t open = f->s.find('(', at);
        if (open == std::string::npos) break;
        size_t start = f->s.find_first_not_of(" \t,", at);
        names.push_back(start < open ? f->s.substr(start, open - start) : "");
        size_t close = f->s.find(')', open);
        at = close == std::string::npos ? f->s.size() : close + 1;
      }
    }
    Json missing = Json::array();
    for (auto &name : names) {
      if (!name.empty() && name != "brightness" && name != "opacity") missing.push(Json::string(name));
    }
    if (!missing.a.empty()) {
      Json none = Json::string("not drawn on iOS: " + [&] { std::string t; for (auto &m : missing.a) t += (t.empty() ? "" : ", ") + m.s; return t; }());
      add("filter", f, &none);
    }
  }
  if (auto re = react.get("elevation"); re && native.get("elevation")) {
    if (std::fabs(numOr(re, 0) - numOr(native.get("elevation"), 0)) > 0.5) add("elevation", re, native.get("elevation"));
  }

  // SVG: brushes, stroke width and opacities as declared vs as the native element holds them.
  if (auto rs = react.get("svg"); rs && native.get("svg")) {
    const Json &ns = *native.get("svg");
    for (const char *k : {"fill", "stroke"}) {
      auto a = rs->get(k), b = ns.get(k);
      if (!a || !b) continue;
      bool bothColors = a->isStr() && b->isStr() && a->s.size() == 9 && b->s.size() == 9 && a->s[0] == '#' && b->s[0] == '#';
      bool differ = bothColors ? colorDistance(a, b) > 2 : !(a->t == b->t && a->dump() == b->dump());
      if (differ) add(std::string("svg.") + k, a, b);
    }
    for (auto [k, tol] : {std::pair<const char *, double>{"strokeWidth", 0.5}, {"fillOpacity", 0.02}, {"strokeOpacity", 0.02}, {"opacity", 0.02},
                          {"strokeDashoffset", 0.5}}) {
      auto a = rs->get(k), b = ns.get(k);
      if (a && b && std::fabs(numOr(a, 0) - numOr(b, 0)) > tol) add(std::string("svg.") + k, a, b);
    }
    if (auto a = rs->get("strokeDasharray"), b = ns.get("strokeDasharray"); a && a->isArr()) {
      bool differ = !b || !b->isArr() || a->a.size() != b->a.size();
      for (size_t i = 0; !differ && i < a->a.size(); i++) differ = std::fabs(numOr(&a->a[i], 0) - numOr(&b->a[i], 0)) > 0.5;
      if (differ) add("svg.strokeDasharray", a, b);
    }
  }

  // Blend mode: both platforms report what they applied; "normal" when nothing is set.
  {
    auto rb = str(react.get("blendMode"));
    auto nb = str(native.get("blendMode"));
    std::string r = rb ? *rb : "normal", n = nb && *nb != "src-over" ? *nb : "normal";
    if (r != n) {
      Json rj = Json::string(r), nj = Json::string(n);
      add("blendMode", &rj, &nj);
    }
  }

  const Json *rt = react.get("text"), *nt = native.get("text");
  if (isText && rt && nt) {
    // While an empty input shows its placeholder, the drawn color is the placeholder color.
    auto sp = nt->get("showingPlaceholder");
    if (sp && sp->t == Json::T::Bool && sp->b) {
      if (auto c = rt->get("placeholderColor"); c && colorDistance(c, nt->get("color")) > 2) add("text.placeholderColor", c, nt->get("color"));
    } else if (auto c = rt->get("color"); c && colorDistance(c, nt->get("color")) > 2) {
      add("text.color", c, nt->get("color"));
    }
    for (auto [k, tol] : {std::pair<const char *, double>{"fontSize", 0.5}, {"lineHeight", 0.5}, {"letterSpacing", 0.1}}) {
      if (auto v = rt->get(k); v && std::fabs(numOr(v, 0) - numOr(nt->get(k), 0)) > tol) add(std::string("text.") + k, v, nt->get(k));
    }
    if (auto v = rt->get("fontWeight"); v && std::fabs(numOr(v, 400) - numOr(nt->get("fontWeight"), 400)) >= 100) add("text.fontWeight", v, nt->get("fontWeight"));
    for (const char *k : {"italic", "underline", "strikethrough"}) {
      if (auto v = rt->get(k); v && v->t == Json::T::Bool) {
        auto n = nt->get(k);
        bool nb = n && n->t == Json::T::Bool && n->b;
        if (v->b != nb) add(std::string("text.") + k, v, n);
      }
    }
    if (auto v = rt->get("align"); v && v->isStr() && (v->s == "left" || v->s == "center" || v->s == "right" || v->s == "justify")) {
      auto n = nt->get("align");
      if (!n || !n->isStr() || n->s != v->s) add("text.align", v, n);
    }
  }
  return diffs;
}

}  // namespace uitq
