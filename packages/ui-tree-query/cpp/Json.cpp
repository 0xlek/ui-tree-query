#include "Json.hpp"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace uitq {

namespace {

constexpr int kMaxDepth = 1024;

// strtod and snprintf follow the C locale, which a host app may change (e.g. "1,5" in de_DE).
char localeDecimalPoint() {
  const lconv *lc = std::localeconv();
  return lc && lc->decimal_point && lc->decimal_point[0] ? lc->decimal_point[0] : '.';
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

struct Parser {
  const std::string &src;
  size_t i = 0;
  bool ok = true;

  void ws() {
    while (i < src.size() && (src[i] == ' ' || src[i] == '\n' || src[i] == '\r' || src[i] == '\t')) i++;
  }

  bool lit(const char *w) {
    size_t k = 0;
    while (w[k]) {
      if (i + k >= src.size() || src[i + k] != w[k]) return false;
      k++;
    }
    i += k;
    return true;
  }

  static void utf8(std::string &out, unsigned cp) {
    if (cp < 0x80) {
      out += char(cp);
    } else if (cp < 0x800) {
      out += char(0xC0 | (cp >> 6));
      out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += char(0xE0 | (cp >> 12));
      out += char(0x80 | ((cp >> 6) & 0x3F));
      out += char(0x80 | (cp & 0x3F));
    } else {
      out += char(0xF0 | (cp >> 18));
      out += char(0x80 | ((cp >> 12) & 0x3F));
      out += char(0x80 | ((cp >> 6) & 0x3F));
      out += char(0x80 | (cp & 0x3F));
    }
  }

  unsigned hex4() {
    if (i + 4 > src.size()) { ok = false; return 0; }
    unsigned v = 0;
    for (int k = 0; k < 4; k++) {
      int h = hexValue(src[i + k]);
      if (h < 0) { ok = false; return 0; }
      v = (v << 4) | unsigned(h);
    }
    i += 4;
    return v;
  }

  std::string str() {
    std::string out;
    i++;
    while (i < src.size() && src[i] != '"') {
      char c = src[i++];
      if (c != '\\') { out += c; continue; }
      if (i >= src.size()) break;
      char e = src[i++];
      switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'u': {
          unsigned cp = hex4();
          if (!ok) return out;
          if (cp >= 0xD800 && cp < 0xDC00) {
            // A high surrogate must be followed by a low one; anything else becomes U+FFFD.
            if (i + 5 < src.size() && src[i] == '\\' && src[i + 1] == 'u') {
              size_t save = i;
              i += 2;
              unsigned lo = hex4();
              if (ok && lo >= 0xDC00 && lo < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
              } else {
                ok = true;
                i = save;
                cp = 0xFFFD;
              }
            } else {
              cp = 0xFFFD;
            }
          } else if (cp >= 0xDC00 && cp < 0xE000) {
            cp = 0xFFFD;
          }
          utf8(out, cp);
          break;
        }
        case '"': case '\\': case '/': out += e; break;
        default: ok = false; return out;
      }
    }
    if (i >= src.size()) ok = false;
    i++;
    return out;
  }

  Json number() {
    size_t start = i;
    if (i < src.size() && src[i] == '-') i++;
    if (i >= src.size() || !isDigit(src[i])) { ok = false; return {}; }
    if (src[i] == '0') i++;
    else while (i < src.size() && isDigit(src[i])) i++;
    if (i < src.size() && src[i] == '.') {
      i++;
      if (i >= src.size() || !isDigit(src[i])) { ok = false; return {}; }
      while (i < src.size() && isDigit(src[i])) i++;
    }
    if (i < src.size() && (src[i] == 'e' || src[i] == 'E')) {
      i++;
      if (i < src.size() && (src[i] == '+' || src[i] == '-')) i++;
      if (i >= src.size() || !isDigit(src[i])) { ok = false; return {}; }
      while (i < src.size() && isDigit(src[i])) i++;
    }
    std::string token = src.substr(start, i - start);
    char dp = localeDecimalPoint();
    if (dp != '.') {
      for (char &c : token) if (c == '.') c = dp;
    }
    double v = std::strtod(token.c_str(), nullptr);
    // Out-of-range literals clamp instead of becoming infinity, which JSON cannot represent.
    if (std::isinf(v)) v = v > 0 ? std::numeric_limits<double>::max() : -std::numeric_limits<double>::max();
    return Json::number(v);
  }

  Json value(int depth) {
    ws();
    if (i >= src.size() || depth > kMaxDepth) { ok = false; return {}; }
    char c = src[i];
    if (c == '{') {
      Json j = Json::object();
      i++;
      ws();
      if (i < src.size() && src[i] == '}') { i++; return j; }
      while (ok) {
        ws();
        if (i >= src.size() || src[i] != '"') { ok = false; break; }
        std::string k = str();
        ws();
        if (i >= src.size() || src[i] != ':') { ok = false; break; }
        i++;
        j.o.emplace_back(std::move(k), value(depth + 1));
        ws();
        if (i < src.size() && src[i] == ',') { i++; continue; }
        if (i < src.size() && src[i] == '}') { i++; break; }
        ok = false;
      }
      return j;
    }
    if (c == '[') {
      Json j = Json::array();
      i++;
      ws();
      if (i < src.size() && src[i] == ']') { i++; return j; }
      while (ok) {
        j.a.push_back(value(depth + 1));
        ws();
        if (i < src.size() && src[i] == ',') { i++; continue; }
        if (i < src.size() && src[i] == ']') { i++; break; }
        ok = false;
      }
      return j;
    }
    if (c == '"') return Json::string(str());
    if (lit("true")) return Json::boolean(true);
    if (lit("false")) return Json::boolean(false);
    if (lit("null")) return {};
    return number();
  }
};

void escape(std::string &out, const std::string &s) {
  out += '"';
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof buf, "\\u%04x", c);
          out += buf;
        } else {
          out += char(c);
        }
    }
  }
  out += '"';
}

