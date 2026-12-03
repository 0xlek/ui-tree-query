// `uitq frames`: per-frame timing, recorded raw. The platform hands over one row per frame (iOS: the
// display link's timestamps; Android: FrameMetrics, the data behind `dumpsys gfxinfo`). Nothing is
// computed here: the dump returns the rows and the host's analyzer (FramesAnalyze.cpp) judges them.
#include "Json.hpp"
#include "UiTreeQueryCore.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

using uitq::Json;

namespace {

constexpr double kKeepAfterStopMs = 30 * 60 * 1000.0;
constexpr double kMaxRecordingMs = 10 * 60 * 1000.0;
constexpr size_t kMaxRecordings = 10;
constexpr size_t kMaxFrames = 30000;  // about 4 minutes at 120 Hz
constexpr int kMaxValues = 14;
constexpr int kLost = kMaxValues;  // per row, not dumped: reports Android lost just before it

// Row layouts, by kind. Times are the platform's monotonic clock (iOS seconds, Android nanoseconds).
const char *const kIosFields[] = {"vsync", "target", "resumed"};  // resumed: first callback after the background
const char *const kAndroidFields[] = {"intendedVsync", "vsync", "total", "deadline", "delay", "input", "animation",
                                      "layout", "draw", "sync", "commands", "swap", "gpu", "firstDraw"};

struct Recording {
  std::string id;
  int kind = 0;  // 0 until the first frame
  double startedAt = 0, stoppedAt = 0;  // epoch ms
  double startMono = 0;                 // seconds
  double offsetMs = 0;                  // epoch ms - monotonic ms, read together at the start
  double refreshHz = 60;                // the display's rate at the start
  std::string stopReason;
  long lostReports = 0;
  bool truncated = false;
  double truncatedAt = 0;               // monotonic s of the first frame left out by the cap
  std::vector<std::array<double, kMaxValues + 1>> rows;
  bool running() const { return stoppedAt == 0; }
};

struct State {
  std::mutex mutex;
  std::vector<Recording> recordings;
  double refreshHz = 60;
  long nextId = 1;
  bool anyRunning = false;
};

State &state() {
  static State s;
  return s;
}

int fieldCount(int kind) { return kind == 1 ? 3 : kind == 2 ? kMaxValues : 0; }

template <typename Row>
double rowStartSeconds(int kind, const Row &r) { return kind == 2 ? r[0] / 1e9 : r[0]; }

void refreshRunning(State &s) {
  s.anyRunning = std::any_of(s.recordings.begin(), s.recordings.end(), [](const Recording &r) { return r.running(); });
}

void stop(Recording &r, double nowMs, const char *reason) {
  if (!r.running()) return;
  r.stoppedAt = nowMs;
  r.stopReason = reason;
}

void purge(State &s, double nowMs) {
  for (auto &r : s.recordings) {
    if (r.running() && nowMs - r.startedAt >= kMaxRecordingMs) stop(r, r.startedAt + kMaxRecordingMs, "max-duration");
  }
  s.recordings.erase(std::remove_if(s.recordings.begin(), s.recordings.end(),
                                    [&](const Recording &r) { return !r.running() && nowMs - r.stoppedAt >= kKeepAfterStopMs; }),
                     s.recordings.end());
  refreshRunning(s);
}

double round3(double v) { return std::round(v * 1000) / 1000; }

Json describe(const Recording &r, double nowMs, bool withRows) {
  Json j = Json::object();
  j.set("id", Json::string(r.id));
  j.set("status", Json::string(r.running() ? "recording" : "stopped"));
  if (!r.stopReason.empty()) j.set("stopReason", Json::string(r.stopReason));
  j.set("startedAt", Json::number(r.startedAt));
  if (!r.running()) {
    j.set("stoppedAt", Json::number(r.stoppedAt));
    j.set("expiresAt", Json::number(r.stoppedAt + kKeepAfterStopMs));
  }
  j.set("durationMs", Json::number(std::max(0.0, (r.running() ? nowMs : r.stoppedAt) - r.startedAt)));
  j.set("refreshHz", Json::number(r.refreshHz));
  j.set("source", Json::string(r.kind == 1 ? "ios-displaylink" : r.kind == 2 ? "android-framemetrics" : "none"));
  j.set("frameCount", Json::number(double(r.rows.size())));
  if (r.lostReports) j.set("lostReports", Json::number(double(r.lostReports)));
  if (r.truncated) j.set("truncated", Json::boolean(true));
  if (!withRows) return j;
  // Monotonic → epoch ms with the offset of the start: a wall clock change later does not move the rows.
  double offsetMs = r.offsetMs;
  Json fields = Json::array();
  int n = fieldCount(r.kind);
  const char *const *names = r.kind == 1 ? kIosFields : kAndroidFields;
  for (int i = 0; i < n; i++) fields.push(Json::string(names[i]));
  j.set("fields", std::move(fields));
  Json rows = Json::array();
  for (auto &row : r.rows) {
    Json a = Json::array();
    for (int i = 0; i < n; i++) {
      double v = row[i];
      if (r.kind == 1) v = i < 2 ? round3(v * 1000 + offsetMs) : v;         // times → epoch ms
      else if (i < 2) v = round3(v / 1e6 + offsetMs);                         // times → epoch ms
      else if (i < 13) v = round3(v / 1e6);                                   // durations → ms
      a.push(Json::number(v));
    }
    rows.push(std::move(a));
  }
  j.set("frames", std::move(rows));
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

Json command(State &s, const Json &params, double nowMs, double nowMono) {
  purge(s, nowMs);
  auto actionJ = params.get("action");
  std::string action = actionJ && actionJ->isStr() ? actionJ->s : "status";
  if (action == "status" || action == "list") {
    Json j = Json::object();
    Json list = Json::array();
    for (auto &r : s.recordings) list.push(describe(r, nowMs, false));
    j.set("recordings", std::move(list));
    j.set("refreshHz", Json::number(s.refreshHz));
    return j;
  }
  if (action == "start") {
    if (s.recordings.size() >= kMaxRecordings) {
      auto it = std::find_if(s.recordings.begin(), s.recordings.end(), [](const Recording &r) { return !r.running(); });
      if (it == s.recordings.end()) return error("too many recordings are running");
      s.recordings.erase(it);
    }
    Json others = Json::array();
    for (auto &o : s.recordings) {
      if (o.running()) others.push(Json::string(o.id));
    }
    Recording r;
    r.id = "frames-" + std::to_string(s.nextId++);
    r.startedAt = nowMs;
    r.startMono = nowMono;
    r.offsetMs = nowMs - nowMono * 1000;
    r.refreshHz = s.refreshHz;
    s.recordings.push_back(std::move(r));
    refreshRunning(s);
    Json j = Json::object();
    j.set("recording", describe(s.recordings.back(), nowMs, false));
    if (!others.a.empty()) j.set("alsoRunning", std::move(others));
    return j;
  }
  if (action == "stop" || action == "read") {
    Recording *r = find(s, params.get("id"), action == "stop");
    if (!r) return error(action == "stop" ? "no running frames recording" : "no such recording (stopped recordings are kept for 30 minutes)");
    if (action == "stop") {
      // untilMono: when the stop was asked. Android delivers a frame's metrics a little after it was
      // drawn, so it stops a moment later; rows that began after the ask are not part of the window.
      double stopAt = nowMs;
      if (auto u = params.get("untilMono"); u && u->isNum() && std::isfinite(u->n) && u->n <= nowMono && u->n >= r->startMono) {
        double until = u->n;
        // What began after the ask is not part of the window: its rows, the reports lost with them,
        // and the cap when only such frames were left out.
        r->rows.erase(std::remove_if(r->rows.begin(), r->rows.end(), [&](const std::array<double, kMaxValues + 1> &row) {
                        if (rowStartSeconds(r->kind, row) <= until) return false;
                        r->lostReports -= long(row[kLost]);
                        return true;
                      }),
                      r->rows.end());
        if (r->truncated && r->truncatedAt > until) r->truncated = false;
        stopAt = nowMs - (nowMono - until) * 1000;
      }
      stop(*r, stopAt, "stopped");
    }
    refreshRunning(s);
    Json j = Json::object();
    j.set("recording", describe(*r, nowMs, true));
    return j;
  }
  return error("unknown action \"" + action + "\"");
}

}  // namespace

extern "C" int UiTreeQueryFramesRunning(void) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  return s.anyRunning ? 1 : 0;
}

