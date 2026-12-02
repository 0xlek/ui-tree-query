// React renders for `uitq perf`, on the JS thread: React's commit callback (the DevTools hook's
// onCommitFiberRoot, wrapped once) hands each committed root to a host function while a recording
// runs. It descends only where the tree changed (a subtree React bailed out of keeps the same child
// fibers as before), and for each component that rendered (PerformedWork) notes why: mounted, props
// (which keys, by identity), state (hooks with an update queue), context, or only its parent. Pointer
// comparisons only; host views are read for recorded components alone.
#include "PerfJsi.hpp"
#include "Perf.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

using namespace facebook;

namespace uitq::perf {

namespace {

constexpr size_t kMaxFibers = 5000;  // per commit
constexpr size_t kMaxHosts = 32;     // host views noted per component
constexpr size_t kMaxOwnHosts = 24;  // deeper host views of its own noted per component
constexpr size_t kMaxKeys = 12;
constexpr size_t kMaxNameFibers = 40000;  // the whole tree, once per recording
constexpr size_t kMaxNamedViews = 10000;

// Nothing was on screen yet when recording began or resumed (the app still starting): the names
// are taken from the first committed root instead.
std::atomic<bool> gNamesPending{false};

// Every committed React root (the DevTools hook keeps them per renderer).
const char *kRoots =
    "(function(){var h=globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__,out=[];if(!h||!h.renderers||typeof h.getFiberRoots!=='function')return out;"
    "h.renderers.forEach(function(_,id){var s=h.getFiberRoots(id);if(s)s.forEach(function(r){out.push(r);});});return out;})";

struct Ids {
  jsi::PropNameID tag, child, sibling, alternate, flags, memoizedProps, memoizedState, next, queue, dependencies, firstContext,
      memoizedValue, type, displayName, name, render, stateNode, canonical, nativeTag, actualDuration, selfBaseDuration, current, debugOwner, containerInfo,
      containerTag, excludeLogBox;
  explicit Ids(jsi::Runtime &rt)
      : tag(jsi::PropNameID::forAscii(rt, "tag")), child(jsi::PropNameID::forAscii(rt, "child")),
        sibling(jsi::PropNameID::forAscii(rt, "sibling")), alternate(jsi::PropNameID::forAscii(rt, "alternate")),
        flags(jsi::PropNameID::forAscii(rt, "flags")), memoizedProps(jsi::PropNameID::forAscii(rt, "memoizedProps")),
        memoizedState(jsi::PropNameID::forAscii(rt, "memoizedState")), next(jsi::PropNameID::forAscii(rt, "next")),
        queue(jsi::PropNameID::forAscii(rt, "queue")), dependencies(jsi::PropNameID::forAscii(rt, "dependencies")),
        firstContext(jsi::PropNameID::forAscii(rt, "firstContext")), memoizedValue(jsi::PropNameID::forAscii(rt, "memoizedValue")),
        type(jsi::PropNameID::forAscii(rt, "type")), displayName(jsi::PropNameID::forAscii(rt, "displayName")),
        name(jsi::PropNameID::forAscii(rt, "name")), render(jsi::PropNameID::forAscii(rt, "render")),
        stateNode(jsi::PropNameID::forAscii(rt, "stateNode")), canonical(jsi::PropNameID::forAscii(rt, "canonical")),
        nativeTag(jsi::PropNameID::forAscii(rt, "nativeTag")), actualDuration(jsi::PropNameID::forAscii(rt, "actualDuration")),
        selfBaseDuration(jsi::PropNameID::forAscii(rt, "selfBaseDuration")),
        current(jsi::PropNameID::forAscii(rt, "current")), debugOwner(jsi::PropNameID::forAscii(rt, "_debugOwner")),
        containerInfo(jsi::PropNameID::forAscii(rt, "containerInfo")), containerTag(jsi::PropNameID::forAscii(rt, "containerTag")),
        excludeLogBox(jsi::PropNameID::forAscii(rt, "internal_excludeLogBox")) {}
};

class Recorder {
 public:
  explicit Recorder(jsi::Runtime &rt) : rt_(rt), n_(rt) {
    try {
      keys_ = rt.global().getPropertyAsObject(rt, "Object").getPropertyAsFunction(rt, "keys");
    } catch (...) {
    }
  }

