// FPS measurement and recording, shared by iOS and Android. The platform feeds one call per
// hardware vsync (CADisplayLink / Choreographer timestamps) from the main thread; everything
// else — the live value, dropped frames, sampled recordings and their expiry — lives here.
#include "Json.hpp"
#include "Trace.hpp"
#include "UiTreeQueryCore.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

using uitq::Json;

namespace {

constexpr double kKeepAfterStopMs = 30 * 60 * 1000.0;
constexpr double kMaxRecordingMs = 30 * 60 * 1000.0;
constexpr size_t kMaxRecordings = 20;
constexpr size_t kMaxSamples = 20000;
constexpr double kMinFrameInterval = 0.0005;

struct Sample {
  double t;       // epoch ms at the end of the interval
  double fps;     // frames per second over the interval, from vsync timestamps
  long frames;    // frames delivered in the interval
  long dropped;   // vsyncs missed in the interval
};

struct Recording {
  std::string id;
  double intervalMs = 1000;
  double startedAt = 0;  // epoch ms
  double stoppedAt = 0;  // epoch ms, 0 while running
  std::string stopReason;
  long frames = 0;
  long dropped = 0;
  double firstVsync = -1;
  double lastVsync = -1;
  double windowStartVsync = -1;
  double windowStartMs = 0;
  long windowFrames = 0;
  long windowDropped = 0;
  std::vector<Sample> samples;

