#pragma once

// Animation / value trace recorder. The write path (append) is what instrumented app code and the
// native frame sampler call while the traced animation runs, so it does as little as possible:
// a clock read, one atomic add and a copy of raw values into preallocated slots. No locks, no heap
// allocation, no JSON, no analysis. Decoding and analysis happen only when a recording is dumped.

#include "Json.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace uitq::trace {

enum Kind : uint8_t { KMark = 1, KLog = 2, KStyle = 3, KInterp = 4, KSample = 5, KNative = 6 };
enum ThreadKind : uint8_t { TOther = 0, TJs = 1, TMain = 2 };
enum FieldType : uint8_t { FNone = 0, FNum = 1, FBool = 2, FStr = 3, FNull = 4 };

struct Field {
  uint32_t key = 0;   // interned key id
  uint8_t type = FNone;
  uint32_t strOff = 0; // FStr: offset into the recording's string arena
  uint32_t strLen = 0;
  double num = 0;      // FNum / FBool
};

/// Rendered-view sample layout written by the native sampler (NaN = not read).
enum SampleField : int {
  SX = 0, SY, SW, SH, SOpacity, STx, STy, SSx, SSy, SRot, SOx, SOy, SBgR, SBgG, SBgB, SBgA, SRadius, SHidden,
  SShadowOpacity, SShadowRadius, SElevation, SCount
};
/// Props a watch can ask for (bit masks over SampleField groups).
enum PropMask : uint32_t { PFrame = 1, POpacity = 2, PTransform = 4, PBackground = 8, PRadius = 16, PShadow = 32 };

// ---- write path -----------------------------------------------------------------------------

/// Monotonic nanoseconds in the same base as the platform's vsync timestamps.
int64_t nowNs();
/// Interns a key (lock-free after the first sighting of a key). 0 when the table is full.
uint32_t intern(const char *s, size_t n);
/// Handle of the running recording with this tag, or -1. Lock-free.
int find(const char *tag, size_t n);
/// Handles of running recordings that capture interpolations; returns the count (lock-free).
int interpTargets(int *out, int max);
/// True if any recording is running (cheap gate for instrumentation).
bool anyRunning();

/// Payload builder that lives on the caller's stack.
struct Payload {
  static constexpr int kMax = 48;
  Field f[kMax];
  int n = 0;
  // Strings are copied into each target recording's arena at append time.
  const char *str[kMax] = {};
  bool full() const { return n >= kMax; }
  void num(uint32_t key, double v) { if (!full()) { f[n] = Field{key, FNum, 0, 0, v}; str[n++] = nullptr; } }
  void boolean(uint32_t key, bool v) { if (!full()) { f[n] = Field{key, FBool, 0, 0, v ? 1.0 : 0.0}; str[n++] = nullptr; } }
  void null(uint32_t key) { if (!full()) { f[n] = Field{key, FNull, 0, 0, 0}; str[n++] = nullptr; } }
  void string(uint32_t key, const char *s, size_t len) {
    if (!full()) { f[n] = Field{key, FStr, 0, uint32_t(len), 0}; str[n++] = s; }
  }
};

/// Appends one entry. Returns false when the recording is not running or is full.
bool append(int handle, Kind kind, uint32_t name, const Payload &p);
/// Starts a recording from app code (same options as the `start` command, minus the tag). Returns the handle.
int start(const std::string &tag, const Json &opts);
void stop(const std::string &tag);  // empty tag stops all
/// Adds a native watch to a running recording.
void watch(int handle, const std::vector<std::string> &ids, uint32_t props);

// ---- frame clock (called by the FPS frame source) ---------------------------------------------

void onVsync(double vsyncSeconds);
bool needsFrames();
void setRefreshHz(double hz);

// ---- thread classification ----------------------------------------------------------------------

void setJsThread();
void setMainThread();
ThreadKind currentThread();

// ---- commands -----------------------------------------------------------------------------------

/// {action: start|stop|list|dump|clear|watch|status, ...}; returns the reply JSON.
Json command(const Json &params, double nowEpochMs);
void reset();

// ---- analysis (TraceAnalysis.cpp) ----------------------------------------------------------------

struct Value {
  uint8_t type = FNone;
  double num = 0;
  std::string str;
};

struct Event {
  double t = 0;  // ms since the recording started
  uint32_t frame = 0;
  uint8_t thread = TOther;
  uint8_t kind = 0;
  std::string name;
  std::vector<std::pair<std::string, Value>> fields;
  const Value *get(const std::string &key) const {
    for (auto &kv : fields) if (kv.first == key) return &kv.second;
    return nullptr;
  }
};

struct Decoded {
  std::string tag;
  double durationMs = 0;
  double refreshHz = 60;
  std::vector<double> vsyncMs;  // ms since start
  std::vector<Event> events;
  uint64_t lost = 0;
  double screenW = 0, screenH = 0;
  double pixel = 1.0 / 3;  // one device pixel in pt/dp (1 / screen scale)
  std::vector<std::string> watched;  // concrete testIDs sampled natively
};

/// Segments, frame pacing, interpolation and declared-vs-rendered findings for a decoded recording.
Json analyze(const Decoded &d);

const char *threadName(uint8_t t);
const char *kindName(uint8_t k);

} // namespace uitq::trace
