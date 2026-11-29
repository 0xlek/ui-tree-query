#include "Perf.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <memory>
#include <unordered_set>

namespace uitq::perf {

namespace {

constexpr size_t kMaxRenderCommits = 3000;  // commits that recorded renders
constexpr size_t kMaxEmptyWalks = 20000;    // commits that recorded none (kept for their JS-thread time)
constexpr size_t kMaxRenders = 200000;  // component records in one recording
constexpr size_t kMaxMarks = 500;

std::mutex gMu;
Session gSession;  // marks and flags; renders are kept as shared chunks (copied by pointer)
std::vector<std::shared_ptr<const RenderCommit>> gRenders;
size_t gRenderCount = 0, gWithRenders = 0;
std::atomic<bool> gActive{false};  // read on every commit, by the JS and UI threads: no lock

double r2(double v) { return std::round(v * 100) / 100; }

} // namespace

double nowMs() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool isBuiltinComponent(const std::string &o) {
  // React Native's own components (exact names): their renders are the app component's around them.
  static const std::set<std::string> kBuiltin = {
      "View", "Text", "TextAncestorContext", "TextAncestor", "Image", "ImageBackground", "ScrollView", "TextInput", "InternalTextInput",
      "Pressable", "TouchableOpacity", "TouchableHighlight", "TouchableWithoutFeedback", "TouchableNativeFeedback", "ActivityIndicator",
      "Switch", "FlatList", "SectionList", "VirtualizedList", "VirtualizedSectionList", "VirtualizedListContextProvider",
      "VirtualizedListCellContextProvider", "CellRenderer", "ScrollViewStickyHeader", "SafeAreaView", "KeyboardAvoidingView", "Modal",
      "RefreshControl", "StatusBar", "AnimatedComponent", "PressabilityDebugView", "AppContainer", "LogBoxStateSubscription",
      "LogBoxNotificationContainer", "DebuggingOverlay", "Anonymous"};
  return kBuiltin.count(o) || o.rfind("RCT", 0) == 0 || o.rfind("Animated(", 0) == 0 || o.rfind("AnimatedComponent(", 0) == 0;
}

bool active() { return gActive.load(std::memory_order_relaxed); }

void begin(const std::string &tag) {
  std::lock_guard<std::mutex> lock(gMu);
  gSession = Session();
  gSession.tag = tag;
  gSession.start = nowMs();
  gRenders.clear();
  gRenderCount = gWithRenders = 0;
  gActive = true;
}

void end() {
  std::lock_guard<std::mutex> lock(gMu);
  if (gActive) gSession.stop = nowMs();
  gActive = false;
}

uint64_t mark(const std::string &what) {
  static uint64_t next = 0;
  double t = nowMs();
  std::lock_guard<std::mutex> lock(gMu);
  if (!gActive || gSession.marks.size() >= kMaxMarks) return 0;
  uint64_t id = ++next;
  gSession.marks.push_back({t, what, id});
  return id;
}

void unmark(uint64_t id) {
  if (!id) return;
  std::lock_guard<std::mutex> lock(gMu);
  for (size_t i = gSession.marks.size(); i-- > 0;) {
    if (gSession.marks[i].id == id) {
      gSession.marks.erase(gSession.marks.begin() + long(i));
      return;
    }
  }
}

void setReloaded() {
  std::lock_guard<std::mutex> lock(gMu);
  gSession.reloaded = true;
}

void addRenders(RenderCommit &&rc) {
  auto chunk = std::make_shared<const RenderCommit>(std::move(rc));  // built before taking the lock
  std::lock_guard<std::mutex> lock(gMu);
  if (!gActive) return;
  if (chunk->truncated) gSession.truncated = true;
  bool empty = chunk->renders.empty();
  if (empty ? gRenders.size() - gWithRenders >= kMaxEmptyWalks : (gWithRenders >= kMaxRenderCommits || gRenderCount + chunk->renders.size() > kMaxRenders)) {
    if (!empty) gSession.truncated = true;
    return;
  }
  gRenderCount += chunk->renders.size();
  gWithRenders += !empty;
  gRenders.push_back(std::move(chunk));
}

Session snapshot() {
  Session s;
  std::vector<std::shared_ptr<const RenderCommit>> chunks;
  {
    // Under the lock (which the JS thread takes when it records): pointers only.
    std::lock_guard<std::mutex> lock(gMu);
    s = gSession;
    chunks = gRenders;
    if (gActive) s.stop = -1;
  }
  s.renders.reserve(chunks.size());
  for (auto &c : chunks) s.renders.push_back(*c);
  return s;
}

void reset() {
  std::lock_guard<std::mutex> lock(gMu);
  gSession = Session();
  gRenders.clear();
  gRenderCount = gWithRenders = 0;
  gActive = false;
}

void attributeToolTime(Session &s) {
  for (auto &c : s.commits) {
    c.toolMs = 0;
    if (c.mountT < 0) continue;
    const RenderCommit *first = nullptr;
    for (auto &rc : s.renders) {
      if (rc.surface >= 0 && rc.surface != c.surface) continue;  // another surface's walk
      if (rc.t >= c.t1 && rc.t <= c.mountT && (!first || rc.t < first->t)) first = &rc;
    }
    if (first) c.toolMs = first->walkMs;
  }
}

std::vector<int> touchedTags(const std::unordered_map<int, int> &parentOf, const std::vector<Mutation> &mutations) {
  std::unordered_set<int> touched;
  auto climb = [&](int t) {
    for (int guard = 0; guard < 500 && touched.insert(t).second; guard++) {
      auto it = parentOf.find(t);
      if (it == parentOf.end()) break;
      t = it->second;
    }
  };
  for (auto &m : mutations) {
    climb(m.tag);
    if ((m.type == 4 || m.type == 8) && m.parent >= 0) climb(m.parent);
  }
  return std::vector<int>(touched.begin(), touched.end());
}

void joinMounts(std::vector<Commit> &commits, const std::vector<uintptr_t> &rootIds, const std::vector<MountRecord> &mounts) {
  // Every mount time of a root address (an address can be reused by a later tree).
  std::unordered_map<uintptr_t, std::vector<double>> mountedAt;
  for (auto &m : mounts) mountedAt[m.root].push_back(m.t);
  auto mountOf = [&](size_t j, double after) -> double {
    auto it = mountedAt.find(rootIds[j]);
    if (it == mountedAt.end()) return -1;
    double best = -1;
    for (double t : it->second) {
      if (t >= after && (best < 0 || t < best)) best = t;
    }
    return best;
  };
  for (size_t i = 0; i < commits.size(); i++) {
    commits[i].mountT = -1;
    for (size_t j = i; j < commits.size() && j < rootIds.size(); j++) {
      if (commits[j].surface != commits[i].surface) continue;
      double t = mountOf(j, commits[j].t1);
      if (t >= 0) {
        commits[i].mountT = t;
        break;
      }
    }
  }
}

// ---- CommitRecorder -----------------------------------------------------------------------------

void CommitRecorder::willCommit(uint64_t thread, int surface, int source, Tree oldRoot, double t) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!recording_) return;
  if (raw_.size() >= kMaxCommits) {
    truncated_ = true;
    return;
  }
  RawCommit c;
  c.t0 = t;
  c.surface = surface;
  c.source = source;
  c.oldRoot = std::move(oldRoot);
  pairing_.will(thread, surface, raw_.size());
  raw_.push_back(std::move(c));
}

