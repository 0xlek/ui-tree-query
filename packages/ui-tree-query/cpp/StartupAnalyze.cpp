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
    {"reactNativeStart", "React Native starts"},
    {"activityCreate", "Activity.onCreate"},
    {"didFinishLaunching", "didFinishLaunching returned"},
    {"activityResume", "Activity resumed"},
    {"didBecomeActive", "app active"},
    {"bundleStart", "JS bundle starts"},
    {"appStartupEnd", "React Native startup done"},
    {"firstReactCommit", "first React render committed"},
    {"firstMount", "first mount of the app's views"},
    {"mainContent", "main content committed (most views created)"},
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

/// Two-sided p of a Mann-Whitney U test (ties count a half): exact for small sets, else the normal
/// approximation. Whether set b differs from set a beyond the luck of a few runs.
double mannWhitneyP(const std::vector<double> &a, const std::vector<double> &b) {
  size_t n1 = a.size(), n2 = b.size();
  if (!n1 || !n2) return 1;
  double u = 0;
  for (double x : a) {
    for (double y : b) u += y > x ? 1 : y == x ? 0.5 : 0;
  }
  double mean = double(n1 * n2) / 2;
  if (n1 <= 20 && n2 <= 20) {
    // count[i][j][k]: orderings of i values of a and j of b with U = k (b above a).
    size_t umax = n1 * n2;
    std::vector<std::vector<std::vector<double>>> c(n1 + 1, std::vector<std::vector<double>>(n2 + 1, std::vector<double>(umax + 1, 0)));
    for (size_t i = 0; i <= n1; i++) c[i][0][0] = 1;
    for (size_t j = 0; j <= n2; j++) c[0][j][0] = 1;
    for (size_t i = 1; i <= n1; i++) {
      for (size_t j = 1; j <= n2; j++) {
        for (size_t k = 0; k <= i * j; k++) {
          // The largest value is from b (above every a: adds i) or from a (adds nothing).
          c[i][j][k] = (k >= i ? c[i][j - 1][k - i] : 0) + c[i - 1][j][k];
        }
      }
    }
    double total = 0, tail = 0, d = std::fabs(u - mean);
    for (size_t k = 0; k <= umax; k++) {
      total += c[n1][n2][k];
      if (std::fabs(double(k) - mean) >= d - 1e-9) tail += c[n1][n2][k];
    }
    return total > 0 ? tail / total : 1;
  }
  double sd = std::sqrt(double(n1 * n2) * double(n1 + n2 + 1) / 12);
  double z = (std::fabs(u - mean) - 0.5) / sd;
  return std::erfc(z / std::sqrt(2.0));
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
  std::string failed;  // the run crashed or showed a fatal error: not counted
  std::optional<double> load;
  std::map<std::string, double> at;  // milestone -> ms after the process started
  std::vector<std::string> notes;
};