  jsi::Value read(const jsi::Value &o, const jsi::PropNameID &k) {
    if (!o.isObject()) return jsi::Value::undefined();
    try {
      return o.getObject(rt_).getProperty(rt_, k);
    } catch (...) {
      return jsi::Value::undefined();
    }
  }
  bool same(const jsi::Value &a, const jsi::Value &b) { return jsi::Value::strictEquals(rt_, a, b); }
  int num(const jsi::Value &v, int def = -1) {
    if (!v.isNumber() || !std::isfinite(v.getNumber()) || std::fabs(v.getNumber()) > 1e9) return def;
    return int(v.getNumber());
  }
  bool isComposite(int kind) { return kind == 0 || kind == 1 || kind == 11 || kind == 14 || kind == 15; }

  std::string name(const jsi::Value &t, int depth = 0) {
    if (depth > 3) return "";
    if (t.isString()) return t.getString(rt_).utf8(rt_);
    if (!t.isObject()) return "";
    for (const jsi::PropNameID *k : {&n_.displayName, &n_.name}) {
      jsi::Value v = read(t, *k);
      if (v.isString()) {
        std::string s = v.getString(rt_).utf8(rt_);
        if (!s.empty()) return componentName(s.substr(0, 120));
      }
    }
    jsi::Value r = read(t, n_.render);
    if (r.isObject()) return name(r, depth + 1);
    jsi::Value inner = read(t, n_.type);
    if ((inner.isObject() || inner.isString()) && !same(inner, t)) return name(inner, depth + 1);
    return "";
  }

  // Who wrote the element (dev builds keep it: _debugOwner, a fiber or React's component info):
  // the component whose render created these props, not the one it sits inside.
  std::string author(const jsi::Value &f) {
    // React Native's own components (a list's CellRenderer, VirtualizedList) create elements from
    // the app's render functions: climb past them to the app component.
    jsi::Value o = read(f, n_.debugOwner);
    for (int i = 0; o.isObject() && i < 20; i++) {
      std::string t = name(read(o, n_.type));
      if (t.empty()) {
        jsi::Value nm = read(o, n_.name);
        if (nm.isString()) t = nm.getString(rt_).utf8(rt_);
      }
      if (!t.empty() && !isBuiltinComponent(t)) return t;
      // A fiber links on through _debugOwner, React's component info through owner.
      jsi::Value next = read(o, n_.debugOwner);
      if (!next.isObject()) {
        try {
          next = o.getObject(rt_).getProperty(rt_, "owner");
        } catch (...) {
          next = jsi::Value::undefined();
        }
      }
      o = std::move(next);
    }
    return "";
  }

  // Changed props by identity, each key with its value type (f function, o object, p other).
  std::vector<std::string> changedKeys(const jsi::Value &now, const jsi::Value &was) {
    std::vector<std::string> out;
    if (!keys_ || !now.isObject() || !was.isObject()) return out;
    try {
      jsi::Object a = now.getObject(rt_), b = was.getObject(rt_);
      auto scan = [&](jsi::Object &from, jsi::Object &other, bool second) {
        jsi::Array ks = keys_->call(rt_, from).getObject(rt_).getArray(rt_);
        size_t n = ks.size(rt_);
        for (size_t i = 0; i < n && out.size() < kMaxKeys; i++) {
          jsi::String k = ks.getValueAtIndex(rt_, i).getString(rt_);
          std::string key = k.utf8(rt_);
          if (key == "children") continue;
          jsi::Value x = from.getProperty(rt_, k), y = other.getProperty(rt_, k);
          if (second && !y.isUndefined()) continue;  // already compared from the other side
          if (same(x, y)) continue;
          char t = x.isObject() ? (x.getObject(rt_).isFunction(rt_) ? 'f' : 'o') : 'p';
          out.push_back(std::string(1, t) + ":" + key);
        }
      };
      scan(a, b, false);
      scan(b, a, true);
    } catch (...) {
    }
    return out;
  }