void CommitRecorder::didCommit(uint64_t thread, int surface, Tree root, size_t affected, double t) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!recording_) return;
  long i = pairing_.did(thread, surface);
  if (i < 0 || size_t(i) >= raw_.size()) return;
  RawCommit &c = raw_[size_t(i)];
  c.t1 = t;
  c.newRoot = std::move(root);
  c.affected = affected;
  c.done = true;
}

void CommitRecorder::mounted(int surface, uintptr_t root, double t) {
  std::lock_guard<std::mutex> lock(mu_);
  if (recording_ && mounts_.size() < kMaxCommits * 2) mounts_.push_back({surface, root, t});
}

void CommitRecorder::start() {
  std::vector<RawCommit> drop;  // released outside the lock
  {
    std::lock_guard<std::mutex> lock(mu_);
    drop = std::move(raw_);
    raw_.clear();
    mounts_.clear();
    pairing_.clear();
    truncated_ = frozen_ = freezing_ = false;
    frozenCommits_.clear();
    lastAbandoned_.clear();
    lastAbandonedMounts_.clear();
    generation_++;
    recording_ = true;
  }
}

void CommitRecorder::stop(bool reloaded, std::function<bool()> runtimeAlive) {
  std::function<void()> job;
  auto ran = std::make_shared<std::atomic<bool>>(false);  // the job runs once, whatever the executor does
  {
    std::lock_guard<std::mutex> lock(mu_);
    recording_ = false;
    if (frozen_ || freezing_) return;
    if (reloaded) {
      // The trees belong to a runtime that is gone: kept forever, read (not released) for the report.
      for (auto &r : raw_) kept_->push_back(r);
      lastAbandoned_ = std::move(raw_);
      lastAbandonedMounts_ = std::move(mounts_);
      raw_.clear();
      mounts_.clear();
      return;
    }
    freezing_ = true;
    uint64_t gen = generation_;
    auto raw = std::make_shared<std::vector<RawCommit>>(std::move(raw_));
    auto mounts = std::make_shared<std::vector<MountRecord>>(std::move(mounts_));
    raw_.clear();
    mounts_.clear();
    Convert convert = convert_;
    job = [this, gen, raw, mounts, convert, runtimeAlive, ran] {
      if (ran->exchange(true)) return;
      std::vector<Commit> plain;
      try {
        plain = convert(*raw, *mounts);
      } catch (...) {
      }
      {
        std::lock_guard<std::mutex> lock(mu_);
        // The runtime died meanwhile (a reload right after stop): keep the trees, do not release them.
        if (runtimeAlive && !runtimeAlive()) {
          for (auto &r : *raw) kept_->push_back(r);
        }
        if (generation_ == gen) {  // not if a new recording started meanwhile
          frozenCommits_ = std::move(plain);
          frozen_ = true;
          freezing_ = false;
        }
      }
      raw->clear();  // the trees are released here, outside the lock (unless kept above)
    };
  }
  try {
    executor_(job);
  } catch (...) {
    job();  // no thread could be started: convert here rather than never (a no-op if it already ran)
  }
}

