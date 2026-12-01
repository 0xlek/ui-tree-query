// Trace recorder storage, frame clock, native watch registry and commands. See Trace.hpp for the
// write-path rules: append() must stay lock-free and allocation-free.
#include "Glob.hpp"
#include "Trace.hpp"
#include "UiTreeQueryCore.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <pthread.h>

namespace uitq::trace {

namespace {

constexpr int kRecs = 16;
constexpr int kInline = 12;
constexpr uint32_t kDefaultCapacity = 16384;
constexpr uint32_t kMinCapacity = 256;
constexpr uint32_t kMaxCapacity = 1u << 18;  // 320 bytes per slot: 84 MB at most
constexpr uint32_t kArenaBytes = 1u << 20;
constexpr uint32_t kVsyncCap = 1u << 16;  // ~9 min at 120 Hz
constexpr double kDefaultMaxMs = 10000;
constexpr double kMaxMaxMs = 300000;
constexpr double kKeepAfterStopMs = 30 * 60 * 1000.0;
constexpr size_t kInternCap = 8192;  // power of two

struct Slot {
  std::atomic<uint64_t> seq{0};  // write index + 1 once the slot is complete; 0 while being written
  int64_t t = 0;
  uint32_t frame = 0;
  uint32_t name = 0;
  uint8_t kind = 0;
  uint8_t thread = 0;
  uint8_t n = 0;     // fields in this slot
  uint8_t cont = 0;  // 0 = first slot of an entry, k = k-th continuation
  Field f[kInline];
};

struct Rec {
  std::atomic<int> state{0};  // 0 free, 1 running, 2 stopped
  std::atomic<uint32_t> gen{0};
  char tag[64] = {};
  size_t tagLen = 0;
  int64_t startNs = 0;
  std::atomic<int64_t> stopNs{0};
  double startEpochMs = 0;
  std::atomic<double> stopEpochMs{0};
  int64_t maxNs = 0;
  bool keepLast = false;
  bool interps = true;
  Slot *slots = nullptr;  // read under gMu (dump, list); append() reads `buf`
  uint32_t cap = 0;
  // The buffer and its capacity, published together: a writer that passed the running check just
  // before a restart with another capacity must not pair the old buffer with the new capacity.
  std::atomic<struct SlotBuf *> buf{nullptr};
  char *arena = nullptr;
  std::atomic<uint32_t> arenaW{0};
  std::atomic<uint64_t> w{0};
  std::atomic<uint64_t> lost{0};
  std::atomic<uint64_t> lostStrings{0};
  // Cost of the native sampler on the main thread while this recording ran (self-measured).
  std::atomic<uint64_t> samplerTicks{0}, samplerNs{0}, samplerMaxNs{0};
  int64_t *vsync = nullptr;
  std::atomic<uint32_t> vsyncN{0};
  std::atomic<int> stopReason{0};  // index into kStopReasons
  double refreshHz = 60;
  // Watch patterns (pattern, props); written under gMu.
  std::vector<std::pair<std::string, uint32_t>> watches;
};

const char *kStopReasons[] = {"", "stopped", "max-duration", "replaced", "cleared"};

struct WatchEntry {
  std::string testID;
  uint32_t name = 0;
  uint32_t props[kRecs] = {};  // per recording
  double last[SCount];
  bool hasLast = false;
};

Rec gRecs[kRecs];
std::mutex gMu;  // start/stop/clear/watch registry; never taken by append()
struct SlotBuf {
  uint32_t cap;
  std::unique_ptr<Slot[]> slots;
};
std::vector<std::unique_ptr<SlotBuf>> gSlotBufs;     // buffers in use by a recording
// Buffers replaced by a different capacity: a writer that passed the running check just before the
// swap may still be copying into one, so they are freed only after kRetireNs.
std::vector<std::pair<int64_t, std::unique_ptr<SlotBuf>>> gRetired;
constexpr int64_t kRetireNs = 5'000'000'000;
std::vector<std::unique_ptr<char[]>> gArenaBufs;
std::vector<std::unique_ptr<int64_t[]>> gVsyncBufs;
std::atomic<int> gRunning{0};
std::atomic<int> gInterps{0};
std::atomic<uint32_t> gFrame{0};
std::atomic<uint32_t> gWatchVersion{1};
std::atomic<double> gRefreshHz{60};
std::atomic<double> gScreenW{0}, gScreenH{0};
std::atomic<double> gPixel{1.0 / 3};
std::vector<WatchEntry> gWatch;  // guarded by gMu
uint32_t gWatchBuiltFor = 0;

std::atomic<uintptr_t> gJsThread{0}, gMainThread{0};
std::atomic<UiTreeQueryTraceWakeFn> gWake{nullptr};

// Tells the platform to start its frame source (a recording started from JS needs vsyncs and samples).
void wake() {
  if (auto fn = gWake.load()) fn();
}

struct InternSlot {
  std::atomic<const std::string *> s{nullptr};
};
InternSlot gIntern[kInternCap];
std::mutex gInternMu;

uint64_t fnv(const char *s, size_t n) {
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < n; i++) h = (h ^ uint8_t(s[i])) * 1099511628211ull;
  return h;
}

const std::string &keyName(uint32_t id) {
  static const std::string empty = "?";
  if (id == 0 || id > kInternCap) return empty;
  const std::string *p = gIntern[id - 1].s.load(std::memory_order_acquire);
  return p ? *p : empty;
}

uint32_t parseProps(const Json *props) {
  if (!props || !props->isArr() || props->a.empty()) return PFrame | POpacity | PTransform | PBackground;
  uint32_t m = 0;
  for (auto &v : props->a) {
    if (!v.isStr()) continue;
    if (v.s == "frame") m |= PFrame;
    else if (v.s == "opacity") m |= POpacity;
    else if (v.s == "transform") m |= PTransform;
    else if (v.s == "backgroundColor") m |= PBackground;
    else if (v.s == "radius" || v.s == "borderRadius") m |= PRadius;
    else if (v.s == "shadow" || v.s == "elevation") m |= PShadow;
    else if (v.s == "all") m |= PFrame | POpacity | PTransform | PBackground | PRadius | PShadow;
  }
  return m ? m : PFrame | POpacity | PTransform;
}

double epochMs() {
  return double(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count()) / 1000.0;
}

int handleOf(int idx) { return int((gRecs[idx].gen.load(std::memory_order_relaxed) & 0xFFFFFF) << 5) | idx; }

void stopRec(Rec &r, int reason) {
  int expected = 1;
  if (!r.state.compare_exchange_strong(expected, 2, std::memory_order_acq_rel)) return;
  r.stopNs.store(nowNs(), std::memory_order_relaxed);
  r.stopEpochMs.store(epochMs(), std::memory_order_relaxed);
  r.stopReason.store(reason, std::memory_order_relaxed);
  gRunning.fetch_sub(1, std::memory_order_relaxed);
  if (r.interps) gInterps.fetch_sub(1, std::memory_order_relaxed);
  if (!r.watches.empty()) gWatchVersion.fetch_add(1, std::memory_order_release);
}

void purgeLocked(double now) {
  for (auto &r : gRecs) {
    if (r.state.load() == 2 && now - r.stopEpochMs.load() >= kKeepAfterStopMs) r.state.store(0);
  }
}

int findAny(const std::string &tag) {
  for (int i = 0; i < kRecs; i++) {
    Rec &r = gRecs[i];
    if (r.state.load() != 0 && r.tagLen == tag.size() && std::memcmp(r.tag, tag.data(), tag.size()) == 0) return i;
  }
  return -1;
}

int startLocked(const std::string &tag, const Json &opts) {
  if (tag.empty() || tag.size() >= sizeof(Rec::tag)) return -1;
  purgeLocked(epochMs());
  int existing = findAny(tag);
  if (existing >= 0 && gRecs[existing].state.load() == 1) return handleOf(existing);  // idempotent while running
  int idx = existing;
  if (idx < 0) {
    for (int i = 0; i < kRecs && idx < 0; i++) if (gRecs[i].state.load() == 0) idx = i;
  }
  if (idx < 0) {
    double oldest = 0;
    for (int i = 0; i < kRecs; i++) {
      Rec &r = gRecs[i];
      if (r.state.load() == 2 && (idx < 0 || r.stopEpochMs.load() < oldest)) { idx = i; oldest = r.stopEpochMs.load(); }
    }
  }
  if (idx < 0) return -1;
  Rec &r = gRecs[idx];
  r.state.store(0, std::memory_order_release);

  auto numOpt = [&](const char *k, double dflt) {
    const Json *v = opts.get(k);
    return v && v->isNum() && std::isfinite(v->n) ? v->n : dflt;
  };
  double maxMs = std::clamp(numOpt("max", kDefaultMaxMs), 50.0, kMaxMaxMs);
  uint32_t cap = uint32_t(std::clamp(numOpt("capacity", kDefaultCapacity), double(kMinCapacity), double(kMaxCapacity)));
  const Json *keep = opts.get("keep");
  const Json *interps = opts.get("interpolations");

  if (!r.slots || r.cap != cap) {
    int64_t now = nowNs();
    gRetired.erase(std::remove_if(gRetired.begin(), gRetired.end(), [&](auto &e) { return now - e.first > kRetireNs; }), gRetired.end());
    for (auto it = gSlotBufs.begin(); it != gSlotBufs.end(); ++it) {
      if ((*it)->slots.get() == r.slots) {
        gRetired.emplace_back(now, std::move(*it));
        gSlotBufs.erase(it);
        break;
      }
    }
    gSlotBufs.emplace_back(new SlotBuf{cap, std::unique_ptr<Slot[]>(new Slot[cap])});
    r.slots = gSlotBufs.back()->slots.get();
    r.cap = cap;
    r.buf.store(gSlotBufs.back().get(), std::memory_order_release);
  } else {
    for (uint32_t i = 0; i < cap; i++) r.slots[i].seq.store(0, std::memory_order_relaxed);
  }
  if (!r.arena) { gArenaBufs.emplace_back(new char[kArenaBytes]); r.arena = gArenaBufs.back().get(); }
  if (!r.vsync) { gVsyncBufs.emplace_back(new int64_t[kVsyncCap]); r.vsync = gVsyncBufs.back().get(); }

  std::memcpy(r.tag, tag.data(), tag.size());
  r.tag[tag.size()] = 0;
  r.tagLen = tag.size();
  r.maxNs = int64_t(maxMs * 1e6);
  r.keepLast = keep && keep->isStr() && keep->s == "last";
  r.interps = !(interps && interps->t == Json::T::Bool && !interps->b);
  r.w.store(0);
  r.lost.store(0);
  r.lostStrings.store(0);
  r.arenaW.store(0);
  r.vsyncN.store(0);
  r.samplerTicks.store(0);
  r.samplerNs.store(0);
  r.samplerMaxNs.store(0);
  r.stopNs.store(0);
  r.stopEpochMs.store(0);
  r.stopReason.store(0);
  r.refreshHz = gRefreshHz.load();
  r.watches.clear();
  if (const Json *wt = opts.get("watch"); wt && wt->isObj()) {
    uint32_t props = parseProps(wt->get("props"));
    if (const Json *ids = wt->get("ids"); ids && ids->isArr()) {
      for (auto &id : ids->a) {
        if (!id.isStr() || id.s.empty()) continue;
        bool dup = false;
        for (auto &[p, pr] : r.watches) if (p == id.s) { pr |= props; dup = true; }
        if (!dup) r.watches.emplace_back(id.s, props);
      }
    }
  }
  r.gen.fetch_add(1);
  r.startEpochMs = epochMs();
  r.startNs = nowNs();
  gRunning.fetch_add(1);
  if (r.interps) gInterps.fetch_add(1);
  r.state.store(1, std::memory_order_release);
  if (!r.watches.empty()) gWatchVersion.fetch_add(1, std::memory_order_release);
  wake();
  return handleOf(idx);
}

// Rebuilds the concrete watch entries' per-recording props after a watch change (gMu held).
void refreshWatchLocked() {
  uint32_t v = gWatchVersion.load(std::memory_order_acquire);
  if (v == gWatchBuiltFor) return;
  gWatchBuiltFor = v;
  for (auto &e : gWatch) {
    for (int i = 0; i < kRecs; i++) {
      e.props[i] = 0;
      Rec &r = gRecs[i];
      if (r.state.load() != 1) continue;
      for (auto &[pattern, props] : r.watches) if (uitq::globMatch(pattern, e.testID)) e.props[i] |= props;
    }
    e.hasLast = false;
  }
}

// A recording's raw contents, copied out under gMu (the slots validated by their seq, the arena's
// strings), so the events can be built and analysed without the lock.
struct RawSlot {
  int64_t t;
  uint32_t frame, name;
  uint8_t kind;
  uint8_t thread, n, cont;
  Field f[kInline];
};
struct Snapshot {
  Decoded d;  // tag, duration, lost, vsync, refresh rate, watched views
  int64_t startNs = 0;
  std::vector<RawSlot> slots;
  std::string arena;
};

Snapshot snapshot(Rec &r) {
  Snapshot sn;
  Decoded &d = sn.d;
  d.tag.assign(r.tag, r.tagLen);
  int64_t end = r.state.load() == 1 ? nowNs() : r.stopNs.load();
  d.durationMs = double(end - r.startNs) / 1e6;
  d.lost = r.lost.load();
  d.screenW = gScreenW.load();
  d.screenH = gScreenH.load();
  d.pixel = gPixel.load();
  sn.startNs = r.startNs;
  uint32_t vn = std::min(r.vsyncN.load(std::memory_order_acquire), kVsyncCap);
  d.vsyncMs.reserve(vn);
  for (uint32_t i = 0; i < vn; i++) d.vsyncMs.push_back(double(r.vsync[i] - r.startNs) / 1e6);
  d.refreshHz = r.refreshHz;
  if (vn > 8) {
    std::vector<double> gaps;
    for (uint32_t i = 1; i < vn; i++) gaps.push_back(d.vsyncMs[i] - d.vsyncMs[i - 1]);
    std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
    double med = gaps[gaps.size() / 2];
    if (med > 0.4) d.refreshHz = std::round(1000.0 / med);
  }
  uint64_t W = r.w.load(std::memory_order_acquire);
  uint64_t from = 0, to = W;
  if (r.keepLast) { if (W > r.cap) from = W - r.cap; }
  else to = std::min<uint64_t>(W, r.cap);
  if (r.keepLast && W > r.cap) d.lost += W - r.cap;
  sn.slots.reserve(size_t(to - from));
  for (uint64_t w = from; w < to; w++) {
    Slot &s = r.slots[w % r.cap];
    uint64_t s1 = s.seq.load(std::memory_order_acquire);
    if (s1 != w + 1) continue;
    RawSlot c;
    c.t = s.t; c.frame = s.frame; c.name = s.name; c.kind = s.kind; c.thread = s.thread;
    c.n = std::min<uint8_t>(s.n, kInline); c.cont = s.cont;
    std::memcpy(c.f, s.f, sizeof(Field) * c.n);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (s.seq.load(std::memory_order_relaxed) != s1) continue;
    sn.slots.push_back(c);
  }
  if (r.arena) sn.arena.assign(r.arena, std::min<uint64_t>(r.arenaW.load(std::memory_order_acquire), kArenaBytes));
  for (auto &e : gWatch) {
    for (int i = 0; i < kRecs; i++) {
      if (&gRecs[i] == &r && e.props[i]) { d.watched.push_back(e.testID); break; }
    }
  }
  return sn;
}

Value valueOf(const std::string &arena, const Field &f) {
  Value v;
  v.type = f.type;
  v.num = f.num;
  if (f.type == FStr && f.strLen && uint64_t(f.strOff) + f.strLen <= arena.size()) v.str.assign(arena, f.strOff, f.strLen);
  return v;
}

// The events from a snapshot: no lock (names come from the lock-free intern table).
Decoded build(Snapshot &&sn) {
  Decoded d = std::move(sn.d);
  d.events.reserve(sn.slots.size());
  for (const RawSlot &c : sn.slots) {
    if (c.cont > 0) {
      if (d.events.empty()) continue;
      for (int i = 0; i < c.n; i++) d.events.back().fields.emplace_back(keyName(c.f[i].key), valueOf(sn.arena, c.f[i]));
      continue;
    }
    Event e;
    e.t = double(c.t - sn.startNs) / 1e6;
    e.frame = c.frame;
    e.thread = c.thread;
    e.kind = c.kind;
    e.name = keyName(c.name);
    for (int i = 0; i < c.n; i++) e.fields.emplace_back(keyName(c.f[i].key), valueOf(sn.arena, c.f[i]));
    d.events.push_back(std::move(e));
  }
  std::stable_sort(d.events.begin(), d.events.end(), [](const Event &a, const Event &b) { return a.t < b.t; });
  return d;
}


Json eventJson(const Event &e) {
  Json j = Json::object();
  j.set("t", Json::number(std::round(e.t * 1000) / 1000));
  j.set("frame", Json::number(e.frame));
  j.set("thread", Json::string(threadName(e.thread)));
  j.set("kind", Json::string(kindName(e.kind)));
  j.set("name", Json::string(e.name));
  Json data = Json::object();
  for (auto &[k, v] : e.fields) {
    if (v.type == FNum) data.set(k, Json::number(v.num));
    else if (v.type == FBool) data.set(k, Json::boolean(v.num != 0));
    else if (v.type == FStr) data.set(k, Json::string(v.str));
    else data.set(k, Json());
  }
  j.set("data", std::move(data));
  return j;
}

Json summaryJson(Rec &r) {
  Json j = Json::object();
  j.set("tag", Json::string(std::string(r.tag, r.tagLen)));
  int st = r.state.load();
  j.set("status", Json::string(st == 1 ? "recording" : "stopped"));
  if (st == 2) j.set("stopReason", Json::string(kStopReasons[r.stopReason.load()]));
  j.set("startedAt", Json::number(r.startEpochMs));
  int64_t end = st == 1 ? nowNs() : r.stopNs.load();
  j.set("durationMs", Json::number(std::round(double(end - r.startNs) / 1e5) / 10));
  uint64_t W = r.w.load();
  j.set("slots", Json::number(double(r.keepLast ? std::min<uint64_t>(W, r.cap) : std::min<uint64_t>(W, r.cap))));
  j.set("capacity", Json::number(r.cap));
  j.set("keep", Json::string(r.keepLast ? "last" : "first"));
  j.set("maxMs", Json::number(double(r.maxNs) / 1e6));
  uint64_t lost = r.lost.load() + (r.keepLast && W > r.cap ? W - r.cap : 0);
  j.set("lost", Json::number(double(lost)));
  j.set("frames", Json::number(std::min(r.vsyncN.load(), kVsyncCap)));
  j.set("interpolations", Json::boolean(r.interps));
  if (uint64_t ticks = r.samplerTicks.load()) {
    Json o = Json::object();
    o.set("ticks", Json::number(double(ticks)));
    o.set("avgUs", Json::number(std::round(double(r.samplerNs.load()) / double(ticks) / 10) / 100));
    o.set("maxUs", Json::number(std::round(double(r.samplerMaxNs.load()) / 10) / 100));
    j.set("sampler", std::move(o));
  }
  if (!r.watches.empty()) {
    Json w = Json::array();
    for (auto &[p, props] : r.watches) w.push(Json::string(p));
    j.set("watch", std::move(w));
  }
  return j;
}

Json error(const std::string &msg) {
  Json j = Json::object();
  j.set("ok", Json::boolean(false));
  j.set("error", Json::string(msg));
  return j;
}

} // namespace

