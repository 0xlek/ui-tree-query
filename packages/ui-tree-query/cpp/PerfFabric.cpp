// Fabric's side of `uitq perf`: UIManager commit and mount hooks feeding the CommitRecorder (Perf.cpp,
// pure and unit-tested), which keeps each commit's old and new root (shared, immutable trees) with its
// times, source, thread and the layout nodes it recomputed, and settles it when its mount arrives.
// Nothing else happens on the committing thread. One background thread (the drain) converts settled
// commits to plain data (calculateShadowViewMutations, clones, changed views), takes what the render
// recorder and the marks recorded, and writes it all as a chunk to the app's storage (PerfSpool) every
// few hundred ms; the client sends the chunks to the server. The recording's state is stored too, so a
// restarted app resumes recording the same session (action "resume").
#include "Perf.hpp"
#include "PerfSpool.hpp"
#include "PerfJsi.hpp"
#include "UiTreeQueryCore.h"

#include <jsi/jsi.h>
#include <react/renderer/components/root/RootShadowNode.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/mounting/Differentiator.h>
#include <react/renderer/mounting/ShadowTree.h>
#include <react/renderer/uimanager/UIManager.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <react/renderer/uimanager/UIManagerCommitHook.h>
#include <react/renderer/uimanager/UIManagerMountHook.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace facebook;
namespace fr = facebook::react;
namespace pf = uitq::perf;
using uitq::Json;

