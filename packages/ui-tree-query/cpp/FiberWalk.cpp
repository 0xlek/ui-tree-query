// React's fiber tree read through JSI, on the JS thread, and the three actions that change the app
// (tap's direct onPress call, scroll, route). Everything here touches objects the app owns, so every
// read is guarded and the output is bounded: the walk must never throw into the app, hang, call an
// app getter, or change what the app renders.
#include "FiberWalk.hpp"
#include "Perf.hpp"

#include <chrono>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

using namespace facebook;
using uitq::Json;

namespace {

constexpr size_t kMaxNodes = 50000;  // past this the walk reports "truncated" (the CLI treats it as no answer)
constexpr size_t kMaxKeys = 100;
constexpr size_t kMaxItems = 100;
constexpr size_t kMaxString = 2000;  // UTF-16 code units, as String.prototype.slice counts
constexpr int kMaxDepth = 6;

// What a command needs from the fiber tree.
struct Fields {
  bool props = true;       // host props as declared (style, test id, accessibility, ...)
  bool handlers = true;    // names of host touch handlers
  bool pressState = false; // Pressability state of Pressable / Touchable* (reads hooks)
};

Fields fieldsFor(const std::string &cmd) {
  Fields f;
  if (cmd == "pressstate") {
    f.props = false;
    f.handlers = false;
  }
  // The only commands whose output carries it (pressstate, touchmap).
  f.pressState = cmd == "pressstate" || cmd == "touchmap";
  return f;
}

/// A JS number as a whole number when it is one within ±2^53 (hostile values are not cast).
std::optional<long long> whole(const jsi::Value &v) {
  if (!v.isNumber()) return std::nullopt;
  double d = v.getNumber();
  if (!std::isfinite(d) || std::fabs(d) > 9007199254740992.0 || d != std::floor(d)) return std::nullopt;
  return (long long)d;
}

struct Names {
  jsi::PropNameID tag, stateNode, canonical, nativeTag, memoizedProps, memoizedState, child, sibling, type, displayName,
      name, render, next, current, touchState, getValue, containerInfo, containerTag, testID, get, set, ariaHidden;
  explicit Names(jsi::Runtime &rt)
      : tag(jsi::PropNameID::forAscii(rt, "tag")), stateNode(jsi::PropNameID::forAscii(rt, "stateNode")),
        canonical(jsi::PropNameID::forAscii(rt, "canonical")), nativeTag(jsi::PropNameID::forAscii(rt, "nativeTag")),
        memoizedProps(jsi::PropNameID::forAscii(rt, "memoizedProps")),
        memoizedState(jsi::PropNameID::forAscii(rt, "memoizedState")), child(jsi::PropNameID::forAscii(rt, "child")),
        sibling(jsi::PropNameID::forAscii(rt, "sibling")), type(jsi::PropNameID::forAscii(rt, "type")),
        displayName(jsi::PropNameID::forAscii(rt, "displayName")), name(jsi::PropNameID::forAscii(rt, "name")),
        render(jsi::PropNameID::forAscii(rt, "render")), next(jsi::PropNameID::forAscii(rt, "next")),
        current(jsi::PropNameID::forAscii(rt, "current")), touchState(jsi::PropNameID::forAscii(rt, "_touchState")),
        getValue(jsi::PropNameID::forAscii(rt, "__getValue")), containerInfo(jsi::PropNameID::forAscii(rt, "containerInfo")),
        containerTag(jsi::PropNameID::forAscii(rt, "containerTag")), testID(jsi::PropNameID::forAscii(rt, "testID")),
        get(jsi::PropNameID::forAscii(rt, "get")), set(jsi::PropNameID::forAscii(rt, "set")),
        ariaHidden(jsi::PropNameID::forAscii(rt, "aria-hidden")) {}
};

// Touch handlers whose presence decides which element a touch reaches (only their names are copied).
const char *const kTouch[] = {"onPress", "onPressIn", "onPressOut", "onLongPress", "onClick", "onTouchStart", "onTouchEnd",
                              "onStartShouldSetResponder", "onStartShouldSetResponderCapture", "onMoveShouldSetResponder",
                              "onMoveShouldSetResponderCapture", "onResponderGrant", "onResponderRelease"};

class Walker {
 public:
  Walker(jsi::Runtime &rt, Fields fields) : rt_(rt), fields_(fields), n(rt) {
    // The engine's own functions, taken once (a hostile global may lack them: then degrade).
    auto fn = [&](const char *object, const char *name) -> std::optional<jsi::Function> {
      try {
        jsi::Value o = rt.global().getProperty(rt, object);
        if (!o.isObject()) return std::nullopt;
        jsi::Value f = o.getObject(rt).getProperty(rt, name);
        if (f.isObject() && f.getObject(rt).isFunction(rt)) return f.getObject(rt).getFunction(rt);
      } catch (...) {
      }
      return std::nullopt;
    };
    keys_ = fn("Object", "keys");
    isFrozen_ = fn("Object", "isFrozen");
    descriptor_ = fn("Object", "getOwnPropertyDescriptor");
    arrayFrom_ = fn("Array", "from");
    stringify_ = fn("JSON", "stringify");
    try {
      jsi::Value proto = rt.global().getProperty(rt, "String").getObject(rt).getProperty(rt, "prototype");
      jsi::Value s = proto.getObject(rt).getProperty(rt, "slice");
      if (s.isObject() && s.getObject(rt).isFunction(rt)) {
        // A string is not an object: slice is called through Function.prototype.call.
        jsi::Value call = s.getObject(rt).getProperty(rt, "call");
        if (call.isObject() && call.getObject(rt).isFunction(rt)) {
          slice_ = s.getObject(rt).getFunction(rt);
          call_ = call.getObject(rt).getFunction(rt);
        }
      }
    } catch (...) {
    }
    for (const char *h : kTouch) touch_.push_back(jsi::PropNameID::forAscii(rt, h));
  }

