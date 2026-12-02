// `uitq startup`, the app's part: raw timestamps of this process's launch, kept in memory and handed
// over as they are (UiTreeQueryStartupDump). Nothing is interpreted here: the server's analyzer
// (StartupAnalyze.cpp) decides phases, readiness and statistics.
//
// Clock: uitq::perf::nowMs (steady, ms). React Native's StartupLogger uses the same clock as JS's
// performance.now, which is steady too; the platforms convert the process start into it.
#include "Json.hpp"
#include "Perf.hpp"
#include "UiTreeQueryCore.h"

#include <cxxreact/ReactMarker.h>
#include <jsi/jsi.h>
#include <react/renderer/components/root/RootShadowNode.h>
#include <react/renderer/uimanager/UIManager.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <react/renderer/uimanager/UIManagerCommitHook.h>
#include <react/renderer/uimanager/UIManagerMountHook.h>

#include <unistd.h>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace facebook;
namespace fr = facebook::react;
using uitq::Json;

namespace {

constexpr size_t kMaxMounts = 5000;
constexpr size_t kMaxMarks = 64;
constexpr double kWindowMs = 120000;  // mounts are kept for the first two minutes after attaching

std::mutex gMu;
std::vector<std::pair<std::string, double>> gMarks;
std::vector<double> gMounts;
std::vector<double> gReactCommits;  // commits React made (renders), not animation or native state updates
std::vector<double> gReactCreated;  // how many views each of them created (0: props only, e.g. animated values)
std::mutex gSeenMu;  // the walk below runs outside gMu, which the main thread's mount hook takes
std::unordered_set<int> gSeenTags;  // every view tag committed so far
constexpr size_t kMaxSeen = 200000;
double gAttachedT = -1;
double gBundleStart = -1;  // Metro's __BUNDLE_START_TIME__: the bundle's first statement
std::atomic<bool> gOpen{true};  // false once the window passed or the list is full: a mount then costs a load
jsi::Runtime *gRuntime = nullptr;  // the attached runtime, read on its own (JS) thread at React's first commit

bool inWindow(double t) { return gAttachedT >= 0 && t - gAttachedT < kWindowMs; }

class Hooks : public fr::UIManagerCommitHook, public fr::UIManagerMountHook {
 public:
  void commitHookWasRegistered(const fr::UIManager &) noexcept override {}
  void commitHookWasUnregistered(const fr::UIManager &) noexcept override {}

  fr::RootShadowNode::Unshared shadowTreeWillCommit(const fr::ShadowTree &, const fr::RootShadowNode::Shared &,
                                                    const fr::RootShadowNode::Unshared &newRoot,
                                                    const fr::ShadowTreeCommitOptions &options) noexcept override {
    if (!gOpen.load(std::memory_order_relaxed) || options.source != fr::ShadowTreeCommitSource::React) return newRoot;
    double t = uitq::perf::nowMs();
    // Views this commit creates: React rendering new content, as opposed to a commit that only updates
    // props (a library pushing an animation's values back to React).
    double created = 0;
    {
      std::lock_guard<std::mutex> seen(gSeenMu);
      if (newRoot && gSeenTags.size() < kMaxSeen) {
        std::vector<const fr::ShadowNode *> stack{newRoot.get()};
        while (!stack.empty() && gSeenTags.size() < kMaxSeen) {
          const fr::ShadowNode *n = stack.back();
          stack.pop_back();
          if (gSeenTags.insert(n->getTag()).second) created++;
          for (auto &c : n->getChildren()) stack.push_back(c.get());
        }
      }
    }
    std::lock_guard<std::mutex> lock(gMu);
    if (gReactCommits.empty() && gRuntime) {
      // On the JS thread (React commits there): the bundle has run its first statement by now.
      try {
        jsi::Value v = gRuntime->global().getProperty(*gRuntime, "__BUNDLE_START_TIME__");
        if (v.isNumber()) gBundleStart = v.getNumber();
      } catch (...) {
      }
    }
    if (gReactCommits.size() < kMaxMounts && inWindow(t)) {
      gReactCommits.push_back(t);
      gReactCreated.push_back(created);
    }
    return newRoot;
  }

