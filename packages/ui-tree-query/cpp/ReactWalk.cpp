// The React side of a read: the fiber walk (FiberWalk.cpp) on the JS thread, plus layout from Fabric's
// committed shadow trees, read off the JS thread. The walk copies each surface's root (a shared_ptr)
// in the same JS task as the fibers; the background build computes every host node's rect as
// nativeFabricUIManager.getBoundingClientRect does (with and without transforms), in one pass.
#include "ErrorMatch.hpp"
#include "FiberWalk.hpp"
#include "Json.hpp"
#include "Perf.hpp"
#include "Query.hpp"
#include "UiTreeQueryCore.h"

#include <jsi/jsi.h>
#include <react/renderer/components/root/RootShadowNode.h>
#include <react/renderer/core/LayoutableShadowNode.h>
#include <react/renderer/mounting/ShadowTree.h>
#include <react/renderer/mounting/ShadowTreeRegistry.h>
#include <react/renderer/uimanager/UIManager.h>
#include <react/renderer/uimanager/UIManagerBinding.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace facebook;
namespace fr = facebook::react;
using uitq::Json;

namespace {

struct Walk {
  Json react = Json::object();
  std::vector<fr::RootShadowNode::Shared> roots;
  bool fabric = false;
  double ms = 0;  // time spent on the JS thread
};

double nowMs() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The committed root of every surface: the revision JS sees (as getBoundingClientRect reads it),
// else the tree's current one. A root whose tag and surface id disagree means this module's view of
// Fabric's C++ types does not match the React Native it runs in (build flags): no layout then.
bool copyRoots(jsi::Runtime &rt, Walk &w) {
  jsi::Value fum = rt.global().getProperty(rt, "nativeFabricUIManager");
  if (!fum.isObject() || !fum.getObject(rt).isHostObject(rt)) return false;
  auto binding = fr::UIManagerBinding::getBinding(rt);
  if (!binding) return false;
  auto &ui = binding->getUIManager();
  auto *provider = ui.getShadowTreeRevisionProvider();
  bool consistent = true;
  ui.getShadowTreeRegistry().enumerate([&](const fr::ShadowTree &tree, bool &) {
    fr::SurfaceId id = tree.getSurfaceId();
    fr::RootShadowNode::Shared root = provider ? provider->getCurrentRevision(id) : nullptr;
    if (!root) root = tree.getCurrentRevision().rootShadowNode;
    if (!root) return;
    if (root->getTag() != id || root->getSurfaceId() != id) consistent = false;
    w.roots.push_back(std::move(root));
  });
  if (!consistent) {
    w.roots.clear();
    w.react.set("layoutError", Json::string("Fabric's shadow tree could not be read by this build (ABI mismatch)"));
    return false;
  }
  return true;
}

// [x, y, w, h] as getBoundingClientRect returns it (zeros when the node is not laid out).
Json rectJson(const fr::LayoutMetrics &m) {
  Json r = Json::array();
  bool empty = m == fr::EmptyLayoutMetrics;
  for (double v : {double(m.frame.origin.x), double(m.frame.origin.y), double(m.frame.size.width), double(m.frame.size.height)}) {
    r.push(Json::number(empty || !std::isfinite(v) ? 0 : v));
  }
  return r;
}

// Every host node's `rect` (transforms and scroll offsets) and `box` (neither), as
// getBoundingClientRect(node, withTransform). One depth-first pass keeps the path from the root, so
// each node's layout is computed from its ancestors directly (no search from the root per node).
void addLayout(Walk &w) {
  Json *nodes = nullptr;
  for (auto &m : w.react.o) {
    if (m.first == "nodes" && m.second.isArr()) nodes = &m.second;
  }
  if (!nodes || !w.fabric) return;
  std::unordered_set<int> wanted;  // only tags the React walk has (host fibers)
  for (auto &n : nodes->a) {
    const Json *k = n.get("kind"), *t = n.get("tag");
    if (k && k->isNum() && k->n == 5 && t && t->isNum()) wanted.insert(int(t->n));
  }
  std::unordered_map<int, std::pair<Json, Json>> byTag;
  // Hosts that move their children themselves (a ScrollView's offset, a bottom sheet's card at its
  // detent): their content origin offset, which `rect` and `box` of the children already include.
  std::unordered_map<int, std::pair<double, double>> originOf;
  std::unordered_set<int> rtlScroll;  // scroll views laid out right to left: their start is the right edge
  fr::LayoutableShadowNode::LayoutInspectingPolicy withT{};
  withT.includeTransform = true;
  withT.includeViewportOffset = true;
  fr::LayoutableShadowNode::LayoutInspectingPolicy without = withT;
  without.includeTransform = false;
  for (auto &root : w.roots) {
    fr::ShadowNodeFamily::AncestorList path;
    struct Frame { const fr::ShadowNode *node; size_t next; };
    std::vector<Frame> stack{{root.get(), 0}};
    while (!stack.empty()) {
      Frame &top = stack.back();
      const auto &children = top.node->getChildren();
      if (top.next >= children.size()) {
        stack.pop_back();
        if (!path.empty()) path.pop_back();
        continue;
      }
      size_t i = top.next++;
      const fr::ShadowNode *child = children[i].get();
      path.emplace_back(std::cref(*top.node), int(i));
      int tag = child->getTag();
      if (wanted.count(tag) && !byTag.count(tag)) {
        byTag.emplace(tag, std::make_pair(rectJson(fr::LayoutableShadowNode::computeRelativeLayoutMetrics(path, withT)),
                                          rectJson(fr::LayoutableShadowNode::computeRelativeLayoutMetrics(path, without))));
        // dynamic_cast finds no type info in React Native's prebuilt Android library: there, views
        // (ConcreteViewShadowNode, so layoutable) are recognised by their trait. The offset is read from
        // the same revision as `rect`, so the two agree.
        const auto *l = dynamic_cast<const fr::LayoutableShadowNode *>(child);
        if (!l && child->getTraits().check(fr::ShadowNodeTraits::Trait::ViewKind)) l = static_cast<const fr::LayoutableShadowNode *>(child);
        if (l) {
          fr::Point o = l->getContentOriginOffset(false);
          if (std::isfinite(o.x) && std::isfinite(o.y) && (std::fabs(o.x) > 0.01 || std::fabs(o.y) > 0.01)) originOf[tag] = {o.x, o.y};
          if (std::string(child->getComponentName()).find("ScrollView") != std::string::npos &&
              l->getLayoutMetrics().layoutDirection == fr::LayoutDirection::RightToLeft) {
            rtlScroll.insert(tag);
          }
        }
      }
      stack.push_back({child, 0});
    }
  }
  Json zeros = Json::array();
  for (int i = 0; i < 4; i++) zeros.push(Json::number(0));
  for (auto &n : nodes->a) {
    const Json *k = n.get("kind");
    if (!k || !k->isNum() || k->n != 5) continue;
    // The tag is copied: setting members on `n` may move them (a pointer into it would dangle).
    const Json *tj = n.get("tag");
    const int tag = tj && tj->isNum() ? int(tj->n) : -1;
    auto it = tag >= 0 ? byTag.find(tag) : byTag.end();
    n.set("rect", it == byTag.end() ? zeros : it->second.first);
    n.set("box", it == byTag.end() ? zeros : it->second.second);
    if (auto o = originOf.find(tag); o != originOf.end()) {
      Json off = Json::array();
      off.push(Json::number(o->second.first));
      off.push(Json::number(o->second.second));
      n.set("originOffset", std::move(off));
    }
    if (rtlScroll.count(tag)) n.set("rtl", Json::boolean(true));
  }
}

// The app's JS errors, so an action can say one was raised during it (React Native shows it in
// LogBox: a red screen, or a toast). Recorded by wrapping ErrorUtils' global handler (uncaught
// errors) and console.error (what LogBox's toast shows), once per runtime; the last ones kept.
struct JsError {
  uint64_t seq;
  std::string message;
  bool fatal;
  bool uncaught;  // through ErrorUtils' handler (thrown), not only logged with console.error
  double at;      // steady clock, ms
};
std::mutex gErrMu;
std::vector<JsError> gErrors;
uint64_t gErrSeq = 0;
// This process: numbers restart in a new one, so a reader tells the runs apart.
const double gErrRun = double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());