CommitRecorder::Result CommitRecorder::commits() {
  Result r;
  std::vector<RawCommit> raw;
  std::vector<MountRecord> mounts;
  {
    std::lock_guard<std::mutex> lock(mu_);
    r.truncated = truncated_;
    if (frozen_) {
      r.commits = frozenCommits_;
      return r;
    }
    if (freezing_) {
      r.converting = true;
      return r;
    }
    raw = lastAbandoned_.empty() ? raw_ : lastAbandoned_;
    mounts = lastAbandoned_.empty() ? mounts_ : lastAbandonedMounts_;
  }
  r.commits = convert_(raw, mounts);  // copies: the originals stay where they are
  return r;
}

size_t CommitRecorder::keptCommits() {
  std::lock_guard<std::mutex> lock(mu_);
  return kept_->size();
}

// ---- Analysis -----------------------------------------------------------------------------------

namespace {

// Thresholds: starting points, each finding prints the numbers it rests on.
constexpr int kWastedRenders = 3;        // renders of one instance in one interaction with nothing changed on screen
constexpr int kUnstableRenders = 2;      // memo re-renders caused only by new identities, with nothing changed
constexpr int kContextConsumers = 10;    // components one context change rendered...
constexpr double kContextUseful = 0.2;   // ...of which at most this share changed anything
constexpr int kFrameRenders = 20;        // state renders of one instance in distinct commits within a second
constexpr size_t kUselessClones = 50;    // existing nodes cloned by a React commit that changed nothing
constexpr size_t kLayoutNodes = 100;     // layout nodes one commit recomputed (without creating views)
constexpr double kFrameMs = 16.7;        // one frame at 60 Hz
constexpr int kStateFanout = 10;         // components one state change rendered inside its owner...
constexpr double kStateUseful = 0.2;     // ...of which at most this share changed anything

const char *causeName(int bit) {
  switch (bit) {
    case CMount: return "mounted";
    case CProps: return "props";
    case CState: return "state";
    case CContext: return "context";
    case CParent: return "parent";
  }
  return "?";
}

const char *mutationName(uint8_t t) {
  switch (t) {
    case 1: return "create";
    case 2: return "delete";
    case 4: return "insert";
    case 8: return "remove";
    case 16: return "update";
  }
  return "other";
}

struct Window {
  std::string label;
  double t0, t1;
};

struct Agg {
  std::string type, owner;
  bool memo = false;
  int renders = 0, mounts = 0;
  std::map<int, int> causes;  // bit -> count
  std::set<std::string> keys;
  std::unordered_set<int> hosts;
  std::set<double> stateCommits;  // commit times of state-caused renders
  double actualMs = 0;
  bool hasActual = false;
  int unstableOnly = 0;  // renders caused only by props whose changed keys are all functions / objects
};

Json finding(const char *rule, const char *severity, const std::string &message, Json evidence) {
  Json f = Json::object();
  f.set("rule", Json::string(rule));
  f.set("severity", Json::string(severity));
  f.set("message", Json::string(message));
  f.set("evidence", std::move(evidence));
  return f;
}

std::string joinKeys(const std::set<std::string> &keys, size_t max = 6) {
  std::string out;
  size_t n = 0;
  for (auto &k : keys) {
    if (n++ >= max) {
      out += ", …";
      break;
    }
    if (!out.empty()) out += ", ";
    out += k.size() > 2 && k[1] == ':' ? k.substr(2) : k;
  }
  return out;
}

std::string fmt(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.1f", v);
  return b;
}

void addRender(Agg &a, const Render &r, double t) {
  a.type = r.type;
  if (a.owner.empty()) a.owner = r.owner;
  a.memo = a.memo || r.memo;
  a.renders++;
  if (r.cause & CMount) a.mounts++;
  for (int bit : {CMount, CProps, CState, CContext, CParent}) {
    if (r.cause & bit) a.causes[bit]++;
  }
  bool identityOnly = (r.cause & CProps) && !(r.cause & (CState | CContext | CMount)) && !r.keys.empty();
  for (auto &k : r.keys) {
    a.keys.insert(k);
    if (k.size() < 2 || (k[0] != 'f' && k[0] != 'o')) identityOnly = false;
  }
  if (identityOnly) a.unstableOnly++;
  if ((r.cause & CState) && !(r.cause & CMount)) a.stateCommits.insert(t);
  for (int h : r.hosts) a.hosts.insert(h);
  if (r.actualMs >= 0) {
    a.actualMs += r.actualMs;
    a.hasActual = true;
  }
}

std::string causeText(const Agg &a) {
  std::string why;
  for (auto &kv : a.causes) why += (why.empty() ? "" : ", ") + std::string(causeName(kv.first)) + " ×" + std::to_string(kv.second);
  return why;
}

} // namespace