void write(std::string &out, const Json &j) {
  switch (j.t) {
    case Json::T::Null: out += "null"; break;
    case Json::T::Bool: out += j.b ? "true" : "false"; break;
    case Json::T::Num: {
      if (!std::isfinite(j.n)) { out += "null"; break; }
      // Shortest of %.15g / %.17g that reads back exactly; otherwise values near the double range
      // (e.g. the clamped maximum) print slightly too large and other parsers read them as infinity.
      char buf[40];
      char dp = localeDecimalPoint();
      if (j.n == std::floor(j.n) && std::fabs(j.n) < 1e15) {
        std::snprintf(buf, sizeof buf, "%.0f", j.n);
      } else {
        std::snprintf(buf, sizeof buf, "%.15g", j.n);
        if (std::strtod(buf, nullptr) != j.n) std::snprintf(buf, sizeof buf, "%.17g", j.n);
      }
      for (char *c = buf; *c; c++) if (*c == dp) *c = '.';
      out += buf;
      break;
    }
    case Json::T::Str: escape(out, j.s); break;
    case Json::T::Arr:
      out += '[';
      for (size_t k = 0; k < j.a.size(); k++) {
        if (k) out += ',';
        write(out, j.a[k]);
      }
      out += ']';
      break;
    case Json::T::Obj:
      out += '{';
      for (size_t k = 0; k < j.o.size(); k++) {
        if (k) out += ',';
        escape(out, j.o[k].first);
        out += ':';
        write(out, j.o[k].second);
      }
      out += '}';
      break;
  }
}

} // namespace

Json Json::parse(const std::string &text) {
  Parser p{text};
  Json j = p.value(0);
  p.ws();
  return p.ok && p.i == text.size() ? j : Json{};
}

Json Json::number(double v) { Json j; j.t = T::Num; j.n = v; return j; }
Json Json::string(std::string v) { Json j; j.t = T::Str; j.s = std::move(v); return j; }
Json Json::boolean(bool v) { Json j; j.t = T::Bool; j.b = v; return j; }
Json Json::array() { Json j; j.t = T::Arr; return j; }
Json Json::object() { Json j; j.t = T::Obj; return j; }

std::string Json::dump() const {
  std::string out;
  write(out, *this);
  return out;
}

// Duplicate keys resolve to the last occurrence, as in JSON.parse.
const Json *Json::get(const std::string &key) const {
  if (t != T::Obj) return nullptr;
  for (auto it = o.rbegin(); it != o.rend(); ++it) {
    if (it->first == key) return &it->second;
  }
  return nullptr;
}

Json &Json::set(const std::string &key, Json value) {
  if (t != T::Obj) { *this = object(); }
  for (auto it = o.rbegin(); it != o.rend(); ++it) {
    if (it->first == key) {
      it->second = std::move(value);
      return it->second;
    }
  }
  o.emplace_back(key, std::move(value));
  return o.back().second;
}

} // namespace uitq
