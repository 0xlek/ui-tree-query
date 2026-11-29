// The React side of a read: the fiber walk (FiberWalk.cpp) on the JS thread, plus layout from Fabric's
// committed shadow trees, read off the JS thread. The walk copies each surface's root (a shared_ptr)
// in the same JS task as the fibers; the background build computes every host node's rect as
// nativeFabricUIManager.getBoundingClientRect does (with and without transforms), in one pass.
#include "FiberWalk.hpp"
#include "Json.hpp"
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
      }
      stack.push_back({child, 0});
    }
  }
  Json zeros = Json::array();
  for (int i = 0; i < 4; i++) zeros.push(Json::number(0));
  for (auto &n : nodes->a) {
    const Json *k = n.get("kind");
    if (!k || !k->isNum() || k->n != 5) continue;
    const Json *t = n.get("tag");
    auto it = t && t->isNum() ? byTag.find(int(t->n)) : byTag.end();
    n.set("rect", it == byTag.end() ? zeros : it->second.first);
    n.set("box", it == byTag.end() ? zeros : it->second.second);
  }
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
    w->fabric = copyRoots(rt, *w);
  } catch (...) {
    w->roots.clear();
    w->fabric = false;
  }
  w->ms = nowMs() - t0;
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
  return copyOut(uitq::react::action(*static_cast<jsi::Runtime *>(runtime), p));
}