  bool stateChanged(const jsi::Value &f, const jsi::Value &alt, int kind) {
    jsi::Value h1 = read(f, n_.memoizedState), h2 = read(alt, n_.memoizedState);
    if (kind == 1) return !same(h1, h2);  // a class component's state object
    // Hooks: only those with an update queue hold state (useState / useReducer); effects and memos
    // are new objects on every render.
    for (int i = 0; h1.isObject() && h2.isObject() && i < 100; i++) {
      if (!read(h1, n_.queue).isNull() && !read(h1, n_.queue).isUndefined()) {
        if (!same(read(h1, n_.memoizedState), read(h2, n_.memoizedState))) return true;
      }
      h1 = read(h1, n_.next);
      h2 = read(h2, n_.next);
    }
    return false;
  }

  bool contextChanged(const jsi::Value &f, const jsi::Value &alt) {
    jsi::Value c1 = read(read(f, n_.dependencies), n_.firstContext), c2 = read(read(alt, n_.dependencies), n_.firstContext);
    for (int i = 0; c1.isObject() && c2.isObject() && i < 50; i++) {
      if (!same(read(c1, n_.memoizedValue), read(c2, n_.memoizedValue))) return true;
      c1 = read(c1, n_.next);
      c2 = read(c2, n_.next);
    }
    return false;
  }

  // The nearest host views under a component (their native tags), bounded.
  // Every host view inside (capped): a LogBox subtree's views, left out of the app's.
  void allHosts(const jsi::Value &f, std::vector<int> &out) {
    std::vector<jsi::Value> stack;
    jsi::Value c = read(f, n_.child);
    if (c.isObject()) stack.push_back(std::move(c));
    for (size_t visited = 0; !stack.empty() && out.size() < 400 && visited < 2000; visited++) {
      jsi::Value x = std::move(stack.back());
      stack.pop_back();
      jsi::Value sib = read(x, n_.sibling);
      if (sib.isObject()) stack.push_back(std::move(sib));
      if (num(read(x, n_.tag)) == 5) {
        int t = num(read(read(read(x, n_.stateNode), n_.canonical), n_.nativeTag));
        if (t > 0) out.push_back(t);
      }
      jsi::Value ch = read(x, n_.child);
      if (ch.isObject()) stack.push_back(std::move(ch));
    }
  }

  std::vector<int> hosts(const jsi::Value &f) {
    std::vector<int> out;
    std::vector<jsi::Value> stack;
    jsi::Value c = read(f, n_.child);
    if (c.isObject()) stack.push_back(std::move(c));
    for (size_t visited = 0; !stack.empty() && out.size() < kMaxHosts && visited < 500; visited++) {
      jsi::Value x = std::move(stack.back());
      stack.pop_back();
      jsi::Value sib = read(x, n_.sibling);
      if (sib.isObject()) stack.push_back(std::move(sib));
      if (num(read(x, n_.tag)) == 5) {
        int t = num(read(read(read(x, n_.stateNode), n_.canonical), n_.nativeTag));
        if (t > 0) out.push_back(t);
        continue;
      }
      jsi::Value ch = read(x, n_.child);
      if (ch.isObject()) stack.push_back(std::move(ch));
    }
    return out;
  }