  /// o[k] without letting an app getter or a proxy throw into the walk.
  jsi::Value read(const jsi::Value &o, const jsi::PropNameID &k) {
    if (!o.isObject()) return jsi::Value::undefined();
    try {
      return o.getObject(rt_).getProperty(rt_, k);
    } catch (...) {
      return jsi::Value::undefined();
    }
  }
  jsi::Value read(const jsi::Object &o, const jsi::PropNameID &k) {
    try {
      return o.getProperty(rt_, k);
    } catch (...) {
      return jsi::Value::undefined();
    }
  }
  jsi::Value read(const jsi::Object &o, const char *k) {
    try {
      return o.getProperty(rt_, k);
    } catch (...) {
      return jsi::Value::undefined();
    }
  }

  bool isFn(const jsi::Value &v) { return v.isObject() && v.getObject(rt_).isFunction(rt_); }

  /// At most kMaxString UTF-16 units, cut in the engine before any copy (a data URI of megabytes
  /// is not converted whole).
  std::string text(const jsi::Value &v) {
    try {
      jsi::String s = v.isString() ? v.getString(rt_) : v.toString(rt_);
      if (s.length(rt_) > kMaxString && slice_ && call_) {
        jsi::Value cut = call_->callWithThis(rt_, *slice_, s, 0, int(kMaxString));
        if (cut.isString()) s = cut.getString(rt_);
      }
      return s.utf8(rt_);
    } catch (...) {
      return std::string();
    }
  }

  std::optional<std::string> name(const jsi::Value &t, int depth) {
    if (depth > 3 || t.isNull() || t.isUndefined()) return std::nullopt;
    if (t.isString()) return text(t);
    if (!t.isObject()) return std::nullopt;
    jsi::Object o = t.getObject(rt_);
    for (const jsi::PropNameID *k : {&n.displayName, &n.name}) {
      jsi::Value v = read(o, *k);
      if (v.isString() && v.getString(rt_).length(rt_) > 0) return text(v);
    }
    jsi::Value render = read(o, n.render);
    if (render.isObject()) return name(render, depth + 1);
    jsi::Value inner = read(o, n.type);
    if ((inner.isObject() || inner.isString()) && !jsi::Value::strictEquals(rt_, inner, t)) return name(inner, depth + 1);
    return std::nullopt;
  }

