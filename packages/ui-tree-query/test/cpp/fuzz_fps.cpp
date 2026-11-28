// libFuzzer target for the FPS recorder: the input is a program of vsync frames, pauses,
// refresh-rate changes and JSON commands. Any program must keep every reply a JSON object.
#include "Json.hpp"
#include "UiTreeQueryCore.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  UiTreeQueryFpsReset();
  double vsync = 1;
  double now = 1.7e12;
  size_t i = 0;
  auto take = [&](size_t n) {
    double v = 0;
    if (i + n <= size) std::memcpy(&v, data + i, n < sizeof v ? n : sizeof v);
    i += n;
    return v;
  };
  while (i < size) {
    uint8_t op = data[i++];
    switch (op % 6) {
      case 0: {  // a run of frames with a byte-sized gap
        int count = i < size ? data[i++] : 1;
        double gap = (i < size ? data[i++] : 16) / 1000.0;
        for (int k = 0; k < count; k++) {
          vsync += gap;
          now += gap * 1000;
          UiTreeQueryFpsFrame(vsync, now);
        }
        break;
      }
      case 1:  // raw doubles, including NaN, infinity and time going backwards
        UiTreeQueryFpsFrame(take(8), take(8));
        break;
      case 2:
        UiTreeQueryFpsSetRefreshRate(take(8));
        break;
      case 3:
        UiTreeQueryFpsPause();
        now += 60000 * (i < size ? data[i++] : 1);
        break;
      case 4: {  // a JSON command taken from the input up to the next 0x00
        std::string params;
        while (i < size && data[i] != 0) params.push_back(static_cast<char>(data[i++]));
        i++;
        char *out = UiTreeQueryFpsCommand(params.c_str(), now);
        uitq::Json reply = uitq::Json::parse(out ? out : "");
        UiTreeQueryFree(out);
        if (!reply.isObj()) __builtin_trap();
        break;
      }
      default: {
        UiTreeQueryFpsPurge(now + take(4));
        double fps = UiTreeQueryFpsCurrent();
        if (!(fps >= 0) || fps > 1e7) __builtin_trap();
        UiTreeQueryFpsNeedsFrames();
      }
    }
  }
  return 0;
}
