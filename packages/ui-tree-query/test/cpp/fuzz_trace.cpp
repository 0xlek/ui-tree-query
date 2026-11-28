// libFuzzer target for the trace recorder: the input is a program of commands (start/stop/dump/
// watch with fuzzed JSON), appends with fuzzed payloads, native samples and vsyncs. Every reply must
// be a JSON object, and analysis of whatever was recorded must not crash.
#include "Json.hpp"
#include "Trace.hpp"
#include "UiTreeQueryCore.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace tr = uitq::trace;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  tr::reset();
  size_t i = 0;
  auto byte = [&]() -> uint8_t { return i < size ? data[i++] : 0; };
  auto num = [&]() {
    double v = 0;
    if (i + sizeof v <= size) std::memcpy(&v, data + i, sizeof v);
    i += sizeof v;
    return v;
  };
  auto text = [&]() {
    size_t n = byte();
    std::string s(reinterpret_cast<const char *>(data + std::min(i, size)), std::min(n, size - std::min(i, size)));
    i += n;
    return s;
  };
  static const char *tags[] = {"a", "b", "anim"};
  double vsync = double(tr::nowNs()) / 1e9;
  while (i < size) {
    switch (byte() % 7) {
      case 0: {  // command with fuzzed JSON
        std::string json = text();
        char *out = UiTreeQueryTraceCommand(json.c_str(), 1.7e12);
        uitq::Json r = uitq::Json::parse(out ? out : "");
        if (!r.isObj()) std::abort();
        UiTreeQueryFree(out);
        break;
      }
      case 1: {  // start with fuzzed options
        uitq::Json opts = uitq::Json::parse(text());
        tr::start(tags[byte() % 3], opts.isObj() ? opts : uitq::Json::object());
        break;
      }
      case 2: {  // append a fuzzed payload
        int h = tr::find(tags[byte() % 3], 1);
        tr::Payload p;
        int n = byte() % 60;
        std::string keys[60], strs[60];
        for (int k = 0; k < n; k++) {
          keys[k] = text();
          uint32_t key = tr::intern(keys[k].data(), keys[k].size());
          switch (byte() % 4) {
            case 0: p.num(key, num()); break;
            case 1: p.boolean(key, byte() & 1); break;
            case 2: strs[k] = text(); p.string(key, strs[k].data(), strs[k].size()); break;
            default: p.null(key); break;
          }
        }
        std::string name = text();
        tr::append(h, tr::Kind(1 + byte() % 6), tr::intern(name.data(), name.size()), p);
        break;
      }
      case 3: {  // vsync
        vsync += (byte() + 1) / 1000.0;
        UiTreeQueryFpsFrame(vsync, 1.7e12 + vsync * 1000);
        break;
      }
      case 4: {  // resolve + sample a watched view
        std::string id = text();
        unsigned props = 0;
        int idx = UiTreeQueryTraceResolve(id.c_str(), &props);
        double v[tr::SCount];
        for (double &x : v) x = byte() % 5 == 0 ? NAN : num();
        UiTreeQueryTraceSample(byte() % 2 ? idx : int(byte()) - 2, v);
        break;
      }
      case 5: {  // native event with fuzzed JSON
        std::string name = text(), json = text();
        UiTreeQueryTraceNativeEvent(int(byte()) - 2, name.c_str(), json.c_str());
        break;
      }
      default: {  // dump everything recorded so far
        for (const char *t : tags) {
          std::string cmd = std::string(R"({"action":"dump","raw":true,"tag":")") + t + "\"}";
          char *out = UiTreeQueryTraceCommand(cmd.c_str(), 1.7e12);
          if (!uitq::Json::parse(out ? out : "").isObj()) std::abort();
          UiTreeQueryFree(out);
        }
      }
    }
  }
  return 0;
}