  /// A value as plain JSON data: no functions, symbols or cycles, bounded in size. Own enumerable
  /// keys only (Object.keys), never an accessor (a Reanimated shared value's getter reads the UI
  /// runtime), except the identity getters React Native's dev builds put on frozen prop objects
  /// (deepFreezeAndThrowOnMutationInDev). nullopt where JSON.stringify would leave the key out.
  std::optional<Json> toJson(const jsi::Value &v, int depth, std::vector<jsi::Object> &seen) {
    if (v.isNull()) return Json();
    if (v.isBool()) return Json::boolean(v.getBool());
    if (v.isNumber()) return std::isfinite(v.getNumber()) ? Json::number(v.getNumber()) : Json();
    if (v.isString() || v.isBigInt()) return Json::string(text(v));
    if (!v.isObject()) return std::nullopt;
    jsi::Object o = v.getObject(rt_);
    if (o.isFunction(rt_)) return std::nullopt;
    if (depth > kMaxDepth) return Json();
    for (auto &s : seen) {
      if (jsi::Object::strictEquals(rt_, s, o)) return Json();
    }
    jsi::Value gv = read(o, n.getValue);  // Animated values: their current value
    if (isFn(gv)) {
      try {
        return toJson(gv.getObject(rt_).getFunction(rt_).callWithThis(rt_, o), depth + 1, seen);
      } catch (...) {
        return Json();
      }
    }
    seen.push_back(v.getObject(rt_));
    Json out;
    try {
      if (o.isArray(rt_)) {
        jsi::Array a = o.getArray(rt_);
        size_t len = std::min(a.size(rt_), kMaxItems);
        out = Json::array();
        for (size_t i = 0; i < len; i++) {
          jsi::Value item;
          try {
            item = a.getValueAtIndex(rt_, i);
          } catch (...) {
          }
          auto j = toJson(item, depth + 1, seen);
          out.push(j ? std::move(*j) : Json());
        }
      } else if (keys_) {
        out = Json::object();
        bool frozen = isFrozen_ && isFrozen_->call(rt_, o).getBool();
        jsi::Value kv = keys_->call(rt_, o);
        jsi::Array keys = kv.getObject(rt_).getArray(rt_);
        size_t nk = keys.size(rt_), count = 0;
        for (size_t i = 0; i < nk && count < kMaxKeys; i++) {
          jsi::Value k = keys.getValueAtIndex(rt_, i);
          if (!k.isString()) continue;
          jsi::String ks = k.getString(rt_);
          std::string key = ks.utf8(rt_);
          if (key == "children" || (!key.empty() && key[0] == '_')) continue;
          if (!frozen) {
            if (!descriptor_) continue;
            jsi::Value d = descriptor_->call(rt_, o, ks);
            if (!d.isObject()) continue;
            jsi::Object dob = d.getObject(rt_);
            if (!dob.getProperty(rt_, n.get).isUndefined() || !dob.getProperty(rt_, n.set).isUndefined()) continue;
          }
          jsi::Value val;
          try {
            val = o.getProperty(rt_, ks);
          } catch (...) {
            continue;
          }
          // A host's event handlers (functions are not copied): their names, for Fabric's view rule.
          if (depth == 0 && collect_ && key.size() > 2 && key[0] == 'o' && key[1] == 'n' && val.isObject() && val.getObject(rt_).isFunction(rt_)) {
            collect_->push_back(key);
            continue;
          }
          auto j = toJson(val, depth + 1, seen);
          if (j) {
            out.set(key, std::move(*j));
            count++;
          }
        }
      }
    } catch (...) {
      out = Json();
    }
    seen.pop_back();
    return out;
  }

  std::optional<Json> handlers(const jsi::Value &props) {
    if (!props.isObject()) return std::nullopt;
    jsi::Object p = props.getObject(rt_);
    Json out = Json::array();
    for (size_t i = 0; i < touch_.size(); i++) {
      if (isFn(read(p, touch_[i]))) out.push(Json::string(kTouch[i]));
    }
    if (out.a.empty()) return std::nullopt;
    return out;
  }

  // Pressable / Touchable* keep a Pressability instance in a hook (useRef or useMemo); its
  // `_touchState` says whether this component is the touch's responder right now (read only).
  std::optional<std::string> pressState(const jsi::Object &f) {
    jsi::Value hook = read(f, n.memoizedState);
    for (int i = 0; hook.isObject() && i < 40; i++) {
      jsi::Object h = hook.getObject(rt_);
      jsi::Value v = read(h, n.memoizedState);
      if (v.isObject()) {
        jsi::Object vo = v.getObject(rt_);
        jsi::Value st = read(vo, n.touchState);
        if (st.isString()) return text(st);
        st = read(read(vo, n.current), n.touchState);
        if (st.isString()) return text(st);
        if (vo.isArray(rt_)) {
          jsi::Array va = vo.getArray(rt_);
          if (va.size(rt_) > 0) {
            st = read(va.getValueAtIndex(rt_, 0), n.touchState);
            if (st.isString()) return text(st);
          }
        }
      }
      hook = read(h, n.next);
    }
    return std::nullopt;
  }

  std::vector<jsi::Value> list(const jsi::Value &iterable) {
    std::vector<jsi::Value> out;
    if (!iterable.isObject() || !arrayFrom_) return out;
    try {
      jsi::Value arr = arrayFrom_->call(rt_, iterable);
      if (!arr.isObject() || !arr.getObject(rt_).isArray(rt_)) return out;
      jsi::Array a = arr.getObject(rt_).getArray(rt_);
      size_t len = std::min<size_t>(a.size(rt_), 50);
      for (size_t i = 0; i < len; i++) out.push_back(a.getValueAtIndex(rt_, i));
    } catch (...) {
    }
    return out;
  }

