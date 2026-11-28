// libFuzzer target for the whole C API. The input is split on 0x01 into
// cmd, params, native snapshot, React dump and error; any split must produce a JSON object.
#include "Json.hpp"
#include "UiTreeQueryCore.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  std::vector<std::string> parts(1);
  for (size_t i = 0; i < size; i++) {
    if (data[i] == 0x01 && parts.size() < 5) parts.emplace_back();
    else parts.back().push_back(static_cast<char>(data[i]));
  }
  parts.resize(5);
  static const char *const kCommands[] = {"measure", "tree", "fits", "squeezed"};
  // A short first part selects a real command so most executions reach the deep code paths.
  const std::string cmd = parts[0].size() <= 1 ? kCommands[parts[0].empty() ? 0 : uint8_t(parts[0][0]) % 4] : parts[0];
  char *out = UiTreeQueryBuild(cmd.c_str(), parts[1].c_str(), parts[2].c_str(), parts[3].c_str(), parts[4].c_str());
  if (!out) __builtin_trap();
  uitq::Json result = uitq::Json::parse(out);
  UiTreeQueryFree(out);
  if (!result.isObj()) __builtin_trap();
  return 0;
}
