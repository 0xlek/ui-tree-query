#include "StartupAnalyze.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace uitq::startup {

namespace {

struct Milestone {
  const char *key;    // in the record: marks.<key>, reactNative.<key>, or computed (firstMount, ready)
  const char *label;  // for people
};

// Every moment a launch can show, roughly in launch order. Each platform records its own subset.
const Milestone kMilestones[] = {
    {"processRequested", "launch requested"},
    {"processStart", "process started"},
    {"appDelegate", "app delegate created"},
    {"applicationCreate", "Application.onCreate"},
    {"appStartupStart", "React Native starts"},
    {"activityCreate", "Activity.onCreate"},
    {"initReactRuntimeStart", "JS runtime starts"},
    {"didFinishLaunching", "didFinishLaunching returned"},
    {"runJSBundleStart", "JS bundle runs"},
    {"activityResume", "Activity resumed"},
    {"didBecomeActive", "app active"},
    {"appStartupEnd", "React Native startup done"},
    {"firstMount", "first mount"},
    {"ready", "screen ready"},
};

const char *labelOf(const std::string &key) {
  for (auto &m : kMilestones) {
    if (key == m.key) return m.label;
  }
  return key.c_str();
}

std::optional<double> num(const Json *j) {
  if (j && j->isNum() && std::isfinite(j->n)) return j->n;
  return std::nullopt;
}

double r1(double v) { return std::round(v * 10) / 10; }

double quantile(std::vector<double> v, double q) {
  std::sort(v.begin(), v.end());
  if (v.empty()) return NAN;
  double pos = q * double(v.size() - 1);
  size_t lo = size_t(std::floor(pos)), hi = size_t(std::ceil(pos));
  return v[lo] + (v[hi] - v[lo]) * (pos - double(lo));
}

/// Median absolute deviation, scaled to a standard deviation for normal data.
double mad(const std::vector<double> &v) {
  if (v.size() < 2) return 0;
  double m = quantile(v, 0.5);
  std::vector<double> d;
  for (double x : v) d.push_back(std::fabs(x - m));
  return 1.4826 * quantile(d, 0.5);
}

Json stats(const std::vector<double> &v) {
  Json s = Json::object();
  s.set("n", Json::number(double(v.size())));
  if (v.empty()) return s;
  double sum = 0;
  for (double x : v) sum += x;
  s.set("median", Json::number(r1(quantile(v, 0.5))));
  s.set("mean", Json::number(r1(sum / double(v.size()))));
  s.set("p90", Json::number(r1(quantile(v, 0.9))));
  s.set("min", Json::number(r1(*std::min_element(v.begin(), v.end()))));
  s.set("max", Json::number(r1(*std::max_element(v.begin(), v.end()))));
  s.set("mad", Json::number(r1(mad(v))));
  return s;
}

struct Run {
  int index = 0;
  bool warmup = false;
  std::optional<double> load;
  std::map<std::string, double> at;  // milestone -> ms after the process started
  std::vector<std::string> notes;
};

Run readRun(const Json &in, const Options &o) {
  Run r;
  r.index = int(num(in.get("run")).value_or(0));
  r.warmup = in.get("warmup") && in.get("warmup")->t == Json::T::Bool && in.get("warmup")->b;
  r.load = num(in.get("load"));
  const Json *rec = in.get("record");
  if (!rec || !rec->isObj()) {
    r.notes.push_back("no record");
    return r;
  }
  std::map<std::string, double> abs;
  if (const Json *m = rec->get("marks"); m && m->isObj()) {
    for (auto &kv : m->o) {
      if (auto v = num(&kv.second)) abs[kv.first] = *v;
    }
  }
  if (const Json *rn = rec->get("reactNative"); rn && rn->isObj()) {
    for (auto &kv : rn->o) {
      if (auto v = num(&kv.second)) abs[kv.first] = *v;
    }
  }
  std::vector<double> mounts;
  if (const Json *ms = rec->get("mounts"); ms && ms->isArr()) {
    for (auto &x : ms->a) {
      if (auto v = num(&x)) mounts.push_back(*v);
    }
  }
  std::sort(mounts.begin(), mounts.end());
  if (!mounts.empty()) {
    abs["firstMount"] = mounts.front();
    // Ready: the last mount before the screen stayed still for quietMs. A recording that ends sooner
    // than that after its last mount has not seen the screen settle.
    double now = num(rec->get("now")).value_or(mounts.back());
    size_t k = 0;
    while (k + 1 < mounts.size() && mounts[k + 1] - mounts[k] < o.quietMs) k++;
    if (k + 1 < mounts.size() || now - mounts.back() >= o.quietMs) abs["ready"] = mounts[k];
    else r.notes.push_back("still mounting when the record was taken");
  } else {
    r.notes.push_back("nothing mounted");
  }
  auto origin = abs.count("processStart") ? std::optional<double>(abs["processStart"]) : std::nullopt;
  if (!origin) {
    r.notes.push_back("no process start");
    return r;
  }
  for (auto &[k, v] : abs) {
    bool known = false;
    for (auto &m : kMilestones) known = known || k == m.key;
    if (known) r.at[k] = v - *origin;
  }
  return r;
}

}  // namespace