Run readRun(const Json &in, const Options &o) {
  Run r;
  r.index = int(num(in.get("run")).value_or(0));
  r.warmup = in.get("warmup") && in.get("warmup")->t == Json::T::Bool && in.get("warmup")->b;
  r.load = num(in.get("load"));
  if (auto f = in.get("failed"); f && f->isStr() && !f->s.empty()) {
    r.failed = f->s;
    r.notes.push_back("failed: " + f->s);
  }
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
    // React Native logs its start, runtime and bundle markers together (the same microsecond on both
    // platforms): one milestone, at the earliest of them.
    std::optional<double> start;
    for (auto &kv : rn->o) {
      auto v = num(&kv.second);
      if (!v) continue;
      if (kv.first == "appStartupEnd") abs[kv.first] = *v;
      else start = start ? std::min(*start, *v) : *v;
    }
    if (start) abs["reactNativeStart"] = *start;
  }
  if (auto b = num(rec->get("bundleStart"))) abs["bundleStart"] = *b;
  auto times = [&](const char *k) {
    std::vector<double> v;
    if (const Json *a = rec->get(k); a && a->isArr()) {
      for (auto &x : a->a) {
        if (auto t = num(&x)) v.push_back(*t);
      }
    }
    std::sort(v.begin(), v.end());
    return v;
  };
  std::vector<double> mounts = times("mounts"), commits = times("reactCommits");
  if (!commits.empty()) abs["firstReactCommit"] = commits.front();
  // React commits that created views (new content). A commit that only updates props (a library
  // pushing an animation's values back to React) does not keep the screen from settling.
  std::vector<double> viewCommits;
  std::vector<std::pair<double, double>> sized;  // (time, views created) of the commits that created any
  {
    const Json *tc = rec->get("reactCommits"), *cc = rec->get("reactCreated");
    if (tc && cc && tc->isArr() && cc->isArr() && tc->a.size() == cc->a.size()) {
      for (size_t i = 0; i < tc->a.size(); i++) {
        auto t = num(&tc->a[i]);
        double c = num(&cc->a[i]).value_or(0);
        if (!t || c <= 0) continue;
        viewCommits.push_back(*t);
        sized.push_back({*t, c});
      }
      std::sort(viewCommits.begin(), viewCommits.end());
      std::sort(sized.begin(), sized.end());
    } else {
      viewCommits = commits;
    }
  }
  // The app's first views: the first mount once React committed (earlier mounts are the empty root).
  for (double m : mounts) {
    if (commits.empty() || m >= commits.front()) {
      abs["firstMount"] = m;
      break;
    }
  }
  // Ready: the last time React changed the screen before it stayed still for quietMs. React's commits
  // only, so an animation's frames (native or JS-driven, not React renders) do not keep it from
  // settling; without them (an older app), the mounts.
  const std::vector<double> &ev = viewCommits.empty() ? mounts : viewCommits;
  if (!ev.empty()) {
    double now = num(rec->get("now")).value_or(ev.back());
    size_t k = 0;
    while (k + 1 < ev.size() && ev[k + 1] - ev[k] < o.quietMs) k++;
    if (k + 1 < ev.size() || now - ev.back() >= o.quietMs) {
      double t = ev[k];
      // On screen at the mount that follows that commit.
      if (!viewCommits.empty()) {
        for (double m : mounts) {
          if (m >= t) {
            t = m;
            break;
          }
        }
      }
      abs["ready"] = t;
      // The main content: of the commits up to ready, the one that created the most views (an Expo
      // Router app's first commit is the router's shell; its screens come in later commits). The same
      // moment as React's first commit has no milestone of its own.
      double most = 0, when = -1;
      for (auto &[ct, c] : sized) {
        if (ct > ev[k]) break;
        if (c > most) most = c, when = ct;
      }
      if (when >= 0 && !commits.empty() && when > commits.front()) abs["mainContent"] = when;
    } else {
      r.notes.push_back("still rendering when the record was taken");
    }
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
  // Counted: every run that is not the warm-up and did not fail. Ready only where it settled.
  std::vector<const Run *> counted;
  size_t settled = 0, failed = 0;
  for (auto &r : runs) {
    if (r.warmup) continue;
    if (!r.failed.empty()) {
      failed++;
      continue;
    }
    if (!r.at.count("processStart")) continue;
    counted.push_back(&r);
    settled += r.at.count("ready");
  }

  // Milestones, in the order their medians fall.
  std::map<std::string, std::vector<double>> values;
  for (auto *r : counted) {
    for (auto &[k, v] : r->at) values[k].push_back(v);
  }
  std::vector<std::pair<std::string, double>> order;
  for (auto &[k, v] : values) {
    // Seen in most runs (ready: in most of those that settled).
    if (v.size() * 2 >= (k == "ready" ? settled : counted.size()) && !v.empty()) order.push_back({k, quantile(v, 0.5)});
  }
  std::stable_sort(order.begin(), order.end(), [](auto &a, auto &b) { return a.second < b.second; });
  std::map<std::string, std::string> labels;
  for (auto &[k, med] : order) labels[k] = labelOf(k);

  Json out = Json::object();
  out.set("ok", Json::boolean(true));
  out.set("quietMs", Json::number(o.quietMs));
  out.set("runs", Json::number(double(runs.size())));
  out.set("counted", Json::number(double(counted.size())));
  out.set("settled", Json::number(double(settled)));
  if (failed) out.set("failed", Json::number(double(failed)));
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
  if (values.count("ready")) {
    Json rr = Json::array();
    for (double v : values["ready"]) rr.push(Json::number(r1(v)));
    out.set("readyRuns", std::move(rr));  // for compare's rank test
  }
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
    if (r->at.count("ready")) readies.push_back(r->at.at("ready"));
    if (r->load) loads.push_back(*r->load);
  }
  // A floor of 2 % of the median: runs a few ms apart are not outliers.
  double readyMad = std::max(mad(readies), readies.empty() ? 0.0 : 0.02 * quantile(readies, 0.5));
  double loadMedian = loads.empty() ? NAN : quantile(loads, 0.5);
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
      // Beyond twice the runs' spread and 5 % of the value: a few runs on a busy host shift a few % alone.
      double noise = std::max({a[key].second, b[key].second, 0.02 * std::fabs(a[key].first)});
      r.set("beyondNoise", Json::boolean(std::fabs(d) > std::max(2 * noise, 0.05 * std::fabs(a[key].first)) && std::fabs(d) >= 5));
      rows.push(std::move(r));
    }
    out.set(list, std::move(rows));
  }
  for (auto [name, rep] : {std::pair<const char *, const Json *>{"failedBefore", &before}, {"failedAfter", &after}}) {
    if (auto f = num(rep->get("failed")); f && *f > 0) out.set(name, Json::number(*f));
  }
  // The host's load in each set: timings move with it.
  auto loadOf = [](const Json &rep) -> std::optional<double> {
    std::vector<double> l;
    if (const Json *runs = rep.get("perRun"); runs && runs->isArr()) {
      for (auto &x : runs->a) {
        bool warm = x.get("warmup") && x.get("warmup")->t == Json::T::Bool && x.get("warmup")->b;
        if (auto v = num(x.get("load")); v && !warm) l.push_back(*v);
      }
    }
    if (l.empty()) return std::nullopt;
    return quantile(l, 0.5);
  };
  auto la = loadOf(before), lb = loadOf(after);
  if (la && lb) {
    out.set("loadBefore", Json::number(r1(*la)));
    out.set("loadAfter", Json::number(r1(*lb)));
    double lo = std::min(*la, *lb), hi = std::max(*la, *lb);
    if (hi > 1.5 * std::max(lo, 1.0)) out.set("loadDiffers", Json::boolean(true));
  }
  auto ra = medians(before, "milestones", "at"), rb = medians(after, "milestones", "at");
  if (ra.count("ready") && rb.count("ready")) {
    double d = rb["ready"].first - ra["ready"].first, noise = std::max({ra["ready"].second, rb["ready"].second, 0.02 * ra["ready"].first});
    double needed = std::max({2 * noise, 0.05 * ra["ready"].first, 5.0});
    // With four runs or more on each side, the runs must also differ beyond luck (a rank test): one
    // noisy set against a tight one can move a median by 5 % alone.
    auto readies = [](const Json &rep) {
      std::vector<double> v;
      if (const Json *a = rep.get("readyRuns"); a && a->isArr()) {
        for (auto &x : a->a) {
          if (auto n = num(&x)) v.push_back(*n);
        }
      }
      return v;
    };
    std::vector<double> va = readies(before), vb = readies(after);
    bool ranked = va.size() >= 4 && vb.size() >= 4;
    double p = ranked ? mannWhitneyP(va, vb) : 0;
    if (ranked) out.set("pValue", Json::number(std::round(p * 1000) / 1000));
    bool changed = std::fabs(d) > needed && (!ranked || p < 0.05);
    out.set("verdict", Json::string(!changed ? "within noise" : d < 0 ? "faster" : "slower"));
    out.set("readyNeeded", Json::number(r1(needed)));
    out.set("readyChange", Json::number(r1(d)));
  }
  return out;
}

}  // namespace uitq::startup