// ---- write path -----------------------------------------------------------------------------------

int64_t nowNs() {
#if defined(__APPLE__)
  // CADisplayLink timestamps are CACurrentMediaTime: mach absolute time, which pauses in sleep.
  return int64_t(clock_gettime_nsec_np(CLOCK_UPTIME_RAW));
#else
  // Choreographer frame times are System.nanoTime: CLOCK_MONOTONIC.
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
#endif
}

uint32_t intern(const char *s, size_t n) {
  uint64_t h = fnv(s, n);
  for (size_t i = 0; i < kInternCap; i++) {
    size_t idx = (h + i) & (kInternCap - 1);
    const std::string *p = gIntern[idx].s.load(std::memory_order_acquire);
    if (!p) {
      std::lock_guard<std::mutex> lock(gInternMu);
      p = gIntern[idx].s.load(std::memory_order_acquire);
      if (!p) {
        p = new std::string(s, n);  // first sighting only; never freed (keys are a small stable set)
        gIntern[idx].s.store(p, std::memory_order_release);
        return uint32_t(idx + 1);
      }
    }
    if (p->size() == n && std::memcmp(p->data(), s, n) == 0) return uint32_t(idx + 1);
  }
  return 0;
}

int find(const char *tag, size_t n) {
  if (gRunning.load(std::memory_order_relaxed) == 0) return -1;
  for (int i = 0; i < kRecs; i++) {
    Rec &r = gRecs[i];
    if (r.state.load(std::memory_order_acquire) == 1 && r.tagLen == n && std::memcmp(r.tag, tag, n) == 0) return handleOf(i);
  }
  return -1;
}

