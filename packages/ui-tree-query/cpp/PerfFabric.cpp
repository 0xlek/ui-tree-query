// Fabric's side of `uitq perf`: UIManager commit and mount hooks feeding the CommitRecorder (Perf.cpp,
// pure and unit-tested), which keeps each commit's old and new root (shared, immutable trees) with its
// times, source, thread and the layout nodes it recomputed, and each mount's root identity. Nothing
// else happens on the committing thread. This file supplies the conversion of the trees to plain data
// (calculateShadowViewMutations, clones, changed views), run off the app's threads at stop.
#include "Perf.hpp"
#include "PerfJsi.hpp"
#include "UiTreeQueryCore.h"

#include <jsi/jsi.h>
#include <react/renderer/components/root/RootShadowNode.h>
#include <react/renderer/mounting/Differentiator.h>
#include <react/renderer/mounting/ShadowTree.h>
#include <react/renderer/uimanager/UIManager.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <react/renderer/uimanager/UIManagerCommitHook.h>
#include <react/renderer/uimanager/UIManagerMountHook.h>

#include <chrono>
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

// Raw commits to plain data: mutations, clones, changed views, mounts. Reads the trees only.
std::vector<pf::Commit> convert(const std::vector<pf::RawCommit> &raw, const std::vector<pf::MountRecord> &mounts) {
  std::vector<pf::Commit> out;
  std::vector<uintptr_t> rootIds;
  for (auto &r : raw) {
    if (!r.done) continue;  // failed: never committed
    pf::Commit c;
    c.t0 = r.t0;
    c.t1 = r.t1;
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
          if (m.type == fr::ShadowViewMutation::Update) mu.what = updateWhat(m.oldChildShadowView, m.newChildShadowView);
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
    }
    rootIds.push_back(reinterpret_cast<uintptr_t>(newRoot));
    out.push_back(std::move(c));
  }
  pf::joinMounts(out, rootIds, mounts);
  return out;
}

pf::CommitRecorder &recorder() {
  // Never destroyed: a conversion may still run when the app quits.
  static auto *r = new pf::CommitRecorder(convert, [](std::function<void()> job) { std::thread(std::move(job)).detach(); });
  return *r;
}

class Hooks : public fr::UIManagerCommitHook, public fr::UIManagerMountHook {
 public:
  void commitHookWasRegistered(const fr::UIManager &) noexcept override {}
  void commitHookWasUnregistered(const fr::UIManager &) noexcept override {}

  fr::RootShadowNode::Unshared shadowTreeWillCommit(const fr::ShadowTree &tree, const fr::RootShadowNode::Shared &oldRoot,
                                                    const fr::RootShadowNode::Unshared &newRoot,
                                                    const fr::ShadowTreeCommitOptions &options) noexcept override {
    if (pf::active()) recorder().willCommit(threadKey(), tree.getSurfaceId(), int(options.source), oldRoot, pf::nowMs());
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

std::mutex gMu;
Hooks *gHooks = nullptr;  // never destroyed: a UIManager may still hold it
std::weak_ptr<fr::UIManagerBinding> gBinding;
bool gHadBinding = false;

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

void unregister() {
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

bool reloadedSinceStart() { return gHadBinding && gBinding.expired(); }

} // namespace

// JS thread: start / stop / status.
extern "C" char *UiTreeQueryPerfCommand(void *runtime, const char *params) {
  Json p;
  try {
    p = Json::parse(params ? params : "{}");
  } catch (...) {
    return copyOut(error("params are not valid JSON").dump());
  }
  const Json *a = p.get("action");
  std::string action = a && a->isStr() ? a->s : "";
  if (!runtime) return copyOut(error("JS runtime not available").dump());
  auto &rt = *static_cast<jsi::Runtime *>(runtime);
  std::lock_guard<std::mutex> lock(gMu);
  try {
    if (action == "start") {
      const Json *t = p.get("tag");
      // A recording still open from a runtime that reloaded: its trees are kept, not released.
      if (pf::active() && reloadedSinceStart()) recorder().stop(true, nullptr);
      unregister();
      pf::begin(t && t->isStr() ? t->s : "perf");
      recorder().start();
      Json out = Json::object();
      out.set("ok", Json::boolean(true));
      out.set("action", Json::string("start"));
      bool renders = false;
      try {
        renders = pf::installJsi(rt);
        pf::setOn(rt, true);
      } catch (...) {
      }
      out.set("renders", Json::boolean(renders));
      bool fabric = false;
      jsi::Value fum = rt.global().getProperty(rt, "nativeFabricUIManager");
      if (fum.isObject() && fum.getObject(rt).isHostObject(rt)) {
        if (auto b = fr::UIManagerBinding::getBinding(rt)) {
          if (!gHooks) gHooks = new Hooks();
          b->getUIManager().registerCommitHook(*gHooks);
          b->getUIManager().registerMountHook(*gHooks);
          gBinding = b;
          gHadBinding = true;
          fabric = true;
        }
      }
      out.set("commits", Json::boolean(fabric));
      return copyOut(out.dump());
    }
    if (action == "stop") {
      bool was = pf::active();
      bool reloaded = reloadedSinceStart();
      pf::end();
      if (reloaded) pf::setReloaded();
      try {
        pf::setOn(rt, false);
      } catch (...) {
      }
      // The runtime the trees belong to, watched while they are converted after stop.
      std::weak_ptr<fr::UIManagerBinding> alive = gBinding;
      unregister();
      if (was) recorder().stop(reloaded, [alive] { return !alive.expired(); });
      Json out = Json::object();
      out.set("ok", Json::boolean(true));
      out.set("action", Json::string("stop"));
      out.set("wasRecording", Json::boolean(was));
      return copyOut(out.dump());
    }
    if (action == "status") {
      Json out = Json::object();
      out.set("ok", Json::boolean(true));
      out.set("running", Json::boolean(pf::active()));
      return copyOut(out.dump());
    }
  } catch (const std::exception &e) {
    return copyOut(error(std::string("perf failed: ") + e.what()).dump());
  }
  return copyOut(error("perf needs action start, stop, status, mark or dump").dump());
}

// Any thread (not the JS or main thread: converting the recorded trees is real work): the report.
extern "C" char *UiTreeQueryPerfDump(const char *params) {
  (void)params;
  try {
    pf::Session s = pf::snapshot();
    {
      std::lock_guard<std::mutex> lock(gMu);
      s.reloaded = s.reloaded || (pf::active() && reloadedSinceStart());
    }
    // Just stopped: the conversion may still be running.
    pf::CommitRecorder::Result r = recorder().commits();
    for (int i = 0; i < 500 && r.converting; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      r = recorder().commits();
    }
    if (r.converting) return copyOut(error("still converting the recorded commits: try uitq perf dump again in a moment").dump());
    s.commits = std::move(r.commits);
    if (r.truncated) s.truncated = true;
    pf::attributeToolTime(s);
    Json out = pf::analyze(s);
    out.set("ok", Json::boolean(true));
    out.set("action", Json::string("dump"));
    return copyOut(out.dump());
  } catch (const std::exception &e) {
    return copyOut(error(std::string("perf dump failed: ") + e.what()).dump());
  }
}