Json analyze(const std::vector<Json> &input, const Options &o) {
  std::vector<Run> runs;
  for (auto &in : input) runs.push_back(readRun(in, o));
  std::vector<const Run *> counted;
  for (auto &r : runs) {
    if (!r.warmup && r.at.count("ready")) counted.push_back(&r);
  }

  // Milestones, in the order their medians fall.
  std::map<std::string, std::vector<double>> values;
  for (auto *r : counted) {
    for (auto &[k, v] : r->at) values[k].push_back(v);
  }
  std::vector<std::pair<std::string, double>> order;
  for (auto &[k, v] : values) {
    if (v.size() * 2 >= counted.size()) order.push_back({k, quantile(v, 0.5)});  // seen in most runs
  }
  std::stable_sort(order.begin(), order.end(), [](auto &a, auto &b) { return a.second < b.second; });
  // Moments a platform logs together (iOS logs React Native's start, runtime and bundle markers in
  // the same microsecond): one row, so no zero-length phases between them.
  std::map<std::string, std::string> labels;
  for (auto &[k, med] : order) labels[k] = labelOf(k);
  for (size_t i = 1; i < order.size();) {
    const std::string &a = order[i - 1].first, &b = order[i].first;
    bool together = !counted.empty();
    for (auto *r : counted) {
      if (!r->at.count(a) || !r->at.count(b) || std::fabs(r->at.at(a) - r->at.at(b)) >= 1) together = false;
    }
    if (together && b != "ready" && b != "firstMount") {
      labels[a] += " · " + labels[b];
      order.erase(order.begin() + long(i));
    } else {
      i++;
    }
  }

  Json out = Json::object();
  out.set("ok", Json::boolean(true));
  out.set("quietMs", Json::number(o.quietMs));
  out.set("runs", Json::number(double(runs.size())));
  out.set("counted", Json::number(double(counted.size())));
  Json milestones = Json::array();
  for (auto &[k, med] : order) {
    Json m = Json::object();
    m.set("key", Json::string(k));
    m.set("label", Json::string(labels[k]));
    m.set("at", stats(values[k]));
    milestones.push(std::move(m));
  }
  out.set("milestones", std::move(milestones));

  // Phases: from each milestone to the next, measured within each run.
  Json phases = Json::array();
  double readyMedian = values.count("ready") ? quantile(values["ready"], 0.5) : NAN;
  long worst = -1;
  double worstMedian = -1;
  for (size_t i = 1; i < order.size(); i++) {
    const std::string &a = order[i - 1].first, &b = order[i].first;
    std::vector<double> d;
    for (auto *r : counted) {
      if (r->at.count(a) && r->at.count(b)) d.push_back(r->at.at(b) - r->at.at(a));
    }
    if (d.empty()) continue;
    Json p = Json::object();
    p.set("from", Json::string(a));
    p.set("to", Json::string(b));
    p.set("label", Json::string(labels[a] + " → " + labels[b]));
    Json s = stats(d);
    double med = quantile(d, 0.5);
    if (std::isfinite(readyMedian) && readyMedian > 0) s.set("shareOfReady", Json::number(std::round(med / readyMedian * 1000) / 1000));
    p.set("ms", std::move(s));
    if (med > worstMedian) {
      worstMedian = med;
      worst = long(phases.a.size());
    }
    phases.push(std::move(p));
  }
  if (worst >= 0) out.set("slowestPhase", phases.a[size_t(worst)]);
  out.set("phases", std::move(phases));

  // Runs, with outliers: "ready" far from the others (3 MADs), or the host much busier than usual.
  std::vector<double> readies, loads;
  for (auto *r : counted) {
    readies.push_back(r->at.at("ready"));
    if (r->load) loads.push_back(*r->load);
  }
  double readyMad = mad(readies), loadMedian = loads.empty() ? NAN : quantile(loads, 0.5);
  Json list = Json::array();
  for (auto &r : runs) {
    Json j = Json::object();
    j.set("run", Json::number(r.index));
    if (r.warmup) j.set("warmup", Json::boolean(true));
    if (r.load) j.set("load", Json::number(r1(*r.load)));
    Json at = Json::object();
    for (auto &[k, v] : r.at) at.set(k, Json::number(r1(v)));
    j.set("at", std::move(at));
    Json notes = Json::array();
    for (auto &n : r.notes) notes.push(Json::string(n));
    if (!r.warmup && r.at.count("ready") && readies.size() >= 3) {
      double d = r.at.at("ready") - readyMedian;
      if (readyMad > 0 && std::fabs(d) > 3 * readyMad) notes.push(Json::string(d > 0 ? "outlier: much slower than the others" : "outlier: much faster than the others"));
    }
    if (r.load && std::isfinite(loadMedian) && loadMedian > 0 && *r.load > 1.5 * loadMedian) notes.push(Json::string("the host was much busier than in the other runs"));
    if (!notes.a.empty()) j.set("notes", std::move(notes));
    list.push(std::move(j));
  }
  out.set("perRun", std::move(list));
  return out;
}