int interpTargets(int *out, int max) {
  if (gInterps.load(std::memory_order_relaxed) == 0) return 0;
  int c = 0;
  for (int i = 0; i < kRecs && c < max; i++) {
    Rec &r = gRecs[i];
    if (r.interps && r.state.load(std::memory_order_acquire) == 1) out[c++] = handleOf(i);
  }
  return c;
}

bool anyRunning() { return gRunning.load(std::memory_order_relaxed) > 0; }

bool append(int handle, Kind kind, uint32_t name, const Payload &p) {
  if (handle < 0) return false;
  Rec &r = gRecs[handle & 31];
  if (r.state.load(std::memory_order_acquire) != 1 || (r.gen.load(std::memory_order_relaxed) & 0xFFFFFF) != uint32_t(handle >> 5)) return false;
  int64_t t = nowNs();
  if (t - r.startNs > r.maxNs) {
    stopRec(r, 2);
    return false;
  }
  SlotBuf *buf = r.buf.load(std::memory_order_acquire);
  if (!buf) return false;
  int nslots = p.n == 0 ? 1 : (p.n + kInline - 1) / kInline;
  uint64_t w = r.w.fetch_add(uint64_t(nslots), std::memory_order_relaxed);
  if (!r.keepLast && w + uint64_t(nslots) > buf->cap) {
    r.lost.fetch_add(uint64_t(nslots), std::memory_order_relaxed);
    return false;
  }
  uint8_t thread = currentThread();
  uint32_t frame = gFrame.load(std::memory_order_relaxed);
  int fi = 0;
  for (int s = 0; s < nslots; s++) {
    Slot &sl = buf->slots[(w + uint64_t(s)) % buf->cap];
    sl.seq.store(0, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    sl.t = t;
    sl.frame = frame;
    sl.name = name;
    sl.kind = kind;
    sl.thread = thread;
    sl.cont = uint8_t(s);
    int cnt = std::min(kInline, p.n - fi);
    sl.n = uint8_t(std::max(0, cnt));
    for (int k = 0; k < cnt; k++, fi++) {
      Field f = p.f[fi];
      if (f.type == FStr) {
        uint32_t len = std::min<uint32_t>(f.strLen, 4096);
        uint32_t off = r.arenaW.fetch_add(len, std::memory_order_relaxed);
        if (uint64_t(off) + len <= kArenaBytes) {
          std::memcpy(r.arena + off, p.str[fi], len);
          f.strOff = off;
          f.strLen = len;
        } else {
          r.lostStrings.fetch_add(1, std::memory_order_relaxed);
          f.type = FNull;
        }
      }
      sl.f[k] = f;
    }
    sl.seq.store(w + uint64_t(s) + 1, std::memory_order_release);
  }
  return true;
}

int start(const std::string &tag, const Json &opts) {
  std::lock_guard<std::mutex> lock(gMu);
  return startLocked(tag, opts);
}

void stop(const std::string &tag) {
  std::lock_guard<std::mutex> lock(gMu);
  for (auto &r : gRecs) {
    if (r.state.load() == 1 && (tag.empty() || (r.tagLen == tag.size() && std::memcmp(r.tag, tag.data(), tag.size()) == 0))) stopRec(r, 1);
  }
}

void watch(int handle, const std::vector<std::string> &ids, uint32_t props) {
  if (handle < 0) return;
  std::lock_guard<std::mutex> lock(gMu);
  Rec &r = gRecs[handle & 31];
  if (r.state.load() != 1) return;
  uint32_t want = props ? props : (PFrame | POpacity | PTransform | PBackground);
  for (auto &id : ids) {
    bool merged = false;  // the same pattern again (a screen re-rendering its trace.watch call) widens it
    for (auto &[p, pr] : r.watches) {
      if (p == id) { pr |= want; merged = true; }
    }
    if (!merged) r.watches.emplace_back(id, want);
  }
  gWatchVersion.fetch_add(1, std::memory_order_release);
  wake();
}

// ---- frame clock -----------------------------------------------------------------------------------

void onVsync(double vsyncSeconds) {
  gFrame.fetch_add(1, std::memory_order_relaxed);
  if (gRunning.load(std::memory_order_relaxed) == 0 || !std::isfinite(vsyncSeconds)) return;
  int64_t ns = int64_t(vsyncSeconds * 1e9);
  int64_t now = nowNs();
  for (auto &r : gRecs) {
    if (r.state.load(std::memory_order_acquire) != 1) continue;
    if (now - r.startNs > r.maxNs) { stopRec(r, 2); continue; }
    uint32_t n = r.vsyncN.load(std::memory_order_relaxed);
    if (n < kVsyncCap && ns >= r.startNs) {
      r.vsync[n] = ns;
      r.vsyncN.store(n + 1, std::memory_order_release);
    }
  }
}

bool needsFrames() { return gRunning.load(std::memory_order_relaxed) > 0; }

void setRefreshHz(double hz) {
  if (std::isfinite(hz) && hz >= 1 && hz <= 1000) gRefreshHz.store(hz);
}

// ---- threads ---------------------------------------------------------------------------------------

void setJsThread() { gJsThread.store(uintptr_t(pthread_self())); }
void setMainThread() { gMainThread.store(uintptr_t(pthread_self())); }

ThreadKind currentThread() {
  thread_local int cached = -1;
  if (cached >= 0) return ThreadKind(cached);
  uintptr_t self = uintptr_t(pthread_self());
  ThreadKind k = self == gMainThread.load() ? TMain : self == gJsThread.load() ? TJs : TOther;
  // Cache only once both threads are known, so an early call cannot pin the wrong answer.
  if (gMainThread.load() && gJsThread.load()) cached = k;
  return k;
}

const char *threadName(uint8_t t) { return t == TJs ? "js" : t == TMain ? "ui" : "other"; }

const char *kindName(uint8_t k) {
  switch (k) {
    case KMark: return "mark";
    case KLog: return "log";
    case KStyle: return "style";
    case KInterp: return "interpolate";
    case KSample: return "view";
    case KNative: return "native";
    default: return "?";
  }
}

// ---- commands --------------------------------------------------------------------------------------

Json command(const Json &params, double nowEpochMs) {
  const Json *a = params.get("action");
  std::string action = a && a->isStr() ? a->s : "list";
  const Json *t = params.get("tag");
  std::string tag = t && t->isStr() ? t->s : "";
  std::unique_lock<std::mutex> lock(gMu);
  purgeLocked(std::isfinite(nowEpochMs) ? nowEpochMs : epochMs());

  if (action == "start") {
    if (tag.empty()) return error("start needs a tag");
    int h = startLocked(tag, params);
    if (h < 0) return error("no free recording slot (16 running) or tag too long");
    Json j = summaryJson(gRecs[h & 31]);
    j.set("ok", Json::boolean(true));
    return j;
  }
  if (action == "stop") {
    Json list = Json::array();
    for (auto &r : gRecs) {
      if (r.state.load() != 1) continue;
      if (!tag.empty() && !(r.tagLen == tag.size() && std::memcmp(r.tag, tag.data(), tag.size()) == 0)) continue;
      stopRec(r, 1);
      list.push(summaryJson(r));
    }
    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("stopped", std::move(list));
    return j;
  }
  if (action == "watch") {
    int idx = findAny(tag);
    if (idx < 0 || gRecs[idx].state.load() != 1) return error("no running recording \"" + tag + "\"");
    uint32_t props = parseProps(params.get("props"));
    if (const Json *ids = params.get("ids"); ids && ids->isArr()) {
      for (auto &id : ids->a) if (id.isStr() && !id.s.empty()) gRecs[idx].watches.emplace_back(id.s, props);
    }
    gWatchVersion.fetch_add(1, std::memory_order_release);
    Json j = summaryJson(gRecs[idx]);
    j.set("ok", Json::boolean(true));
    return j;
  }
  if (action == "clear") {
    int n = 0;
    for (auto &r : gRecs) {
      if (r.state.load() == 0) continue;
      if (!tag.empty() && !(r.tagLen == tag.size() && std::memcmp(r.tag, tag.data(), tag.size()) == 0)) continue;
      stopRec(r, 4);
      r.state.store(0);
      n++;
    }
    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("cleared", Json::number(n));
    return j;
  }
  if (action == "dump") {
    int idx = -1;
    if (tag.empty()) {
      // Most recently started recording.
      double best = -1;
      for (int i = 0; i < kRecs; i++) if (gRecs[i].state.load() != 0 && gRecs[i].startEpochMs > best) { best = gRecs[i].startEpochMs; idx = i; }
    } else {
      idx = findAny(tag);
    }
    if (idx < 0) return error(tag.empty() ? "no recordings" : "no recording \"" + tag + "\"");
    Rec &r = gRecs[idx];
    Snapshot sn = snapshot(r);
    Json j = summaryJson(r);
    // The copy is taken: decoding and analysis run without the lock, which the main thread's sampler
    // takes on every frame while a recording runs (holding it would stall drawing for the whole dump).
    lock.unlock();
    Decoded d = build(std::move(sn));
    j.set("ok", Json::boolean(true));
    j.set("refreshHz", Json::number(d.refreshHz));
    j.set("lost", Json::number(double(d.lost)));
    j.set("entries", Json::number(double(d.events.size())));
    Json an = analyze(d);
    for (auto &m : an.o) j.set(m.first, std::move(m.second));
    const Json *raw = params.get("raw");
    if (raw && raw->t == Json::T::Bool && raw->b) {
      const Json *lim = params.get("limit");
      size_t limit = lim && lim->isNum() && lim->n > 0 ? size_t(lim->n) : 5000;
      Json ev = Json::array();
      for (size_t i = 0; i < d.events.size() && i < limit; i++) ev.push(eventJson(d.events[i]));
      j.set("events", std::move(ev));
      if (d.events.size() > limit) j.set("eventsTruncated", Json::number(double(d.events.size() - limit)));
    }
    return j;
  }
  // list / status
  Json list = Json::array();
  for (auto &r : gRecs) if (r.state.load() != 0) list.push(summaryJson(r));
  Json j = Json::object();
  j.set("ok", Json::boolean(true));
  j.set("running", Json::number(gRunning.load()));
  j.set("recordings", std::move(list));
  return j;
}

void reset() {
  std::lock_guard<std::mutex> lock(gMu);
  for (auto &r : gRecs) {
    r.state.store(0);
    r.watches.clear();
  }
  gRunning.store(0);
  gInterps.store(0);
  gWatch.clear();
  gWatchVersion.fetch_add(1);
  gFrame.store(0);
  gRetired.clear();  // tests only: no writers are running
}

} // namespace uitq::trace