  // The host views inside those that the component renders itself: down through host views and
  // React Native's own components, up to the next other component (which renders its own). Names the
  // component around a deep view (an animated bar inside a row).
  std::vector<int> ownHosts(const jsi::Value &f, const std::vector<int> &nearest) {
    std::vector<int> out;
    std::vector<jsi::Value> stack;
    jsi::Value c = read(f, n_.child);
    if (c.isObject()) stack.push_back(std::move(c));
    for (size_t visited = 0; !stack.empty() && out.size() < kMaxOwnHosts && visited < 300; visited++) {
      jsi::Value x = std::move(stack.back());
      stack.pop_back();
      jsi::Value sib = read(x, n_.sibling);
      if (sib.isObject()) stack.push_back(std::move(sib));
      int kind = num(read(x, n_.tag));
      if (kind == 6) continue;  // text
      if (kind == 5) {
        int t = num(read(read(read(x, n_.stateNode), n_.canonical), n_.nativeTag));
        if (t > 0 && std::find(nearest.begin(), nearest.end(), t) == nearest.end()) out.push_back(t);
      } else if (isComposite(kind) && kind != 14) {
        // Another component renders its own views; an unnamed one is passed through, as the walk
        // does ("Anonymous" is never recorded).
        std::string t = name(read(x, n_.type));
        if (!t.empty() && !isBuiltinComponent(t)) continue;
      }
      jsi::Value ch = read(x, n_.child);
      if (ch.isObject()) stack.push_back(std::move(ch));
    }
    return out;
  }

  // Whether a subtree holds a component that is not React Native's own (it notes its own render).
  bool hasOwnComponent(const jsi::Value &f) {
    std::vector<jsi::Value> stack;
    jsi::Value c = read(f, n_.child);
    if (c.isObject()) stack.push_back(std::move(c));
    for (size_t visited = 0; !stack.empty() && visited < 300; visited++) {
      jsi::Value x = std::move(stack.back());
      stack.pop_back();
      jsi::Value sib = read(x, n_.sibling);
      if (sib.isObject()) stack.push_back(std::move(sib));
      int kind = num(read(x, n_.tag));
      if (isComposite(kind) && kind != 14) {
        std::string t = name(read(x, n_.type));
        if (!t.empty() && !isBuiltinComponent(t) && t.rfind("LogBox", 0) != 0) return true;
      }
      jsi::Value ch = read(x, n_.child);
      if (ch.isObject()) stack.push_back(std::move(ch));
    }
    return false;
  }

  // A View with nothing inside (a list's spacer, which VirtualizedList itself remounts as it scrolls).
  bool emptyView(const jsi::Value &f) {
    if (name(read(f, n_.type)) != "View") return false;
    jsi::Value h = read(f, n_.child);
    return !h.isObject() || (num(read(h, n_.tag)) == 5 && !read(h, n_.child).isObject() && !read(h, n_.sibling).isObject());
  }