namespace {

uint64_t threadKey() { return uint64_t(std::hash<std::thread::id>{}(std::this_thread::get_id())); }

const fr::RootShadowNode *rootOf(const pf::Tree &t) { return static_cast<const fr::RootShadowNode *>(t.get()); }

uint8_t updateWhat(const fr::ShadowView &a, const fr::ShadowView &b) {
  uint8_t w = 0;
  if (a.props != b.props) w |= 1;
  if (!(a.layoutMetrics == b.layoutMetrics)) w |= 2;
  if (a.state != b.state) w |= 4;
  return w;
}

// How far a View's update moved or resized it on screen, in points: its frame, and its transform's
// translation and scale. -1 when it changed something else (colors, opacity, state) or is not a
// plain View (an SVG shape animates other props).
float movement(const fr::ShadowView &a, const fr::ShadowView &b, float *dx, float *dy, float *dw, float *dh) {
  if (a.state != b.state || !a.componentName || std::strcmp(a.componentName, "View") != 0) return -1;
  const auto &fa = a.layoutMetrics.frame, &fb = b.layoutMetrics.frame;
  double d = std::max({std::fabs(double(fa.origin.x) - fb.origin.x), std::fabs(double(fa.origin.y) - fb.origin.y),
                       std::fabs(double(fa.size.width) - fb.size.width), std::fabs(double(fa.size.height) - fb.size.height)});
  *dx = float(double(fb.origin.x) - fa.origin.x);
  *dy = float(double(fb.origin.y) - fa.origin.y);
  *dw = float(double(fb.size.width) - fa.size.width);
  *dh = float(double(fb.size.height) - fa.size.height);
  if (a.props == b.props) return float(d);
  const auto *pa = dynamic_cast<const fr::ViewProps *>(a.props.get());
  const auto *pb = dynamic_cast<const fr::ViewProps *>(b.props.get());
  if (!pa || !pb) return -1;
  // Translate, scale and rotate are kept as operations: the matrix is resolved with the frame size.
  const auto ta = pa->resolveTransform(a.layoutMetrics), tb = pb->resolveTransform(b.layoutMetrics);
  const auto &ma = ta.matrix, &mb = tb.matrix;
  double w = std::max(double(fa.size.width), double(fb.size.width)), h = std::max(double(fa.size.height), double(fb.size.height));
  auto dm = [&](int i) { return std::fabs(double(ma[i]) - double(mb[i])); };
  double moved = std::max({dm(12), dm(13), (dm(0) + dm(1)) * w, (dm(4) + dm(5)) * h});
  *dx += float(double(mb[12]) - double(ma[12]));
  *dy += float(double(mb[13]) - double(ma[13]));
  *dw += float((double(mb[0]) - double(ma[0])) * w);
  *dh += float((double(mb[5]) - double(ma[5])) * h);
  // React Native's library can be built with other debug flags than this module (react-android's
  // prebuilt one, React-Core-prebuilt on iOS), which moves Props' fields: none is read here, only
  // what its own code computes (the resolved transform). Props that changed without moving the view
  // changed something else (a color, opacity): not measured.
  if (moved == 0 && d == 0) return -1;
  return float(std::max(d, moved));
}

// Settled commits to plain data: mutations, clones, changed views. Reads the trees only.
std::vector<pf::Commit> convert(const std::vector<pf::RawCommit> &raw) {
  std::vector<pf::Commit> out;
  for (auto &r : raw) {
    if (!r.done) continue;  // failed: never committed
    pf::Commit c;
    c.t0 = r.t0;
    c.t1 = r.t1;
    c.mountT = r.mountT;
    c.surface = r.surface;
    c.source = r.source;
    c.affected = r.affected;
    const fr::RootShadowNode *oldRoot = rootOf(r.oldRoot), *newRoot = rootOf(r.newRoot);
    if (oldRoot && newRoot) {
      try {
        for (auto &m : fr::calculateShadowViewMutations(*oldRoot, *newRoot)) {
          pf::Mutation mu;
          mu.type = uint8_t(m.type);
          const fr::ShadowView &v = m.type == fr::ShadowViewMutation::Delete || m.type == fr::ShadowViewMutation::Remove ? m.oldChildShadowView : m.newChildShadowView;
          mu.tag = v.tag;
          mu.parent = m.parentTag;
          mu.component = v.componentName ? v.componentName : "";
          if (m.type == fr::ShadowViewMutation::Update) {
            mu.what = updateWhat(m.oldChildShadowView, m.newChildShadowView);
            mu.move = movement(m.oldChildShadowView, m.newChildShadowView, &mu.dx, &mu.dy, &mu.dw, &mu.dh);
          }
          c.mutations.push_back(std::move(mu));
        }
      } catch (...) {
      }
      std::unordered_map<int, const fr::ShadowNode *> before;
      std::vector<const fr::ShadowNode *> stack{oldRoot};
      while (!stack.empty()) {
        const fr::ShadowNode *n = stack.back();
        stack.pop_back();
        before[n->getTag()] = n;
        for (auto &ch : n->getChildren()) stack.push_back(ch.get());
      }
      std::unordered_map<int, int> parentOf;
      stack = {newRoot};
      while (!stack.empty()) {
        const fr::ShadowNode *n = stack.back();
        stack.pop_back();
        c.nodes++;
        // A clone: a node that existed before, now a different node (new nodes are not clones).
        auto it = before.find(n->getTag());
        if (it != before.end() && it->second != n) c.cloned++;
        for (auto &ch : n->getChildren()) {
          parentOf[ch->getTag()] = n->getTag();
          stack.push_back(ch.get());
        }
      }
      c.touched = pf::touchedTags(parentOf, c.mutations);
      std::vector<pf::Mutation> content;
      for (auto &m : c.mutations) {
        if (!(m.type == 16 && m.what == 2)) content.push_back(m);
      }
      c.touchedContent = pf::touchedTags(parentOf, content);
    }
    out.push_back(std::move(c));
  }
  return out;
}

pf::CommitRecorder &recorder() {
  // Never destroyed: the drain thread may still run when the app quits.
  static auto *r = new pf::CommitRecorder(convert);
  return *r;
}

pf::Spool &spool() {
  static auto *s = new pf::Spool();
  return *s;
}

void installRendersLate();

class Hooks : public fr::UIManagerCommitHook, public fr::UIManagerMountHook {
 public:
  void commitHookWasRegistered(const fr::UIManager &) noexcept override {}
  void commitHookWasUnregistered(const fr::UIManager &) noexcept override {}

  fr::RootShadowNode::Unshared shadowTreeWillCommit(const fr::ShadowTree &tree, const fr::RootShadowNode::Shared &oldRoot,
                                                    const fr::RootShadowNode::Unshared &newRoot,
                                                    const fr::ShadowTreeCommitOptions &options) noexcept override {
    if (pf::active()) {
      recorder().willCommit(threadKey(), tree.getSurfaceId(), int(options.source), oldRoot, pf::nowMs());
      // A React commit runs on the JS thread: the render recorder can be installed now if React's
      // DevTools hook did not exist yet when recording started (resumed before the bundle ran).
      if (options.source == fr::ShadowTreeCommitSource::React) installRendersLate();
    }
    return newRoot;
  }