using namespace uitq::trace;
using uitq::Json;

// ---- C ABI used by the native sampler -------------------------------------------------------------------

extern "C" char *UiTreeQueryTraceCommand(const char *params, double nowEpochMs) {
  Json p = Json::parse(params ? params : "{}");
  std::string out = command(p.isObj() ? p : Json::object(), nowEpochMs).dump();
  char *r = static_cast<char *>(std::malloc(out.size() + 1));
  if (r) std::memcpy(r, out.c_str(), out.size() + 1);
  return r;
}

extern "C" void UiTreeQueryTraceSetMainThread(void) { setMainThread(); }

extern "C" unsigned UiTreeQueryTraceWatchVersion(void) { return gWatchVersion.load(std::memory_order_acquire); }

extern "C" char *UiTreeQueryTracePatterns(void) {
  Json list = Json::array();
  {
    std::lock_guard<std::mutex> lock(gMu);
    refreshWatchLocked();
    for (auto &r : gRecs) {
      if (r.state.load() != 1) continue;
      for (auto &[p, props] : r.watches) {
        Json e = Json::object();
        e.set("pattern", Json::string(p));
        e.set("props", Json::number(props));
        list.push(std::move(e));
      }
    }
  }
  std::string out = list.dump();
  char *r = static_cast<char *>(std::malloc(out.size() + 1));
  if (r) std::memcpy(r, out.c_str(), out.size() + 1);
  return r;
}