Json analyze(const Session &s) {
  Json out = Json::object();
  out.set("tag", Json::string(s.tag));
  double stop = s.stop >= 0 ? s.stop : nowMs();
  out.set("durationMs", Json::number(r2(stop - s.start)));
  out.set("running", Json::boolean(s.stop < 0));
  if (s.truncated) out.set("truncated", Json::boolean(true));
  if (s.reloaded) out.set("reloaded", Json::boolean(true));

  // Interactions: from each mark to the next (what happened before the first one is "before").
  std::vector<Window> windows;
  std::vector<Mark> marks = s.marks;
  std::sort(marks.begin(), marks.end(), [](const Mark &a, const Mark &b) { return a.t < b.t; });
  if (marks.empty()) {
    windows.push_back({"the whole recording", s.start, stop});
  } else {
    if (marks.front().t > s.start) windows.push_back({"before the first action", s.start, marks.front().t});
    for (size_t i = 0; i < marks.size(); i++) windows.push_back({marks[i].what, marks[i].t, i + 1 < marks.size() ? marks[i + 1].t : stop});
  }

  Json interactions = Json::array();
  Json findings = Json::array();
  std::vector<size_t> findingWindow;  // the window index of each finding, for merging
  auto push = [&](Json f, size_t w) {
    findings.push(std::move(f));
    findingWindow.push_back(w);
  };
  size_t totalRenders = 0, reactCommits = 0;
  for (auto &rc : s.renders) totalRenders += rc.renders.size();
  for (auto &c : s.commits) reactCommits += c.source == 1;

  for (size_t wi = 0; wi < windows.size(); wi++) {
    const Window &w = windows[wi];
    std::vector<const Commit *> commits;
    for (auto &c : s.commits) {
      if (c.t0 >= w.t0 && c.t0 < w.t1) commits.push_back(&c);
    }
    std::vector<const RenderCommit *> rcs;
    for (auto &rc : s.renders) {
      if (rc.t >= w.t0 && rc.t < w.t1) rcs.push_back(&rc);
    }
    size_t windowRenders = 0;
    for (auto *rc : rcs) windowRenders += rc->renders.size();
    if (commits.empty() && windowRenders == 0 && w.label == "before the first action") continue;

    std::unordered_set<int> changed;  // views that changed or have a changed view inside them
    std::map<std::string, int> mutationCounts;
    size_t react = 0;
    double maxCommit = 0, maxMount = 0, lastScreen = -1, walkMs = 0;
    for (auto *c : commits) {
      react += c->source == 1;
      for (auto &m : c->mutations) {
        changed.insert(m.tag);
        mutationCounts[mutationName(m.type)]++;
      }
      for (int t : c->touched) changed.insert(t);
      maxCommit = std::max(maxCommit, c->t1 - c->t0);
      if (c->mutations.empty()) continue;  // nothing to show: no mount follows (Android) and no screen change
      if (c->mountT >= 0) {
        maxMount = std::max(maxMount, c->mountT - c->t1 - c->toolMs);
        lastScreen = std::max(lastScreen, c->mountT);
      } else {
        lastScreen = std::max(lastScreen, c->t1);
      }
    }
    auto viewsChanged = [&](const Agg &a) {
      size_t n = 0;
      for (int h : a.hosts) n += changed.count(h);
      return n;
    };

    // Components by name (for the listing) and by instance (for the rules: one instance rendering
    // again and again, not several instances once each). An instance is its first host view.
    std::map<std::string, Agg> byType, byInstance;
    for (auto *rc : rcs) {
      walkMs += rc->walkMs;
      for (auto &r : rc->renders) {
        addRender(byType[r.type], r, rc->t);
        std::string inst = r.type + "#" + (r.hosts.empty() ? std::string("-") : std::to_string(r.hosts[0]));
        addRender(byInstance[inst], r, rc->t);
      }
    }

    // State (or context) held too high: one component's change rendered many components inside it,
    // and few of them changed anything on screen.
    std::unordered_set<std::string> explained;  // components whose renders a state-too-high finding explains
    for (auto *rc : rcs) {
      const auto &rs = rc->renders;
      for (size_t i = 0; i < rs.size(); i++) {
        const Render &o = rs[i];
        if (!(o.cause & (CState | CContext)) || (o.cause & CMount)) continue;
        std::vector<size_t> under;
        for (size_t j = 0; j < rs.size(); j++) {
          if (j == i) continue;
          for (int p = rs[j].parent, guard = 0; p >= 0 && guard < 500; p = rs[size_t(p)].parent, guard++) {
            if (size_t(p) == i) {
              under.push_back(j);
              break;
            }
          }
        }
        int inside = int(under.size()), useful = 0;
        std::set<std::string> showing;
        for (size_t j : under) {
          bool did = false;
          for (int h : rs[j].hosts) did = did || changed.count(h);
          if (did) {
            useful++;
            showing.insert(rs[j].type);
          }
        }
        if (inside < kStateFanout || useful > inside * kStateUseful) continue;
        for (size_t j : under) explained.insert(rs[j].type);
        Json ev = Json::object();
        ev.set("subject", Json::string(o.type));
        ev.set("rendered", Json::number(inside));
        ev.set("changedSomething", Json::number(useful));
        if (o.actualMs >= 0) ev.set("renderMs", Json::number(r2(o.actualMs)));
        std::string what = (o.cause & CState) ? "state" : "context";
        push(finding("state-too-high", "warning",
                     o.type + "'s " + what + " change rendered " + std::to_string(inside) + " components inside it" +
                         (o.actualMs >= 0 ? " (" + fmt(o.actualMs) + " ms)" : std::string()) + " during " + w.label + ", and only " +
                         std::to_string(useful) + (showing.empty() ? std::string() : " (" + joinKeys(showing, 3) + ")") +
                         " changed what is shown: move the " + what + " down into the component that shows it, or memoize the others.",
                     std::move(ev)),
             wi);
      }
    }

    // Instance rules.
    std::set<std::string> wastedDone, unstableDone, animationDone;
    for (auto &kv : byInstance) {
      const Agg &a = kv.second;
      size_t did = viewsChanged(a);
      bool onlyMounts = a.mounts == a.renders;
      // Rendered again and again and changed nothing on screen.
      if (a.renders >= kWastedRenders && !onlyMounts && !a.hosts.empty() && did == 0 && !explained.count(a.type) && wastedDone.insert(a.type).second) {
        Json ev = Json::object();
        ev.set("subject", Json::string(a.type));
        ev.set("renders", Json::number(a.renders));
        ev.set("views", Json::number(double(a.hosts.size())));
        ev.set("viewsUpdated", Json::number(0));
        ev.set("causes", Json::string(causeText(a)));
        bool fromProps = a.causes.count(CParent) || a.unstableOnly;
        std::string fix = fromProps ? "wrap it in React.memo" + std::string(a.owner.empty() ? "" : " and keep the props " + a.owner + " passes stable (useCallback / useMemo)")
                                    : "find what changes in its " + std::string(a.causes.count(CContext) ? "context" : "state") + " without changing what it shows";
        push(finding("wasted-render", "warning",
                     "one " + a.type + " rendered " + std::to_string(a.renders) + " times during " + w.label + " and none of its " +
                         std::to_string(a.hosts.size()) + " views changed (" + causeText(a) + "): " + fix + ".",
                     std::move(ev)),
             wi);
      }
      // A memo component re-rendered only because a function / object prop got a new identity, and
      // nothing it shows changed (new data that changes nothing is the same waste).
      if (a.memo && !a.hosts.empty() && a.unstableOnly >= kUnstableRenders && did == 0 && unstableDone.insert(a.type).second) {
        Json ev = Json::object();
        ev.set("subject", Json::string(a.type));
        ev.set("renders", Json::number(a.unstableOnly));
        ev.set("props", Json::string(joinKeys(a.keys)));
        ev.set("viewsUpdated", Json::number(0));
        push(finding("unstable-prop", "warning",
                     "memo(" + a.type + ") re-rendered " + std::to_string(a.unstableOnly) + " times for new " + joinKeys(a.keys) +
                         (a.owner.empty() ? "" : " from " + a.owner) +
                         " and nothing it shows changed: create them with useCallback / useMemo (or move them out of the render).",
                     std::move(ev)),
             wi);
      }
      // One instance re-rendered from its own state in distinct commits on every frame: an
      // animation driven by setState.
      if (!a.hosts.empty() && int(a.stateCommits.size()) >= kFrameRenders && !animationDone.count(a.type)) {
        std::vector<double> t(a.stateCommits.begin(), a.stateCommits.end());
        int best = 0;
        for (size_t i = 0, j = 0; i < t.size(); i++) {
          while (t[i] - t[j] > 1000) j++;
          best = std::max(best, int(i - j + 1));
        }
        if (best >= kFrameRenders) {
          animationDone.insert(a.type);
          Json ev = Json::object();
          ev.set("subject", Json::string(a.type));
          ev.set("stateCommitsInOneSecond", Json::number(best));
          push(finding("animation-on-js", "warning",
                       "one " + a.type + " re-rendered from its own state " + std::to_string(best) + " times within a second (about every " +
                           std::to_string(int(1000 / best)) + " ms) during " + w.label +
                           ": state updated at animation speed runs the JS thread each time; drive the motion with Animated (native driver) or Reanimated, or update less often.",
                       std::move(ev)),
               wi);
        }
      }
    }

    // One context change that rendered many consumers, few of which changed anything.
    for (auto *rc : rcs) {
      int ctx = 0, useful = 0;
      std::set<std::string> names;
      for (auto &r : rc->renders) {
        if (!(r.cause & CContext) || (r.cause & CMount)) continue;
        ctx++;
        names.insert(r.type);
        for (int h : r.hosts) {
          if (changed.count(h)) {
            useful++;
            break;
          }
        }
      }
      if (ctx >= kContextConsumers && useful <= ctx * kContextUseful) {
        Json ev = Json::object();
        ev.set("consumers", Json::number(ctx));
        ev.set("changedSomething", Json::number(useful));
        push(finding("context-fan-out", "warning",
                     "one context change rendered " + std::to_string(ctx) + " consumers (" + joinKeys(names, 5) + ") and only " +
                         std::to_string(useful) + " changed anything: split the context, or select only what each consumer uses.",
                     std::move(ev)),
             wi);
        break;
      }
    }

    // Fabric commits: clones without effect, layout thrash, slow commits.
    std::map<double, int> perMount;
    for (auto *c : commits) {
      bool creates = false;
      for (auto &m : c->mutations) creates = creates || m.type == 1;
      if (c->source == 1 && c->cloned >= kUselessClones && c->mutations.empty()) {
        Json ev = Json::object();
        ev.set("cloned", Json::number(double(c->cloned)));
        push(finding("clone-without-effect", "info",
                     "a React commit during " + w.label + " cloned " + std::to_string(c->cloned) +
                         " existing shadow nodes and changed nothing on screen: a render that produced the same output (memoize the subtree).",
                     std::move(ev)),
             wi);
      }
      if (c->affected >= kLayoutNodes && !creates) {
        Json ev = Json::object();
        ev.set("layoutNodes", Json::number(double(c->affected)));
        push(finding("layout-thrash", "info",
                     "one commit during " + w.label + " laid out " + std::to_string(c->affected) +
                         " existing nodes again: a size change high in the tree (text, images or a container without a fixed size).",
                     std::move(ev)),
             wi);
      }
      if (c->mutations.empty()) continue;
      if (c->source == 1 && c->mountT >= 0) perMount[c->mountT]++;
      double mount = c->mountT >= 0 ? std::max(0.0, c->mountT - c->t1 - c->toolMs) : 0;
      double total = (c->t1 - c->t0) + mount;
      if (c->source == 1 && total > kFrameMs) {
        Json ev = Json::object();
        ev.set("commitMs", Json::number(r2(c->t1 - c->t0)));
        if (c->mountT >= 0) ev.set("mountMs", Json::number(r2(mount)));
        if (c->toolMs > 0) ev.set("uitqMs", Json::number(r2(c->toolMs)));
        push(finding("slow-commit", "warning",
                     "a commit during " + w.label + " took " + fmt(total) + " ms from commit to screen (over one frame, uitq's own time left out): " +
                         std::to_string(c->mutations.size()) + " mutations, " + std::to_string(c->affected) + " layout nodes.",
                     std::move(ev)),
             wi);
      }
    }
    for (auto &kv : perMount) {
      if (kv.second >= 2) {
        Json ev = Json::object();
        ev.set("commits", Json::number(kv.second));
        push(finding("commits-before-mount", "info",
                     std::to_string(kv.second) + " React commits reached the screen in one mount during " + w.label +
                         ": a render followed at once by another (onLayout or an effect that sets state).",
                     std::move(ev)),
             wi);
        break;
      }
    }
    // Views created and deleted again in one interaction: a remount, or flattening flapping.
    {
      std::unordered_map<int, uint8_t> seen;
      std::unordered_map<int, std::string> names;
      for (auto *c : commits) {
        for (auto &m : c->mutations) {
          if (m.type == 1 || m.type == 2) {
            seen[m.tag] |= m.type;
            names[m.tag] = m.component;
          }
        }
      }
      int flapping = 0;
      std::set<std::string> which;
      for (auto &kv : seen) {
        if (kv.second == 3) {
          flapping++;
          which.insert(names[kv.first]);
        }
      }
      if (flapping >= 3) {
        Json ev = Json::object();
        ev.set("views", Json::number(flapping));
        push(finding("views-recreated", "info",
                     std::to_string(flapping) + " native views (" + joinKeys(which, 4) + ") were created and destroyed again during " + w.label +
                         ": a remount (a changing key) or a prop that toggles view flattening (opacity, a handler, overflow).",
                     std::move(ev)),
             wi);
      }
    }

    // The listing, by name.
    std::vector<const Agg *> ranked;
    for (auto &kv : byType) ranked.push_back(&kv.second);
    std::sort(ranked.begin(), ranked.end(), [](const Agg *a, const Agg *b) { return a->renders != b->renders ? a->renders > b->renders : a->type < b->type; });
    Json comps = Json::array();
    for (auto *a : ranked) {
      if (comps.a.size() >= 30) break;
      Json c = Json::object();
      c.set("type", Json::string(a->type));
      if (!a->owner.empty()) c.set("owner", Json::string(a->owner));
      c.set("renders", Json::number(a->renders));
      Json causes = Json::object();
      for (auto &kv : a->causes) causes.set(causeName(kv.first), Json::number(kv.second));
      c.set("causes", std::move(causes));
      if (!a->keys.empty()) c.set("changedProps", Json::string(joinKeys(a->keys)));
      c.set("views", Json::number(double(a->hosts.size())));
      c.set("viewsUpdated", Json::number(double(viewsChanged(*a))));
      if (a->hasActual) c.set("renderMs", Json::number(r2(a->actualMs)));
      comps.push(std::move(c));
    }

    Json iv = Json::object();
    iv.set("label", Json::string(w.label));
    iv.set("startMs", Json::number(r2(w.t0 - s.start)));
    iv.set("durationMs", Json::number(r2(w.t1 - w.t0)));
    iv.set("commits", Json::number(double(commits.size())));
    iv.set("reactCommits", Json::number(double(react)));
    size_t renders = 0;
    for (auto *rc : rcs) renders += rc->renders.size();
    iv.set("renders", Json::number(double(renders)));
    Json mc = Json::object();
    for (auto &kv : mutationCounts) mc.set(kv.first, Json::number(kv.second));
    iv.set("mutations", std::move(mc));
    if (lastScreen >= 0 && w.label != "before the first action") iv.set("screenDoneMs", Json::number(r2(lastScreen - w.t0)));
    iv.set("maxCommitMs", Json::number(r2(maxCommit)));
    iv.set("maxMountMs", Json::number(r2(maxMount)));
    iv.set("recordingMs", Json::number(r2(walkMs)));  // what recording the renders cost on the JS thread
    iv.set("components", std::move(comps));
    interactions.push(std::move(iv));
  }
  out.set("commits", Json::number(double(s.commits.size())));
  out.set("reactCommits", Json::number(double(reactCommits)));
  out.set("renders", Json::number(double(totalRenders)));
  out.set("interactions", std::move(interactions));

  // The same finding about the same component in several interactions: said once, with the count of
  // interactions it was seen in.
  Json merged = Json::array();
  std::map<std::string, size_t> at;
  std::vector<std::set<size_t>> seenIn;
  for (size_t k = 0; k < findings.a.size(); k++) {
    Json &f = findings.a[k];
    const Json *ev = f.get("evidence");
    const Json *subj = ev ? ev->get("subject") : nullptr;
    std::string key = (f.get("rule") ? f.get("rule")->s : "") + "|" + (subj && subj->isStr() ? subj->s : "#" + std::to_string(k));
    auto it = at.find(key);
    if (it == at.end()) {
      at[key] = merged.a.size();
      merged.push(f);
      seenIn.push_back({findingWindow[k]});
    } else {
      seenIn[it->second].insert(findingWindow[k]);
    }
  }
  for (size_t k = 0; k < merged.a.size(); k++) {
    Json &g = merged.a[k];
    g.set("interactions", Json::number(double(seenIn[k].size())));
    if (seenIn[k].size() > 1) g.set("message", Json::string(g.get("message")->s + " Seen in " + std::to_string(seenIn[k].size()) + " interactions."));
  }
  out.set("findings", std::move(merged));
  return out;
}

} // namespace uitq::perf

extern "C" unsigned long long UiTreeQueryPerfMark(const char *what) {
  return what && uitq::perf::active() ? uitq::perf::mark(what) : 0;
}

extern "C" void UiTreeQueryPerfUnmark(unsigned long long id) { uitq::perf::unmark(id); }