  void shadowTreeDidCommit(const fr::ShadowTree &tree, const fr::RootShadowNode::Shared &root,
                           const std::vector<const fr::LayoutableShadowNode *> &affected) noexcept override {
    // The root that committed, after every commit hook.
    if (pf::active()) recorder().didCommit(threadKey(), tree.getSurfaceId(), root, affected.size(), pf::nowMs());
  }

  void shadowTreeDidMount(const fr::RootShadowNode::Shared &root, fr::HighResTimeStamp) noexcept override {
    if (pf::active() && root) recorder().mounted(root->getSurfaceId(), reinterpret_cast<uintptr_t>(root.get()), pf::nowMs());
  }
};

std::mutex gMu;  // the recording's state and the binding
Hooks *gHooks = nullptr;  // never destroyed: a UIManager may still hold it
std::weak_ptr<fr::UIManagerBinding> gBinding;  // where the hooks are registered
std::weak_ptr<fr::UIManagerBinding> gTrees;    // the runtime the recorded trees belong to

// The recording this process writes chunks for (empty: none).
std::string gSession, gTag;
uint32_t gProc = 0;
uint64_t gSeq = 0;
double gChunkT0 = 0;
std::string gBegins;      // what the next chunk opens: "start", "restart", "reload"
double gBeganT = -1;      // when that happened
double gStopT = -1;       // stop was asked: the next chunk is the final one
uint64_t gFlushAsked = 0, gFlushDone = 0;
std::string gLast;        // the last chunk written: {"session","proc","seq"}
uint32_t gRuntimeMark = 0;               // set on the runtime's global at each install
jsi::Runtime *gRuntime = nullptr;           // the runtime the hooks are registered for (valid while gBinding is)
std::atomic<bool> gRendersPending{false};   // the render recorder is still to be installed in it
std::condition_variable gCv;
std::mutex gDrainMu;      // one chunk at a time (the drain thread, or start replacing a recording)

double wallNow() {
  return std::chrono::duration<double, std::milli>(std::chrono::system_clock::now().time_since_epoch()).count();
}

char *copyOut(const std::string &s) {
  char *buf = static_cast<char *>(std::malloc(s.size() + 1));
  if (buf) std::memcpy(buf, s.c_str(), s.size() + 1);
  return buf;
}

Json error(const std::string &msg) {
  Json o = Json::object();
  o.set("ok", Json::boolean(false));
  o.set("error", Json::string(msg));
  return o;
}

void unregisterLocked() {
  gRendersPending = false;
  if (!gHooks) return;
  if (auto b = gBinding.lock()) {
    try {
      b->getUIManager().unregisterCommitHook(*gHooks);
      b->getUIManager().unregisterMountHook(*gHooks);
    } catch (...) {
    }
  }
  gBinding.reset();
}

/// Installs the render recorder and the commit / mount hooks in this runtime: {renders, commits}.
std::pair<bool, bool> installLocked(jsi::Runtime &rt) {
  bool renders = false;
  try {
    renders = pf::installJsi(rt);
    pf::setOn(rt, true);
    if (renders) pf::snapshotNames(rt);
  } catch (...) {
  }
  bool fabric = false;
  jsi::Value fum = rt.global().getProperty(rt, "nativeFabricUIManager");
  if (fum.isObject() && fum.getObject(rt).isHostObject(rt)) {
    if (auto b = fr::UIManagerBinding::getBinding(rt)) {
      if (!gHooks) gHooks = new Hooks();
      b->getUIManager().registerCommitHook(*gHooks);
      b->getUIManager().registerMountHook(*gHooks);
      gBinding = b;
      gTrees = b;
      fabric = true;
    }
  }
  gRuntime = &rt;
  // Marks this runtime: a reload makes a new one (which may reuse the old one's address).
  rt.global().setProperty(rt, "__uitqPerfRuntime", double(++gRuntimeMark));
  gRendersPending = fabric && !renders;
  return {renders, fabric};
}

void installRendersLate() {
  if (!gRendersPending.load(std::memory_order_relaxed)) return;
  std::lock_guard<std::mutex> lock(gMu);
  // Only on the runtime of the UIManager the hooks are registered with (this commit's).
  if (!gRendersPending || !gRuntime || gBinding.expired() || gSession.empty()) return;
  try {
    if (pf::installJsi(*gRuntime)) {
      pf::setOn(*gRuntime, true);
      pf::snapshotNames(*gRuntime);
      gRendersPending = false;
    }
  } catch (...) {
    gRendersPending = false;  // never again on a runtime that throws here
  }
}

/// Writes what was recorded since the last chunk (the final chunk once stop was asked). Takes gDrainMu.
void drainOnce() {
  std::lock_guard<std::mutex> drain(gDrainMu);
  pf::Chunk c;
  bool final;
  std::weak_ptr<fr::UIManagerBinding> trees;
  {
    std::lock_guard<std::mutex> lock(gMu);
    if (gSession.empty()) return;
    c.session = gSession;
    c.tag = gTag;
    c.proc = gProc;
    c.begins = gBegins;
    c.beganT = gBeganT;
    final = gStopT >= 0;
    c.final = final;
    c.stopT = gStopT;
    c.t0 = gChunkT0;
    trees = gTrees;
  }
  double now = pf::nowMs();
  pf::Batch b = pf::takeBatch();
  bool truncated = b.truncated;
  c.commits = recorder().drain(now, final, [trees] { return !trees.expired(); }, &truncated);
  if (b.empty() && c.commits.empty() && c.begins.empty() && !final && !truncated) return;
  c.t1 = final ? std::max(now, c.stopT) : now;
  c.wall = wallNow();
  c.truncated = truncated;
  c.marks = std::move(b.marks);
  c.jsLags = std::move(b.jsLags);
  c.unmarks = std::move(b.unmarks);
  c.renders = std::move(b.renders);
  c.names = std::move(b.names);
  {
    std::lock_guard<std::mutex> lock(gMu);
    if (gSession != c.session) return;  // replaced meanwhile (start --force wrote the old one's end)
    c.seq = gSeq++;
    gChunkT0 = now;
    gBegins.clear();
    gBeganT = -1;
  }
  spool().write(c);
  std::lock_guard<std::mutex> lock(gMu);
  Json last = Json::object();
  last.set("session", Json::string(c.session));
  last.set("proc", Json::number(c.proc));
  last.set("seq", Json::number(double(c.seq)));
  gLast = last.dump();
  if (final && gSession == c.session) {
    spool().clearState();
    gSession.clear();
    gStopT = -1;
  }
}

void drainLoop() {
  for (;;) {
    uint64_t asked;
    {
      std::unique_lock<std::mutex> lock(gMu);
      gCv.wait_for(lock, std::chrono::milliseconds(300), [] { return gFlushAsked != gFlushDone || gStopT >= 0; });
      asked = gFlushAsked;
    }
    try {
      drainOnce();
    } catch (...) {
    }
    {
      std::lock_guard<std::mutex> lock(gMu);
      if (gFlushDone < asked) gFlushDone = asked;
    }
    gCv.notify_all();
  }
}

void startDrainThread() {
  static std::once_flag once;
  std::call_once(once, [] {
    try {
      std::thread(drainLoop).detach();
    } catch (...) {
    }
  });
}

/// Ends the recording now (before replacing it): its final chunk is written on this thread.
void finishLocked(std::unique_lock<std::mutex> &lock, jsi::Runtime &rt) {
  pf::end();
  try {
    pf::setOn(rt, false);
  } catch (...) {
  }
  unregisterLocked();
  recorder().stop();
  gStopT = pf::nowMs();
  lock.unlock();
  drainOnce();
  lock.lock();
}

bool recordingHere() { return pf::active() && !gSession.empty() && !gBinding.expired(); }

Json beginLocked(jsi::Runtime &rt, const std::string &session, const std::string &tag, uint32_t proc, const std::string &begins) {
  gSession = session;
  gTag = tag;
  gProc = proc;
  gSeq = 0;
  gBegins = begins;
  gBeganT = pf::nowMs();
  gStopT = -1;
  gChunkT0 = pf::nowMs();
  pf::setProc(proc);
  pf::begin(tag);
  recorder().start();
  unregisterLocked();
  auto [renders, fabric] = installLocked(rt);
  Json out = Json::object();
  out.set("ok", Json::boolean(true));
  out.set("session", Json::string(session));
  out.set("renders", Json::boolean(renders));
  out.set("commits", Json::boolean(fabric));
  return out;
}

} // namespace