extern "C" int UiTreeQueryTraceResolve(const char *testID, unsigned *propsOut) {
  if (!testID || !*testID) return -1;
  std::lock_guard<std::mutex> lock(gMu);
  refreshWatchLocked();
  uint32_t props[kRecs] = {};
  uint32_t any = 0;
  for (int i = 0; i < kRecs; i++) {
    Rec &r = gRecs[i];
    if (r.state.load() != 1) continue;
    for (auto &[pattern, pr] : r.watches) if (uitq::globMatch(pattern, testID)) props[i] |= pr;
    any |= props[i];
  }
  if (!any) return -1;
  int idx = -1;
  for (size_t i = 0; i < gWatch.size(); i++) if (gWatch[i].testID == testID) idx = int(i);
  if (idx < 0) {
    WatchEntry e;
    e.testID = testID;
    e.name = intern(testID, std::strlen(testID));
    gWatch.push_back(std::move(e));
    idx = int(gWatch.size() - 1);
  }
  std::memcpy(gWatch[idx].props, props, sizeof(props));
  if (propsOut) *propsOut = any;
  return idx;
}

extern "C" void UiTreeQueryTraceSetScreen(double w, double h) {
  gScreenW.store(w);
  gScreenH.store(h);
}

extern "C" void UiTreeQueryTraceSample(int index, const double *v) {
  static const char *names[SCount] = {"x", "y", "width", "height", "opacity", "translateX", "translateY", "scaleX", "scaleY",
                                      "rotate", "originX", "originY", "bgR", "bgG", "bgB", "bgA", "radius", "hidden",
                                      "shadowOpacity", "shadowRadius", "elevation"};
  static uint32_t keys[SCount] = {};
  if (!keys[0]) for (int i = 0; i < SCount; i++) keys[i] = intern(names[i], std::strlen(names[i]));
  if (!v || gRunning.load(std::memory_order_relaxed) == 0) return;
  std::lock_guard<std::mutex> lock(gMu);
  if (index < 0 || size_t(index) >= gWatch.size()) return;
  WatchEntry &e = gWatch[size_t(index)];
  // Only changes are stored: a view that does not move costs one comparison per frame.
  bool changed = !e.hasLast;
  for (int i = 0; i < SCount && !changed; i++) {
    bool an = std::isnan(v[i]), bn = std::isnan(e.last[i]);
    if (an != bn || (!an && std::fabs(v[i] - e.last[i]) > 1e-6)) changed = true;
  }
  if (!changed) return;
  std::memcpy(e.last, v, sizeof(e.last));
  e.hasLast = true;
  for (int ri = 0; ri < kRecs; ri++) {
    uint32_t props = e.props[ri];
    if (!props) continue;
    Payload p;
    auto put = [&](int i) { if (!std::isnan(v[i])) p.num(keys[i], v[i]); };
    if (props & PFrame) { put(SX); put(SY); put(SW); put(SH); }
    if (props & POpacity) put(SOpacity);
    if (props & PTransform) { put(STx); put(STy); put(SSx); put(SSy); put(SRot); put(SOx); put(SOy); }
    if (props & PBackground) { put(SBgR); put(SBgG); put(SBgB); put(SBgA); }
    if (props & PRadius) put(SRadius);
    if (props & PShadow) { put(SShadowOpacity); put(SShadowRadius); put(SElevation); }
    put(SHidden);
    append(handleOf(ri), KSample, e.name, p);
  }
}

