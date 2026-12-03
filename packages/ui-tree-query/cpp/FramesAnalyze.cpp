#include "FramesAnalyze.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace uitq::frames {

namespace {

// Android stages, by row index (Frames.cpp's kAndroidFields).
struct Stage {
  int index;
  const char *name;
};
constexpr Stage kStages[] = {{4, "delay"}, {5, "input"}, {6, "animation"}, {7, "layout"}, {8, "draw"},
                             {9, "sync"},  {10, "commands"}, {11, "swap"}, {12, "gpu"}};
constexpr double kStageShare = 0.25;  // a stage is named only when it holds this share of the frame

struct Frame {
  double at;      // ms from the recording's start
  double ms;      // frame time: iOS the interval; Android TOTAL_DURATION (intended vsync until done)
  double budget;  // ms the frame had
  double period;  // ms of one vsync
  int row;
};

double num(const Json *j, double fallback = 0) { return j && j->isNum() && std::isfinite(j->n) ? j->n : fallback; }

double round2(double v) { return std::round(v * 100) / 100; }

double percentile(const std::vector<double> &sorted, double p) {
  if (sorted.empty()) return 0;
  size_t rank = size_t(std::ceil(p * double(sorted.size())));
  return sorted[std::min(sorted.size() - 1, rank ? rank - 1 : 0)];
}

// Vsyncs the frame ran past. iOS: whole periods of the interval beyond the first. Android: periods
// past the deadline (a deadline can span several vsyncs).
int missedVsyncs(const Frame &f, bool ios) {
  if (f.budget <= 0 || f.period <= 0) return 1;
  int n = ios ? int(std::lround(f.ms / f.period)) - 1 : int(std::ceil((f.ms - f.budget) / f.period - 1e-9));
  return std::max(1, n);
}

}  // namespace

