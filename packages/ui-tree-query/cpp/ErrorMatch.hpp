#pragma once

// Whether two error texts are one error reported twice: React Native's handler logs a thrown error
// with console.error too, as "<message>, js engine: hermes" or with a prefix such as
// "Uncaught Error: <message>". Pure (unit-tested).
#include <string>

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

} // namespace uitq
