#pragma once

// Whether two error texts are one error reported twice: React Native's handler logs a thrown error
// with console.error too, as "<message>, js engine: hermes" or with a prefix such as
// "Uncaught Error: <message>". Pure (unit-tested).
#include <string>
#include <vector>

namespace uitq {

inline bool sameError(const std::string &a, const std::string &b) {
  if (a.empty() || b.empty()) return false;
  if (a == b) return true;
  const std::string &shorter = a.size() < b.size() ? a : b, &longer = a.size() < b.size() ? b : a;
  // React Native's echo of a thrown error, whatever its length.
  if (longer.find(shorter + ", js engine:") != std::string::npos) return true;
  // One inside the other, when long enough to be the same error (a short message like "1" or
  // "undefined" is inside many unrelated logs).
  return shorter.size() >= 12 && longer.find(shorter) != std::string::npos;
}

// console.error's arguments as the console prints them: a first string's %s, %d, %i, %f, %o and %O
// take the next arguments in turn, %c takes one and shows nothing (a style), %% is a percent sign;
// the arguments left over follow, separated by spaces (React's warnings are format strings).
inline std::string consoleText(const std::vector<std::string> &args) {
  if (args.empty()) return "";
  std::string out;
  size_t next = 1;
  const std::string &f = args[0];
  for (size_t i = 0; i < f.size(); i++) {
    if (f[i] != '%' || i + 1 >= f.size()) {
      out += f[i];
      continue;
    }
    char c = f[i + 1];
    if (c == '%') {
      out += '%';
      i++;
    } else if (c == 's' || c == 'd' || c == 'i' || c == 'f' || c == 'o' || c == 'O' || c == 'c') {
      if (next < args.size()) {
        if (c != 'c') out += args[next];
        next++;
      } else if (c != 'c') {
        out += f.substr(i, 2);
      }
      i++;
    } else {
      out += f[i];
    }
  }
  for (; next < args.size(); next++) {
    if (!args[next].empty()) out += (out.empty() ? "" : " ") + args[next];
  }
  return out;
}

// An error's text on one line: its lines joined, up to its stack (an indented line "in X" or "at X";
// a message line that starts with "at" or "in" is not indented).
inline std::string errorLine(const std::string &text) {
  std::string out;
  size_t at = 0;
  while (at <= text.size()) {
    size_t nl = text.find('\n', at);
    std::string line = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
    at = nl == std::string::npos ? text.size() + 1 : nl + 1;
    size_t b = line.find_first_not_of(" \t\r"), e = line.find_last_not_of(" \t\r");
    if (b == std::string::npos) continue;
    bool indented = b > 0;
    line = line.substr(b, e - b + 1);
    if (!out.empty() && indented && (line.rfind("in ", 0) == 0 || line.rfind("at ", 0) == 0)) break;
    out += (out.empty() ? "" : " ") + line;
  }
  return out;
}

} // namespace uitq