  bool running() const { return stoppedAt == 0; }
};

struct State {
  std::mutex mutex;
  double refreshHz = 60;
  double lastVsync = -1;
  std::deque<double> recent;  // vsync timestamps (s) of the last second
  std::vector<Recording> recordings;
  long nextId = 1;
};

State &state() {
  static State s;
  return s;
}


double round1(double v) { return std::round(v * 10) / 10; }

// Frames per second over a span of vsync timestamps: (frames - 1) / elapsed.
double currentFps(const State &s) {
  if (s.recent.size() < 2) return 0;
  double span = s.recent.back() - s.recent.front();
  return span > 0 ? (double(s.recent.size()) - 1) / span : 0;
}

void closeWindow(Recording &r, double vsync, double nowMs) {
  if (r.windowFrames == 0 || r.windowStartVsync < 0) return;
  double span = vsync - r.windowStartVsync;
  double fps = span > 0 ? double(r.windowFrames) / span : 0;
  if (r.samples.size() < kMaxSamples) r.samples.push_back({nowMs, round1(fps), r.windowFrames, r.windowDropped});
  r.windowFrames = 0;
  r.windowDropped = 0;
  r.windowStartVsync = vsync;
  r.windowStartMs = nowMs;
}

void stop(Recording &r, double nowMs, const char *reason) {
  if (!r.running()) return;
  closeWindow(r, r.lastVsync, nowMs);
  r.stoppedAt = nowMs;
  r.stopReason = reason;
}

void purge(State &s, double nowMs) {
  for (auto &r : s.recordings) {
    if (r.running() && nowMs - r.startedAt >= kMaxRecordingMs) stop(r, nowMs, "max-duration");
  }
  s.recordings.erase(std::remove_if(s.recordings.begin(), s.recordings.end(),
                                    [&](const Recording &r) { return !r.running() && nowMs - r.stoppedAt >= kKeepAfterStopMs; }),
                     s.recordings.end());
}

Json summary(const Recording &r, double nowMs) {
  Json j = Json::object();
  j.set("id", Json::string(r.id));
  j.set("status", Json::string(r.running() ? "recording" : "stopped"));
  if (!r.stopReason.empty()) j.set("stopReason", Json::string(r.stopReason));
  j.set("intervalMs", Json::number(r.intervalMs));
  j.set("startedAt", Json::number(r.startedAt));
  if (!r.running()) {
    j.set("stoppedAt", Json::number(r.stoppedAt));
    j.set("expiresAt", Json::number(r.stoppedAt + kKeepAfterStopMs));
  }
  double end = r.running() ? nowMs : r.stoppedAt;
  j.set("durationMs", Json::number(std::max(0.0, end - r.startedAt)));
  j.set("frames", Json::number(double(r.frames)));
  j.set("dropped", Json::number(double(r.dropped)));
  double span = r.lastVsync - r.firstVsync;
  j.set("avgFps", Json::number(span > 0 && r.frames > 1 ? round1(double(r.frames - 1) / span) : 0));
  if (!r.samples.empty()) {
    std::vector<double> values;
    values.reserve(r.samples.size());
    for (auto &x : r.samples) values.push_back(x.fps);
    std::sort(values.begin(), values.end());
    j.set("minFps", Json::number(values.front()));
    j.set("maxFps", Json::number(values.back()));
    // Mean of the slowest 1% of samples (at least one): the usual "1% low".
    size_t n = std::max<size_t>(1, values.size() / 100);
    double sum = 0;
    for (size_t i = 0; i < n; i++) sum += values[i];
    j.set("low1Fps", Json::number(round1(sum / double(n))));
  }
  j.set("sampleCount", Json::number(double(r.samples.size())));
  return j;
}

Json full(const Recording &r, double nowMs) {
  Json j = summary(r, nowMs);
  Json samples = Json::array();
  for (auto &x : r.samples) {
    Json s = Json::object();
    s.set("t", Json::number(x.t));
    s.set("fps", Json::number(x.fps));
    s.set("frames", Json::number(double(x.frames)));
    s.set("dropped", Json::number(double(x.dropped)));
    samples.push(std::move(s));
  }
  j.set("samples", std::move(samples));
  return j;
}

Recording *find(State &s, const Json *idJ, bool preferRunning) {
  if (idJ && idJ->isStr()) {
    for (auto &r : s.recordings) {
      if (r.id == idJ->s) return &r;
    }
    return nullptr;
  }
  for (auto it = s.recordings.rbegin(); it != s.recordings.rend(); ++it) {
    if (!preferRunning || it->running()) return &*it;
  }
  return nullptr;
}

Json error(const std::string &message) {
  Json j = Json::object();
  j.set("error", Json::string(message));
  return j;
}

Json status(State &s, double nowMs) {
  Json j = Json::object();
  j.set("fps", Json::number(round1(currentFps(s))));
  j.set("refreshRate", Json::number(round1(s.refreshHz)));
  Json list = Json::array();
  for (auto &r : s.recordings) list.push(summary(r, nowMs));
  j.set("recordings", std::move(list));
  return j;
}

Json command(State &s, const Json &params, double nowMs) {
  purge(s, nowMs);
  auto actionJ = params.get("action");
  std::string action = actionJ && actionJ->isStr() ? actionJ->s : "status";
  if (action == "status" || action == "show" || action == "hide" || action == "list") return status(s, nowMs);
  if (action == "start") {
    double interval = 1000;
    if (auto i = params.get("interval"); i && i->isNum() && std::isfinite(i->n)) interval = std::min(std::max(i->n, 50.0), 10000.0);
    if (s.recordings.size() >= kMaxRecordings) {
      // Make room by dropping the oldest stopped recording; refuse when every slot is still recording.
      auto it = std::find_if(s.recordings.begin(), s.recordings.end(), [](const Recording &r) { return !r.running(); });
      if (it == s.recordings.end()) return error("too many recordings are running");
      s.recordings.erase(it);
    }
    Recording r;
    r.id = "fps-" + std::to_string(s.nextId++);
    r.intervalMs = interval;
    r.startedAt = nowMs;
    r.windowStartMs = nowMs;
    s.recordings.push_back(r);
    Json j = Json::object();
    j.set("recording", summary(s.recordings.back(), nowMs));
    return j;
  }
  if (action == "stop" || action == "read") {
    Recording *r = find(s, params.get("id"), action == "stop");
    if (!r) return error(action == "stop" ? "no running recording" : "no such recording (stopped recordings are kept for 30 minutes)");
    if (action == "stop") stop(*r, nowMs, "stopped");
    Json j = Json::object();
    j.set("recording", full(*r, nowMs));
    return j;
  }
  return error("unknown action \"" + action + "\"");
}

char *copy(const std::string &s) {
  char *buf = static_cast<char *>(std::malloc(s.size() + 1));
  if (buf) std::memcpy(buf, s.c_str(), s.size() + 1);
  return buf;
}

} // namespace