extern "C" void UiTreeQueryTraceNativeEvent(int index, const char *name, const char *json) {
  if (gRunning.load() == 0 || !name) return;
  std::string id;
  uint32_t props[kRecs] = {};
  {
    std::lock_guard<std::mutex> lock(gMu);
    if (index < 0 || size_t(index) >= gWatch.size()) return;
    id = gWatch[size_t(index)].testID;
    std::memcpy(props, gWatch[size_t(index)].props, sizeof(props));
  }
  Json data = Json::parse(json ? json : "{}");
  Payload p;
  p.string(intern("event", 5), name, std::strlen(name));
  std::vector<std::string> keep;  // owns string values until append copies them
  keep.reserve(data.o.size());
  if (data.isObj()) {
    for (auto &m : data.o) {
      uint32_t k = intern(m.first.data(), m.first.size());
      if (m.second.isNum()) p.num(k, m.second.n);
      else if (m.second.t == Json::T::Bool) p.boolean(k, m.second.b);
      else if (m.second.isStr()) { keep.push_back(m.second.s); p.string(k, keep.back().data(), keep.back().size()); }
    }
  }
  uint32_t nm = intern(id.data(), id.size());
  for (int ri = 0; ri < kRecs; ri++) if (props[ri]) append(handleOf(ri), KNative, nm, p);
}