  void commit(const jsi::Value &fiberRoot) {
    double t0 = nowMs();
    RenderCommit rc;
    rc.t = t0;
    // The root's surface: FiberRoot.containerInfo is the root tag (or {containerTag}).
    {
      jsi::Value ci = read(fiberRoot, n_.containerInfo);
      int tag = ci.isNumber() ? num(ci) : num(read(ci, n_.containerTag));
      if (tag >= 0) rc.surface = tag;
    }
    // React Native renders its LogBox surface (a root of its own) in an AppContainer that leaves LogBox
    // out of itself: found near the root, whatever this commit changed (it changes deep inside).
    {
      jsi::Value x = read(read(fiberRoot, n_.current), n_.child);
      for (int depth = 0; x.isObject() && depth < 12; depth++) {
        if (isComposite(num(read(x, n_.tag))) && name(read(x, n_.type)) == "AppContainer") {
          jsi::Value ex = read(read(x, n_.memoizedProps), n_.excludeLogBox);
          rc.dev = ex.isBool() && ex.getBool();
          break;
        }
        x = read(x, n_.child);
      }
    }
    bool logBoxWorked = false;  // a LogBox component (its toast inside the app's root) rendered
    // covered: an app component around it noted a render or mount in this commit (its views are that one's).
    struct Entry { jsi::Value fiber; std::string owner; int parent; bool memo; bool work; bool covered; };
    std::vector<Entry> stack;
    jsi::Value top = read(fiberRoot, n_.current);
    if (top.isObject()) stack.push_back({std::move(top), "", -1, false, false, false});
    size_t visited = 0;
    while (!stack.empty()) {
      if (visited++ >= kMaxFibers) {
        rc.truncated = true;
        break;
      }
      Entry e = std::move(stack.back());
      stack.pop_back();
      const jsi::Value &f = e.fiber;
      int kind = num(read(f, n_.tag));
      jsi::Value alt = read(f, n_.alternate);
      std::string owner = e.owner;
      int parent = e.parent;
      bool memo = false;  // what this fiber passes to its child
      bool composite = isComposite(kind);
      bool work = e.work;  // a component around it rendered in this commit
      bool covered = e.covered;
      // React.memo with a compare function or around forwardRef is its own fiber (14) that renders
      // the inner component: the inner fiber is the render; it is marked as inside memo.
      if (kind == 14) {
        composite = false;
        memo = true;
      }
      std::string type;
      if (composite) {
        type = name(read(f, n_.type));
        if (type.empty()) type = "Anonymous";
        // React Native's dev-only LogBox (its inspector opens over the app on an error): not the app's.
        if (type.rfind("LogBox", 0) == 0) {
          if (!alt.isObject() || (num(read(f, n_.flags), 0) & 1)) {
            logBoxWorked = true;
            allHosts(f, rc.devTags);
          }
          continue;
        }
        // React Native's own components are passed through: their renders belong to the app's
        // component around them (which is what rendered them).
        composite = !isBuiltinComponent(type);
        // The outermost component that rendered: where this commit's update started (an app
        // component's state, a navigator's, or an animation wrapper pushing values to React).
        if (!work && alt.isObject() && (num(read(f, n_.flags), 0) & 1)) {
          work = true;
          if (std::find(rc.origins.begin(), rc.origins.end(), type) == rc.origins.end()) {
            // Capped; "…" (not an animation wrapper) says there were more, so the commit is not taken for an animation's.
            if (rc.origins.size() < 8) rc.origins.push_back(type);
            else if (rc.origins.back() != "…") rc.origins.push_back("…");
          }
        }
      }
      if (composite) {
        if (!alt.isObject()) {
          // Mounted now, with everything inside it: noted once, not descended.
          Render r;
          r.type = type;
          r.owner = owner;
          r.kind = kind;
          r.cause = CMount;
          r.hosts = hosts(f);
          r.own = ownHosts(f, r.hosts);
          r.parent = e.parent;
          r.memo = e.memo || kind == 15;
          std::string by = author(f);
          if (!by.empty()) r.owner = by;
          rc.renders.push_back(std::move(r));
          continue;
        }
        covered = false;
        if (num(read(f, n_.flags), 0) & 1) {  // PerformedWork: it rendered in this commit
          Render r;
          r.type = type;
          r.owner = owner;
          r.kind = kind;
          jsi::Value p1 = read(f, n_.memoizedProps), p2 = read(alt, n_.memoizedProps);
          if (!same(p1, p2)) {
            r.keys = changedKeys(p1, p2);
            r.cause |= r.keys.empty() ? CParent : CProps;
          }
          if (stateChanged(f, alt, kind)) r.cause |= CState;
          if (contextChanged(f, alt)) r.cause |= CContext;
          if (!r.cause) r.cause = CParent;
          jsi::Value ad = read(f, n_.actualDuration);
          if (ad.isNumber() && std::isfinite(ad.getNumber()) && ad.getNumber() >= 0) r.actualMs = ad.getNumber();
          jsi::Value sd = read(f, n_.selfBaseDuration);
          if (sd.isNumber() && std::isfinite(sd.getNumber()) && sd.getNumber() >= 0) r.selfMs = sd.getNumber();
          r.hosts = hosts(f);
          r.own = ownHosts(f, r.hosts);
          r.parent = e.parent;
          r.memo = e.memo || kind == 15;
          std::string by = author(f);
          if (!by.empty()) r.owner = by;
          rc.renders.push_back(std::move(r));
          parent = int(rc.renders.size()) - 1;
          covered = true;
        }
        owner = type;
      } else if (!alt.isObject() && isComposite(kind) && kind != 14 && !covered && !hasOwnComponent(f) && !emptyView(f)) {
        // React Native's own components mounting with nothing of the app's inside (a list's new
        // rows: CellRenderer > Pressable > Text from renderItem): noted as a mount of the app
        // component whose render function made them, so a list's windowing is not "0 renders".
        std::string by = author(f);
        if (by.empty()) by = owner;
        if (by.empty()) continue;
        Render r;
        r.type = by;
        r.owner = owner.empty() ? by : owner;
        r.kind = kind;
        r.cause = CMount;
        r.hosts = hosts(f);
        r.own = ownHosts(f, r.hosts);
        r.parent = e.parent;
        r.memo = e.memo;
        rc.renders.push_back(std::move(r));
        continue;
      } else if (!alt.isObject() && kind == 5) {
        continue;  // a new host subtree under a component already noted as mounted
      }
      // Descend only where this commit changed the children (a bailed-out subtree keeps them).
      jsi::Value child = read(f, n_.child);
      if (!child.isObject()) continue;
      if (alt.isObject() && same(child, read(alt, n_.child))) continue;
      std::vector<jsi::Value> kids;
      for (int i = 0; child.isObject(); i++) {
        if (i >= 2000) {
          rc.truncated = true;
          break;
        }
        jsi::Value sib = read(child, n_.sibling);
        kids.push_back(std::move(child));
        child = std::move(sib);
      }
      for (size_t i = kids.size(); i-- > 0;) stack.push_back({std::move(kids[i]), owner, parent, memo, work, covered});
    }
    // Only LogBox worked in this commit (its toast showing up in the app's root): not the app's.
    rc.devOnly = logBoxWorked && rc.renders.empty() && rc.origins.empty();
    rc.walkMs = nowMs() - t0;
    toolSpan(t0, t0 + rc.walkMs);
    // Kept even when nothing rendered: its JS-thread time sits inside that commit's span to the screen.
    addRenders(std::move(rc));
  }

