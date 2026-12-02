// `uitq perf` analysis: the rules over a recorded session (plain data). Pure C++: built into the
// app (perf nodes uses the component lists) and into the server's analyzer program (uitq-analyze).
#include "Perf.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <unordered_set>

namespace uitq::perf {

namespace {
double r2(double v) { return std::round(v * 100) / 100; }
} // namespace

bool isBuiltinComponent(const std::string &o) {
  // React Native's own components (exact names): their renders are the app component's around them.
  static const std::set<std::string> kBuiltin = {
      "View", "Text", "TextAncestorContext", "TextAncestor", "Image", "ImageBackground", "ScrollView", "TextInput", "InternalTextInput",
      "Pressable", "TouchableOpacity", "TouchableHighlight", "TouchableWithoutFeedback", "TouchableNativeFeedback", "ActivityIndicator",
      "Switch", "FlatList", "SectionList", "VirtualizedList", "VirtualizedSectionList", "VirtualizedListContextProvider",
      "VirtualizedListCellContextProvider", "CellRenderer", "ScrollViewStickyHeader", "SafeAreaView", "KeyboardAvoidingView", "Modal",
      "RefreshControl", "StatusBar", "AnimatedComponent", "PressabilityDebugView", "AppContainer", "LogBoxStateSubscription",
      "LogBoxNotificationContainer", "DebuggingOverlay", "Anonymous"};
  // A name ending in Context is a React context (ScrollViewContext, RootTagContext): never a component.
  bool context = o.size() > 7 && o.compare(o.size() - 7, 7, "Context") == 0;
  return kBuiltin.count(o) || context || o.rfind("RCT", 0) == 0 || o.rfind("Animated(", 0) == 0 || o.rfind("AnimatedComponent(", 0) == 0;
}

bool isLibraryComponent(const std::string &o) {
  static const std::set<std::string> kLibrary = {
      "StandardRouterNavigator", "SceneView", "NavigationProvider", "LayoutAncestorHiddenProvider", "BottomTabNavigatorContent",
      "NativeStackView", "NativeStackViewInner", "NavigationContainerInner", "BaseNavigationContainer", "NavigationContainer",
      "NavigationStateListenerProvider", "NavigationContent", "NativeStackNavigator", "StackNavigator", "StackView", "CardStack",
      "BottomTabNavigator", "BottomTabView", "TabNavigator", "ScreenContainer", "ScreenStack", "ScreenStackItem", "Screen",
      "NativeScreen", "InnerScreen", "MaybeScreen", "MaybeScreenContainer", "ScreenContentWrapper", "DebugContainer",
      "SafeAreaProvider", "SafeAreaProviderCompat", "SafeAreaInsetsContext", "ExpoRoot", "ContextNavigator", "Navigator", "Slot",
      "NavigatorSlot", "QualifiedSlot", "Route", "RouteNode", "Sitemap", "ErrorBoundary", "ExpoRouterRoot", "Stack", "Tabs",
      "HeaderConfig", "HeaderShownContext", "GestureHandlerRootView", "GestureDetector", "Wrap", "AnimatedWrap",
      // react-navigation internals
      "EnsureSingleNavigator", "NavigationActivityProvider", "PreventRemovalProvider", "PreventRemoveProvider",
      "NavigationIndependentTree", "ThemeProvider", "Header", "HeaderContainer", "HeaderTitle", "HeaderBackButton",
      "HeaderBackground", "HeaderButton", "PlatformPressable", "ScreenFooter", "FooterComponent", "StackScreen",
      // react-native-screens
      "ScreenStackHeaderConfig", "ScreenStackHeaderSubview", "ScreenStackHeaderBackButtonImage", "ScreenStackHeaderRightView",
      "ScreenStackHeaderLeftView", "ScreenStackHeaderCenterView", "ScreenStackHeaderSearchBarView", "SearchBar",
      "FullWindowOverlay", "ScreensRefsProvider", "Freeze", "DelayedFreeze", "Suspender",
      // react-native-svg's elements: the app's component around them is what can change
      "Svg", "G", "Path", "Circle", "Rect", "Line", "Polyline", "Polygon", "Ellipse", "TSpan", "TextPath", "Defs", "LinearGradient",
      "RadialGradient", "Stop", "ClipPath", "Mask", "Use", "Symbol", "Pattern", "Marker", "ForeignObject", "SvgImage", "SvgText"};
  if (kLibrary.count(o)) return true;
  // Navigator internals by naming: react-navigation's NavigationX / XNavigator / XNavigatorContent,
  // react-native-screens' ScreenStackX, Gesture Handler's RNGestureHandlerX.
  auto ends = [&](const char *suffix) {
    size_t n = std::char_traits<char>::length(suffix);
    return o.size() > n && o.compare(o.size() - n, n, suffix) == 0;
  };
  return o.rfind("Navigation", 0) == 0 || ends("Navigator") || ends("NavigatorContent") || o.rfind("ScreenStack", 0) == 0 ||
         o.rfind("RNGestureHandler", 0) == 0;
}

std::string componentName(const std::string &o) {
  size_t at = o.find("(./");
  return at != std::string::npos && at > 0 && !o.empty() && o.back() == ')' ? o.substr(0, at) : o;
}

void attributeToolTime(Session &s) {
  for (auto &c : s.commits) {
    c.toolMs = 0;
    if (c.mountT < 0) continue;
    const RenderCommit *first = nullptr;
    for (auto &rc : s.renders) {
      if (rc.surface >= 0 && rc.surface != c.surface) continue;  // another surface's walk
      if (rc.t >= c.t1 && rc.t <= c.mountT && (!first || rc.t < first->t)) first = &rc;
    }
    if (first) c.toolMs = first->walkMs;
  }
}

// ---- Analysis -----------------------------------------------------------------------------------

namespace {

// Thresholds: starting points, each finding prints the numbers it rests on.
constexpr int kWastedRenders = 3;        // renders of one instance in one interaction with nothing changed on screen
constexpr int kUnstableRenders = 2;      // memo re-renders caused only by new identities, with nothing changed
constexpr int kContextConsumers = 10;    // components one context change rendered...
constexpr double kContextUseful = 0.2;   // ...of which at most this share changed anything
constexpr int kFrameRenders = 20;        // state renders of one instance in distinct commits within a second
constexpr size_t kUselessClones = 50;    // existing nodes cloned by a React commit that changed nothing
constexpr size_t kLayoutNodes = 100;     // layout nodes one commit recomputed (without creating views)
constexpr double kSlowToScreenMs = 33.4; // two frames: one is the wait for the next frame (Android mounts on it)
constexpr double kRecordAfterCommitMs = 200;  // a React commit's render record follows it within this (layout effects run between)
constexpr float kTailMove = 0.25f;       // an update that moved a view less than this (points) is not seen...
constexpr size_t kTailFrames = 30;       // ...and an animation's last frames doing only such updates, this many...
constexpr double kTailWindowMs = 250;    // ...and every this long of them moved it under...
constexpr double kTailTravel = 0.5;      // ...this much in all (points)...
constexpr double kTailTravelAll = 2;     // ...and in all moved it under this, or faded (points)...
constexpr double kTailGapMs = 100;       // (a pause longer than this splits a tail)
constexpr double kTailMs = 500;          // ...over at least this long, are a tail of work for nothing
constexpr int kStateFanout = 10;         // components one state change rendered inside its owner...
constexpr double kStateUseful = 0.2;     // ...of which at most this share changed anything

const char *causeName(int bit) {
  switch (bit) {
    case CMount: return "mounted";
    case CProps: return "props";
    case CState: return "state";
    case CContext: return "context";
    case CParent: return "parent";
  }
  return "?";
}

const char *mutationName(uint8_t t) {
  switch (t) {
    case 1: return "create";
    case 2: return "delete";
    case 4: return "insert";
    case 8: return "remove";
    case 16: return "update";
  }
  return "other";
}

struct Window {
  std::string label;
  double t0, t1;
  bool hard = false;  // the app restarted or reloaded: nothing before it continues into it
};

// What apps write themselves of the libraries' components.
bool isPublicLibraryComponent(const std::string &o) {
  static const std::set<std::string> kPublic = {"StackScreen", "Screen", "TabsScreen", "DrawerScreen", "GestureDetector", "Stack",
                                                "Tabs", "Drawer", "Slot", "NavigationContainer", "Link", "Redirect"};
  return kPublic.count(o) > 0;
}

// Animation wrappers (Reanimated's, React Native's Animated): a React render they start pushes an
// animation's values back to React, it is not an action's own work.
bool isAnimationComponent(const std::string &o) {
  return o.rfind("AnimatedComponent", 0) == 0 || o.rfind("Animated(", 0) == 0;
}

struct Agg {
  std::string type, owner;
  bool memo = false;
  int renders = 0, mounts = 0;
  std::map<int, int> causes;  // bit -> count
  std::set<std::string> keys;
  std::unordered_set<int> hosts;
  std::set<double> stateCommits;  // commit times of state-caused renders
  double actualMs = 0, selfMs = 0;
  bool hasActual = false, hasSelf = false;
  int unstableOnly = 0;  // renders caused only by props whose changed keys are all functions / objects
};

Json finding(const char *rule, const char *severity, const std::string &message, Json evidence) {
  Json f = Json::object();
  f.set("rule", Json::string(rule));
  f.set("severity", Json::string(severity));
  f.set("message", Json::string(message));
  f.set("evidence", std::move(evidence));
  return f;
}

std::string joinKeys(const std::set<std::string> &keys, size_t max = 6) {
  std::string out;
  size_t n = 0;
  for (auto &k : keys) {
    if (n++ >= max) {
      out += ", …";
      break;
    }
    if (!out.empty()) out += ", ";
    out += k.size() > 2 && k[1] == ':' ? k.substr(2) : k;
  }
  return out;
}

std::string fmt(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.1f", v);
  return b;
}

void addRender(Agg &a, const Render &r, double t) {
  a.type = r.type;
  if (a.owner.empty()) a.owner = r.owner;
  a.memo = a.memo || r.memo;
  a.renders++;
  if (r.cause & CMount) a.mounts++;
  for (int bit : {CMount, CProps, CState, CContext, CParent}) {
    if (r.cause & bit) a.causes[bit]++;
  }
  bool identityOnly = (r.cause & CProps) && !(r.cause & (CState | CContext | CMount)) && !r.keys.empty();
  for (auto &k : r.keys) {
    a.keys.insert(k);
    if (k.size() < 2 || (k[0] != 'f' && k[0] != 'o')) identityOnly = false;
  }
  if (identityOnly) a.unstableOnly++;
  if ((r.cause & CState) && !(r.cause & CMount)) a.stateCommits.insert(t);
  for (int h : r.hosts) a.hosts.insert(h);
  if (r.actualMs >= 0) {
    a.actualMs += r.actualMs;
    a.hasActual = true;
  }
  if (r.selfMs >= 0) {
    a.selfMs += r.selfMs;
    a.hasSelf = true;
  }
}

std::string causeText(const Agg &a) {
  std::string why;
  for (auto &kv : a.causes) why += (why.empty() ? "" : ", ") + std::string(causeName(kv.first)) + " ×" + std::to_string(kv.second);
  return why;
}

} // namespace

Json analyze(const Session &s) {
  // React Native's dev-only LogBox: its inspector's surface (a root of its own) and its toast's views
  // in the app's root are left out. Surfaces and view tags are reused after a restart or reload, so
  // each is known within its app process only.
  auto epochOf = [&](double t) {
    int ep = 0;
    for (auto &r : s.restarts) if (r.t <= t) ep++;
    return ep;
  };
  std::set<std::pair<int, int>> devSurfaces, devTags;
  bool dev = false;
  for (auto &rc : s.renders) {
    int ep = epochOf(rc.t);
    if (rc.dev && rc.surface >= 0) devSurfaces.insert({ep, rc.surface});
    for (int t : rc.devTags) devTags.insert({ep, t});
    dev = dev || rc.dev || rc.devOnly || !rc.devTags.empty();
  }
  if (dev) {
    Session app = s;
    app.commits.clear();
    for (auto &c : s.commits) {
      int ep = epochOf(c.t0);
      if (devSurfaces.count({ep, c.surface})) continue;
      Commit k = c;
      k.mutations.erase(std::remove_if(k.mutations.begin(), k.mutations.end(), [&](const Mutation &m) { return devTags.count({ep, m.tag}) > 0; }),
                        k.mutations.end());
      if (!c.mutations.empty() && k.mutations.empty()) continue;  // only LogBox's views changed
      app.commits.push_back(std::move(k));
    }
    app.renders.clear();
    for (auto &rc : s.renders) {
      if (rc.dev || rc.devOnly || devSurfaces.count({epochOf(rc.t), rc.surface})) continue;
      RenderCommit k = rc;
      k.devTags.clear();
      app.renders.push_back(std::move(k));
    }
    return analyze(app);
  }
  Json out = Json::object();
  out.set("tag", Json::string(s.tag));
  double stop = s.stop >= s.start ? s.stop : s.start;
  out.set("durationMs", Json::number(r2(stop - s.start)));
  out.set("running", Json::boolean(s.running));
  if (s.truncated) out.set("truncated", Json::boolean(true));
  if (s.reloaded) out.set("reloaded", Json::boolean(true));
  {
    Json rs = Json::array();
    for (auto &r : s.restarts) {
      Json e = Json::object();
      e.set("atMs", Json::number(r2(r.t - s.start)));
      e.set("downMs", Json::number(r2(r.downMs)));
      e.set("reason", Json::string(r.reason));
      rs.push(std::move(e));
    }
    out.set("restarts", std::move(rs));
  }

  // Interactions: from each mark to the next (what happened before the first one is "before").
  std::vector<Window> windows;
  std::vector<Mark> marks = s.marks;
  std::sort(marks.begin(), marks.end(), [](const Mark &a, const Mark &b) { return a.t < b.t; });
  if (marks.empty()) {
    windows.push_back({"the whole recording", s.start, stop});
  } else {
    if (marks.front().t > s.start) windows.push_back({"before the first action", s.start, marks.front().t});
    for (size_t i = 0; i < marks.size(); i++) {
      bool hard = (marks[i].id == 0 && marks[i].what.rfind("app re", 0) == 0) || marks[i].what == kFastRefreshMark;
      windows.push_back({marks[i].what, marks[i].t, i + 1 < marks.size() ? marks[i + 1].t : stop, hard});
    }
  }

  // When it happened: "during <action>", or before any action.
  // After a restart or reload: "after the app restarted".
  auto during = [](const std::string &label) {
    const std::string resumed = ", recording resumed";
    if (label == "before the first action") return label;
    if (label == kFastRefreshMark) return std::string("after a Fast Refresh");
    if (label.rfind("app re", 0) == 0 && label.size() > resumed.size() && label.compare(label.size() - resumed.size(), resumed.size(), resumed) == 0)
      return "after the " + label.substr(0, label.size() - resumed.size());
    return "during " + label;
  };
  Json interactions = Json::array();
  Json findings = Json::array();
  std::vector<size_t> findingWindow;  // the window index of each finding, for merging
  auto push = [&](Json f, size_t w) {
    findings.push(std::move(f));
    findingWindow.push_back(w);
  };
  size_t totalRenders = 0, reactCommits = 0;
  for (auto &rc : s.renders) totalRenders += rc.renders.size();
  for (auto &c : s.commits) reactCommits += c.source == 1;

  // Which interaction each commit and render belongs to: by time, except that what an earlier
  // interaction started and that is still going on stays with it until the new action's own work
  // begins. Its own work: a React commit started by anything but an animation wrapper. Until then,
  // native commits continuing without a break (gaps under 50 ms: an animation's frames) and React
  // commits an animation wrapper started (an animation's values pushed back to React, also late)
  // are the earlier interaction's. A restart or reload ends everything before it.
  auto timeWindow = [&](double t) {
    size_t w = 0;
    for (size_t i = 0; i < windows.size(); i++) {
      if (t >= windows[i].t0) w = i;
    }
    return w;
  };
  struct Ev { double t; bool commit; size_t index; };
  std::vector<Ev> evs;
  for (size_t i = 0; i < s.commits.size(); i++) evs.push_back({s.commits[i].t0, true, i});
  for (size_t i = 0; i < s.renders.size(); i++) evs.push_back({s.renders[i].t, false, i});
  // A commit before its render record when they share a time (the record pairs with the commit before it).
  std::stable_sort(evs.begin(), evs.end(), [](const Ev &a, const Ev &b) { return a.t != b.t ? a.t < b.t : a.commit && !b.commit; });
  enum Kind { None, Own, Animation, Frame };
  // By where the update started (even when no recorded component rendered: an animation wrapper
  // pushing values into React records only React Native's own components).
  auto renderKind = [&](const RenderCommit &rc) {
    if (rc.origins.empty()) return rc.renders.empty() ? None : Own;
    bool animation = true;
    for (auto &o : rc.origins) animation = animation && isAnimationComponent(o);
    return animation ? Animation : Own;
  };
  std::vector<Kind> kinds(evs.size(), None);
  // When a React commit's render began: React's own time for its outermost renders before the commit
  // (the render took at least that long; a busy JS thread stretches it further).
  std::vector<double> renderStart(s.commits.size(), -1);
  for (size_t k = 0; k < evs.size(); k++) {
    const Ev &e = evs[k];
    if (!e.commit) {
      kinds[k] = renderKind(s.renders[e.index]);
      continue;
    }
    const Commit &c = s.commits[e.index];
    if (c.source != 1) {
      kinds[k] = Frame;
      continue;
    }
    // A React commit is what its renders are (React reports them right after the commit).
    Kind kind = Own;
    for (size_t j = k + 1; j < evs.size() && evs[j].t - e.t < kRecordAfterCommitMs; j++) {
      if (evs[j].commit) {
        if (s.commits[evs[j].index].source == 1) break;
        continue;
      }
      const RenderCommit &rc = s.renders[evs[j].index];
      if (rc.surface >= 0 && rc.surface != c.surface) continue;
      Kind rk = renderKind(rc);
      if (rk != None) kind = rk;
      double took = -1;
      for (auto &r : rc.renders) {
        if (r.parent < 0 && r.actualMs > took) took = r.actualMs;
      }
      if (took > 0) renderStart[e.index] = c.t0 - took;
      break;
    }
    kinds[k] = kind;
  }
  std::vector<Kind> commitKind(s.commits.size(), Own);
  for (size_t k = 0; k < evs.size(); k++) {
    if (evs[k].commit) commitKind[evs[k].index] = kinds[k];
  }
  std::vector<size_t> commitWindow(s.commits.size()), renderWindow(s.renders.size());
  // A frame that carries two interactions' animations at once (Reanimated updates every running
  // animation in one commit) counts for both: commitAlso is the other one, alsoTags its views.
  const size_t kNoWindow = size_t(-1);
  std::vector<size_t> commitAlso(s.commits.size(), kNoWindow);
  std::unordered_map<size_t, std::unordered_set<int>> alsoTags;
  {
    // Animation commits (native frames, or React commits an animation wrapper started) continue an
    // earlier interaction while its animation is running: within 50 ms of its last frame, which was
    // within 50 ms of the one before or updated the same views, and on the views it is animating
    // (those its frames updated in its last 50 ms). Started after the mark, a lone one (an
    // animation's late push of its final values) is still the earlier interaction's, but a new run of
    // them (three or more within 100 ms: a gesture driving an animation) is the new action's own. A
    // render record belongs where the React commit just before it went.
    auto frameLike = [&](size_t j) { return evs[j].commit && (kinds[j] == Frame || kinds[j] == Animation); };
    auto runAhead = [&](size_t k) {
      int n = 1;
      for (size_t j = k + 1; j < evs.size() && evs[j].t - evs[k].t < 100; j++) n += evs[j].commit && kinds[j] == kinds[k];  // the same kind of commits
      return n >= 3;
    };
    struct Anim {
      struct Step {
        double t;           // when its frames last updated it
        float move, dx, dy, dw, dh;  // how far that moved or resized it, and which way
        bool turned;         // it has turned around at full speed by itself (a shake, a back-and-forth loader)
        float sx = 0, sy = 0, sw = 0, sh = 0;  // its last step that showed which way (a quarter point or more)
        bool swung = false;                    // it has turned around slowly by itself (a spring swinging)
        double movedT = -1e18;                  // when it last moved measurably
      };
      std::unordered_map<int, Step> views;
      double lastT = -1e18, prevT = -1e18;                       // its last two frames
    };
    Anim curA, befA;  // the current interaction's animation, and the one before's
    // A view it is animating now. Not one that it was only nudging by a fraction of a point (a spring
    // settling) and that now jumps by much more (a point, and 8 times as far): a new animation of the
    // same view (a spring's own frames grow at most about 3 times from one to the next).
    // An animation sent the other way at full speed (a toggle reversed mid-flight) is new too: a
    // running one slows down before it turns (its steps pass near zero).
    // Whether its new step goes back the way the previous one came, each at least so long. Which way:
    // position and size (a height opening, then closing, turns too).
    auto goesBack = [](const float (&a)[4], const Mutation &m, double before, double now) {
      double b[4] = {m.dx, m.dy, m.dw, m.dh}, pp = 0, nn = 0, dot = 0;
      for (int i = 0; i < 4; i++) pp += a[i] * a[i], nn += b[i] * b[i], dot += a[i] * b[i];
      pp = std::sqrt(pp), nn = std::sqrt(nn);
      return pp >= before && nn >= now && dot < -0.5 * pp * nn;
    };
    auto reverses = [&](const Anim::Step &p, const Mutation &m) {  // below half a point: the re-target rule above
      float a[4] = {p.dx, p.dy, p.dw, p.dh};
      return goesBack(a, m, 0.5, 1);
    };
    // A quarter point (above rounding), against its last step that showed a direction.
    auto turnsBack = [&](const Anim::Step &p, const Mutation &m) {
      float a[4] = {p.sx, p.sy, p.sw, p.sh};
      return goesBack(a, m, 0.25, 0.25);
    };
    // How far a step shows which way it went (a rotation or an opacity change moves without one).
    auto way = [](const Mutation &m) { return std::sqrt(m.dx * m.dx + m.dy * m.dy + m.dw * m.dw + m.dh * m.dh); };
    double markT = -1e18;  // when the action now going on was marked
    double ownT = -1e18;   // its latest own React commit (what starts a new animation)
    int framesAfterOwn = 0;  // frames since then, this one included
    double nowT = 0;       // the event being placed
    // The reversal counts only right after an action began (within 200 ms of its mark), and not for
    // a view that already turned that way by itself. An earlier animation whose first full-speed turn
    // falls within 200 ms after a new mark looks exactly like a reversal by that action, and is taken
    // as one: the recording cannot tell them apart.
    // Sent back by the new action.
    auto sentBack = [&](const Anim::Step &was, const Mutation &m) {
      if (was.turned) return false;
      bool nearMark = was.t >= markT - 200 && was.t < markT + 200;  // its previous step, around the mark
      if (nearMark && reverses(was, m)) return true;
      // In the first two frames, or 60 ms, after the new action's own React commit (its new
      // animation's first frames; the old one may draw one more before it, late on a busy device), it
      // turns back against its last step that showed a direction, even slowly (an eased animation
      // starts at rest).
      bool afterOwn = ownT >= markT && (nowT - ownT < 60 || framesAfterOwn <= 2) && !was.swung;
      return afterOwn && turnsBack(was, m);
    };
    auto live = [&](const Anim &a, const Mutation &m) {
      auto it = a.views.find(m.tag);
      if (it == a.views.end() || it->second.t < a.lastT - 50) return false;
      const auto &was = it->second;
      if (was.move >= 0 && was.move < 0.5f && m.move >= 1 && m.move >= 8 * was.move) return false;
      return !sentBack(was, m);
    };
    auto touches = [&](const Anim &a, const Commit &c) {
      for (auto &m : c.mutations) {
        if (live(a, m)) return true;
      }
      return false;
    };
    auto note = [&](Anim &a, const Mutation &m, double t) {
      // A commit that set the same values again (Reanimated's push to React), or changed the view
      // in a way not measured, keeps the last move and its direction.
      auto it = a.views.find(m.tag);
      if (m.move <= 0 && it != a.views.end()) a.views[m.tag].t = t;
      else {
        bool had = it != a.views.end();
        Anim::Step step{t, m.move, m.dx, m.dy, m.dw, m.dh, had && (it->second.turned || reverses(it->second, m))};
        step.swung = had && (it->second.swung || turnsBack(it->second, m));
        if (m.move > 0) step.movedT = t;
        if (way(m) >= 0.25f) step.sx = m.dx, step.sy = m.dy, step.sw = m.dw, step.sh = m.dh;
        else if (had) step.sx = it->second.sx, step.sy = it->second.sy, step.sw = it->second.sw, step.sh = it->second.sh;
        a.views[m.tag] = step;
      }
      if (a.lastT != t) {
        a.prevT = a.lastT;
        a.lastT = t;
      }
    };
    // The views each interaction's own React commits changed (created, moved or given new props), and
    // when its last one landed. An animation those views run (an effect animating to new values, a
    // staggered start) is that interaction's, even when it starts after the next action's mark.
    std::unordered_map<size_t, std::unordered_set<int>> ownTags;
    std::unordered_map<size_t, double> ownLastT;
    auto changedBy = [&](size_t win, int tag) {
      auto it = ownTags.find(win);
      return it != ownTags.end() && it->second.count(tag) > 0;
    };
    // Changed by win's own commits, not by other's.
    auto startedBy = [&](size_t win, size_t other, const Mutation &m) { return changedBy(win, m.tag) && !changedBy(other, m.tag); };
    // A frame that moves other views than the animation is moving: a new animation beside it. Only
    // once it has moved something itself (it may have only set its first values yet).
    auto newMotion = [&](const Anim &a, const Commit &c) {
      bool moving = false, fresh = false;
      for (auto &[tag, v] : a.views) moving = moving || v.movedT >= a.lastT - 50;
      if (!moving) return false;
      for (auto &m : c.mutations) {
        auto it = a.views.find(m.tag);
        bool moved = it != a.views.end() && it->second.move > 0;
        if (moved && it->second.movedT >= a.lastT - 50) return false;
        fresh = fresh || (!moved && m.move >= 0.5f);
      }
      return fresh;
    };
    double prevT = -1e18, lastReactT = -1e18;
    size_t cur = 0, lastReactAt = 0, beforeAt = 0;
    int lastReactSurface = -1;
    bool lastReactPaired = true;  // React reports one render record per commit, right after it
    for (size_t k = 0; k < evs.size(); k++) {
      const Ev &e = evs[k];
      Kind kind = kinds[k];
      size_t w = timeWindow(e.t);
      markT = windows[w].t0;
      nowT = e.t;
      if (frameLike(k) && e.t > ownT) framesAfterOwn++;
      size_t at = cur;
      bool shared = false;
      // A React commit of a render that began before this action: its work, not the new action's
      // (nothing can be caused by an action before it), unless the app restarted or reloaded between.
      size_t began = w;
      if (e.commit && kind == Own && renderStart[e.index] >= 0) {
        began = timeWindow(renderStart[e.index]);
        for (size_t i = began + 1; i <= w && began < w; i++) {
          if (windows[i].hard) began = w;
        }
        if (began < w && began > cur) {  // it opens the action it began in
          w = began;
          markT = windows[w].t0;
        }
      }
      // The earlier animation's views this frame still moves. Not those a new animation took over,
      // nor, when the new action sent views back, what changes with them in the same frame
      // unmeasured or by too little to tell which way it goes.
      bool takenOver = false;
      if (frameLike(k)) {
        for (auto &m : s.commits[e.index].mutations) {
          auto it = befA.views.find(m.tag);
          takenOver = takenOver || (m.move > 0 && it != befA.views.end() && it->second.t >= befA.lastT - 50 && sentBack(it->second, m));
        }
      }
      // A frame of only the earlier interaction's views (none the new action's animation moved, one
      // still running in its animation): views its own commits changed join that animation (a
      // staggered start).
      bool noneNew = frameLike(k);
      if (noneNew) {
        bool running = false;
        for (auto &m : s.commits[e.index].mutations) {
          noneNew = noneNew && !curA.views.count(m.tag);
          running = running || live(befA, m);
        }
        noneNew = noneNew && running && !newMotion(befA, s.commits[e.index]);
      }
      // A view both animations move (a container the new action resizes while the earlier one moves
      // it): a step along the earlier animation's way and across the new one's is the earlier's.
      auto along = [&](const Anim::Step &st, const Mutation &m, double cosMin) {
        double a[4] = {st.sx, st.sy, st.sw, st.sh}, b[4] = {m.dx, m.dy, m.dw, m.dh}, pa = 0, pb = 0, dot = 0;
        for (int i = 0; i < 4; i++) pa += a[i] * a[i], pb += b[i] * b[i], dot += a[i] * b[i];
        return pa > 0 && pb > 0 && std::fabs(dot) >= cosMin * std::sqrt(pa * pb);
      };
      auto sideways = [&](const Mutation &m) {
        auto ib = befA.views.find(m.tag), ic = curA.views.find(m.tag);
        return ib != befA.views.end() && ic != curA.views.end() && along(ib->second, m, 0.7) && !along(ic->second, m, 0.3);
      };
      // In a frame both animations share, an unmeasured update (values pushed again for every running
      // animation, a color) of the earlier one's view does not hand it to the new one.
      auto keeps = [&](const Mutation &m) { return m.move <= 0 && beforeAt < cur && befA.views.count(m.tag) && !curA.views.count(m.tag); };
      auto liveBefore = [&](const Mutation &m) {
        bool l = live(befA, m) || (noneNew && startedBy(beforeAt, cur, m)) || sideways(m);
        return l && !(takenOver && way(m) < 0.25f);  // too small (or turning, fading) to tell which way
      };
      auto touchesBefore = [&](const Commit &c) {
        for (auto &m : c.mutations) {
          if (liveBefore(m)) return true;
        }
        return false;
      };
      if (!e.commit && !lastReactPaired && e.t - lastReactT < kRecordAfterCommitMs &&
          (s.renders[e.index].surface < 0 || lastReactSurface < 0 || s.renders[e.index].surface == lastReactSurface)) {
        // The record of the React commit just before it (late when the JS thread is busy). A record
        // with no commit of its own (a render that changed nothing on screen) is placed by itself.
        at = lastReactAt;
        lastReactPaired = true;
      } else if (w == cur && cur > 0 && frameLike(k) && beforeAt < cur && e.t - befA.lastT < 100 && befA.lastT - befA.prevT < 100 &&
                 touchesBefore(s.commits[e.index])) {
        // The earlier interaction's animation, still running beside the new action's (a run of frames;
        // they come late while the new action keeps the threads busy).
        // A view the new animation does not know, changed unmeasured (now and then: a ring's color),
        // goes with the frame's measured moves (not one the new action's own commit made or changed:
        // its first values).
        const Commit &c = s.commits[e.index];
        bool mover = false, other = false;
        size_t movers = 0, riders = 0;
        auto rideable = [&](const Mutation &m) { return m.move <= 0 && !liveBefore(m) && !curA.views.count(m.tag) && !changedBy(cur, m.tag); };
        for (auto &m : c.mutations) {
          if (m.move > 0 && liveBefore(m)) movers++;
          if (rideable(m)) riders++;
        }
        mover = movers > 0;
        // A few, beside its moves; many views it never moved, changing at once, are a new animation
        // starting (40 bars beside one spinning icon).
        bool ride = mover && riders <= std::max<size_t>(2, movers);
        for (auto &m : c.mutations) {
          bool rides = ride && rideable(m);
          other = other || (!liveBefore(m) && !rides);
        }
        if (other) shared = true;
        else at = beforeAt;
      } else if (began < w && began <= cur) {
        at = began;
      } else if (w > cur) {
        bool hard = false;
        for (size_t i = cur + 1; i <= w; i++) hard = hard || windows[i].hard;
        bool continues = false, both = false;
        if (!hard && frameLike(k)) {
          const Commit &c = s.commits[e.index];
          bool same = curA.views.empty() || c.mutations.empty() || touches(curA, c);
          // Running: its last frame within 50 ms, or within 100 ms when it was still drawing frames
          // right up to the mark, frame after frame (the new action's touch delays the next frame).
          bool atMark = curA.lastT >= windows[w].t0 - 50 && e.t - curA.lastT < 100 && curA.lastT - curA.prevT < 50;
          bool running = (e.t - curA.lastT < 50 || atMark) && (curA.lastT - curA.prevT < 50 || (!curA.views.empty() && touches(curA, c)));
          // Drawing past the mark, frame after frame, then a stall (the new action's touch holds the
          // threads up): a frame of only its views, each going on its way (a catch-up step), is the
          // same animation going on.
          if (!running && same && !curA.views.empty() && curA.lastT > windows[w].t0 && curA.lastT - curA.prevT < 50 && e.t - curA.lastT < 250) {
            bool goesOn = false;
            for (auto &m : c.mutations) {
              auto it = curA.views.find(m.tag);
              if (it == curA.views.end() || (m.move > 0 && !along(it->second, m, 0.7))) { goesOn = false; break; }
              goesOn = goesOn || m.move > 0;
            }
            running = goesOn;
          }
          // Views it was not animating too: the new action's animation started in the same frame
          // (Reanimated updates every running animation in one commit).
          bool fresh = false, mover = false;
          for (auto &m : c.mutations) mover = mover || (m.move > 0 && live(curA, m));
          // An unmeasured change beside its measured moves (a view it updates now and then) is not fresh.
          for (auto &m : c.mutations) fresh = fresh || (!live(curA, m) && !(mover && m.move <= 0));
          // Views the current interaction's own commits changed (the new action has none yet: its
          // own React commit takes over at once), while it is not drawing or with views it is
          // animating: its animation starting late (waiting for its layout, a delay, a stagger).
          // Apart from its running animation, views it changed moving again are a new action's.
          bool mine = false;
          for (auto &m : c.mutations) mine = mine || changedBy(cur, m.tag);
          auto lastOwn = ownLastT.find(cur);
          bool started = (!running || same) && mine && lastOwn != ownLastT.end() && e.t - lastOwn->second < 400;
          bool motion = newMotion(curA, c);
          both = running && same && fresh && !curA.views.empty() && !started && !motion;
          continues = (running && same && !both && !motion) || (started && !motion) || (kind == Animation && !runAhead(k));
        } else if (!hard && kind == None) {
          continues = e.t - prevT < 50;
        } else if (!hard && !e.commit && kind == Animation) {
          // An animation wrapper rendering again with nothing to show, while that animation is going
          // on: not the new action's work.
          continues = e.t - std::max(prevT, curA.lastT) < kRecordAfterCommitMs;
        }
        if (!continues) {
          at = w;
          if (kind != None && cur != w) {
            befA = std::move(curA);
            curA = Anim();
            beforeAt = cur;
            cur = w;
            shared = both;
          }
        }
      }
      (e.commit ? commitWindow : renderWindow)[e.index] = at;
      if (kind != None) prevT = e.t;
      if (frameLike(k)) {
        const Commit &c = s.commits[e.index];
        if (shared) {
          commitAlso[e.index] = beforeAt;
          auto &tags = alsoTags[e.index];
          bool established = !curA.views.empty();  // not the frame the new action's animation starts in
          for (auto &m : c.mutations) {
            // Its own, or a view neither knows that the earlier interaction's commit set (its
            // staggered start, in a frame the new action's running animation shares).
            bool startsBefore = established && !curA.views.count(m.tag) && !befA.views.count(m.tag) && startedBy(beforeAt, cur, m);
            if (liveBefore(m) || startsBefore) tags.insert(m.tag);
          }
          for (auto &m : c.mutations) note(tags.count(m.tag) || keeps(m) ? befA : curA, m, e.t);
        } else {
          for (auto &m : c.mutations) {
            note(at == cur ? curA : befA, m, e.t);
            // The new action's animation took this view over: it is no longer the earlier one's.
            if (at == cur && beforeAt < cur) befA.views.erase(m.tag);
          }
          if (c.mutations.empty() && at == cur) note(curA, Mutation{16, -1, -1, "", 0, -1}, e.t);
        }
      }
      if (e.commit && kind == Own && at == cur && w == cur) {
        ownT = e.t;
        framesAfterOwn = 0;
      }
      if (e.commit && kind == Own && s.commits[e.index].source == 1) {
        for (auto &m : s.commits[e.index].mutations) ownTags[at].insert(m.tag);
        ownLastT[at] = e.t;
      }
      if (e.commit && s.commits[e.index].source == 1) {
        lastReactT = e.t;
        lastReactAt = at;
        lastReactSurface = s.commits[e.index].surface;
        lastReactPaired = false;
      }
    }
  }

  // The component around each host view React reported (an app component over a library one).
  std::unordered_map<int, std::string> hostOwner;
  bool ownViews = false;  // recorded with each component's own deeper views (not by an older app)
  for (auto &rc : s.renders) {
    for (auto &r : rc.renders) ownViews = ownViews || !r.own.empty();
  }
  // First the app components on screen when recording began (their views, for components that never
  // render while recording); then what rendered, which is exact and newer.
  for (auto &[tag, type] : s.names) hostOwner[tag] = type;
  for (auto &rc : s.renders) {
    for (auto &r : rc.renders) {
      for (int h : r.own) hostOwner[h] = r.type;  // exact: the views it renders itself
    }
  }
  for (auto &rc : s.renders) {
    for (auto &r : rc.renders) {
      for (int h : r.hosts) {  // its outermost views, which may be a component's inside it
        auto it = hostOwner.find(h);
        if (it == hostOwner.end() || (isLibraryComponent(it->second) && !isLibraryComponent(r.type))) hostOwner[h] = r.type;
      }
    }
  }

  // A view no recorded component reported (its component did not render while recording; an
  // animated view updated by its wrapper): named by the nearest reported view around it.
  std::unordered_map<int, int> parentOf;
  for (auto &c : s.commits) {
    for (auto &m : c.mutations) {
      if ((m.type == 4 || m.type == 16) && m.parent >= 0) parentOf[m.tag] = m.parent;  // inserted into, or updated in
    }
  }
  auto viewName = [&](const Mutation &m) {
    auto ho = hostOwner.find(m.tag);
    if (ho != hostOwner.end()) return ho->second + "'s " + m.component;
    int t = m.tag;
    for (int depth = 0; depth < 8; depth++) {
      auto p = parentOf.find(t);
      if (p == parentOf.end()) break;
      t = p->second;
      auto o = hostOwner.find(t);
      if (o != hostOwner.end()) return m.component + " inside " + o->second;
    }
    return m.component;
  };

  // Long tasks on the JS thread (probes that ran late), merged where they overlap, by window: what
  // blocked JS-driven animations, touches and React work, even with no commit to show for it.
  struct Blocked { double ms = 0, longest = 0; int count = 0; };
  std::vector<Blocked> blockedIn(windows.size());
  {
    std::vector<JsLag> lags = s.jsLags;
    std::sort(lags.begin(), lags.end(), [](const JsLag &a, const JsLag &b) { return a.t < b.t; });
    double curStart = 0, curEnd = -1;
    auto close = [&]() {
      if (curEnd <= curStart) return;
      size_t w = timeWindow(curStart);
      blockedIn[w].ms += curEnd - curStart;
      blockedIn[w].longest = std::max(blockedIn[w].longest, curEnd - curStart);
      blockedIn[w].count++;
    };
    for (auto &l : lags) {
      if (l.t <= curEnd) curEnd = std::max(curEnd, l.t + l.ms);
      else {
        close();
        curStart = l.t;
        curEnd = l.t + l.ms;
      }
    }
    close();
  }

  for (size_t wi = 0; wi < windows.size(); wi++) {
    const Window &w = windows[wi];
    if (const Blocked &b = blockedIn[wi]; b.count && (b.ms >= 200 || b.longest >= 100)) {
      Json ev = Json::object();
      ev.set("blockedMs", Json::number(r2(b.ms)));
      ev.set("tasks", Json::number(b.count));
      ev.set("longestMs", Json::number(r2(b.longest)));
      push(finding("js-blocked", "warning",
                   "the JS thread was blocked for " + std::to_string(int(std::lround(b.ms))) + " ms in " + std::to_string(b.count) +
                       (b.count == 1 ? " long task" : " long tasks") + " (the longest " + std::to_string(int(std::lround(b.longest))) + " ms) " +
                       during(w.label) + ": JS-driven animations, touches and React work wait meanwhile.",
                   std::move(ev)),
           wi);
    }
    std::vector<const Commit *> commits, alsoHere;  // its own, and frames shared with a later interaction
    size_t sharedCommits = 0;
    for (size_t i = 0; i < s.commits.size(); i++) {
      if (commitWindow[i] == wi) commits.push_back(&s.commits[i]);
      if (commitAlso[i] == wi) alsoHere.push_back(&s.commits[i]);
      sharedCommits += commitWindow[i] == wi && commitAlso[i] != kNoWindow;
    }
    // A shared frame's mutations: each interaction counts those on its own views.
    auto mine = [&](const Commit *c, const Mutation &m) {
      size_t i = size_t(c - s.commits.data());
      if (commitAlso[i] == kNoWindow) return true;
      bool theirs = alsoTags[i].count(m.tag) > 0;
      return commitAlso[i] == wi ? theirs : !theirs;
    };
    std::vector<const RenderCommit *> rcs;
    for (size_t i = 0; i < s.renders.size(); i++) {
      if (renderWindow[i] == wi) rcs.push_back(&s.renders[i]);
    }
    size_t windowRenders = 0;
    for (auto *rc : rcs) windowRenders += rc->renders.size();
    if (commits.empty() && windowRenders == 0 && w.label == "before the first action") continue;
    std::vector<const Commit *> counted = commits;
    counted.insert(counted.end(), alsoHere.begin(), alsoHere.end());
    sharedCommits += alsoHere.size();

    std::unordered_set<int> changed;  // views whose content changed, or with such a view inside them
    std::unordered_set<int> direct;   // views whose content changed themselves
    std::map<std::string, int> mutationCounts;
    size_t react = 0;
    double maxCommit = 0, maxMount = 0, lastScreen = -1, walkMs = 0;
    for (auto *c : counted) {
      react += c->source == 1;
      for (auto &m : c->mutations) {
        if (mine(c, m)) mutationCounts[mutationName(m.type)]++;
      }
      // What a component "changed": its content (a view created, removed or given new props or
      // state, or anything inside it), not a layout shift caused elsewhere (Android reports many).
      // A view removed and inserted again in the same commit only moved to another parent (Android
      // reports it when a wrapper around it starts or stops being flattened): not its own change.
      std::unordered_set<int> removed, inserted;
      for (auto &m : c->mutations) {
        if (m.type == 8) removed.insert(m.tag);
        if (m.type == 4) inserted.insert(m.tag);
      }
      for (auto &m : c->mutations) {
        if ((m.type == 4 || m.type == 8) && removed.count(m.tag) && inserted.count(m.tag)) continue;
        if (!(m.type == 16 && m.what == 2) && mine(c, m)) {
          changed.insert(m.tag);
          direct.insert(m.tag);
        }
      }
      if (commitWindow[size_t(c - s.commits.data())] == wi) {
        for (int t : c->touchedContent.empty() && !c->touched.empty() ? c->touched : c->touchedContent) changed.insert(t);
      }
      maxCommit = std::max(maxCommit, c->t1 - c->t0);
      if (c->mutations.empty()) continue;  // nothing to show: no mount follows (Android) and no screen change
      if (c->mountT >= 0) {
        maxMount = std::max(maxMount, c->mountT - c->t1 - c->toolMs);
        lastScreen = std::max(lastScreen, c->mountT);
      } else {
        lastScreen = std::max(lastScreen, c->t1);
      }
    }
    auto viewsChanged = [&](const Agg &a) {
      size_t n = 0;
      for (int h : a.hosts) n += changed.count(h);
      return n;
    };

    // Components by name (for the listing) and by instance (for the rules: one instance rendering
    // again and again, not several instances once each). An instance is its first host view.
    std::map<std::string, Agg> byType, byInstance;
    for (auto *rc : rcs) {
      walkMs += rc->walkMs;
      for (auto &r : rc->renders) {
        addRender(byType[r.type], r, rc->t);
        std::string inst = r.type + "#" + (r.hosts.empty() ? std::string("-") : std::to_string(r.hosts[0]));
        addRender(byInstance[inst], r, rc->t);
      }
    }

    // State (or context) held too high: one component's change rendered many components inside it,
    // and few of them changed anything on screen.
    std::unordered_set<std::string> explained;  // components whose renders a state-too-high finding explains
    for (auto *rc : rcs) {
      const auto &rs = rc->renders;
      for (size_t i = 0; i < rs.size(); i++) {
        const Render &o = rs[i];
        if (!(o.cause & (CState | CContext)) || (o.cause & CMount) || isLibraryComponent(o.type)) continue;
        // The app's own component: written by the app, or creating the app's components (a tab bar the
        // navigator renders) or what apps write themselves (a layout's Stack). A library's internal
        // provider (expo-router's RoutingQueueProvider, its navigator's Content) is none of these,
        // whatever its name: the app cannot move that state.
        if (!o.owner.empty() && (isLibraryComponent(o.owner) || isBuiltinComponent(o.owner))) {
          bool app = false;
          for (size_t j = 0; j < rs.size() && !app; j++) {
            const Render &c = rs[j];
            if (c.parent != int(i) || c.owner != o.type) continue;
            app = isPublicLibraryComponent(c.type) || (!isLibraryComponent(c.type) && !isBuiltinComponent(c.type));
          }
          if (!app) continue;
        }
        std::vector<size_t> under;
        for (size_t j = 0; j < rs.size(); j++) {
          if (j == i) continue;
          for (int p = rs[j].parent, guard = 0; p >= 0 && guard < 500; p = rs[size_t(p)].parent, guard++) {
            if (size_t(p) == i) {
              under.push_back(j);
              break;
            }
          }
        }
        int inside = int(under.size()), useful = 0;
        std::set<std::string> showing;
        for (size_t j : under) {
          // Its own views changed (not only a container around a view another component renders).
          const auto &seen = ownViews ? direct : changed;
          bool did = false;
          for (int h : rs[j].hosts) did = did || seen.count(h);
          for (int h : rs[j].own) did = did || seen.count(h);
          if (did) {
            useful++;
            showing.insert(rs[j].type);
          }
        }
        if (inside < kStateFanout || useful > inside * kStateUseful) continue;
        for (size_t j : under) explained.insert(rs[j].type);
        // Props it creates anew in each render (an inline array, object or function): memo cannot skip those.
        std::set<std::string> fresh;
        for (size_t j : under) {
          const Render &u = rs[j];
          if (!(u.cause & CProps) || u.owner != o.type) continue;
          std::set<std::string> ks;
          for (auto &k : u.keys) {
            if (k.size() > 2 && (k[0] == 'f' || k[0] == 'o')) ks.insert(k);
          }
          if (!ks.empty()) fresh.insert(u.type + "'s " + joinKeys(ks, 3));
        }
        Json ev = Json::object();
        ev.set("subject", Json::string(o.type));
        ev.set("rendered", Json::number(inside));
        ev.set("changedSomething", Json::number(useful));
        if (o.actualMs >= 0) ev.set("renderMsWithChildren", Json::number(r2(o.actualMs)));
        std::string what = (o.cause & CState) ? "state" : "context";
        push(finding("state-too-high", "warning",
                     o.type + "'s " + what + " change rendered " + std::to_string(inside) + " components inside it" +
                         (o.actualMs >= 0 ? " (" + fmt(o.actualMs) + " ms with them)" : std::string()) + " " + during(w.label) + ", and only " +
                         std::to_string(useful) + (showing.empty() ? std::string() : " (" + joinKeys(showing, 3) + ")") +
                         " changed what is shown: move the " + what + " down into the component that shows it, or memoize the others." +
                         (fresh.empty() ? std::string()
                                        : " Memoizing alone will not help: " + o.type + " creates " + joinKeys(fresh, 3) +
                                              " anew in each render; create them once first (outside the component, or with useMemo / useCallback)."),
                     std::move(ev)),
             wi);
      }
    }

    // A library component given a new object or function by an app component in each render: it
    // cannot tell it is the same, so it does its work again (screen options set again, which renders
    // the navigator once more; a gesture attached again). The app component is what can change.
    {
      std::map<std::string, std::pair<int, std::set<std::string>>> given;  // "owner|type" -> renders, keys
      for (auto *rc : rcs) {
        for (auto &r : rc->renders) {
          // Only what apps write themselves (the libraries' public components): internals hand each
          // other new objects all the time, and no app can change that.
          if (!isPublicLibraryComponent(r.type) || !(r.cause & CProps) || (r.cause & CMount) || r.keys.empty() || r.owner.empty()) continue;
          if (isLibraryComponent(r.owner) || isBuiltinComponent(r.owner)) continue;
          std::set<std::string> ks;
          for (auto &k : r.keys) {
            if (k.size() > 2 && (k[0] == 'f' || k[0] == 'o')) ks.insert(k);
          }
          if (ks.empty()) continue;
          auto &g = given[r.owner + "|" + r.type];
          g.first++;
          g.second.insert(ks.begin(), ks.end());
        }
      }
      for (auto &kv : given) {
        std::string owner = kv.first.substr(0, kv.first.find('|')), type = kv.first.substr(kv.first.find('|') + 1);
        Json ev = Json::object();
        ev.set("subject", Json::string(owner + " > " + type));
        ev.set("renders", Json::number(kv.second.first));
        ev.set("props", Json::string(joinKeys(kv.second.second)));
        // What a new identity costs, by the prop.
        std::set<std::string> plain;
        for (auto &k : kv.second.second) plain.insert(k.size() > 2 && k[1] == ':' ? k.substr(2) : k);
        std::string cost;
        if (plain.count("gesture")) cost = "the gesture is configured and attached to its view again";
        else if (plain.count("options") || plain.count("screenOptions")) cost = "the screen options are set again, which renders the navigator once more";
        else cost = type + " renders again, and whatever depends on " + std::string(plain.size() > 1 ? "those props" : "that prop") + " runs again";
        push(finding("unstable-prop", "info",
                     owner + " gives " + type + " a new " + joinKeys(kv.second.second) + " each time it renders (" + std::to_string(kv.second.first) +
                         " " + during(w.label) + "): " + type + " cannot tell it is the same, so " + cost + ". Create it once: outside the component, or with useMemo / useCallback.",
                     std::move(ev)),
             wi);
      }
    }

    // Instance rules.
    std::set<std::string> wastedDone, unstableDone, animationDone;
    for (auto &kv : byInstance) {
      const Agg &a = kv.second;
      size_t did = viewsChanged(a);
      bool onlyMounts = a.mounts == a.renders;
      // Rendered again and again and changed nothing on screen.
      if (isLibraryComponent(a.type)) continue;
      // A memoized component re-rendered by unstable props is the unstable-prop finding's (below).
      bool unstableReported = a.memo && a.unstableOnly >= kUnstableRenders;
      if (a.renders >= kWastedRenders && !onlyMounts && !a.hosts.empty() && did == 0 && !explained.count(a.type) && !unstableReported &&
          wastedDone.insert(a.type).second) {
        Json ev = Json::object();
        ev.set("subject", Json::string(a.type));
        ev.set("renders", Json::number(a.renders));
        ev.set("views", Json::number(double(a.hosts.size())));
        ev.set("viewsUpdated", Json::number(0));
        ev.set("causes", Json::string(causeText(a)));
        bool fromProps = a.causes.count(CParent) || a.unstableOnly;
        std::string stable = a.owner.empty() ? "" : "keep the props " + a.owner + " passes stable (useCallback / useMemo)";
        std::string fix = fromProps ? (a.memo ? (stable.empty() ? std::string("it is memoized already: find which prop changes") : "it is memoized already: " + stable)
                                              : "wrap it in React.memo" + std::string(stable.empty() ? "" : " and " + stable))
                                    : "find what changes in its " + std::string(a.causes.count(CContext) ? "context" : "state") + " without changing what it shows";
        push(finding("wasted-render", "warning",
                     "one " + a.type + " rendered " + std::to_string(a.renders) + " times " + during(w.label) + " and none of its " +
                         std::to_string(a.hosts.size()) + " views changed (" + causeText(a) + "): " + fix + ".",
                     std::move(ev)),
             wi);
      }
      // A memo component re-rendered only because a function / object prop got a new identity, and
      // nothing it shows changed (new data that changes nothing is the same waste).
      if (a.memo && !a.hosts.empty() && a.unstableOnly >= kUnstableRenders && did == 0 && unstableDone.insert(a.type).second) {
        Json ev = Json::object();
        ev.set("subject", Json::string(a.type));
        ev.set("renders", Json::number(a.unstableOnly));
        ev.set("props", Json::string(joinKeys(a.keys)));
        ev.set("viewsUpdated", Json::number(0));
        push(finding("unstable-prop", "warning",
                     "memo(" + a.type + ") re-rendered " + std::to_string(a.unstableOnly) + " times for new " + joinKeys(a.keys) +
                         (a.owner.empty() ? "" : " from " + a.owner) +
                         " and nothing it shows changed: create them with useCallback / useMemo (or move them out of the render).",
                     std::move(ev)),
             wi);
      }
      // One instance re-rendered from its own state in distinct commits on every frame: an
      // animation driven by setState.
      if (!a.hosts.empty() && int(a.stateCommits.size()) >= kFrameRenders && !animationDone.count(a.type)) {
        std::vector<double> t(a.stateCommits.begin(), a.stateCommits.end());
        int best = 0;
        for (size_t i = 0, j = 0; i < t.size(); i++) {
          while (t[i] - t[j] > 1000) j++;
          best = std::max(best, int(i - j + 1));
        }
        if (best >= kFrameRenders) {
          animationDone.insert(a.type);
          Json ev = Json::object();
          ev.set("subject", Json::string(a.type));
          ev.set("stateCommitsInOneSecond", Json::number(best));
          push(finding("animation-on-js", "warning",
                       "one " + a.type + " re-rendered from its own state " + std::to_string(best) + " times within a second (about every " +
                           std::to_string(int(1000 / best)) + " ms) " + during(w.label) +
                           ": state updated at animation speed runs the JS thread each time; drive the motion with Animated (native driver) or Reanimated, or update less often.",
                       std::move(ev)),
               wi);
        }
      }
    }

    // Rendered only because its parent did (the same props: React.memo would skip it), with
    // components inside it, and nothing it shows changed.
    {
      struct Memo { int renders = 0, inside = 0; std::set<int> views; std::string owner; std::set<std::string> kids; };
      std::map<std::string, Memo> memo;
      for (auto *rc : rcs) {
        const auto &rs = rc->renders;
        for (size_t i = 0; i < rs.size(); i++) {
          const Render &r = rs[i];
          if (r.cause != CParent || r.memo || r.hosts.empty() || isLibraryComponent(r.type) || explained.count(r.type) || wastedDone.count(r.type)) continue;
          bool did = false;
          for (int h : r.hosts) did = did || changed.count(h);
          if (did) continue;
          Memo &m = memo[r.type];
          m.renders++;
          m.views.insert(r.hosts.begin(), r.hosts.end());  // each view once, however often it rendered
          if (m.owner.empty()) m.owner = r.owner;
          for (size_t j = i + 1; j < rs.size(); j++) {
            for (int p = rs[j].parent, guard = 0; p >= 0 && guard < 500; p = rs[size_t(p)].parent, guard++) {
              if (size_t(p) == i) {
                m.inside++;
                m.kids.insert(rs[j].type);
                break;
              }
            }
          }
        }
      }
      for (auto &kv : memo) {
        const Memo &m = kv.second;
        if (m.renders < 2 || m.renders + m.inside < 6) continue;
        Json ev = Json::object();
        ev.set("subject", Json::string(kv.first));
        ev.set("renders", Json::number(m.renders));
        ev.set("inside", Json::number(m.inside));
        push(finding("memo-candidate", "info",
                     kv.first + " rendered " + std::to_string(m.renders) + " times " + during(w.label) + " with the same props, only because " +
                         (m.owner.empty() ? std::string("its parent") : m.owner) + " rendered" +
                         (m.inside ? ", with " + std::to_string(m.inside) + " components inside it (" + joinKeys(m.kids, 3) + ")" : std::string()) +
                         ", and none of its " + std::to_string(m.views.size()) + " views changed: React.memo(" + kv.first + ") would skip all of it.",
                     std::move(ev)),
             wi);
      }
    }

    // One context change that rendered many consumers, few of which changed anything.
    for (auto *rc : rcs) {
      int ctx = 0, useful = 0;
      std::set<std::string> names;
      for (auto &r : rc->renders) {
        if (!(r.cause & CContext) || (r.cause & CMount)) continue;
        ctx++;
        names.insert(r.type);
        for (int h : r.hosts) {
          if (changed.count(h)) {
            useful++;
            break;
          }
        }
      }
      if (ctx >= kContextConsumers && useful <= ctx * kContextUseful) {
        Json ev = Json::object();
        ev.set("consumers", Json::number(ctx));
        ev.set("changedSomething", Json::number(useful));
        ev.set("subject", Json::string(joinKeys(names, 5)));  // the same consumers again: said once, "seen in N interactions"
        push(finding("context-fan-out", "warning",
                     "one context change rendered " + std::to_string(ctx) + " consumers (" + joinKeys(names, 5) + ") and only " +
                         std::to_string(useful) + " changed anything: split the context, or select only what each consumer uses.",
                     std::move(ev)),
             wi);
        break;
      }
    }

    // Fabric commits: clones without effect, layout thrash, slow commits. A shared frame's findings
    // are the interaction's whose views it updated most.
    auto leads = [&](const Commit *c) {
      size_t i = size_t(c - s.commits.data());
      if (commitAlso[i] == kNoWindow) return true;
      size_t own = 0, other = 0;
      for (auto &m : c->mutations) (mine(c, m) ? own : other)++;
      return commitWindow[i] == wi ? own >= other : own > other;
    };
    std::map<double, int> perMount;
    // One finding per rule (and per kind of layout thrash) in an interaction: its worst commit, with
    // how many commits did the same (an animation does it on every frame).
    struct Worst {
      Json f;
      double key = -1;
      int n = 0;
    };
    std::map<std::string, Worst> worst;
    auto keep = [&](const std::string &slot, Json f, double key) {
      Worst &x = worst[slot];
      x.n++;
      if (key > x.key) {
        x.key = key;
        x.f = std::move(f);
      }
    };
    for (auto *c : counted) {
      if (!leads(c)) continue;
      bool creates = false;
      for (auto &m : c->mutations) creates = creates || m.type == 1;
      if (c->source == 1 && c->cloned >= kUselessClones && c->mutations.empty()) {
        Json ev = Json::object();
        ev.set("cloned", Json::number(double(c->cloned)));
        keep("clone-without-effect",
             finding("clone-without-effect", "info",
                     "a React commit " + during(w.label) + " cloned " + std::to_string(c->cloned) +
                         " existing shadow nodes and changed nothing on screen: a render that produced the same output (memoize the subtree).",
                     std::move(ev)),
             double(c->cloned));
      }
      if (c->affected >= kLayoutNodes && !creates) {
        // What started it: the views whose props this commit changed.
        std::unordered_set<int> propTags;
        std::map<std::string, int> propViews;
        for (auto &m : c->mutations) {
          if (m.type != 16 || !(m.what & 1) || !propTags.insert(m.tag).second) continue;
          propViews[viewName(m)]++;
        }
        // Animated: a native commit, or a React commit an animation wrapper started (Reanimated on Fabric).
        bool animated = c->source != 1 || commitKind[size_t(c - s.commits.data())] == Animation;
        std::vector<std::pair<int, std::string>> byCount;
        for (auto &kv : propViews) byCount.push_back({-kv.second, kv.first});
        std::sort(byCount.begin(), byCount.end());
        std::string listed;
        for (size_t i = 0; i < byCount.size() && i < 4; i++) listed += (i ? ", " : "") + byCount[i].second + " ×" + std::to_string(-byCount[i].first);
        if (byCount.size() > 4) listed += ", …";
        Json ev = Json::object();
        ev.set("layoutNodes", Json::number(double(c->affected)));
        ev.set("propsChanged", Json::number(double(propTags.size())));
        if (animated) ev.set("fromAnimation", Json::boolean(true));
        // The same views thrashing in several interactions are one finding (merged below).
        if (!byCount.empty()) ev.set("subject", Json::string(byCount[0].second + (animated ? " (animated)" : "")));
        std::string why;
        if (propTags.empty()) why = "a size change high in the tree (text, images or a container without a fixed size).";
        else if (animated)
          why = "an animation changed the props of " + std::to_string(propTags.size()) + " views (" + listed +
                ") in it: animating a size or position that takes part in layout (width, height, margin, padding, flex, top / left) lays the tree out again on every frame; animate a transform (scaleX, translateX) instead.";
        else
          why = "React changed the props of " + std::to_string(propTags.size()) + " views (" + listed +
                ") in it, and their new size moved the layout around them (text, images, or a container without a fixed size).";
        keep(std::string("layout-thrash") + (animated ? "/animated" : "/react"),
             finding("layout-thrash", "info", "one commit " + during(w.label) + " laid out " + std::to_string(c->affected) + " existing nodes again: " + why,
                     std::move(ev)),
             double(c->affected));
      }
      if (c->mutations.empty()) continue;
      if (c->source == 1 && c->mountT >= 0) perMount[c->mountT]++;
      double mount = c->mountT >= 0 ? std::max(0.0, c->mountT - c->t1 - c->toolMs) : 0;
      double total = (c->t1 - c->t0) + mount;
      if (c->source == 1 && total > kSlowToScreenMs) {
        Json ev = Json::object();
        ev.set("commitMs", Json::number(r2(c->t1 - c->t0)));
        if (c->mountT >= 0) ev.set("untilMountMs", Json::number(r2(mount)));
        if (c->toolMs > 0) ev.set("uitqMs", Json::number(r2(c->toolMs)));
        // Commit to screen, not frame time: the wait until the mount includes the rest of the JS task
        // after React committed (layout effects, other updates) and the UI thread's queue.
        keep("slow-commit", finding("slow-commit", total > 100 ? "warning" : "info",
                     "a commit " + during(w.label) + " reached the screen " + fmt(total) + " ms after React started committing it (commit " +
                         fmt(c->t1 - c->t0) + " ms, then " + fmt(mount) + " ms until the mount: the JS work after the commit, layout effects, or a busy UI thread; uitq's own time left out). " +
                         std::to_string(c->mutations.size()) + " mutations, " + std::to_string(c->affected) + " layout nodes. A trace (uitq trace) shows whether frames dropped.",
                     std::move(ev)),
             total);
      }
    }
    for (auto &kv : worst) {
      Json f = std::move(kv.second.f);
      if (kv.second.n > 1) {
        f.set("message", Json::string(f.get("message")->s + " The worst of " + std::to_string(kv.second.n) + " such commits " + during(w.label) + "."));
        if (Json *ev = const_cast<Json *>(f.get("evidence"))) ev->set("commits", Json::number(kv.second.n));
      }
      push(std::move(f), wi);
    }
    for (auto &kv : perMount) {
      if (kv.second >= 2) {
        Json ev = Json::object();
        ev.set("commits", Json::number(kv.second));
        push(finding("commits-before-mount", "info",
                     std::to_string(kv.second) + " React commits reached the screen in one mount " + during(w.label) +
                         ": a render followed at once by another (onLayout or an effect that sets state).",
                     std::move(ev)),
             wi);
        break;
      }
    }
    // Views created and deleted again in one interaction: a remount, or flattening flapping.
    {
      std::unordered_map<int, uint8_t> seen, first;
      std::unordered_map<int, std::string> names;
      for (auto *c : commits) {
        for (auto &m : c->mutations) {
          if (m.type == 1 || m.type == 2) {
            seen[m.tag] |= m.type;
            first.emplace(m.tag, m.type);
            names[m.tag] = m.component;
          }
        }
      }
      int flapping = 0, shortLived = 0;
      std::set<std::string> which;
      for (auto &kv : seen) {
        if (kv.second == 3) {
          flapping++;
          shortLived += first[kv.first] == 1;
          which.insert(names[kv.first]);
        }
      }
      // Views created here and destroyed by a commit that mostly destroyed views older than them
      // (a screen leaving) were added to a screen on its way out, not swapped for content.
      int leaving = 0;
      for (auto *c : commits) {
        int briefGone = 0, oldGone = 0, made = 0;
        for (auto &m : c->mutations) {
          if (m.type == 1) made++;
          if (m.type != 2) continue;
          auto f = first.find(m.tag);
          if (f != first.end() && f->second == 1) briefGone++;
          else oldGone++;
        }
        if (briefGone && oldGone >= 10 && made * 4 <= oldGone) leaving += briefGone;
      }
      if (flapping >= 3 && !w.hard) {  // a new runtime reuses the old one's view tags
        Json ev = Json::object();
        ev.set("views", Json::number(flapping));
        ev.set("shownBriefly", Json::number(shortLived));
        std::string why = leaving * 2 > shortLived && shortLived * 2 > flapping
                              ? ": they were added to a screen that was already leaving and went with it: work started on that screen (a timer, a request, an effect) finished after it began to close. Cancel it in the effect's cleanup, or skip it when the screen loses focus."
                          : shortLived * 2 > flapping
                              ? ": shown only briefly, like a loading placeholder replaced by the content. What both show (a header, a title) is built twice: render it once, outside the condition."
                              : ": views that were there already were destroyed and created again: a remount (a changing key, or a different component type at the same place) or a prop that toggles view flattening (opacity, a handler, overflow).";
        push(finding("views-recreated", "info",
                     std::to_string(flapping) + " native views (" + joinKeys(which, 4) + ") were created and destroyed again " + during(w.label) + why,
                     std::move(ev)),
             wi);
      }
    }

    // An animation still running after it stopped visibly moving: its last frames each moved its
    // views by less than a fraction of a point (a spring settling to a threshold far below a pixel).
    {
      std::unordered_map<int, std::vector<std::pair<double, float>>> byView;  // a view's updates in frames: when, how far
      std::vector<const Commit *> frames;
      for (auto *c : counted) {
        if (c->source == 1 && commitKind[size_t(c - s.commits.data())] != Animation) continue;
        frames.push_back(c);
        for (auto &m : c->mutations) {
          if (m.type == 16 && mine(c, m)) byView[m.tag].push_back({c->t0, m.move});
        }
      }
      // Where each view's tail starts: after its last update that moved it visibly. Changes not
      // measured (a radius, a color, a text style driven by the same spring) ride along: they are
      // left out of the sums, and a view counts only with measured moves in its tail.
      std::unordered_map<int, double> tailFrom;
      for (auto &kv : byView) {
        auto &u = kv.second;
        std::sort(u.begin(), u.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        // The trailing updates in which every quarter second moved it less than half a point in
        // all: below what anyone sees, whatever the refresh rate (a spring settling under its rest
        // threshold). Steady slow motion, an ease-out and a slowing bar travel more and are seen.
        size_t i = u.size();
        while (i > 0) {
          const auto &p = u[i - 1];
          if (p.second >= kTailMove) break;
          double sum = 0;
          for (size_t j = i - 1; j < u.size() && u[j].first - p.first < kTailWindowMs; j++) sum += std::max(0.0f, u[j].second);
          if (sum >= kTailTravel) break;
          i--;
        }
        bool measured = false;
        for (size_t j = i; j < u.size(); j++) measured = measured || u[j].second >= 0;
        // A tail follows visible motion: a view that never moved visibly here (updated with no
        // measured move, while something unmeasured moved it: a scroll bounce, a scale) has none.
        if (i == 0 || i == u.size() || !measured) continue;
        while (i < u.size() && u[i].second < 0) i++;  // it starts with a measured step
        // Motion slower than 2 pt/s for many seconds (a progress bar over a minute, a slow zoom)
        // passes the windows but is seen over time: a tail moves little in all, or fades.
        double travel = 0, head = 0, end = 0;
        for (size_t j = i; j < u.size(); j++) {
          float d = std::max(0.0f, u[j].second);
          travel += d;
          if (u[j].first - u[i].first < kTailWindowMs) head += d;
          if (u.back().first - u[j].first < kTailWindowMs) end += d;
        }
        if (travel > kTailTravelAll && end >= head * 0.5) continue;
        tailFrom[kv.first] = u[i].first;
      }
      // The longest run of tail-only frames (a pause longer than kTailGapMs ends a run: two small
      // animations seconds apart are not one tail).
      size_t tail = 0, run = 0;
      double from = 1e18, to = -1e18, runFrom = 0, last = -1e18;
      std::map<std::string, int> names, runNames;
      for (auto *c : frames) {
        // Tail moves only, with at least one measured. Unmeasured updates ride along when they are a
        // tail view's own (its radius) or not a View (a label's text style); another View changing
        // unmeasured (fading in) may be seen, and ends it.
        bool only = true, moved = false;
        for (auto &m : c->mutations) {
          if (!mine(c, m)) continue;
          auto it = tailFrom.find(m.tag);
          if (m.type == 16 && it != tailFrom.end() && c->t0 >= it->second) moved = moved || m.move >= 0;
          else if (m.type != 16 || m.move >= 0 || m.component == "View") only = false;
        }
        only = only && moved;
        if (!only) continue;
        if (c->t0 - last > kTailGapMs) {
          run = 0;
          runFrom = c->t0;
          runNames.clear();
        }
        last = c->t0;
        run++;
        for (auto &m : c->mutations) {
          if (!mine(c, m) || m.move < 0) continue;
          runNames[viewName(m)] |= 1;
        }
        if (c->t0 - runFrom > to - from || (c->t0 - runFrom == to - from && run > tail)) {
          tail = run;
          from = runFrom;
          to = c->t0;
          names = runNames;
        }
      }
      if (tail >= kTailFrames && to - from >= kTailMs) {
        std::set<std::string> which;
        for (auto &kv : names) which.insert(kv.first);
        Json ev = Json::object();
        ev.set("subject", Json::string(*which.begin()));
        ev.set("frames", Json::number(double(tail)));
        ev.set("tailMs", Json::number(r2(to - from)));
        push(finding("animation-tail", "info",
                     during(w.label) + ", an animation went on for " + fmt(to - from) + " ms (" + std::to_string(tail) +
                         " frames) after it stopped visibly moving: it moved " + joinKeys(which, 3) + " by less than half a point in any quarter of a second, at the cost of a frame of work each time. Typically a spring settling far below a pixel: end it sooner with a higher rest threshold (Reanimated 4: energyThreshold; earlier: restDisplacementThreshold, restSpeedThreshold), more damping, or overshootClamping. Or an easing curve's long flat end: shorten it.",
                     std::move(ev)),
             wi);
      }
    }

    // The listing, by name.
    std::vector<const Agg *> ranked;
    for (auto &kv : byType) ranked.push_back(&kv.second);
    std::sort(ranked.begin(), ranked.end(), [](const Agg *a, const Agg *b) { return a->renders != b->renders ? a->renders > b->renders : a->type < b->type; });
    Json comps = Json::array();
    for (auto *a : ranked) {
      if (comps.a.size() >= 30) break;
      Json c = Json::object();
      c.set("type", Json::string(a->type));
      if (!a->owner.empty()) c.set("owner", Json::string(a->owner));
      c.set("renders", Json::number(a->renders));
      Json causes = Json::object();
      for (auto &kv : a->causes) causes.set(causeName(kv.first), Json::number(kv.second));
      c.set("causes", std::move(causes));
      if (!a->keys.empty()) c.set("changedProps", Json::string(joinKeys(a->keys)));
      c.set("views", Json::number(double(a->hosts.size())));
      c.set("viewsUpdated", Json::number(double(viewsChanged(*a))));
      if (a->hasActual) c.set("renderMs", Json::number(r2(a->actualMs)));  // with its children (React's actualDuration)
      if (a->hasSelf) c.set("selfMs", Json::number(r2(a->selfMs)));
      comps.push(std::move(c));
    }

    Json iv = Json::object();
    iv.set("label", Json::string(w.label));
    iv.set("startMs", Json::number(r2(w.t0 - s.start)));
    iv.set("durationMs", Json::number(r2(w.t1 - w.t0)));
    iv.set("commits", Json::number(double(counted.size())));
    if (sharedCommits) iv.set("sharedCommits", Json::number(double(sharedCommits)));  // frames that also carry another interaction's animation
    iv.set("reactCommits", Json::number(double(react)));
    size_t renders = 0;
    for (auto *rc : rcs) renders += rc->renders.size();
    iv.set("renders", Json::number(double(renders)));
    Json mc = Json::object();
    for (auto &kv : mutationCounts) mc.set(kv.first, Json::number(kv.second));
    iv.set("mutations", std::move(mc));
    if (lastScreen >= 0 && w.label != "before the first action") iv.set("screenDoneMs", Json::number(r2(lastScreen - w.t0)));
    iv.set("maxCommitMs", Json::number(r2(maxCommit)));
    iv.set("maxMountMs", Json::number(r2(maxMount)));
    iv.set("recordingMs", Json::number(r2(walkMs)));  // what recording the renders cost on the JS thread
    if (blockedIn[wi].count) {
      iv.set("jsBlockedMs", Json::number(r2(blockedIn[wi].ms)));
      iv.set("jsLongTasks", Json::number(blockedIn[wi].count));
    }
    iv.set("components", std::move(comps));
    interactions.push(std::move(iv));
  }
  out.set("commits", Json::number(double(s.commits.size())));
  out.set("reactCommits", Json::number(double(reactCommits)));
  out.set("renders", Json::number(double(totalRenders)));
  out.set("interactions", std::move(interactions));

  // The same finding about the same component in several interactions: said once, with the count of
  // interactions it was seen in.
  Json merged = Json::array();
  std::map<std::string, size_t> at;
  std::vector<std::set<size_t>> seenIn;
  for (size_t k = 0; k < findings.a.size(); k++) {
    Json &f = findings.a[k];
    const Json *ev = f.get("evidence");
    const Json *subj = ev ? ev->get("subject") : nullptr;
    std::string key = (f.get("rule") ? f.get("rule")->s : "") + "|" + (subj && subj->isStr() ? subj->s : "#" + std::to_string(k));
    auto it = at.find(key);
    auto launch = [&](size_t w) { return windows[w].label == "before the first action"; };
    if (it == at.end()) {
      at[key] = merged.a.size();
      merged.push(f);
      seenIn.push_back({findingWindow[k]});
    } else {
      // Said with an action's example rather than the app's launch.
      if (launch(*seenIn[it->second].begin()) && seenIn[it->second].size() == 1 && !launch(findingWindow[k])) merged.a[it->second] = f;
      seenIn[it->second].insert(findingWindow[k]);
    }
  }
  for (size_t k = 0; k < merged.a.size(); k++) {
    Json &g = merged.a[k];
    g.set("interactions", Json::number(double(seenIn[k].size())));
    if (seenIn[k].size() > 1) g.set("message", Json::string(g.get("message")->s + " Seen in " + std::to_string(seenIn[k].size()) + " interactions."));
  }
  out.set("findings", std::move(merged));
  return out;
}

} // namespace uitq::perf
