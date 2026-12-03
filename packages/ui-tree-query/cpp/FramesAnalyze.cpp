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
constexpr double kPauseMs = 5000;  // a gap this long on iOS is a paused display link (app in the background), not a frame

struct Frame {
  double at;      // ms from the recording's start
  double ms;      // frame time
  double budget;  // ms the frame had
  int row;
};

double num(const Json *j, double fallback = 0) { return j && j->isNum() && std::isfinite(j->n) ? j->n : fallback; }

double round2(double v) { return std::round(v * 100) / 100; }

double percentile(const std::vector<double> &sorted, double p) {
  if (sorted.empty()) return 0;
  size_t rank = size_t(std::ceil(p * double(sorted.size())));
  return sorted[std::min(sorted.size() - 1, rank ? rank - 1 : 0)];
}

int missedVsyncs(const Frame &f, bool ios) {
  if (f.budget <= 0) return 0;
  return ios ? std::max(0, int(std::lround(f.ms / f.budget)) - 1) : std::max(0, int(std::ceil(f.ms / f.budget - 1e-9)) - 1);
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
    // A frame is the time between two display link callbacks; its budget is the vsync period the
    // previous callback was given (targetTimestamp - timestamp).
    for (size_t i = 1; i < rows.size(); i++) {
      double prev = (*rows[i - 1])[0].n, prevTarget = (*rows[i - 1])[1].n, t = (*rows[i])[0].n;
      double interval = t - prev;
      if (interval <= 0) continue;
      if (interval >= kPauseMs) {
        pauses++;
        continue;
      }
      double budget = prevTarget - prev;
      if (!(budget > 0.5 && budget < 100)) budget = nominal;
      frames.push_back({prev - startedAt, interval, budget, int(i)});
    }
  } else if (source == "android-framemetrics") {
    for (size_t i = 0; i < rows.size(); i++) {
      auto &r = *rows[i];
      double total = r[2].n, deadline = r[3].n;
      if (!(total > 0)) continue;
      frames.push_back({r[0].n - startedAt, total, deadline > 0.5 && deadline < 1000 ? deadline : nominal, int(i)});
    }
  }

  out.set("frames", Json::number(double(frames.size())));
  if (pauses) out.set("pauses", Json::number(pauses));
  if (auto lost = rec.get("lostReports"); lost && lost->isNum()) out.set("lostReports", *lost);
  if (auto tr = rec.get("truncated"); tr && tr->t == Json::T::Bool && tr->b) out.set("truncated", Json::boolean(true));
  if (frames.empty()) return out;

  std::vector<double> times, budgets;
  for (auto &f : frames) {
    times.push_back(f.ms);
    budgets.push_back(f.budget);
  }
  std::sort(times.begin(), times.end());
  std::sort(budgets.begin(), budgets.end());
  Json ms = Json::object();
  ms.set("p50", Json::number(round2(percentile(times, 0.5))));
  ms.set("p90", Json::number(round2(percentile(times, 0.9))));
  ms.set("p95", Json::number(round2(percentile(times, 0.95))));
  ms.set("p99", Json::number(round2(percentile(times, 0.99))));
  ms.set("max", Json::number(round2(times.back())));
  out.set("frameMs", std::move(ms));
  out.set("budgetMs", Json::number(round2(percentile(budgets, 0.5))));

  // iOS: a frame is janky once it took a whole vsync longer than its budget (half a period is jitter).
  // Android: once it took longer than its deadline, as `dumpsys gfxinfo` counts janky frames.
  long janky = 0, missed = 0;
  double hitchMs = 0;
  std::vector<const Frame *> slow;
  for (auto &f : frames) {
    bool isJanky = ios ? f.ms > 1.5 * f.budget : f.ms > f.budget;
    if (!isJanky) continue;
    janky++;
    missed += std::max(1, missedVsyncs(f, ios));
    hitchMs += f.ms - f.budget;
    slow.push_back(&f);
  }
  out.set("janky", Json::number(double(janky)));
  out.set("jankyPct", Json::number(round2(100.0 * double(janky) / double(frames.size()))));
  out.set("missedVsyncs", Json::number(double(missed)));
  double spanS = ios ? std::max(1e-3, (frames.back().at + frames.back().ms - frames.front().at) / 1000) : std::max(1e-3, durationMs / 1000);
  out.set("hitchMsPerS", Json::number(round2(hitchMs / spanS)));

  auto dominant = [&](int row) -> std::string {
    if (ios) return "";
    auto &r = *rows[size_t(row)];
    const Stage *best = nullptr;
    for (auto &s : kStages) {
      if (!best || r[size_t(s.index)].n > r[size_t(best->index)].n) best = &s;
    }
    return best ? best->name : "";
  };

  if (!ios) {
    Json stages = Json::array();
    double bestJanky = -1;
    std::string slowest;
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
    if (!slowest.empty()) out.set("slowestStage", Json::string(slowest));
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
    w.set("missed", Json::number(std::max(1, missedVsyncs(f, ios))));
    if (auto st = dominant(f.row); !st.empty()) w.set("stage", Json::string(st));
    list.push(std::move(w));
  }
  out.set("worst", std::move(list));
  return out;
}

}  // namespace uitq::frames