  /// React's fiber roots (FiberRoot objects; `current` is the committed tree), deduplicated.
  std::vector<jsi::Object> fiberRoots() {
    std::vector<jsi::Object> roots;
    jsi::Value hookV;
    try {
      hookV = rt_.global().getProperty(rt_, "__REACT_DEVTOOLS_GLOBAL_HOOK__");
    } catch (...) {
    }
    if (!hookV.isObject()) return roots;
    jsi::Object hook = hookV.getObject(rt_);
    patchCommits(hook);
    auto addRoot = [&](const jsi::Value &r) {
      if (!r.isObject() || roots.size() >= 50) return;
      jsi::Object o = r.getObject(rt_);
      for (auto &x : roots) {
        if (jsi::Object::strictEquals(rt_, x, o)) return;
      }
      roots.push_back(std::move(o));
    };
    // Renderer ids are the keys of hook.renderers; getFiberRoots(id) gives that renderer's roots.
    jsi::Value getRoots = read(hook, "getFiberRoots");
    jsi::Value renderers = read(hook, "renderers");
    if (isFn(getRoots) && renderers.isObject()) {
      jsi::Function gr = getRoots.getObject(rt_).getFunction(rt_);
      std::vector<jsi::Value> ids;
      try {
        jsi::Value keysFn = renderers.getObject(rt_).getProperty(rt_, "keys");
        if (isFn(keysFn)) ids = list(keysFn.getObject(rt_).getFunction(rt_).callWithThis(rt_, renderers.getObject(rt_)));
      } catch (...) {
      }
      for (auto &id : ids) {
        try {
          for (auto &r : list(gr.callWithThis(rt_, hook, id))) addRoot(r);
        } catch (...) {
        }
      }
    }
    try {
      for (auto &r : list(rt_.global().getProperty(rt_, "__uiTreeQueryRoots"))) addRoot(r);
    } catch (...) {
    }
    return roots;
  }

  enum class Visit { Done, Capped, Cycle };

  /// Visits fibers in pre-order from the roots' current trees: f(fiber, kind, parent, index) returns
  /// false to stop. React's trees have no cycles, and remembering every fiber costs two JS calls
  /// each, so fibers are remembered (in a JS Set) only past kRemember nodes, or from the start when
  /// `remember`: a hostile cycle shows up as a revisit there, and the caller walks again remembering
  /// from the start. Capped: kMaxNodes reached.
  template <typename F>
  Visit visit(std::vector<jsi::Object> &roots, bool remember, F &&f) {
    constexpr size_t kRemember = 20000;
    std::optional<jsi::Object> seenSet;
    std::optional<jsi::Function> has, add;
    auto startRemembering = [&] {
      try {
        seenSet = rt_.global().getPropertyAsFunction(rt_, "Set").callAsConstructor(rt_).getObject(rt_);
        has = seenSet->getPropertyAsFunction(rt_, "has");
        add = seenSet->getPropertyAsFunction(rt_, "add");
      } catch (...) {
        seenSet.reset();
      }
    };
    if (remember) startRemembering();
    struct Entry { jsi::Value fiber; long parent; };
    std::vector<Entry> stack;
    for (size_t i = roots.size(); i-- > 0;) stack.push_back({read(roots[i], n.current), -1});
    size_t count = 0;
    while (!stack.empty()) {
      Entry e = std::move(stack.back());
      stack.pop_back();
      if (!e.fiber.isObject()) continue;
      if (count >= kMaxNodes) return Visit::Capped;
      if (!seenSet && count == kRemember) startRemembering();
      if (seenSet) {
        try {
          if (has->callWithThis(rt_, *seenSet, e.fiber).getBool()) {
            if (!remember) return Visit::Cycle;
            continue;
          }
          add->callWithThis(rt_, *seenSet, e.fiber);
        } catch (...) {
        }
      }
      jsi::Object fo = e.fiber.getObject(rt_);
      auto kind = whole(read(fo, n.tag));
      long index = long(count++);
      // Siblings first so children are visited first: pre-order for the core.
      jsi::Value sibling = read(fo, n.sibling);
      jsi::Value child = read(fo, n.child);
      if (!f(fo, kind && *kind >= -1 && *kind < 1000 ? int(*kind) : -1, e.parent, index)) return Visit::Done;
      if (sibling.isObject()) stack.push_back({std::move(sibling), e.parent});
      if (child.isObject()) stack.push_back({std::move(child), index});
    }
    return Visit::Done;
  }

