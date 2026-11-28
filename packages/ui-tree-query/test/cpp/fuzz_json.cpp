// libFuzzer target: any byte string must parse without crashing, and every accepted
// document must survive dump -> parse -> dump unchanged.
#include "Json.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  std::string input(reinterpret_cast<const char *>(data), size);
  uitq::Json first = uitq::Json::parse(input);
  if (first.t == uitq::Json::T::Null) return 0;
  std::string once = first.dump();
  uitq::Json second = uitq::Json::parse(once);
  if (second.t != first.t) __builtin_trap();
  if (second.dump() != once) __builtin_trap();
  return 0;
}