Json compare(const Json &before, const Json &after) {
  auto medians = [](const Json &rep, const char *list, const char *field) {
    std::map<std::string, std::pair<double, double>> m;  // key -> (median, mad)
    if (const Json *l = rep.get(list); l && l->isArr()) {
      for (auto &x : l->a) {
        const Json *s = x.get(field);
        std::string key = x.get("key") && x.get("key")->isStr() ? x.get("key")->s
                          : (x.get("from") && x.get("to")) ? x.get("from")->s + "→" + x.get("to")->s : "";
        if (!s || key.empty()) continue;
        if (auto med = num(s->get("median"))) m[key] = {*med, num(s->get("mad")).value_or(0)};
      }
    }
    return m;
  };
  Json out = Json::object();
  out.set("ok", Json::boolean(true));
  for (auto [list, field] : {std::pair<const char *, const char *>{"milestones", "at"}, {"phases", "ms"}}) {
    auto a = medians(before, list, field), b = medians(after, list, field);
    Json rows = Json::array();
    const Json *src = after.get(list);
    for (auto &x : (src && src->isArr()) ? src->a : std::vector<Json>{}) {
      std::string key = x.get("key") && x.get("key")->isStr() ? x.get("key")->s
                        : (x.get("from") && x.get("to")) ? x.get("from")->s + "→" + x.get("to")->s : "";
      if (!a.count(key) || !b.count(key)) continue;
      Json r = Json::object();
      r.set("key", Json::string(key));
      if (auto l = x.get("label")) r.set("label", *l);
      r.set("before", Json::number(a[key].first));
      r.set("after", Json::number(b[key].first));
      double d = b[key].first - a[key].first;
      r.set("change", Json::number(r1(d)));
      if (a[key].first > 0) r.set("changeShare", Json::number(std::round(d / a[key].first * 1000) / 1000));
      // Within the runs' own spread: not a change that these runs can show.
      double noise = std::max(a[key].second, b[key].second);
      r.set("beyondNoise", Json::boolean(std::fabs(d) > 2 * noise && std::fabs(d) >= 5));
      rows.push(std::move(r));
    }
    out.set(list, std::move(rows));
  }
  auto ra = medians(before, "milestones", "at"), rb = medians(after, "milestones", "at");
  if (ra.count("ready") && rb.count("ready")) {
    double d = rb["ready"].first - ra["ready"].first, noise = std::max(ra["ready"].second, rb["ready"].second);
    out.set("verdict", Json::string(std::fabs(d) <= 2 * noise || std::fabs(d) < 5 ? "within noise" : d < 0 ? "faster" : "slower"));
    out.set("readyChange", Json::number(r1(d)));
  }
  return out;
}

}  // namespace uitq::startup