  // The app components on screen and the views each renders itself (the nearest app component
  // around a view: React Native's and libraries' own components are passed through). Once, when
  // recording begins: names the views of components that never render while recording.
  // From every root React has committed, or from the one just committed. True when it named any.
  bool names(const jsi::Value *committed = nullptr) {
    struct Entry { jsi::Value fiber; int owner; };
    std::vector<Entry> stack;
    if (committed) {
      jsi::Value top = read(*committed, n_.current);
      if (top.isObject()) stack.push_back({std::move(top), -1});
    } else {
      jsi::Value fn = rt_.evaluateJavaScript(std::make_shared<jsi::StringBuffer>(kRoots), "uitq-perf-roots");
      jsi::Value roots = fn.getObject(rt_).getFunction(rt_).call(rt_);
      if (!roots.isObject() || !roots.getObject(rt_).isArray(rt_)) return false;
      jsi::Array list = roots.getObject(rt_).getArray(rt_);
      for (size_t i = 0, n = list.size(rt_); i < n; i++) {
        jsi::Value top = read(list.getValueAtIndex(rt_, i), n_.current);
        if (top.isObject()) stack.push_back({std::move(top), -1});
      }
    }
    ViewNames out;
    size_t visited = 0, tags = 0;
    while (!stack.empty() && visited++ < kMaxNameFibers && tags < kMaxNamedViews) {
      Entry e = std::move(stack.back());
      stack.pop_back();
      const jsi::Value &f = e.fiber;
      jsi::Value sib = read(f, n_.sibling);
      if (sib.isObject()) stack.push_back({std::move(sib), e.owner});  // beside it: the same owner
      int kind = num(read(f, n_.tag));
      int owner = e.owner;
      if (isComposite(kind) && kind != 14) {
        std::string type = name(read(f, n_.type));
        if (!type.empty() && !isBuiltinComponent(type) && !isLibraryComponent(type)) {
          out.push_back({type, {}});
          owner = int(out.size()) - 1;
        }
      } else if (kind == 5 && owner >= 0) {
        int t = num(read(read(read(f, n_.stateNode), n_.canonical), n_.nativeTag));
        if (t > 0) {
          out[size_t(owner)].second.push_back(t);
          tags++;
        }
      }
      jsi::Value ch = read(f, n_.child);
      if (ch.isObject()) stack.push_back({std::move(ch), owner});
    }
    out.erase(std::remove_if(out.begin(), out.end(), [](const auto &x) { return x.second.empty(); }), out.end());
    if (out.empty()) return false;
    addNames(std::move(out));
    return true;
  }