extern "C" void UiTreeQueryTraceReset(void) { reset(); }

extern "C" void UiTreeQueryTraceSetPixel(double pt) {
  if (std::isfinite(pt) && pt > 0 && pt <= 1) gPixel.store(pt);
}

/// uitq's own work during a recording: a read of the screen took `uiMs` on the main thread and `jsMs`
/// on the JS thread, ending now. Stored in every running recording, so drops can be put down to it.
extern "C" void UiTreeQueryTraceToolRead(const char *what, double uiMs, double jsMs) {
  if (gRunning.load() == 0) return;
  Payload p;
  const char *w = what ? what : "read";
  p.string(intern("read", 4), w, std::strlen(w));
  if (std::isfinite(uiMs) && uiMs >= 0) p.num(intern("uiMs", 4), uiMs);
  if (std::isfinite(jsMs) && jsMs >= 0) p.num(intern("jsMs", 4), jsMs);
  uint32_t nm = intern("uitq", 4);
  for (int i = 0; i < kRecs; i++) {
    if (gRecs[i].state.load() == 1) append(handleOf(i), KNative, nm, p);
  }
}

/// A finger of a gesture uitq plays (down, up, cancel; up with the release velocity): its timeline
/// inside every running recording, as event "gesture".
extern "C" void UiTreeQueryTraceGestureEvent(const char *json) {
  if (gRunning.load() == 0) return;
  Json data = Json::parse(json ? json : "{}");
  Payload p;
  std::vector<std::string> keep;
  keep.reserve(data.o.size());
  if (data.isObj()) {
    for (auto &m : data.o) {
      uint32_t k = intern(m.first.data(), m.first.size());
      if (m.second.isNum()) p.num(k, m.second.n);
      else if (m.second.isStr()) {
        keep.push_back(m.second.s);
        p.string(k, keep.back().data(), keep.back().size());
      }
    }
  }
  uint32_t nm = intern("gesture", 7);
  for (int i = 0; i < kRecs; i++) {
    if (gRecs[i].state.load() == 1) append(handleOf(i), KNative, nm, p);
  }
}