std::string errorText(jsi::Runtime &rt, const jsi::Value *args, size_t count) {
  std::vector<std::string> parts;
  size_t size = 0;
  for (size_t i = 0; i < count && size < 2000; i++) {
    std::string part;
    try {
      if (args[i].isString()) part = args[i].getString(rt).utf8(rt);
      else if (args[i].isObject()) {
        jsi::Value m = args[i].getObject(rt).getProperty(rt, "message");
        part = m.isString() ? m.getString(rt).utf8(rt) : args[i].toString(rt).utf8(rt);
      } else if (!args[i].isUndefined()) part = args[i].toString(rt).utf8(rt);
    } catch (...) {
    }
    if (part.size() > 600) part = uitq::utf8Prefix(part, 600);
    size += part.size();
    parts.push_back(std::move(part));
  }
  std::string out = uitq::errorLine(uitq::consoleText(parts));
  if (out.size() > 300) out = uitq::utf8Prefix(out, 297) + "...";
  return out;
}

// One error reported both ways (React Native's handler logs a thrown error with console.error too,
// as "<message>, js engine: hermes" or with a prefix): kept once, as thrown.
void noteError(std::string message, bool fatal, bool uncaught) {
  std::lock_guard<std::mutex> lock(gErrMu);
  double now = nowMs();
  for (auto it = gErrors.rbegin(); it != gErrors.rend() && now - it->at < 2000; ++it) {
    const std::string &a = it->message, &b = message;
    bool same = uitq::sameError(a, b);
    if (!same || it->uncaught == uncaught) continue;
    if (uncaught) {
      it->uncaught = true;
      it->fatal = it->fatal || fatal;
      if (b.size() < a.size()) it->message = b;
    }
    return;
  }
  gErrors.push_back({++gErrSeq, std::move(message), fatal, uncaught, now});
  if (gErrors.size() > 20) gErrors.erase(gErrors.begin());
}