  void shadowTreeDidMount(const fr::RootShadowNode::Shared &, fr::HighResTimeStamp) noexcept override {
    if (!gOpen.load(std::memory_order_relaxed)) return;
    double t = uitq::perf::nowMs();
    std::lock_guard<std::mutex> lock(gMu);
    if (gMounts.size() < kMaxMounts && inWindow(t)) gMounts.push_back(t);
    else if (gAttachedT >= 0) gOpen = false;
  }
};
Hooks *gHook = nullptr;  // never destroyed: a UIManager may still hold it
std::weak_ptr<fr::UIManagerBinding> gBinding;

void markAt(const char *name, double t) {
  std::lock_guard<std::mutex> lock(gMu);
  for (auto &m : gMarks) {
    if (m.first == name) return;  // the first time counts
  }
  if (gMarks.size() < kMaxMarks) gMarks.emplace_back(name, t);
}

void putIfSet(Json &o, const char *k, double v) {
  if (std::isfinite(v) && v > 0) o.set(k, Json::number(v));
}

} // namespace

extern "C" void UiTreeQueryStartupMark(const char *name, double t) {
  if (!name || !*name) return;
  markAt(name, t >= 0 ? t : uitq::perf::nowMs());
}

extern "C" void UiTreeQueryStartupAttach(void *runtime) {
  if (!runtime) return;
  auto &rt = *static_cast<jsi::Runtime *>(runtime);
  try {
    jsi::Value fum = rt.global().getProperty(rt, "nativeFabricUIManager");
    if (!fum.isObject() || !fum.getObject(rt).isHostObject(rt)) return;
    auto b = fr::UIManagerBinding::getBinding(rt);
    if (!b) return;
    std::lock_guard<std::mutex> lock(gMu);
    if (gBinding.lock() == b) return;
    if (!gHook) gHook = new Hooks();
    b->getUIManager().registerCommitHook(*gHook);
    b->getUIManager().registerMountHook(*gHook);
    gBinding = b;
    gRuntime = &rt;
    if (gAttachedT < 0) gAttachedT = uitq::perf::nowMs();
  } catch (...) {
  }
}

extern "C" char *UiTreeQueryStartupDump(void) {
  Json o = Json::object();
  o.set("clock", Json::string("steady-ms"));
  o.set("pid", Json::number(double(getpid())));
  o.set("now", Json::number(uitq::perf::nowMs()));
  Json rn = Json::object();
  try {
    auto &s = fr::ReactMarker::StartupLogger::getInstance();
    putIfSet(rn, "appStartupStart", s.getAppStartupStartTime());
    putIfSet(rn, "initReactRuntimeStart", s.getInitReactRuntimeStartTime());
    putIfSet(rn, "runJSBundleStart", s.getRunJSBundleStartTime());
    putIfSet(rn, "appStartupEnd", s.getAppStartupEndTime());
  } catch (...) {
  }
  o.set("reactNative", std::move(rn));
  {
    std::lock_guard<std::mutex> lock(gMu);
    Json marks = Json::object();
    for (auto &m : gMarks) marks.set(m.first, Json::number(m.second));
    o.set("marks", std::move(marks));
    Json mounts = Json::array();
    for (double t : gMounts) mounts.push(Json::number(t));
    o.set("mounts", std::move(mounts));
    Json commits = Json::array();
    for (double t : gReactCommits) commits.push(Json::number(t));
    o.set("reactCommits", std::move(commits));
    Json created = Json::array();
    for (double c : gReactCreated) created.push(Json::number(c));
    o.set("reactCreated", std::move(created));
    if (gBundleStart > 0) o.set("bundleStart", Json::number(gBundleStart));
    if (gAttachedT >= 0) o.set("attached", Json::number(gAttachedT));
    o.set("mountsCapped", Json::boolean(gMounts.size() >= kMaxMounts));
  }
  std::string s = o.dump();
  char *buf = static_cast<char *>(std::malloc(s.size() + 1));
  if (buf) std::memcpy(buf, s.c_str(), s.size() + 1);
  return buf;
}
