// The fiber walk and the actions (cpp/FiberWalk.cpp) against a real Hermes runtime on the host, with
// fiber-shaped fixtures built in JS: the invariants the walker promises the app (never throw, never
// call an app getter, never change app data, bounded output) and parity with React's shapes.
#include "FiberWalk.hpp"
#include "Perf.hpp"
#include "PerfJsi.hpp"
#include "Json.hpp"

#include <hermes/hermes.h>
#include <jsi/jsi.h>

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace facebook;
using uitq::Json;

static int failures = 0, checks = 0;
#define CHECK(c)                                                              \
  do {                                                                        \
    checks++;                                                                 \
    if (!(c)) {                                                               \
      failures++;                                                             \
      std::fprintf(stderr, "  %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
    }                                                                         \
  } while (0)

// Fixtures shared by every test: builders for fibers shaped like React's.
static const char *kPrelude = R"JS(
var fiber = function (tag, type, props, extra) {
  var f = { tag: tag, type: type, memoizedProps: props, child: null, sibling: null, stateNode: null };
  if (extra) for (var k in extra) f[k] = extra[k];
  return f;
};
var link = function (parent) {
  var kids = Array.prototype.slice.call(arguments, 1);
  parent.child = kids[0] || null;
  kids.forEach(function (c, i) { c.sibling = kids[i + 1] || null; });
  return parent;
};
var hookWith = function () {
  var roots = Array.prototype.slice.call(arguments);
  return { renderers: new Map([[1, {}]]), getFiberRoots: function () { return new Set(roots); } };
};
var host = function (type, tag, props) {
  return fiber(5, type, props, { stateNode: { node: {}, canonical: { nativeTag: tag } } });
};
var devFreeze = function (o) {
  if (o === null || typeof o !== 'object' || Object.isFrozen(o)) return o;
  Object.keys(o).forEach(function (k) {
    var v = o[k];
    Object.defineProperty(o, k, { enumerable: true, get: function () { return v; }, set: function () { throw new Error('frozen'); } });
    devFreeze(v);
  });
  return Object.freeze(o);
};
)JS";

struct Env {
  std::unique_ptr<facebook::hermes::HermesRuntime> rt = facebook::hermes::makeHermesRuntime();
  Env() { eval(kPrelude); }
  jsi::Value eval(const std::string &src) { return rt->evaluateJavaScript(std::make_shared<jsi::StringBuffer>(src), "test.js"); }
  Json walk(const std::string &cmd = "measure") { return uitq::react::walk(*rt, cmd); }
  Json act(const std::string &params) { return Json::parse(uitq::react::action(*rt, Json::parse(params))); }
  double num(const std::string &expr) { return eval(expr).getNumber(); }
};

static const Json *nodes(const Json &r) { return r.get("nodes"); }
static std::string str(const Json *j) { return j && j->isStr() ? j->s : std::string("<none>"); }
static double num(const Json *j) { return j && j->isNum() ? j->n : -12345; }
static const Json *byTag(const Json &r, double tag) {
  for (auto &n : nodes(r)->a) {
    if (num(n.get("tag")) == tag) return &n;
  }
  return nullptr;
}

static void missingHook() {
  Env e;
  Json r = e.walk();
  CHECK(str(r.get("error")) == "no-devtools-hook");
  CHECK(nodes(r) && nodes(r)->a.empty());
}

static void rootsFromCommits() {
  Env e;
  e.eval("var calls = []; var hook = { onCommitFiberRoot: function () { calls.push([].slice.call(arguments)); } }; globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hook;");
  Json r = e.walk();
  CHECK(str(r.get("error")) == "no-fiber-roots");
  e.eval("var app = link(fiber(3, null, null), host('RCTView', 7, { testID: 'a' })); var x = { current: app }; hook.onCommitFiberRoot(1, x, 'extra');");
  CHECK(e.num("calls.length") == 1);  // the app's own onCommitFiberRoot still runs, with all arguments
  CHECK(e.eval("calls[0][2] === 'extra'").getBool());
  Json again = e.walk();
  CHECK(!again.get("error"));
  CHECK(nodes(again)->a.size() == 2);
  CHECK(e.eval("hook.__uiTreeQueryPatched === true").getBool());
  // The same root from getFiberRoots and from commits: walked once.
  e.eval("hook.renderers = new Map([[1, {}]]); hook.getFiberRoots = function () { return new Set([x]); };");
  CHECK(nodes(e.walk())->a.size() == 2);
}

