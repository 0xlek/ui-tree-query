#include "Perf.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <memory>
#include <unordered_set>

namespace uitq::perf {

namespace {

// Per batch (one chunk, a few hundred ms): the server holds the recording, the app only what is unsent.
constexpr size_t kMaxRenderCommits = 3000;  // commits that recorded renders
constexpr size_t kMaxEmptyWalks = 20000;    // commits that recorded none (kept for their JS-thread time)
constexpr size_t kMaxRenders = 200000;      // component records
constexpr size_t kMaxMarks = 500;

std::mutex gMu;
Batch gBatch;
size_t gRenderCount = 0, gWithRenders = 0, gEmpty = 0;
uint32_t gProc = 0;
uint32_t gNextMark = 0;
std::atomic<bool> gActive{false};  // read on every commit, by the JS and UI threads: no lock

void clearLocked() {
  gBatch = Batch();
  gRenderCount = gWithRenders = gEmpty = 0;
}

} // namespace

double nowMs() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool active() { return gActive.load(std::memory_order_relaxed); }

void begin(const std::string &) {
  std::lock_guard<std::mutex> lock(gMu);
  clearLocked();
  gActive = true;
}

void end() {
  std::lock_guard<std::mutex> lock(gMu);
  gActive = false;
}

void setProc(uint32_t proc) {
  std::lock_guard<std::mutex> lock(gMu);
  gProc = proc;
}

uint64_t mark(const std::string &what) {
  double t = nowMs();
  std::lock_guard<std::mutex> lock(gMu);
  if (!gActive || gBatch.marks.size() >= kMaxMarks) return 0;
  uint64_t id = (uint64_t(gProc) << 32) | ++gNextMark;
  gBatch.marks.push_back({t, what, id});
  return id;
}

namespace {
std::mutex gToolMu;
std::deque<std::pair<double, double>> gToolSpans;  // recent spans of uitq's own JS-thread work
}  // namespace

void toolSpan(double start, double end) {
  if (!(end > start)) return;
  std::lock_guard<std::mutex> lock(gToolMu);
  gToolSpans.push_back({start, end});
  while (gToolSpans.size() > 64) gToolSpans.pop_front();
}

void jsProbe(double sentMs) {
  double now = nowMs();
  double lag = now - sentMs;
  if (!(lag >= kJsLagMs) || lag > 600000) return;
  {
    // uitq's own reads in that time are not the app's long task.
    std::lock_guard<std::mutex> lock(gToolMu);
    for (auto &[a, b] : gToolSpans) lag -= std::max(0.0, std::min(b, now) - std::max(a, sentMs));
  }
  if (lag < kJsLagMs) return;
  std::lock_guard<std::mutex> lock(gMu);
  if (!gActive || gBatch.jsLags.size() >= 5000) return;
  gBatch.jsLags.push_back({sentMs, lag});
}

void unmark(uint64_t id) {
  if (!id) return;
  std::lock_guard<std::mutex> lock(gMu);
  for (size_t i = gBatch.marks.size(); i-- > 0;) {
    if (gBatch.marks[i].id == id) {
      gBatch.marks.erase(gBatch.marks.begin() + long(i));
      return;
    }
  }
  gBatch.unmarks.push_back(id);  // already sent: the server's copy is taken back
}

void addRenders(RenderCommit &&rc) {
  std::lock_guard<std::mutex> lock(gMu);
  if (!gActive) return;
  if (rc.truncated) gBatch.truncated = true;
  bool empty = rc.renders.empty();
  if (empty ? gEmpty >= kMaxEmptyWalks : (gWithRenders >= kMaxRenderCommits || gRenderCount + rc.renders.size() > kMaxRenders)) {
    if (!empty) gBatch.truncated = true;
    return;
  }
  gRenderCount += rc.renders.size();
  gWithRenders += !empty;
  gEmpty += empty;
  gBatch.renders.push_back(std::move(rc));
}

void addNames(ViewNames &&names) {
  std::lock_guard<std::mutex> lock(gMu);
  if (!gActive) return;
  for (auto &n : names) gBatch.names.push_back(std::move(n));
}

Batch takeBatch() {
  std::lock_guard<std::mutex> lock(gMu);
  Batch out = std::move(gBatch);
  clearLocked();
  return out;
}

void reset() {
  std::lock_guard<std::mutex> lock(gMu);
  clearLocked();
  gActive = false;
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

// ---- CommitRecorder -----------------------------------------------------------------------------

void CommitRecorder::willCommit(uint64_t thread, int surface, int source, Tree oldRoot, double t) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!recording_) return;
  if (raw_.size() >= kMaxPending) {
    truncated_ = true;
    return;
  }
  RawCommit c;
  c.t0 = t;
  c.surface = surface;
  c.source = source;
  c.oldRoot = std::move(oldRoot);
  c.id = ++nextId_;
  pairing_.will(thread, surface, size_t(c.id));
  raw_.push_back(std::move(c));
}