extern "C" void UiTreeQueryPerfConfigure(const char *dir) {
  if (!dir || !*dir) return;
  spool().configure(dir);
  startDrainThread();
}

// JS thread: start / stop / status / resume.
extern "C" char *UiTreeQueryPerfCommand(void *runtime, const char *params) {
  // uitq's own JS-thread work (start's names snapshot): not a long task of the app's.
  struct ToolTime {
    double t0 = uitq::perf::nowMs();
    ~ToolTime() { uitq::perf::toolSpan(t0, uitq::perf::nowMs()); }
  } toolTime;
  Json p;
  try {
    p = Json::parse(params ? params : "{}");
  } catch (...) {
    return copyOut(error("params are not valid JSON").dump());
  }
  auto strOf = [&](const char *k) {
    const Json *v = p.get(k);
    return v && v->isStr() ? v->s : std::string();
  };
  std::string action = strOf("action");
  if (!runtime) return copyOut(error("JS runtime not available").dump());
  auto &rt = *static_cast<jsi::Runtime *>(runtime);
  if (!spool().configured()) return copyOut(error("perf storage is not set up (UiTreeQueryPerfConfigure was not called)").dump());
  std::unique_lock<std::mutex> lock(gMu);
  try {
    if (action == "start") {
      std::string session = strOf("session");
      if (session.empty()) return copyOut(error("perf start needs the session the server registered").dump());
      const Json *force = p.get("force");
      bool forced = force && force->t == Json::T::Bool && force->b;
      // A recording already running is not silently replaced.
      if (recordingHere() && !forced) {
        Json e = error("a recording is already running: stop it first (uitq perf stop), or start with --force to replace it");
        e.set("running", Json::boolean(true));
        e.set("session", Json::string(gSession));
        return copyOut(e.dump());
      }
      std::string replaced = gSession;
      if (!gSession.empty()) finishLocked(lock, rt);
      std::string tag = strOf("tag").empty() ? "perf" : strOf("tag");
      spool().writeState({session, tag, 0, 0});
      Json out = beginLocked(rt, session, tag, 0, "start");
      out.set("action", Json::string("start"));
      if (!replaced.empty() && replaced != session) out.set("replaced", Json::string(replaced));
      return copyOut(out.dump());
    }
    if (action == "resume") {
      Json out = Json::object();
      out.set("ok", Json::boolean(true));
      out.set("action", Json::string("resume"));
      if (!gSession.empty() && gStopT < 0 && pf::active()) {
        // The same runtime and Fabric binding (or still none: old architecture, or not installed yet,
        // which every reconnect asks again): recording here already, not a reload.
        auto current = fr::UIManagerBinding::getBinding(rt);
        jsi::Value mark = rt.global().getProperty(rt, "__uitqPerfRuntime");
        bool sameRuntime = gRuntime == &rt && mark.isNumber() && mark.getNumber() == double(gRuntimeMark);
        bool sameBinding = current ? (!gBinding.expired() && gBinding.lock() == current) : gBinding.expired();
        if (sameRuntime && sameBinding) {
          out.set("resumed", Json::boolean(false));  // recording here already
          return copyOut(out.dump());
        }
        if (sameRuntime) {
          // The same runtime, whose Fabric binding appeared since (it was not there yet): hooked up
          // now, not a reload.
          unregisterLocked();
          auto [renders, fabric] = installLocked(rt);
          out.set("resumed", Json::string("attached"));
          out.set("session", Json::string(gSession));
          out.set("renders", Json::boolean(renders));
          out.set("commits", Json::boolean(fabric));
          return copyOut(out.dump());
        }
        // The JS runtime was replaced (a reload): the recorded trees are kept, recording goes on.
        recorder().reloaded();
        unregisterLocked();
        gBegins = "reload";
        gBeganT = pf::nowMs();
        auto [renders, fabric] = installLocked(rt);
        out.set("resumed", Json::string("reload"));
        out.set("session", Json::string(gSession));
        out.set("renders", Json::boolean(renders));
        out.set("commits", Json::boolean(fabric));
        return copyOut(out.dump());
      }
      if (!gSession.empty()) {
        out.set("resumed", Json::boolean(false));
        return copyOut(out.dump());
      }
      auto st = spool().readState();
      // A recording older than a day that no server confirmed: forgotten.
      if (!st || (st->wall > 0 && wallNow() - st->wall > 24 * 3600 * 1000.0)) {
        if (st) spool().clearState();
        out.set("resumed", Json::boolean(false));
        return copyOut(out.dump());
      }
      uint32_t proc = st->proc + 1;
      spool().writeState({st->session, st->tag, proc, 0});
      Json b = beginLocked(rt, st->session, st->tag, proc, "restart");
      out.set("resumed", Json::string("restart"));
      out.set("session", Json::string(st->session));
      out.set("renders", *b.get("renders"));
      out.set("commits", *b.get("commits"));
      return copyOut(out.dump());
    }
    if (action == "stop") {
      bool was = !gSession.empty() && gStopT < 0;
      std::string session = gSession;
      if (was) {
        pf::end();
        try {
          pf::setOn(rt, false);
        } catch (...) {
        }
        unregisterLocked();
        recorder().stop();
        gStopT = pf::nowMs();  // the drain thread writes the final chunk now
      }
      lock.unlock();
      gCv.notify_all();
      Json out = Json::object();
      out.set("ok", Json::boolean(true));
      out.set("action", Json::string("stop"));
      out.set("wasRecording", Json::boolean(was));
      if (was) out.set("session", Json::string(session));
      return copyOut(out.dump());
    }
    if (action == "status") {
      Json out = Json::object();
      out.set("ok", Json::boolean(true));
      out.set("running", Json::boolean(!gSession.empty() && gStopT < 0 && pf::active()));
      if (!gSession.empty()) out.set("session", Json::string(gSession));
      out.set("pending", Json::number(double(spool().pending())));
      return copyOut(out.dump());
    }
  } catch (const std::exception &e) {
    return copyOut(error(std::string("perf failed: ") + e.what()).dump());
  }
  return copyOut(error("perf needs action start, stop, status, resume or mark").dump());
}