void installErrorRecorder(jsi::Runtime &rt) {
  auto global = rt.global();
  if (global.hasProperty(rt, "__uitqErrors")) return;
  global.setProperty(rt, "__uitqErrors", true);
  // console.error: recorded, then passed on (to LogBox in development).
  jsi::Value console = global.getProperty(rt, "console");
  if (console.isObject()) {
    jsi::Object con = console.getObject(rt);
    jsi::Value orig = con.getProperty(rt, "error");
    if (orig.isObject() && orig.getObject(rt).isFunction(rt)) {
      auto original = std::make_shared<jsi::Value>(rt, orig);
      con.setProperty(rt, "error", jsi::Function::createFromHostFunction(rt, jsi::PropNameID::forAscii(rt, "error"), 0,
          [original](jsi::Runtime &r, const jsi::Value &thisVal, const jsi::Value *args, size_t count) -> jsi::Value {
            noteError(errorText(r, args, count), false, false);
            return original->getObject(r).getFunction(r).callWithThis(r, thisVal.isObject() ? thisVal.getObject(r) : r.global(), args, count);
          }));
    }
  }
  // Uncaught errors: ErrorUtils' global handler, wrapped.
  jsi::Value eu = global.getProperty(rt, "ErrorUtils");
  if (!eu.isObject()) return;
  jsi::Object errorUtils = eu.getObject(rt);
  jsi::Value get = errorUtils.getProperty(rt, "getGlobalHandler"), set = errorUtils.getProperty(rt, "setGlobalHandler");
  if (!get.isObject() || !set.isObject() || !get.getObject(rt).isFunction(rt) || !set.getObject(rt).isFunction(rt)) return;
  jsi::Value prev = get.getObject(rt).getFunction(rt).callWithThis(rt, errorUtils);
  auto previous = std::make_shared<jsi::Value>(rt, prev);
  set.getObject(rt).getFunction(rt).callWithThis(rt, errorUtils, jsi::Function::createFromHostFunction(rt, jsi::PropNameID::forAscii(rt, "uitqErrorHandler"), 2,
      [previous](jsi::Runtime &r, const jsi::Value &, const jsi::Value *args, size_t count) -> jsi::Value {
        noteError(errorText(r, args, count > 0 ? 1 : 0), count > 1 && args[1].isBool() && args[1].getBool(), true);
        if (previous->isObject() && previous->getObject(r).isFunction(r)) return previous->getObject(r).getFunction(r).call(r, args, count);
        return jsi::Value::undefined();
      }));
}