extern "C" void UiTreeQueryFpsFrame(double vsyncSeconds, double nowEpochMs) {
  // Vsync timestamps are monotonic time since boot; negative values are invalid (and -1 is a sentinel below).
  if (!std::isfinite(vsyncSeconds) || !std::isfinite(nowEpochMs) || vsyncSeconds < 0) return;
  uitq::trace::onVsync(vsyncSeconds);
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  // Out-of-order or repeated timestamps (e.g. after the link restarts) start a fresh window.
  if (s.lastVsync >= 0 && vsyncSeconds <= s.lastVsync) {
    s.recent.clear();
    s.lastVsync = -1;
  }
  // No display refreshes faster than 2000 Hz; closer timestamps are duplicates, not frames.
  if (s.lastVsync >= 0 && vsyncSeconds - s.lastVsync < kMinFrameInterval) return;
  long missed = 0;
  if (s.lastVsync >= 0) {
    double expected = 1.0 / std::max(1.0, s.refreshHz);
    double gap = vsyncSeconds - s.lastVsync;
    // A gap of 2.0 intervals means one vsync passed without a frame; allow 0.5 interval of jitter.
    if (gap > 1.5 * expected) missed = std::lround(std::min(gap / expected, 1e6)) - 1;
  }
  bool resumed = s.lastVsync < 0;
  s.lastVsync = vsyncSeconds;
  s.recent.push_back(vsyncSeconds);
  while (!s.recent.empty() && s.recent.front() < vsyncSeconds - 1.0) s.recent.pop_front();

  for (auto &r : s.recordings) {
    if (!r.running()) continue;
    if (r.firstVsync < 0) r.firstVsync = vsyncSeconds;
    r.frames++;
    r.lastVsync = vsyncSeconds;
    if (r.windowStartVsync < 0 || resumed) {
      // The frame that opens a window is its boundary: N frames after it span N intervals.
      r.windowStartVsync = vsyncSeconds;
      r.windowFrames = 0;
      r.windowDropped = 0;
      continue;
    }
    r.windowFrames++;
    if (!resumed) {
      r.dropped += missed;
      r.windowDropped += missed;
    }
    r.lastVsync = vsyncSeconds;
    if (nowEpochMs - r.windowStartMs >= r.intervalMs) closeWindow(r, vsyncSeconds, nowEpochMs);
    if (nowEpochMs - r.startedAt >= kMaxRecordingMs) stop(r, nowEpochMs, "max-duration");
  }
}

extern "C" void UiTreeQueryFpsSetRefreshRate(double hz) {
  if (!std::isfinite(hz) || hz < 1 || hz > 1000) return;
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.refreshHz = hz;
  uitq::trace::setRefreshHz(hz);
}

extern "C" double UiTreeQueryFpsCurrent(void) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  return round1(currentFps(s));
}

extern "C" int UiTreeQueryFpsNeedsFrames(void) {
  if (uitq::trace::needsFrames() || UiTreeQueryFramesRunning()) return 1;
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  for (auto &r : s.recordings) {
    if (r.running()) return 1;
  }
  return 0;
}

extern "C" int UiTreeQueryFpsPurge(double nowEpochMs) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (std::isfinite(nowEpochMs)) purge(s, nowEpochMs);
  return int(s.recordings.size());
}

extern "C" void UiTreeQueryFpsPause(void) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.lastVsync = -1;
  s.recent.clear();
}

extern "C" char *UiTreeQueryFpsCommand(const char *params, double nowEpochMs) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  Json p = Json::parse(params ? params : "{}");
  Json out = command(s, p.isObj() ? p : Json::object(), std::isfinite(nowEpochMs) ? nowEpochMs : 0);
  return copy(out.dump());
}

extern "C" void UiTreeQueryFpsReset(void) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.recordings.clear();
  s.recent.clear();
  s.lastVsync = -1;
  s.refreshHz = 60;
  s.nextId = 1;
}