// Any thread but JS and main: writes what is recorded now as a chunk and says what the last one is.
extern "C" char *UiTreeQueryPerfFlush(int timeoutMs) {
  std::unique_lock<std::mutex> lock(gMu);
  uint64_t want = ++gFlushAsked;
  gCv.notify_all();
  gCv.wait_for(lock, std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 2000), [want] { return gFlushDone >= want; });
  Json out = Json::object();
  out.set("ok", Json::boolean(true));
  out.set("action", Json::string("flush"));
  out.set("flushed", Json::boolean(gFlushDone >= want));
  out.set("running", Json::boolean(!gSession.empty() && gStopT < 0 && pf::active()));
  if (!gSession.empty()) out.set("session", Json::string(gSession));
  if (!gLast.empty()) {
    try {
      out.set("last", Json::parse(gLast));
    } catch (...) {
    }
  }
  lock.unlock();
  out.set("pending", Json::number(double(spool().pending())));
  return copyOut(out.dump());
}

// The client's sender thread: the oldest chunk to send (malloc'd), waiting up to timeoutMs; NULL if none.
extern "C" char *UiTreeQueryPerfNextChunk(int timeoutMs) {
  std::string body;
  if (!spool().next(timeoutMs, &body)) return nullptr;
  return copyOut(body);
}

// The server's {"type":"perfAck", session, proc, seq, stop?}: the chunk is deleted. Returns 1 when the
// server ended this recording (it was stopped while the app was away): the client then stops it.
extern "C" int UiTreeQueryPerfAck(const char *message) {
  try {
    Json a = Json::parse(message ? message : "{}");
    const Json *session = a.get("session"), *proc = a.get("proc"), *seq = a.get("seq"), *stop = a.get("stop");
    if (!session || !session->isStr() || !proc || !proc->isNum() || !seq || !seq->isNum()) return 0;
    spool().ack(session->s, uint32_t(proc->n), uint64_t(seq->n));
    if (stop && stop->t == Json::T::Bool && stop->b) {
      std::lock_guard<std::mutex> lock(gMu);
      return gSession == session->s && gStopT < 0 ? 1 : 0;
    }
  } catch (...) {
  }
  return 0;
}

// The connection to the server was lost: the chunk in flight is sent again on the next one.
extern "C" void UiTreeQueryPerfResend(void) { spool().resend(); }