 private:
  jsi::Runtime &rt_;
  Ids n_;
  std::optional<jsi::Function> keys_;
};

// The wrapper of React's commit callback, installed once per runtime: it calls the recorder only
// while a recording runs, and never lets it throw into React.
// Fast Refresh: React Native keeps react-refresh's runtime in a global that Metro calls after each
// hot update (performReactRefresh); the refresh's commits follow it and are marked as its own.
const char *kPatch =
    "(function(p){try{var R=globalThis[(globalThis.__METRO_GLOBAL_PREFIX__||'')+'__ReactRefresh'];"
    "if(R&&typeof R.performReactRefresh==='function'&&!R.__uitqPerfPatched){var pr=R.performReactRefresh;"
    "R.performReactRefresh=function(){if(p.on){try{p.refreshed();}catch(e){}}return pr.apply(this,arguments);};R.__uitqPerfPatched=true;}}catch(e){}"
    "var h=globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__;if(!h||h.__uitqPerfPatched)return !!h;"
    "var o=h.onCommitFiberRoot;try{h.onCommitFiberRoot=function(id,root){"
    "if(p.on){try{p.commit(root);}catch(e){}}"
    "return typeof o==='function'?o.apply(this,arguments):undefined;};h.__uitqPerfPatched=true;}catch(e){return false;}return true;})";

} // namespace

bool installJsi(jsi::Runtime &rt) {
  jsi::Value existing = rt.global().getProperty(rt, "__uitqPerf");
  jsi::Object perf = existing.isObject() ? existing.getObject(rt) : jsi::Object(rt);
  if (!existing.isObject()) {
    perf.setProperty(rt, "on", false);
    perf.setProperty(rt, "commit", jsi::Function::createFromHostFunction(rt, jsi::PropNameID::forAscii(rt, "commit"), 1,
                                                                         [](jsi::Runtime &r, const jsi::Value &, const jsi::Value *args, size_t count) {
                                                                           if (count < 1 || !active()) return jsi::Value::undefined();
                                                                           try {
                                                                             Recorder rec(r);
                                                                             rec.commit(args[0]);
                                                                             if (gNamesPending.load() && rec.names(&args[0])) gNamesPending = false;
                                                                           } catch (...) {
                                                                           }
                                                                           return jsi::Value::undefined();
                                                                         }));
    perf.setProperty(rt, "refreshed", jsi::Function::createFromHostFunction(rt, jsi::PropNameID::forAscii(rt, "refreshed"), 0,
                                                                            [](jsi::Runtime &, const jsi::Value &, const jsi::Value *, size_t) {
                                                                              if (active()) mark(kFastRefreshMark);
                                                                              return jsi::Value::undefined();
                                                                            }));
    rt.global().setProperty(rt, "__uitqPerf", perf);
  }
  jsi::Value patch = rt.evaluateJavaScript(std::make_shared<jsi::StringBuffer>(kPatch), "uitq-perf");
  jsi::Value ok = patch.getObject(rt).getFunction(rt).call(rt, perf);
  return ok.isBool() && ok.getBool();
}

void snapshotNames(jsi::Runtime &rt) {
  if (!active()) return;
  bool named = false;
  try {
    named = Recorder(rt).names();
  } catch (...) {
  }
  gNamesPending = !named;
}

void setOn(jsi::Runtime &rt, bool on) {
  jsi::Value p = rt.global().getProperty(rt, "__uitqPerf");
  if (p.isObject()) p.getObject(rt).setProperty(rt, "on", on);
}

} // namespace uitq::perf