  Json run() {
    Json result = Json::object();
    if (!read(rt_.global(), "__REACT_DEVTOOLS_GLOBAL_HOOK__").isObject()) {
      result.set("error", Json::string("no-devtools-hook"));
      result.set("nodes", Json::array());
      return result;
    }
    std::vector<jsi::Object> roots = fiberRoots();
    Json nodes = Json::array();
    auto node = [&](const jsi::Object &f, int kind, long parent, long) {
      Json o = Json::object();
      o.set("parent", Json::number(double(parent)));
      o.set("kind", Json::number(kind));
      if (auto t = name(read(f, n.type), 0)) o.set("type", Json::string(*t));
      jsi::Value sn = read(f, n.stateNode);
      // aria-hidden as the app wrote it: React Native's View turns it into the platform's prop
      // (accessibilityElementsHidden, importantForAccessibility) before the host sees it.
      if (kind == 0 || kind == 1 || kind == 11 || kind == 14 || kind == 15) {
        jsi::Value ah = read(read(f, n.memoizedProps), n.ariaHidden);
        if (ah.isBool() && ah.getBool()) o.set("ariaHidden", Json::boolean(true));
      }
      if (kind == 5) {
        if (auto t = whole(read(read(sn, n.canonical), n.nativeTag))) o.set("tag", Json::number(double(*t)));
        jsi::Value props = read(f, n.memoizedProps);
        std::vector<std::string> events;
        if (fields_.props) {
          std::vector<jsi::Object> seen;
          collect_ = &events;
          if (auto p = toJson(props, 0, seen)) o.set("props", std::move(*p));
          collect_ = nullptr;
        } else if (props.isObject()) {
          Json p = Json::object();
          jsi::Value id = read(props, n.testID);
          if (id.isString()) p.set("testID", Json::string(text(id)));
          o.set("props", std::move(p));
        }
        if (!events.empty()) {
          Json ev = Json::array();
          for (auto &k : events) ev.push(Json::string(k));
          o.set("events", std::move(ev));
        }
        // Touch handlers are read directly (every one, whatever the props copy left out): they decide
        // where a touch goes. The collected names above are for Fabric's view rule (perf nodes) only.
        if (fields_.handlers) {
          if (auto h = handlers(props)) o.set("handlers", std::move(*h));
        }
      } else if (kind == 6) {
        o.set("text", Json::string(text(read(f, n.memoizedProps))));
      } else if (kind == 3) {
        jsi::Value ci = read(sn, n.containerInfo);
        auto rt = ci.isNumber() ? whole(ci) : whole(read(ci, n.containerTag));
        if (rt) o.set("rootTag", Json::number(double(*rt)));
      } else if (fields_.pressState && (kind == 0 || kind == 11 || kind == 14 || kind == 15)) {
        if (auto ps = pressState(f)) o.set("pressState", Json::string(*ps));
      }
      nodes.push(std::move(o));
      return true;
    };
    Visit v = visit(roots, false, node);
    if (v == Visit::Cycle) {
      // A fiber seen twice (a hostile graph): walk again remembering every fiber from the start.
      nodes = Json::array();
      v = visit(roots, true, node);
    }
    bool truncated = v == Visit::Capped;
    if (roots.empty()) result.set("error", Json::string("no-fiber-roots"));
    else if (truncated) result.set("error", Json::string("truncated"));
    result.set("nodes", std::move(nodes));
    return result;
  }

  jsi::Runtime &runtime() { return rt_; }
  std::optional<jsi::Function> stringify_;

 private:
  // Roots committed before the DevTools hook listed them (some setups only report commits):
  // remembered from onCommitFiberRoot. Installed once, in JS, since it runs on every commit.
  void patchCommits(jsi::Object &hook) {
    jsi::Value patched = read(hook, "__uiTreeQueryPatched");
    if (patched.isBool() && patched.getBool()) return;
    static const char *kPatch =
        "(function(){var g=globalThis,h=g.__REACT_DEVTOOLS_GLOBAL_HOOK__;if(!h||h.__uiTreeQueryPatched)return;"
        "var s=g.__uiTreeQueryRoots;if(!s||typeof s.add!=='function'){s=new Set();"
        "try{Object.defineProperty(g,'__uiTreeQueryRoots',{value:s,configurable:true});}catch(e){}}"
        "var o=h.onCommitFiberRoot;try{h.onCommitFiberRoot=function(id,root){"
        "if(root&&typeof root==='object'&&s.size<50)s.add(root);"
        "return typeof o==='function'?o.apply(this,arguments):undefined;};h.__uiTreeQueryPatched=true;}catch(e){}})()";
    try {
      rt_.evaluateJavaScript(std::make_shared<jsi::StringBuffer>(kPatch), "uitq-roots");
    } catch (...) {
    }
  }

  jsi::Runtime &rt_;
  Fields fields_;
  std::optional<jsi::Function> keys_, isFrozen_, descriptor_, arrayFrom_, slice_, call_;
  std::vector<std::string> *collect_ = nullptr;  // function-valued on* keys of the props being copied
  std::vector<jsi::PropNameID> touch_;