Json errorsJson() {
  std::lock_guard<std::mutex> lock(gErrMu);
  Json out = Json::array();
  for (auto &e : gErrors) {
    Json o = Json::object();
    o.set("seq", Json::number(double(e.seq)));
    o.set("run", Json::number(gErrRun));
    o.set("message", Json::string(e.message));
    if (e.fatal) o.set("fatal", Json::boolean(true));
    o.set("kind", Json::string(e.uncaught ? "thrown" : "logged"));
    out.push(std::move(o));
  }
  return out;
}

char *copyOut(const std::string &s) {
  char *buf = static_cast<char *>(std::malloc(s.size() + 1));
  if (buf) std::memcpy(buf, s.c_str(), s.size() + 1);
  return buf;
}

} // namespace

extern "C" void *UiTreeQueryReactWalk(void *runtime, const char *cmd) {
  auto *w = new Walk();
  if (!runtime) {
    w->react.set("error", Json::string("walker-failed: no JS runtime"));
    w->react.set("nodes", Json::array());
    return w;
  }
  double t0 = nowMs();
  auto &rt = *static_cast<jsi::Runtime *>(runtime);
  w->react = uitq::react::walk(rt, cmd ? cmd : "");
  try {
    installErrorRecorder(rt);
  } catch (...) {
  }
  if (w->react.isObj()) w->react.set("jsErrors", errorsJson());
  try {
    w->fabric = copyRoots(rt, *w);
  } catch (...) {
    w->roots.clear();
    w->fabric = false;
  }
  w->ms = nowMs() - t0;
  uitq::perf::toolSpan(uitq::perf::nowMs() - w->ms, uitq::perf::nowMs());
  return w;
}

extern "C" double UiTreeQueryReactWalkMs(void *walk) { return walk ? static_cast<Walk *>(walk)->ms : 0; }

extern "C" void UiTreeQueryReactWalkFree(void *walk) { delete static_cast<Walk *>(walk); }

extern "C" char *UiTreeQueryBuildWalk(const char *cmd, const char *params, const char *native, void *walk, const char *error) {
  Json raw;
  if (auto *w = static_cast<Walk *>(walk)) {
    try {
      addLayout(*w);
    } catch (...) {
    }
    // Shadow trees are released as soon as they are read, not kept through the query.
    w->roots.clear();
    raw = std::move(w->react);
    delete w;
  }
  try {
    return copyOut(uitq::buildQuery(cmd ? cmd : "", Json::parse(params ? params : "{}"), Json::parse(native ? native : "null"), raw,
                                    error ? error : "")
                       .dump());
  } catch (...) {
    return copyOut("{\"error\":\"query failed\"}");
  }
}

extern "C" char *UiTreeQueryReactAction(void *runtime, const char *params) {
  if (!runtime) return copyOut("{\"ok\":false,\"error\":\"JS runtime not available\"}");
  Json p;
  try {
    p = Json::parse(params ? params : "{}");
  } catch (...) {
    return copyOut("{\"ok\":false,\"error\":\"params are not valid JSON\"}");
  }
  double t0 = uitq::perf::nowMs();
  char *out = copyOut(uitq::react::action(*static_cast<jsi::Runtime *>(runtime), p));
  uitq::perf::toolSpan(t0, uitq::perf::nowMs());
  return out;
}