extern "C" void UiTreeQueryFramesAdd(int kind, const double *values, int count, int lostReports) {
  if (!values || fieldCount(kind) == 0 || count != fieldCount(kind)) return;
  std::array<double, kMaxValues + 1> row{};
  for (int i = 0; i < count; i++) {
    if (!std::isfinite(values[i])) return;
    row[i] = values[i];
  }
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (!s.anyRunning) return;
  double start = rowStartSeconds(kind, row);
  for (auto &r : s.recordings) {
    if (!r.running() || start < r.startMono) continue;
    if (start - r.startMono >= kMaxRecordingMs / 1000) {
      stop(r, r.startedAt + kMaxRecordingMs, "max-duration");
      continue;
    }
    if (r.kind == 0) r.kind = kind;
    if (r.kind != kind) continue;
    if (r.rows.size() >= kMaxFrames) {
      if (!r.truncated) r.truncatedAt = start;
      r.truncated = true;
      continue;
    }
    r.lostReports += std::max(0, lostReports);
    row[kLost] = std::max(0, lostReports);
    r.rows.push_back(row);
  }
  refreshRunning(s);
}

extern "C" void UiTreeQueryFramesSetRefreshRate(double hz) {
  if (!std::isfinite(hz) || hz < 1 || hz > 1000) return;
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.refreshHz = hz;
}

extern "C" int UiTreeQueryFramesPurge(double nowEpochMs) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (std::isfinite(nowEpochMs)) purge(s, nowEpochMs);
  return int(s.recordings.size());
}

extern "C" char *UiTreeQueryFramesCommand(const char *params, double nowEpochMs, double nowMonoSeconds) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  Json p = Json::parse(params ? params : "{}");
  Json out = command(s, p.isObj() ? p : Json::object(), std::isfinite(nowEpochMs) ? nowEpochMs : 0,
                     std::isfinite(nowMonoSeconds) ? nowMonoSeconds : 0);
  std::string text = out.dump();
  char *buf = static_cast<char *>(std::malloc(text.size() + 1));
  if (buf) std::memcpy(buf, text.c_str(), text.size() + 1);
  return buf;
}

extern "C" void UiTreeQueryFramesReset(void) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.recordings.clear();
  s.refreshHz = 60;
  s.nextId = 1;
  s.anyRunning = false;
}