void CommitRecorder::didCommit(uint64_t thread, int surface, Tree root, size_t affected, double t) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!recording_) return;
  long id = pairing_.did(thread, surface);
  if (id < 0) return;
  auto it = std::find_if(raw_.rbegin(), raw_.rend(), [&](const RawCommit &r) { return r.id == uint64_t(id); });
  if (it == raw_.rend()) return;  // drained meanwhile (failed by timeout)
  RawCommit &c = *it;
  c.t1 = t;
  c.newRoot = std::move(root);
  c.affected = affected;
  c.done = true;
}

void CommitRecorder::mounted(int surface, uintptr_t root, double t) {
  std::lock_guard<std::mutex> lock(mu_);
  // The newest unsettled commit of this surface whose root this is (an unsettled commit still holds
  // its tree, so the address cannot have been reused); it and every earlier unsettled commit of the
  // surface (coalesced into this mount) reached the screen now.
  for (size_t i = raw_.size(); i-- > 0;) {
    RawCommit &c = raw_[i];
    if (c.settled || !c.done || c.surface != surface || reinterpret_cast<uintptr_t>(c.newRoot.get()) != root) continue;
    for (size_t k = 0; k <= i; k++) {
      RawCommit &e = raw_[k];
      if (!e.settled && e.done && e.surface == surface) {
        e.mountT = t;
        e.settled = true;
      }
    }
    return;
  }
}

void CommitRecorder::start() {
  std::vector<RawCommit> drop;  // released outside the lock
  {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto &r : raw_) {
      if (r.keep) kept_->push_back(r);
    }
    drop = std::move(raw_);
    raw_.clear();
    pairing_.clear();
    truncated_ = false;
    generation_++;
    recording_ = true;
  }
}

void CommitRecorder::stop() {
  std::lock_guard<std::mutex> lock(mu_);
  recording_ = false;
  pairing_.clear();
}

void CommitRecorder::reloaded() {
  std::lock_guard<std::mutex> lock(mu_);
  pairing_.clear();
  for (auto &r : raw_) {
    r.keep = true;
    r.settled = true;  // its mount, if any, will never be seen now
  }
}

std::vector<Commit> CommitRecorder::drain(double now, bool all, const std::function<bool()> &runtimeAlive, bool *truncated) {
  std::vector<RawCommit> take;
  uint64_t gen;
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (truncated && truncated_) *truncated = true;
    truncated_ = false;
    bool finish = all || !recording_;
    std::vector<RawCommit> rest;
    for (auto &r : raw_) {
      bool failed = !r.done && (finish || now - r.t0 > kSettleMs);
      if (failed) {
        take.push_back(std::move(r));  // released below, never converted
        continue;
      }
      if (r.done && !r.settled && (finish || now - r.t1 > kSettleMs)) r.settled = true;  // never mounted
      if (r.done && r.settled) take.push_back(std::move(r));
      else rest.push_back(std::move(r));
    }
    raw_ = std::move(rest);
    gen = generation_;
  }
  std::vector<RawCommit> done;
  for (auto &r : take) {
    if (r.done) done.push_back(r);
  }
  std::vector<Commit> out;
  if (!done.empty()) {
    try {
      out = convert_(done);
    } catch (...) {
    }
  }
  bool alive = !runtimeAlive || runtimeAlive();
  {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto &r : take) {
      if (r.keep || !alive) kept_->push_back(r);
    }
    if (generation_ != gen) out.clear();  // a new recording started meanwhile
  }
  done.clear();
  take.clear();  // the trees are released here, outside the lock (unless kept above)
  return out;
}

size_t CommitRecorder::pendingCommits() {
  std::lock_guard<std::mutex> lock(mu_);
  return raw_.size();
}

size_t CommitRecorder::keptCommits() {
  std::lock_guard<std::mutex> lock(mu_);
  return kept_->size();
}

} // namespace uitq::perf

extern "C" unsigned long long UiTreeQueryPerfMark(const char *what) {
  return what && uitq::perf::active() ? uitq::perf::mark(what) : 0;
}

extern "C" void UiTreeQueryPerfUnmark(unsigned long long id) { uitq::perf::unmark(id); }
extern "C" int UiTreeQueryPerfActive(void) { return uitq::perf::active() ? 1 : 0; }
extern "C" double UiTreeQueryPerfNowMs(void) { return uitq::perf::nowMs(); }
extern "C" void UiTreeQueryPerfJsProbe(double sentMs) { uitq::perf::jsProbe(sentMs); }