static void preorderShapes() {
  Env e;
  e.eval(R"JS(
    function Card() {} Card.displayName = 'Card';
    var forwardRef = { render: function Button() {} };
    var memo = { type: { type: 'Inner', displayName: '' } };
    var text = fiber(6, null, 'Hello');
    var label = link(host('RCTText', 12, { testID: 'label', numberOfLines: 1 }), text);
    var box = link(host('RCTView', 10, { testID: 'box', style: [{ width: 10 }, [{ height: 4 }]], onPress: function () {}, children: ['x'], _private: 1, animated: { __getValue: function () { return 3; } } }), label);
    var root = link(fiber(3, null, null, { stateNode: { containerInfo: { containerTag: 11 } } }),
      link(fiber(0, Card, {}), link(fiber(11, forwardRef, {}), link(fiber(14, memo, {}), box))));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json r = e.walk();
  CHECK(!r.get("error"));
  auto &n = nodes(r)->a;
  CHECK(n.size() == 7);
  if (n.size() != 7) return;
  std::vector<double> kinds, parents;
  for (auto &x : n) {
    kinds.push_back(num(x.get("kind")));
    parents.push_back(num(x.get("parent")));
  }
  CHECK((kinds == std::vector<double>{3, 0, 11, 14, 5, 5, 6}));
  CHECK((parents == std::vector<double>{-1, 0, 1, 2, 3, 4, 5}));
  CHECK(str(n[1].get("type")) == "Card");
  CHECK(str(n[2].get("type")) == "Button");
  CHECK(str(n[3].get("type")) == "Inner");
  CHECK(num(n[0].get("rootTag")) == 11);
  CHECK(num(n[4].get("tag")) == 10);
  CHECK(n[4].get("props") && n[4].get("props")->dump() == R"({"testID":"box","style":[{"width":10},[{"height":4}]],"animated":3})");
  CHECK(n[4].get("handlers") && n[4].get("handlers")->dump() == R"(["onPress"])");
  CHECK(str(n[6].get("text")) == "Hello");
  CHECK(!n[6].get("props") && !n[6].get("tag"));
  CHECK(n[5].get("props")->dump() == R"({"testID":"label","numberOfLines":1})");
  // pressstate copies no style and reads no handlers, only the test id.
  Json ps = e.walk("pressstate");
  CHECK(nodes(ps)->a[4].get("props")->dump() == R"({"testID":"box"})");
  CHECK(!nodes(ps)->a[4].get("handlers"));
}

static void hostileObjects() {
  Env e;
  e.eval(R"JS(
    var throwing = {}; Object.defineProperty(throwing, 'boom', { enumerable: true, get: function () { throw new Error('getter'); } });
    var proxy = new Proxy({}, { ownKeys: function () { throw new Error('ownKeys'); }, get: function () { throw new Error('get'); } });
    var cyclic = { a: 1 }; cyclic.self = cyclic;
    var arr = []; for (var i = 0; i < 5000; i++) arr.push(1);
    var big = { arr: arr, str: 'x'.repeat(100000), n: 10n ** 30n, nan: NaN, inf: -Infinity, sym: Symbol('s'), deep: { a: { b: { c: { d: { e: { f: { g: { h: 1 } } } } } } } } };
    var badType = new Proxy({}, { get: function () { throw new Error('type'); } });
    var textObj = { toString: function () { throw new Error('toString'); } };
    var a = host('RCTView', 1, throwing), b = host('RCTView', 2, proxy), c = host('RCTView', 3, cyclic), d = host('RCTView', 4, big);
    var e1 = fiber(0, badType, {}), f = fiber(6, null, textObj);
    var g = fiber(5, 'RCTView', {}, { stateNode: new Proxy({}, { get: function () { throw new Error('stateNode'); } }) });
    var root = link(fiber(3, null, null), a, b, c, d, e1, f, g);
    a.child = root;  // a cycle back to the root
    g.sibling = c;   // a sibling chain that loops back
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json r = e.walk();
  CHECK(!r.get("error"));
  CHECK(nodes(r)->a.size() == 8);  // the root plus seven, each once despite both cycles
  const Json *t1 = byTag(r, 1), *t2 = byTag(r, 2), *t3 = byTag(r, 3), *t4 = byTag(r, 4);
  CHECK(t1 && t1->get("props")->dump() == "{}");  // the throwing getter is not called
  CHECK(t2 && (!t2->get("props") || t2->get("props")->t == Json::T::Null));
  CHECK(t3 && t3->get("props")->dump() == R"({"a":1,"self":null})");
  if (t4) {
    const Json *p = t4->get("props");
    CHECK(p->get("arr")->a.size() == 100);
    CHECK(p->get("str")->s.size() == 2000);
    CHECK(str(p->get("n")) == "1000000000000000000000000000000");
    CHECK(p->get("nan")->t == Json::T::Null && p->get("inf")->t == Json::T::Null);
    CHECK(!p->get("sym"));
  }
  // Strings are cut by UTF-16 units, as before: 2000 Cyrillic letters stay whole.
  e.eval("globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: link(fiber(3, null, null), host('RCTView', 9, { s: '\\u0436'.repeat(1500) })) });");
  CHECK(byTag(e.walk(), 9)->get("props")->get("s")->s.size() == 3000);
}

static void brokenHook() {
  Env e;
  e.eval("globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = { get renderers() { throw new Error('r'); }, getFiberRoots: function () { throw new Error('g'); } };");
  Json r = e.walk();
  CHECK(str(r.get("error")) == "no-fiber-roots");
}

static void caps() {
  Env e;
  e.eval(R"JS(
    var root = fiber(3, null, null), prev = null;
    for (var i = 0; i < 60000; i++) { var h = host('RCTView', i + 1, {}); if (prev) prev.sibling = h; else root.child = h; prev = h; }
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json r = e.walk();
  CHECK(str(r.get("error")) == "truncated");
  CHECK(nodes(r)->a.size() == 50000);
}

static void appGettersAndData() {
  Env e;
  e.eval(R"JS(
    var called = 0;
    var shared = {}; Object.defineProperty(shared, 'value', { enumerable: true, get: function () { called++; return 1; } });
    var proto = {}; Object.defineProperty(proto, 'inherited', { enumerable: true, get: function () { called++; return 2; } });
    var child = Object.create(proto); child.own = 3;
    var frozen = devFreeze({ style: [{ fontSize: 11 }], accessibilityState: { disabled: true } });
    var data = { list: [1, 2], nested: { a: 1 } };
    var before = JSON.stringify(data);
    var root = link(fiber(3, null, null), host('RCTView', 1, { shared: shared, child: child, data: data }), host('RCTText', 2, frozen));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json r = e.walk();
  CHECK(e.num("called") == 0);  // own and inherited accessors are never called
  const Json *p1 = byTag(r, 1)->get("props");
  CHECK(p1->get("shared")->dump() == "{}");
  CHECK(p1->get("child")->dump() == R"({"own":3})");  // inherited keys are not the object's
  CHECK(byTag(r, 2)->get("props")->dump() == R"({"style":[{"fontSize":11}],"accessibilityState":{"disabled":true}})");
  CHECK(e.eval("JSON.stringify(data) === before && Object.keys(globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__).indexOf('__uiTreeQueryPatched') >= 0").getBool());
}

static void pressStateOnlyWhenNeeded() {
  Env e;
  e.eval(R"JS(
    var reads = 0;
    var hookState = { memoizedState: { current: { get _touchState() { reads++; return 'RESPONDER_ACTIVE_PRESS_IN'; } } }, next: null };
    var root = link(fiber(3, null, null), link(fiber(0, 'Pressable', {}, { memoizedState: hookState }), host('RCTView', 1, {})));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json m = e.walk("layers");
  CHECK(!nodes(m)->a[1].get("pressState"));
  Json t = e.walk("touchmap");
  CHECK(str(nodes(t)->a[1].get("pressState")) == "RESPONDER_ACTIVE_PRESS_IN");
}

static void handlersPastThePropsCap() {
  Env e;
  e.eval(R"JS(
    var props = {};
    for (var i = 0; i < 120; i++) props['k' + i] = i;
    props.onPress = function () {};
    var root = link(fiber(3, null, null), host('RCTView', 1, props));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json r = e.walk("touchmap");
  const Json *h = byTag(r, 1)->get("handlers");
  CHECK(h && h->dump() == R"(["onPress"])");  // read directly, not from the capped props copy
}

static void tapUsesTheCommittedFiber() {
  Env e;
  // A Fabric node's instance handle can be the older alternate; the walk from root.current reaches
  // the fiber React committed last, whose props hold the current onPress closure.
  e.eval(R"JS(
    var log = [];
    var stalePress = fiber(0, 'Pressable', { onPress: function () { log.push('stale'); } });
    var press = fiber(0, 'Pressable', { onPress: function (ev) { log.push('current:' + ev.type + ':' + (typeof ev.persist())); } }, { alternate: stalePress });
    var view = host('RCTView', 5, { testID: 'inc' });
    var staleView = host('RCTView', 5, { testID: 'inc' }); staleView.return = stalePress;
    view.alternate = staleView; view.return = stalePress;  // a stale return pointer
    var root = link(fiber(3, null, null), link(press, view));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json r = e.act(R"({"action":"tap","testID":"inc","tag":5})");
  CHECK(r.get("ok") && r.get("ok")->b);
  CHECK(str(r.get("handler")) == "Pressable");
  CHECK(e.eval("log.join(',') === 'current:press:undefined'").getBool());
  CHECK(str(e.act(R"({"action":"tap","testID":"inc","tag":6})").get("error")).find("no longer mounted") != std::string::npos);
  CHECK(str(e.act(R"({"action":"tap","testID":"nope","tag":5})").get("error")) == "No element has testID \"nope\"");
}

static void tapRefusals() {
  Env e;
  e.eval(R"JS(
    var root = link(fiber(3, null, null),
      link(fiber(0, 'Pressable', { onPress: function () {}, disabled: true }), host('RCTView', 1, { testID: 'off' })),
      host('RCTView', 2, { testID: 'plain' }),
      host('RCTView', 3, { testID: 'dup' }), host('RCTView', 4, { testID: 'dup' }),
      link(fiber(0, 'Pressable', { onPress: function () { throw new Error('boom'); } }), host('RCTView', 5, { testID: 'throws' })),
      host('RCTView', 6, { testID: 'notscroll' }));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  CHECK(str(e.act(R"({"action":"tap","testID":"off"})").get("error")) == "\"off\" is disabled");
  CHECK(str(e.act(R"({"action":"tap","testID":"plain"})").get("error")) == "\"plain\" and its ancestors have no onPress handler");
  CHECK(str(e.act(R"({"action":"tap","testID":"dup"})").get("error")).find("2 mounted elements") == 0);
  CHECK(str(e.act(R"({"action":"tap","testID":"dup","index":5})").get("error")).find("out of range") != std::string::npos);
  CHECK(str(e.act(R"({"action":"tap","testID":"dup","index":-1})").get("error")).find("out of range") != std::string::npos);
  CHECK(str(e.act(R"({"action":"tap","testID":"throws"})").get("error")) == "action failed: boom");  // no stack
  CHECK(str(e.act(R"({"action":"scroll","testID":"notscroll"})").get("error")) == "\"notscroll\" is a RCTView, not a ScrollView");
  CHECK(str(e.act(R"({"action":"nope"})").get("error")) == "unknown action");
  CHECK(str(e.act(R"({"action":"tap"})").get("error")) == "testID is required");
}

static void routeState() {
  Env e;
  e.eval(R"JS(
    var big = { blob: 'x'.repeat(600) };
    var state = { type: 'stack', index: 1, routes: [{ name: 'home', key: 'h' }, { name: 'detail', key: 'd', params: { _id: '42', when: new Date(0) },
      state: { type: 'tab', index: 0, routes: [{ name: 'inner', key: 'i', params: big }] } }] };
    var root = link(fiber(3, null, null), fiber(0, 'Navigator', { state: state }));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json r = e.act(R"({"action":"route"})");
  CHECK(r.get("found") && r.get("found")->b);
  CHECK(r.get("focused")->dump() == R"(["detail","inner"])");
  const Json &top = r.get("navigators")->a[0].get("routes")->a[1];
  CHECK(top.get("params")->dump() == R"({"_id":"42","when":"1970-01-01T00:00:00.000Z"})");  // as JSON.stringify gives it
  CHECK(!r.get("navigators")->a[1].get("routes")->a[0].get("params"));                      // over 500 characters: dropped
  // expo-router's root: a partial state (no type) outside; the native stack's view holds the full one.
  Env e2;
  e2.eval(R"JS(
    var partial = { index: 0, routes: [{ name: '(tabs)', key: 't' }, { name: 'stress', key: 's' }] };
    var full = { type: 'stack', index: 0, routes: [{ name: '(tabs)', key: 't' }, { name: 'stress', key: 's' }] };
    var other = { type: 'tab', index: 0, routes: [{ name: 'cards', key: 'c' }] };
    var root = link(fiber(3, null, null), link(fiber(0, 'ExpoRoot', { state: partial }), link(fiber(0, 'Tabs', { state: other }), fiber(0, 'NativeStackView', { state: full }))));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json r2 = e2.act(R"({"action":"route"})");
  CHECK(str(r2.get("navigators")->a[0].get("type")) == "stack");
  // No state carries its type (the router keeps it): named by the view that draws it.
  Env e3;
  e3.eval(R"JS(
    var bare = { index: 0, routes: [{ name: '(tabs)', key: 't' }, { name: 'stress', key: 's' }] };
    function NativeStackView() {}
    var root = link(fiber(3, null, null), fiber(0, NativeStackView, { state: bare }));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: root });
  )JS");
  Json r3 = e3.act(R"({"action":"route"})");
  CHECK(str(r3.get("navigators")->a[0].get("type")) == "stack");
}

static void perfRecordsWhyComponentsRendered() {
  Env e;
  e.eval(R"JS(
    var calls = 0;
    var hook = { onCommitFiberRoot: function () { calls++; } }; globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hook;
    function mk(tag, type, props, extra) { var f = fiber(tag, type, props); f.flags = 0; if (extra) for (var k in extra) f[k] = extra[k]; return f; }
    var hostOld = host('RCTView', 40, {}), hostNew = host('RCTView', 40, {});
    // Row: rendered again with a new onPress (props), its host view 40.
    var onA = function () {}, onB = function () {};
    var rowOld = mk(0, function Row() {}, { onPress: onA, label: 'x' });
    var rowNew = mk(0, rowOld.type, { onPress: onB, label: 'x' }, { alternate: rowOld, flags: 1 });
    rowOld.child = hostOld; rowNew.child = hostNew; hostNew.alternate = hostOld;
    // Inside its view, through React Native's animated wrapper, a bar (41) of its own, and a component
    // of the app (Deep) that renders its own view (42).
    var Wrapper = function () {}; Wrapper.displayName = 'AnimatedComponent(View)';
    var deep = mk(0, function Deep() {}, {}); deep.child = host('RCTView', 42, {});
    // An unnamed component (an anonymous forwardRef or memo) is passed through like React Native's
    // own: its view (43) is Row's too.
    var anon = [function () {}][0]; var unnamed = mk(11, { render: anon }, {}); unnamed.child = host('RCTView', 43, {});
    hostNew.child = link(mk(0, Wrapper, {}), link(host('RCTView', 41, {}), deep, unnamed));
    // Counter: its useState hook changed.
    var qOld = { memoizedState: 1, queue: {}, next: null }, qNew = { memoizedState: 2, queue: {}, next: null };
    var cOld = mk(0, function Counter() {}, {}, { memoizedState: qOld });
    var props = {};
    cOld.memoizedProps = props;
    var cNew = mk(0, cOld.type, props, { alternate: cOld, flags: 1, memoizedState: qNew });
    // Themed: a context value changed.
    var tOld = mk(0, function Themed() {}, props, { dependencies: { firstContext: { memoizedValue: 'light', next: null } } });
    var tNew = mk(0, tOld.type, props, { alternate: tOld, flags: 1, dependencies: { firstContext: { memoizedValue: 'dark', next: null } } });
    // Still: bailed out (same child fibers as before): not descended, its child not recorded.
    var inner = mk(0, function Inner() {}, {}, { flags: 1 });
    var sOld = mk(0, function Still() {}, {}); sOld.child = inner;
    var sNew = mk(0, sOld.type, sOld.memoizedProps, { alternate: sOld }); sNew.child = inner;
    // Fresh: mounted in this commit.
    var fresh = mk(0, function Fresh() {}, {}); fresh.child = host('RCTView', 70, {});
    var app = mk(0, function App() {}, {}, { flags: 0 }); var appOld = mk(0, app.type, {}); app.alternate = appOld;
    link(app, rowNew, cNew, tNew, sNew, fresh);
    appOld.child = rowOld;
    var root = mk(3, null, null); var rootOld = mk(3, null, null); root.alternate = rootOld; root.child = app; rootOld.child = appOld;
    var fiberRoot = { current: root };
  )JS");
  uitq::perf::begin("t");
  CHECK(uitq::perf::installJsi(*e.rt));
  uitq::perf::setOn(*e.rt, true);
  e.eval("hook.onCommitFiberRoot(1, fiberRoot);");
  CHECK(e.num("calls") == 1);  // the app's own callback still runs
  uitq::perf::Batch s = uitq::perf::takeBatch();
  CHECK(s.renders.size() == 1);
  if (s.renders.size() != 1) return;
  auto find = [&](const char *type) -> const uitq::perf::Render * {
    for (auto &r : s.renders[0].renders) if (r.type == type) return &r;
    return nullptr;
  };
  auto row = find("Row"), counter = find("Counter"), themed = find("Themed"), fresh = find("Fresh");
  CHECK(row && row->cause == uitq::perf::CProps && row->keys.size() == 1 && row->keys[0] == "f:onPress");
  CHECK(row && row->hosts.size() == 1 && row->hosts[0] == 40 && row->owner == "App");
  CHECK(row && row->own == std::vector<int>({41, 43}));
  CHECK(counter && (counter->cause & uitq::perf::CState));
  CHECK(themed && (themed->cause & uitq::perf::CContext));
  CHECK(fresh && fresh->cause == uitq::perf::CMount && fresh->hosts.size() == 1 && fresh->hosts[0] == 70);
  CHECK(!find("Still") && !find("Inner") && !find("App"));  // not rendered / bailed out
  // Where the update started: the outermost components that rendered (App did not).
  CHECK((s.renders[0].origins == std::vector<std::string>{"Row", "Counter", "Themed"}));
  // Off: nothing is recorded, and a throwing recorder never reaches React.
  uitq::perf::setOn(*e.rt, false);
  e.eval("hook.onCommitFiberRoot(1, fiberRoot);");
  CHECK(uitq::perf::takeBatch().renders.empty());
  uitq::perf::setOn(*e.rt, true);
  e.eval("hook.onCommitFiberRoot(1, { get current() { throw new Error('x'); } });");
  CHECK(e.num("calls") == 3);
  uitq::perf::end();
}

static void perfListRowsAreTheAppsMounts() {
  // finance-sample's Lists: a FlatList scrolled; VirtualizedList (React Native's) renders from its own
  // state and mounts new cells. A cell of React Native's components only (CellRenderer > Pressable >
  // view 80, from Lists' renderItem) is a mount of Lists; a cell with an app component (Row) is Row's
  // own mount; React Native's dev-only LogBox inspector is left out.
  Env e;
  e.eval(R"JS(
    var hook = { onCommitFiberRoot: function () {} }; globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hook;
    function mk(tag, type, props, extra) { var f = fiber(tag, type, props); f.flags = 0; if (extra) for (var k in extra) f[k] = extra[k]; return f; }
    function named(n) { var f = function () {}; f.displayName = n; return f; }
    var Lists = named('Lists'), VL = named('VirtualizedList'), Cell = named('CellRenderer'), Press = named('Pressable');
    var listsOld = mk(0, Lists, {}), lists = mk(0, Lists, {}, { alternate: listsOld });
    var vlOld = mk(0, VL, {}), vl = mk(0, VL, { a: 1 }, { alternate: vlOld, flags: 1, _debugOwner: lists });
    var oldCell = mk(0, Cell, {}), keptCell = mk(0, Cell, {}, { alternate: oldCell }); keptCell.child = oldCell.child = host('RCTView', 60, {});
    var cell = mk(0, Cell, {}, { _debugOwner: vl }); var press = mk(11, Press, {}, { _debugOwner: vl });
    link(cell, link(press, host('RCTView', 80, {})));
    var rowCell = mk(0, Cell, {}, { _debugOwner: vl }); var row = mk(0, named('Row'), {}, { _debugOwner: lists });
    link(rowCell, link(row, host('RCTView', 90, {})));
    var logbox = mk(0, named('LogBoxInspectorContainer'), {}); link(logbox, link(mk(0, named('LogBoxButton'), {}), host('RCTView', 99, {})));
    var spacer = mk(11, named('View'), {}, { _debugOwner: vl }); spacer.child = host('RCTView', 85, {});  // the list's tail spacer
    link(vl, keptCell, cell, rowCell, spacer); vlOld.child = oldCell;
    link(lists, vl, logbox); listsOld.child = vlOld;
    var root = mk(3, null, null); var rootOld = mk(3, null, null); root.alternate = rootOld; root.child = lists; rootOld.child = listsOld;
    var fiberRoot = { current: root };
  )JS");
  uitq::perf::begin("l");
  CHECK(uitq::perf::installJsi(*e.rt));
  uitq::perf::setOn(*e.rt, true);
  e.eval("hook.onCommitFiberRoot(1, fiberRoot);");
  uitq::perf::Batch s = uitq::perf::takeBatch();
  CHECK(s.renders.size() == 1);
  if (s.renders.size() != 1) return;
  int lists = 0, rows = 0, other = 0;
  for (auto &r : s.renders[0].renders) {
    if (r.type == "Lists" && r.cause == uitq::perf::CMount && r.hosts == std::vector<int>({80})) lists++;
    else if (r.type == "Row" && r.cause == uitq::perf::CMount) rows++;
    else other++;
  }
  CHECK(lists == 1 && rows == 1 && other == 0);
  uitq::perf::end();
}

static void perfMarksAFastRefresh() {
  // Metro calls react-refresh's performReactRefresh (kept in a global by React Native) after a hot update.
  Env e;
  e.eval(R"JS(
    var hook = { onCommitFiberRoot: function () {} }; globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hook;
    var refreshes = 0; globalThis.__ReactRefresh = { performReactRefresh: function () { refreshes++; return 'r'; } };
  )JS");
  uitq::perf::begin("f");
  CHECK(uitq::perf::installJsi(*e.rt));
  CHECK(uitq::perf::installJsi(*e.rt));  // installed twice: wrapped once
  e.eval("var off = __ReactRefresh.performReactRefresh();");
  uitq::perf::setOn(*e.rt, true);
  e.eval("var res = __ReactRefresh.performReactRefresh();");
  CHECK(e.num("refreshes") == 2);
  uitq::perf::Batch s = uitq::perf::takeBatch();
  CHECK(s.marks.size() == 1 && s.marks[0].what == uitq::perf::kFastRefreshMark);
  uitq::perf::end();
}

static void perfMarksReactNativesLogBoxSurface() {
  // React Native renders its LogBox inspector as a surface of its own, in an AppContainer with
  // internal_excludeLogBox; the app's AppContainer has none.
  Env e;
  e.eval(R"JS(
    var hook = { onCommitFiberRoot: function () {} }; globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hook;
    function mk(tag, type, props, extra) { var f = fiber(tag, type, props); f.flags = 0; if (extra) for (var k in extra) f[k] = extra[k]; return f; }
    function named(n) { var f = function () {}; f.displayName = n; return f; }
    function rootWith(props) {
      var app = mk(0, named('AppContainer'), props); link(app, host('RCTView', 5, {}));
      var root = mk(3, null, null); root.alternate = mk(3, null, null); root.child = app; return { current: root };
    }
    var logbox = rootWith({ internal_excludeLogBox: true }), appRoot = rootWith({ internal_excludeLogBox: false });
    // The LogBox root again, changed deep inside only: the walk stops at the root (same child).
    var deep = rootWith({ internal_excludeLogBox: true }); deep.current.alternate.child = deep.current.child;
    // The app's root where only LogBox's toast mounted.
    var toastApp = mk(0, named('AppContainer'), {}), toastOld = mk(0, toastApp.type, {}); toastApp.alternate = toastOld;
    link(toastApp, link(mk(0, named('LogBoxNotificationContainer'), {}), link(host('RCTView', 70, {}), host('RCTView', 71, {}))));
    var toastRoot = mk(3, null, null); toastRoot.alternate = mk(3, null, null); toastRoot.child = toastApp; toastRoot.alternate.child = toastOld;
    var toast = { current: toastRoot };
  )JS");
  uitq::perf::begin("x");
  CHECK(uitq::perf::installJsi(*e.rt));
  uitq::perf::setOn(*e.rt, true);
  e.eval("hook.onCommitFiberRoot(1, logbox); hook.onCommitFiberRoot(1, appRoot); hook.onCommitFiberRoot(1, deep); hook.onCommitFiberRoot(1, toast);");
  uitq::perf::Batch s = uitq::perf::takeBatch();
  CHECK(s.renders.size() == 4);
  if (s.renders.size() == 4) {
    CHECK(s.renders[0].dev && !s.renders[1].dev && s.renders[2].dev && !s.renders[3].dev);
    CHECK(!s.renders[1].devOnly && s.renders[3].devOnly);
    CHECK(s.renders[3].devTags == std::vector<int>({70, 71}));
  }
  uitq::perf::end();
}

static void perfMemoIsOneRender() {
  Env e;
  e.eval(R"JS(
    var hook = { onCommitFiberRoot: function () {} }; globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hook;
    function mk(tag, type, props, extra) { var f = fiber(tag, type, props); f.flags = 0; if (extra) for (var k in extra) f[k] = extra[k]; return f; }
    function Card() {}
    var memoType = { type: Card, compare: function () { return false; } };
    // React.memo(Card, compare): a memo fiber (14) that renders the inner Card fiber; both set PerformedWork.
    var mOld = mk(14, memoType, { id: 1, onPress: function () {} });
    var mNew = mk(14, memoType, { id: 1, onPress: function () {} }, { alternate: mOld, flags: 1 });
    var iOld = mk(0, Card, mOld.memoizedProps), iNew = mk(0, Card, mNew.memoizedProps, { alternate: iOld, flags: 1 });
    mOld.child = iOld; mNew.child = iNew;
    var h = host('RCTView', 9, {}); iNew.child = h; iOld.child = host('RCTView', 9, {});
    var root = mk(3, null, null); var rootOld = mk(3, null, null); root.alternate = rootOld; root.child = mNew; rootOld.child = mOld;
    var fiberRoot = { current: root };
  )JS");
  uitq::perf::begin("m");
  CHECK(uitq::perf::installJsi(*e.rt));
  uitq::perf::setOn(*e.rt, true);
  e.eval("hook.onCommitFiberRoot(1, fiberRoot);");
  auto s = uitq::perf::takeBatch();
  CHECK(s.renders.size() == 1 && s.renders[0].renders.size() == 1);
  if (s.renders.size() == 1 && s.renders[0].renders.size() == 1) {
    auto &r = s.renders[0].renders[0];
    CHECK(r.type == "Card" && r.memo && r.kind == 0);
    CHECK(r.keys.size() == 1 && r.keys[0] == "f:onPress");
  }
  uitq::perf::end();
}

static void perfNamesTheViewsOnScreen() {
  Env e;
  e.eval(R"JS(
    // App > [Header (a library's) > 10, MonthCard > AnimatedComponent(View) > 20 > 21, Fresh > (nothing)]
    var card = link(fiber(0, function MonthCard() {}, {}), link(fiber(11, { render: function () {} , displayName: 'AnimatedComponent(View)' }, {}), link(host('RCTView', 20, {}), host('RCTView', 21, {}))));
    var header = link(fiber(0, function Header() {}, {}), host('RCTView', 10, {}));
    var app = link(fiber(0, function App() {}, {}), header, card, fiber(0, function Empty() {}, {}));
    globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hookWith({ current: link(fiber(3, null, null), app) });
  )JS");
  uitq::perf::snapshotNames(*e.rt);
  CHECK(uitq::perf::takeBatch().names.empty());  // not recording: nothing
  uitq::perf::begin("n");
  uitq::perf::snapshotNames(*e.rt);
  auto b = uitq::perf::takeBatch();
  CHECK(b.renders.empty());  // names only: never renders
  CHECK(b.names.size() == 2);
  for (auto &[type, tags] : b.names) {
    if (type == "App") CHECK(tags == std::vector<int>({10}));  // Header is a library's: passed through
    else CHECK(type == "MonthCard" && tags == std::vector<int>({20, 21}));
  }
  // No hook, or a hook without roots: nothing, and no throw.
  e.eval("globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = { renderers: new Map([[1, {}]]), getFiberRoots: function () { throw new Error('x'); } };");
  uitq::perf::snapshotNames(*e.rt);
  CHECK(uitq::perf::takeBatch().names.empty());
  uitq::perf::end();
  // Resumed while the app is still starting (no roots yet): named from its first commit, once.
  e.eval("var hook = { onCommitFiberRoot: function () {}, renderers: new Map([[1, {}]]), getFiberRoots: function () { return new Set(); } }; globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = hook;");
  uitq::perf::begin("p");
  CHECK(uitq::perf::installJsi(*e.rt));
  uitq::perf::setOn(*e.rt, true);
  uitq::perf::snapshotNames(*e.rt);
  CHECK(uitq::perf::takeBatch().names.empty());
  e.eval("var first = { current: link(fiber(3, null, null), link(fiber(0, function Settings() {}, {}), host('RCTView', 30, {}))) }; hook.onCommitFiberRoot(1, first);");
  auto p1 = uitq::perf::takeBatch();
  CHECK(p1.names.size() == 1 && p1.names[0].first == "Settings" && p1.names[0].second == std::vector<int>({30}));
  e.eval("hook.onCommitFiberRoot(1, first);");
  CHECK(uitq::perf::takeBatch().names.empty());  // once
  uitq::perf::setOn(*e.rt, false);
  uitq::perf::end();
}

int main() {
  struct T { const char *name; void (*fn)(); };
  T tests[] = {{"missing_hook", missingHook}, {"roots_from_commits", rootsFromCommits}, {"preorder_shapes", preorderShapes},
               {"hostile_objects", hostileObjects}, {"broken_hook", brokenHook}, {"caps", caps},
               {"app_getters_and_data", appGettersAndData}, {"press_state_only_when_needed", pressStateOnlyWhenNeeded},
               {"handlers_past_the_props_cap", handlersPastThePropsCap}, {"tap_uses_the_committed_fiber", tapUsesTheCommittedFiber}, {"tap_refusals", tapRefusals}, {"route_state", routeState}, {"perf_records_why_components_rendered", perfRecordsWhyComponentsRendered}, {"perf_memo_is_one_render", perfMemoIsOneRender}, {"perf_list_rows_are_the_apps_mounts", perfListRowsAreTheAppsMounts}, {"perf_marks_a_fast_refresh", perfMarksAFastRefresh}, {"perf_marks_react_natives_logbox_surface", perfMarksReactNativesLogBoxSurface}, {"perf_names_the_views_on_screen", perfNamesTheViewsOnScreen}};
  for (auto &t : tests) {
    int before = failures;
    try {
      t.fn();
    } catch (const std::exception &ex) {
      failures++;
      std::fprintf(stderr, "  %s threw: %s\n", t.name, ex.what());
    }
    std::printf("%s   %s\n", failures == before ? "ok" : "FAIL", t.name);
  }
  std::printf("\n%d checks, %d failed, %zu jsi tests\n", checks, failures, sizeof(tests) / sizeof(tests[0]));
  return failures ? 1 : 0;
}