/// A watched view's lifetime: "mounted" when a (new or recycled) view starts carrying the id (its
/// first values belong to the new view), "left-window" when it leaves the window.
static void lifetime(int index, const char *what) {
  if (gRunning.load() == 0) return;
  std::string id;
  uint32_t props[kRecs] = {};
  {
    std::lock_guard<std::mutex> lock(gMu);
    if (index < 0 || size_t(index) >= gWatch.size()) return;
    id = gWatch[size_t(index)].testID;
    std::memcpy(props, gWatch[size_t(index)].props, sizeof(props));
    gWatch[size_t(index)].hasLast = false;  // the next sample is stored whatever the old view showed
  }
  Payload p;
  p.string(intern("event", 5), what, std::strlen(what));
  uint32_t nm = intern(id.data(), id.size());
  for (int ri = 0; ri < kRecs; ri++) if (props[ri]) append(handleOf(ri), KNative, nm, p);
}

extern "C" void UiTreeQueryTraceMounted(int index) { lifetime(index, "mounted"); }
// The sampler sees a view leave the window, which is not always an unmount (a screen detached by
// react-native-screens, a recycled cell): named for what was observed.
extern "C" void UiTreeQueryTraceUnmounted(int index) { lifetime(index, "left-window"); }

extern "C" void UiTreeQueryTraceSamplerCost(double nanoseconds) {
  if (!(nanoseconds >= 0) || !std::isfinite(nanoseconds)) return;
  uint64_t ns = uint64_t(nanoseconds);
  for (auto &r : gRecs) {
    if (r.state.load(std::memory_order_relaxed) != 1 || r.watches.empty()) continue;
    r.samplerTicks.fetch_add(1, std::memory_order_relaxed);
    r.samplerNs.fetch_add(ns, std::memory_order_relaxed);
    uint64_t prev = r.samplerMaxNs.load(std::memory_order_relaxed);
    while (ns > prev && !r.samplerMaxNs.compare_exchange_weak(prev, ns, std::memory_order_relaxed)) {}
  }
}

extern "C" int UiTreeQueryTraceRunning(void) { return anyRunning() ? 1 : 0; }

extern "C" void UiTreeQueryTraceSetWake(UiTreeQueryTraceWakeFn fn) { gWake.store(fn); }
