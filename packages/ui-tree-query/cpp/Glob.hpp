#pragma once

#include <string>

namespace uitq {

/// Test id globs, the same everywhere (queries, trace watches, the CLI): exact and case-sensitive,
/// `*` matches any run of characters and `?` exactly one character (one UTF-8 code point).
inline bool globMatch(const std::string &pattern, const std::string &s) {
  auto step = [](const std::string &t, size_t i) {
    unsigned char c = (unsigned char)t[i];
    size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
    return i + n > t.size() ? t.size() : i + n;
  };
  size_t p = 0, i = 0, star = std::string::npos, mark = 0;
  while (i < s.size()) {
    if (p < pattern.size() && pattern[p] == '*') {
      star = p++;
      mark = i;
    } else if (p < pattern.size() && pattern[p] == '?') {
      p++;
      i = step(s, i);
    } else if (p < pattern.size() && pattern[p] == s[i]) {
      p++;
      i++;
    } else if (star != std::string::npos) {
      p = star + 1;
      mark = step(s, mark);
      i = mark;
    } else {
      return false;
    }
  }
  while (p < pattern.size() && pattern[p] == '*') p++;
  return p == pattern.size();
}

} // namespace uitq
