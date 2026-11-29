// Fuzzes gesture parsing and playback: any input must be rejected or played to the end without
// crashing, hanging or leaking.
#include "UiTreeQueryCore.h"

#include <cstddef>
#include <cstdint>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  std::string json(reinterpret_cast<const char *>(data), size);
  char *error = nullptr;
  void *g = UiTreeQueryGestureCreate(json.c_str(), &error);
  if (error) UiTreeQueryFree(error);
  if (!g) return 0;
  double end = UiTreeQueryGestureDuration(g);
  for (double t = 0; t <= end + 20; t += 16.7) UiTreeQueryFree(UiTreeQueryGestureStep(g, t));
  UiTreeQueryGestureFree(g);
  return 0;
}