 public:
  Names n;
};

std::string fail(const std::string &msg) {
  Json o = Json::object();
  o.set("ok", Json::boolean(false));
  o.set("error", Json::string(msg));
  return o.dump();
}

std::string errorText(const std::exception &e) {
  if (auto *js = dynamic_cast<const jsi::JSError *>(&e)) return js->getMessage();  // without the stack
  return e.what();
}

// The navigation state (React Navigation, which expo-router uses): the outermost navigator view gets
// it as its `state` prop, nested navigators' states inside its routes. Read only.
std::string route(Walker &w, std::vector<jsi::Object> &roots) {
  jsi::Runtime &rt = w.runtime();
  auto &n = w.n;
  jsi::PropNameID stateK = jsi::PropNameID::forAscii(rt, "state"), routesK = jsi::PropNameID::forAscii(rt, "routes"),
                 indexK = jsi::PropNameID::forAscii(rt, "index"), keyK = jsi::PropNameID::forAscii(rt, "key"),
                 paramsK = jsi::PropNameID::forAscii(rt, "params");
  auto isState = [&](const jsi::Value &st) {
    jsi::Value rs = w.read(st, routesK);
    if (!rs.isObject() || !rs.getObject(rt).isArray(rt)) return false;
    jsi::Array a = rs.getObject(rt).getArray(rt);
    return a.size(rt) > 0 && w.read(st, indexK).isNumber() && w.read(a.getValueAtIndex(rt, 0), n.name).isString();
  };
  std::optional<jsi::Value> rootState;
  auto find = [&](const jsi::Object &f, int, long, long) {
    jsi::Value st = w.read(w.read(f, n.memoizedProps), stateK);
    if (!isState(st)) return true;
    rootState = std::move(st);
    return false;
  };
  if (w.visit(roots, false, find) == Walker::Visit::Cycle) w.visit(roots, true, find);
  Json out = Json::object();
  out.set("ok", Json::boolean(true));
  out.set("action", Json::string("route"));
  if (!rootState) {
    out.set("found", Json::boolean(false));
    return out.dump();
  }
  // Params as JSON.stringify gives them (toJSON, all keys), kept only when small.
  auto params = [&](const jsi::Value &pv) -> std::optional<Json> {
    if (pv.isUndefined() || !w.stringify_) return std::nullopt;
    try {
      jsi::Value s = w.stringify_->call(rt, pv);
      if (!s.isString()) return std::nullopt;
      jsi::String js = s.getString(rt);
      if (js.length(rt) > 500) return std::nullopt;
      return Json::parse(js.utf8(rt));
    } catch (...) {
      return std::nullopt;
    }
  };
  Json navigators = Json::array(), focused = Json::array();
  jsi::Value cur = std::move(*rootState);
  for (int level = 0; level < 12 && isState(cur); level++) {
    jsi::Array routes = w.read(cur, routesK).getObject(rt).getArray(rt);
    size_t size = routes.size(rt);
    Json list = Json::array();
    for (size_t i = 0; i < size && i < 50; i++) {
      jsi::Value r = routes.getValueAtIndex(rt, i);
      Json e = Json::object();
      e.set("name", Json::string(w.text(w.read(r, n.name))));
      e.set("key", Json::string(w.text(w.read(r, keyK))));
      if (auto p = params(w.read(r, paramsK))) e.set("params", std::move(*p));
      list.push(std::move(e));
    }
    auto index = whole(w.read(cur, indexK));
    Json nav = Json::object();
    jsi::Value type = w.read(cur, n.type);
    if (!type.isString()) {
      // A partial state (expo-router's root has no type): the navigator's view below holds the full
      // one, with the same routes, as its `state` prop (a native stack's NativeStackView).
      auto sameRoutes = [&](const jsi::Value &st) {
        jsi::Value rs = w.read(st, routesK);
        if (!rs.isObject() || !rs.getObject(rt).isArray(rt)) return false;
        jsi::Array a = rs.getObject(rt).getArray(rt);
        if (a.size(rt) != size) return false;
        for (size_t i = 0; i < size && i < 50; i++) {
          if (w.text(w.read(a.getValueAtIndex(rt, i), n.name)) != w.text(w.read(routes.getValueAtIndex(rt, i), n.name))) return false;
        }
        return true;
      };
      // Routers that keep the type to themselves (expo-router's bundled React Navigation): named by
      // the view that draws the state (NativeStackView: a stack).
      std::string viewName;
      auto typed = [&](const jsi::Object &f, int, long, long) {
        jsi::Value st = w.read(w.read(f, n.memoizedProps), stateK);
        if (!isState(st) || !sameRoutes(st)) return true;
        jsi::Value t = w.read(st, n.type);
        if (t.isString()) {
          type = std::move(t);
          return false;
        }
        if (viewName.empty()) viewName = w.name(w.read(f, n.type), 0).value_or("");
        return true;
      };
      if (w.visit(roots, false, typed) == Walker::Visit::Cycle) w.visit(roots, true, typed);
      if (!type.isString()) {
        auto has = [&](const char *k) { return viewName.find(k) != std::string::npos; };
        std::string guess = has("Stack") ? "stack" : has("Tab") ? "tab" : has("Drawer") ? "drawer" : "";
        if (!guess.empty()) type = jsi::String::createFromUtf8(rt, guess);
      }
    }
    nav.set("type", Json::string(type.isString() ? w.text(type) : "unknown"));
    nav.set("index", index ? Json::number(double(*index)) : Json());
    nav.set("routes", std::move(list));
    navigators.push(std::move(nav));
    if (!index || *index < 0 || size_t(*index) >= size) break;
    jsi::Value top = routes.getValueAtIndex(rt, size_t(*index));
    focused.push(Json::string(w.text(w.read(top, n.name))));
    cur = w.read(top, stateK);
  }
  out.set("found", Json::boolean(true));
  out.set("focused", std::move(focused));
  out.set("navigators", std::move(navigators));
  return out.dump();
}

double epochMs() {
  return std::chrono::duration<double, std::milli>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string act(jsi::Runtime &rt, const Json &p) {
  const Json *a = p.get("action");
  std::string action = a && a->isStr() ? a->s : "";
  if (action != "tap" && action != "scroll" && action != "route") return fail("unknown action");
  const Json *idJ = p.get("testID");
  std::string id = idJ && idJ->isStr() ? idJ->s : "";
  if (action != "route" && id.empty()) return fail("testID is required");
  Walker w(rt, Fields{});
  auto &n = w.n;
  std::vector<jsi::Object> roots = w.fiberRoots();
  if (roots.empty()) return fail("no React roots found");
  if (action == "route") return route(w, roots);

  // Mounted host elements (fiber tag 5) whose testID matches exactly, found from the roots' current
  // trees, with the path to each: the fibers React committed last (a Fabric node's instance handle
  // can be the other, older alternate), and their real ancestors (`return` may be stale).
  std::vector<jsi::Value> fibers;
  std::vector<long> parents;
  std::vector<long> found;
  const Json *tagJ = p.get("tag");
  std::optional<long long> wantTag;
  if (tagJ && tagJ->isNum() && std::isfinite(tagJ->n) && tagJ->n == std::floor(tagJ->n)) wantTag = (long long)tagJ->n;
  long tagged = -1;
  auto collect = [&](bool useVisited) {
    fibers.clear();
    parents.clear();
    found.clear();
    tagged = -1;
    return w.visit(roots, useVisited, [&](const jsi::Object &f, int kind, long parent, long index) {
      fibers.push_back(jsi::Value(rt, f));
      parents.push_back(parent);
      if (kind == 5) {
        jsi::Value t = w.read(w.read(f, n.memoizedProps), n.testID);
        if (t.isString() && t.getString(rt).utf8(rt) == id) {
          found.push_back(index);
          if (wantTag && whole(w.read(w.read(w.read(f, n.stateNode), n.canonical), n.nativeTag)) == wantTag) {
            tagged = index;
            return false;  // the exact copy: no need to read further
          }
        }
      }
      return true;
    });
  };
  if (collect(false) == Walker::Visit::Cycle) collect(true);
  if (found.empty()) return fail("No element has testID \"" + id + "\"");
  long target;
  if (wantTag) {
    // A native tag picks one exact copy (the one the caller checked), whatever the walk order.
    if (tagged < 0) return fail("The element with testID \"" + id + "\" and tag " + std::to_string(*wantTag) + " is no longer mounted");
    target = tagged;
  } else {
    const Json *ix = p.get("index");
    bool hasIndex = ix && ix->isNum();
    if (found.size() > 1 && !hasIndex) {
      return fail(std::to_string(found.size()) + " mounted elements have testID \"" + id + "\"; pick one with index 0-" + std::to_string(found.size() - 1));
    }
    double i = hasIndex ? ix->n : 0;
    if (!(i >= 0 && i < double(found.size())) || i != std::floor(i)) {
      return fail("index " + Json::number(i).dump() + " is out of range; " + std::to_string(found.size()) + " element(s) have testID \"" + id + "\"");
    }
    target = found[size_t(i)];
  }

  if (action == "tap") {
    jsi::PropNameID onPressK = jsi::PropNameID::forAscii(rt, "onPress"), disabledK = jsi::PropNameID::forAscii(rt, "disabled");
    int depth = 0;
    for (long k = target; k >= 0 && depth < 40; k = parents[size_t(k)], depth++) {
      const jsi::Value &f = fibers[size_t(k)];
      jsi::Value props = w.read(f, n.memoizedProps);
      jsi::Value onPress = w.read(props, onPressK);
      if (!w.isFn(onPress)) continue;
      jsi::Value disabled = w.read(props, disabledK);
      if (disabled.isBool() && disabled.getBool()) return fail("\"" + id + "\" is disabled");
      double now = epochMs();
      jsi::Object native(rt);
      native.setProperty(rt, "timestamp", now);
      for (const char *key : {"pageX", "pageY", "locationX", "locationY", "identifier"}) native.setProperty(rt, key, 0);
      native.setProperty(rt, "target", jsi::Value::null());
      native.setProperty(rt, "changedTouches", jsi::Array(rt, 0));
      native.setProperty(rt, "touches", jsi::Array(rt, 0));
      jsi::Object event(rt);
      event.setProperty(rt, "type", "press");
      event.setProperty(rt, "nativeEvent", native);
      event.setProperty(rt, "currentTarget", jsi::Value::null());
      event.setProperty(rt, "target", jsi::Value::null());
      event.setProperty(rt, "timeStamp", now);
      auto method = [&](const char *name, std::optional<bool> v) {
        event.setProperty(rt, name, jsi::Function::createFromHostFunction(rt, jsi::PropNameID::forAscii(rt, name), 0,
                                                                          [v](jsi::Runtime &, const jsi::Value &, const jsi::Value *, size_t) {
                                                                            return v ? jsi::Value(*v) : jsi::Value::undefined();
                                                                          }));
      };
      method("persist", std::nullopt);
      method("preventDefault", std::nullopt);
      method("stopPropagation", std::nullopt);
      method("isDefaultPrevented", false);
      method("isPropagationStopped", false);
      if (uitq::perf::active()) uitq::perf::mark("tap " + id + " (onPress called directly)");
      try {
        onPress.getObject(rt).getFunction(rt).call(rt, event);
      } catch (const std::exception &e) {
        return fail("action failed: " + errorText(e));
      }
      Json out = Json::object();
      out.set("ok", Json::boolean(true));
      out.set("action", Json::string("tap"));
      out.set("testID", Json::string(id));
      if (auto h = w.name(w.read(f, n.type), 0)) out.set("handler", Json::string(*h));
      out.set("depth", Json::number(depth));
      return out.dump();
    }
    return fail("\"" + id + "\" and its ancestors have no onPress handler");
  }

  // scroll: the element must be the ScrollView itself (ScrollView passes testID to its host view).
  const jsi::Value &f = fibers[size_t(target)];
  std::string type = w.name(w.read(f, n.type), 0).value_or("");
  if (type.find("ScrollView") == std::string::npos) return fail("\"" + id + "\" is a " + type + ", not a ScrollView");
  jsi::Value fum = w.read(rt.global(), "nativeFabricUIManager");
  jsi::Value dispatch = fum.isObject() ? w.read(fum.getObject(rt), "dispatchCommand") : jsi::Value::undefined();
  jsi::Value node = w.read(w.read(f, n.stateNode), jsi::PropNameID::forAscii(rt, "node"));
  if (!w.isFn(dispatch) || !node.isObject()) return fail("scrolling needs the new architecture (Fabric)");
  const Json *an = p.get("animated");
  bool animated = an && an->t == Json::T::Bool && an->b;
  const Json *to = p.get("to");
  jsi::Function d = dispatch.getObject(rt).getFunction(rt);
  jsi::Object fumO = fum.getObject(rt);
  try {
    if (to && to->isStr() && to->s == "end") {
      jsi::Array args(rt, 1);
      args.setValueAtIndex(rt, 0, animated);
      d.callWithThis(rt, fumO, node, jsi::String::createFromAscii(rt, "scrollToEnd"), args);
    } else {
      const Json *x = p.get("x"), *y = p.get("y");
      jsi::Array args(rt, 3);
      args.setValueAtIndex(rt, 0, x && x->isNum() && std::isfinite(x->n) ? x->n : 0.0);
      args.setValueAtIndex(rt, 1, y && y->isNum() && std::isfinite(y->n) ? y->n : 0.0);
      args.setValueAtIndex(rt, 2, animated);
      d.callWithThis(rt, fumO, node, jsi::String::createFromAscii(rt, "scrollTo"), args);
    }
  } catch (const std::exception &e) {
    return fail("action failed: " + errorText(e));
  }
  Json out = Json::object();
  out.set("ok", Json::boolean(true));
  out.set("action", Json::string("scroll"));
  out.set("testID", Json::string(id));
  out.set("type", Json::string(type));
  return out.dump();
}

} // namespace

Json uitq::react::walk(jsi::Runtime &rt, const std::string &cmd) {
  try {
    Walker w(rt, fieldsFor(cmd));
    return w.run();
  } catch (const std::exception &e) {
    Json r = Json::object();
    r.set("error", Json::string("walker-failed: " + errorText(e)));
    r.set("nodes", Json::array());
    return r;
  } catch (...) {
    Json r = Json::object();
    r.set("error", Json::string("walker-failed"));
    r.set("nodes", Json::array());
    return r;
  }
}

std::string uitq::react::action(jsi::Runtime &rt, const Json &params) {
  try {
    return act(rt, params);
  } catch (const std::exception &e) {
    return fail("action failed: " + errorText(e));
  } catch (...) {
    return fail("action failed");
  }
}