Json analyze(const Json &rec) {
  Json out = Json::object();
  out.set("ok", Json::boolean(true));
  if (auto id = rec.get("id"); id && id->isStr()) out.set("id", *id);
  std::string source = rec.get("source") && rec.get("source")->isStr() ? rec.get("source")->s : "none";
  out.set("source", Json::string(source));
  double refreshHz = num(rec.get("refreshHz"), 60);
  if (refreshHz < 1) refreshHz = 60;
  double nominal = 1000 / refreshHz;
  double startedAt = num(rec.get("startedAt"));
  double durationMs = num(rec.get("durationMs"));
  bool truncated = rec.get("truncated") && rec.get("truncated")->t == Json::T::Bool && rec.get("truncated")->b;
  out.set("refreshHz", Json::number(refreshHz));
  out.set("durationMs", Json::number(durationMs));
  bool ios = source == "ios-displaylink";
  const Json *rowsJ = rec.get("frames");
  std::vector<const std::vector<Json> *> rows;
  if (rowsJ && rowsJ->isArr()) {
    for (auto &r : rowsJ->a) {
      if (r.isArr() && r.a.size() >= (ios ? 2u : 14u)) rows.push_back(&r.a);
    }
  }

  std::vector<Frame> frames;
  int pauses = 0;
  if (ios) {
    // A frame is the time between two display link callbacks. Its budget is the vsync period, the
    // longer of the two callbacks' (targetTimestamp - timestamp): a rate change is not a missed frame.
    auto period = [&](size_t i) {
      double v = (*rows[i])[1].n - (*rows[i])[0].n;
      return v > 0.5 && v < 100 ? v : nominal;
    };
    bool inPause = false;
    for (size_t i = 1; i < rows.size(); i++) {
      double prev = (*rows[i - 1])[0].n, t = (*rows[i])[0].n;
      double interval = t - prev;
      // The first callback after the background ends a pause, not a frame. A long gap without it is the
      // main thread hanging in the foreground: a frame, however long. Consecutive marked rows (callbacks
      // while in the background, then the first one back) are one pause.
      if (rows[i]->size() > 2 && (*rows[i])[2].n == 1) {
        if (!inPause) pauses++;
        inPause = true;
        continue;
      }
      inPause = false;
      if (interval <= 0) continue;
      double budget = std::max(period(i - 1), period(i));
      frames.push_back({prev - startedAt, interval, budget, budget, int(i)});
    }
  } else if (source == "android-framemetrics") {
    for (size_t i = 0; i < rows.size(); i++) {
      auto &r = *rows[i];
      double total = r[2].n, deadline = r[3].n;
      if (!(total > 0)) continue;
      frames.push_back({r[0].n - startedAt, total, deadline > 0.5 && deadline < 1000 ? deadline : nominal, nominal, int(i)});
    }
  }

  out.set("frames", Json::number(double(frames.size())));
  if (pauses) out.set("pauses", Json::number(pauses));
  if (auto lost = rec.get("lostReports"); lost && lost->isNum()) out.set("lostReports", *lost);
  if (truncated) out.set("truncated", Json::boolean(true));
  if (frames.empty()) return out;

  std::vector<double> times, budgets;
  for (auto &f : frames) {
    times.push_back(f.ms);
    budgets.push_back(f.budget);
  }
  std::sort(budgets.begin(), budgets.end());
  auto pcts = [](std::vector<double> v) {
    std::sort(v.begin(), v.end());
    Json ms = Json::object();
    ms.set("p50", Json::number(round2(percentile(v, 0.5))));
    ms.set("p90", Json::number(round2(percentile(v, 0.9))));
    ms.set("p95", Json::number(round2(percentile(v, 0.95))));
    ms.set("p99", Json::number(round2(percentile(v, 0.99))));
    ms.set("max", Json::number(round2(v.back())));
    return ms;
  };
  out.set("frameMs", pcts(times));
  out.set("budgetMs", Json::number(round2(percentile(budgets, 0.5))));

  // iOS: janky once 1.5 periods or longer (a whole vsync missed; half a period is jitter).
  // Android: once over its deadline, as `dumpsys gfxinfo` counts janky frames.
  long janky = 0, missed = 0;
  double hitchMs = 0;
  std::vector<const Frame *> slow;
  for (auto &f : frames) {
    bool isJanky = ios ? f.ms > 1.5 * f.budget : f.ms > f.budget;
    if (!isJanky) continue;
    janky++;
    missed += missedVsyncs(f, ios);
    hitchMs += f.ms - f.budget;
    slow.push_back(&f);
  }
  out.set("janky", Json::number(double(janky)));
  out.set("jankyPct", Json::number(round2(100.0 * double(janky) / double(frames.size()))));
  out.set("missedVsyncs", Json::number(double(missed)));
  // Hitch time per second of the time frames were recorded: iOS without the pauses; Android over the
  // whole recording (it draws only when something changes), up to the last frame when truncated.
  double spanMs = 0;
  if (ios) {
    for (auto &f : frames) spanMs += f.ms;
  } else {
    if (truncated) {
      for (auto &f : frames) spanMs = std::max(spanMs, f.at + f.ms);  // rows of several windows interleave
    } else {
      spanMs = durationMs;
    }
  }
  out.set("hitchMsPerS", Json::number(round2(hitchMs / std::max(1.0, spanMs) * 1000)));

  bool gpuReported = false;
  if (!ios) {
    for (auto &f : frames) gpuReported = gpuReported || (*rows[size_t(f.row)])[12].n > 0;
    out.set("gpuReported", Json::boolean(gpuReported));
  }
  // The stage that holds a frame back, named only when it holds a fair share of the frame: stages that
  // do not explain the time (GPU time before Android 12, a stall outside the measured stages) name none.
  auto dominant = [&](const Frame &f) -> std::string {
    if (ios) return "";
    auto &r = *rows[size_t(f.row)];
    const Stage *best = nullptr;
    for (auto &s : kStages) {
      if (!best || r[size_t(s.index)].n > r[size_t(best->index)].n) best = &s;
    }
    return best && r[size_t(best->index)].n >= kStageShare * f.ms ? best->name : "";
  };

  if (!ios) {
    Json stages = Json::array();
    double bestJanky = -1, meanJankyMs = 0;
    std::string slowest;
    for (auto *f : slow) meanJankyMs += f->ms / double(slow.size());
    for (auto &s : kStages) {
      double all = 0, inJanky = 0;
      for (auto &f : frames) all += (*rows[size_t(f.row)])[size_t(s.index)].n;
      for (auto *f : slow) inJanky += (*rows[size_t(f->row)])[size_t(s.index)].n;
      Json st = Json::object();
      st.set("name", Json::string(s.name));
      st.set("meanMs", Json::number(round2(all / double(frames.size()))));
      if (!slow.empty()) {
        double mean = inJanky / double(slow.size());
        st.set("jankyMeanMs", Json::number(round2(mean)));
        if (mean > bestJanky) {
          bestJanky = mean;
          slowest = s.name;
        }
      }
      stages.push(std::move(st));
    }
    out.set("stages", std::move(stages));
    if (!slowest.empty()) {
      if (bestJanky >= kStageShare * meanJankyMs) out.set("slowestStage", Json::string(slowest));
      else out.set("stagesUnexplained", Json::boolean(true));
    }
  }

  // The janky frames that ran most over their own budget (a deadline can be shorter than another's).
  std::vector<const Frame *> worst = slow;
  std::stable_sort(worst.begin(), worst.end(), [](const Frame *a, const Frame *b) { return a->ms - a->budget > b->ms - b->budget; });
  Json list = Json::array();
  for (size_t i = 0; i < worst.size() && i < 5; i++) {
    const Frame &f = *worst[i];
    Json w = Json::object();
    w.set("atMs", Json::number(std::round(f.at)));
    w.set("ms", Json::number(round2(f.ms)));
    w.set("budgetMs", Json::number(round2(f.budget)));
    w.set("missed", Json::number(missedVsyncs(f, ios)));
    if (auto st = dominant(f); !st.empty()) w.set("stage", Json::string(st));
    list.push(std::move(w));
  }
  out.set("worst", std::move(list));
  return out;
}

}  // namespace uitq::frames
