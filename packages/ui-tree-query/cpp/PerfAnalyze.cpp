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
      windows.push_back({marks[i].what, marks[i].t, i + 1 < marks.size() ? marks[i + 1].t : stop, marks[i].id == 0 && marks[i].what.rfind("app re", 0) == 0});
    }
  }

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
  std::sort(evs.begin(), evs.end(), [](const Ev &a, const Ev &b) { return a.t < b.t; });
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
    for (size_t j = k + 1; j < evs.size() && evs[j].t - e.t < 500; j++) {
      if (evs[j].commit) {
        if (s.commits[evs[j].index].source == 1) break;
        continue;
      }
      const RenderCommit &rc = s.renders[evs[j].index];
      if (rc.surface >= 0 && rc.surface != c.surface) continue;
      Kind rk = renderKind(rc);
      if (rk != None) kind = rk;
      break;
    }
    kinds[k] = kind;
  }
  std::vector<Kind> commitKind(s.commits.size(), Own);
  for (size_t k = 0; k < evs.size(); k++) {
    if (evs[k].commit) commitKind[evs[k].index] = kinds[k];
  }
  std::vector<size_t> commitWindow(s.commits.size()), renderWindow(s.renders.size());
  {
    // Animation commits (native frames, or React commits an animation wrapper started) continue an
    // earlier interaction while its animation is running: within 50 ms of the last such commit,
    // which was within 50 ms of the one before. Started after the mark, a lone one (an animation's
    // late push of its final values) is still the earlier interaction's, but a new run of them (three
    // or more within 100 ms: a gesture driving an animation) is the new action's own. A render record
    // belongs where the React commit just before it went.
    auto frameLike = [&](size_t j) { return evs[j].commit && (kinds[j] == Frame || kinds[j] == Animation); };
    auto runAhead = [&](size_t k) {
      int n = 1;
      for (size_t j = k + 1; j < evs.size() && evs[j].t - evs[k].t < 100; j++) n += evs[j].commit && kinds[j] == kinds[k];  // the same kind of commits
      return n >= 3;
    };
    double prevT = -1e18, lastFrameT = -1e18, frameBeforeT = -1e18, lastReactT = -1e18;
    size_t cur = 0, lastReactAt = 0;
    // The views the current interaction's animation commits updated, and when: a running animation
    // keeps updating the same views; another action's animation running at the same time does not.
    std::unordered_map<int, double> animated, before;  // the current interaction's, the one before's
    size_t beforeAt = 0;
    double beforeLastT = -1e18, beforePrevT = -1e18;  // its last two animation commits
    auto touches = [](const std::unordered_map<int, double> &views, const Commit &c, double t) {
      for (auto &m : c.mutations) {
        auto it = views.find(m.tag);
        if (it != views.end() && t - it->second < 200) return true;
      }
      return false;
    };
    auto sameViews = [&](const Commit &c, double t) {
      if (animated.empty() || c.mutations.empty()) return true;  // nothing to compare with
      return touches(animated, c, t);
    };
    for (size_t k = 0; k < evs.size(); k++) {
      const Ev &e = evs[k];
      Kind kind = kinds[k];
      size_t w = timeWindow(e.t);
      size_t at = cur;
      if (!e.commit && e.t - lastReactT < 50) {
        at = lastReactAt;
      } else if (w == cur && cur > 0 && frameLike(k) && beforeAt < cur && e.t - beforeLastT < 50 && beforeLastT - beforePrevT < 50 &&
                 touches(before, s.commits[e.index], e.t) && !touches(animated, s.commits[e.index], e.t)) {
        at = beforeAt;  // the earlier interaction's animation, still running beside the new action's
      } else if (w > cur) {
        bool hard = false;
        for (size_t i = cur + 1; i <= w; i++) hard = hard || windows[i].hard;
        bool running = e.t - lastFrameT < 50 && lastFrameT - frameBeforeT < 50;
        bool continues = false;
        if (!hard) {
          if (kind == Frame) continues = running && sameViews(s.commits[e.index], e.t);
          else if (kind == Animation) continues = (running && sameViews(s.commits[e.index], e.t)) || !runAhead(k);
          else if (kind == None) continues = e.t - prevT < 50;
        }
        if (!continues) {
          at = w;
          if (kind != None && cur != w) {
            before = std::move(animated);
            beforeAt = cur;
            beforeLastT = lastFrameT;
            beforePrevT = frameBeforeT;
            lastFrameT = frameBeforeT = -1e18;
            animated.clear();
            cur = w;
          }
        }
      }
      (e.commit ? commitWindow : renderWindow)[e.index] = at;
      if (kind != None) prevT = e.t;
      if (frameLike(k)) {
        // A running animation is a run of the same interaction's frames: another one's frames in
        // between do not keep it going.
        if (at == cur) {
          frameBeforeT = lastFrameT;
          lastFrameT = e.t;
        }
        for (auto &m : s.commits[e.index].mutations) (at == cur ? animated : before)[m.tag] = e.t;
        if (at != cur && at == beforeAt) {
          beforePrevT = beforeLastT;
          beforeLastT = e.t;
        }
      }
      if (e.commit && s.commits[e.index].source == 1) {
        lastReactT = e.t;
        lastReactAt = at;
      }
    }
  }

  // The component around each host view React reported (an app component over a library one).
  std::unordered_map<int, std::string> hostOwner;
  for (auto &rc : s.renders) {
    for (auto &r : rc.renders) {
      for (int h : r.hosts) {
        auto it = hostOwner.find(h);
        if (it == hostOwner.end() || (isLibraryComponent(it->second) && !isLibraryComponent(r.type))) hostOwner[h] = r.type;
      }
    }
  }

  for (size_t wi = 0; wi < windows.size(); wi++) {
    const Window &w = windows[wi];
    std::vector<const Commit *> commits;
    for (size_t i = 0; i < s.commits.size(); i++) {
      if (commitWindow[i] == wi) commits.push_back(&s.commits[i]);
    }
    std::vector<const RenderCommit *> rcs;
    for (size_t i = 0; i < s.renders.size(); i++) {
      if (renderWindow[i] == wi) rcs.push_back(&s.renders[i]);
    }
    size_t windowRenders = 0;
    for (auto *rc : rcs) windowRenders += rc->renders.size();
    if (commits.empty() && windowRenders == 0 && w.label == "before the first action") continue;

    std::unordered_set<int> changed;  // views whose content changed, or with such a view inside them
    std::map<std::string, int> mutationCounts;
    size_t react = 0;
    double maxCommit = 0, maxMount = 0, lastScreen = -1, walkMs = 0;
    for (auto *c : commits) {
      react += c->source == 1;
      for (auto &m : c->mutations) mutationCounts[mutationName(m.type)]++;
      // What a component "changed": its content (a view created, removed or given new props or
      // state, or anything inside it), not a layout shift caused elsewhere (Android reports many).
      for (auto &m : c->mutations) {
        if (!(m.type == 16 && m.what == 2)) changed.insert(m.tag);
      }
      for (int t : c->touchedContent.empty() && !c->touched.empty() ? c->touched : c->touchedContent) changed.insert(t);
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
          bool did = false;
          for (int h : rs[j].hosts) did = did || changed.count(h);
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
                         (o.actualMs >= 0 ? " (" + fmt(o.actualMs) + " ms with them)" : std::string()) + " during " + w.label + ", and only " +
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
          static const std::set<std::string> kPublic = {"StackScreen", "Screen", "TabsScreen", "DrawerScreen", "GestureDetector", "Stack",
                                                        "Tabs", "Drawer", "Slot", "NavigationContainer", "Link", "Redirect"};
          if (!kPublic.count(r.type) || !(r.cause & CProps) || (r.cause & CMount) || r.keys.empty() || r.owner.empty()) continue;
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
                         " during " + w.label + "): " + type + " cannot tell it is the same, so " + cost + ". Create it once: outside the component, or with useMemo / useCallback.",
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
      if (a.renders >= kWastedRenders && !onlyMounts && !a.hosts.empty() && did == 0 && !explained.count(a.type) && wastedDone.insert(a.type).second) {
        Json ev = Json::object();
        ev.set("subject", Json::string(a.type));
        ev.set("renders", Json::number(a.renders));
        ev.set("views", Json::number(double(a.hosts.size())));
        ev.set("viewsUpdated", Json::number(0));
        ev.set("causes", Json::string(causeText(a)));
        bool fromProps = a.causes.count(CParent) || a.unstableOnly;
        std::string fix = fromProps ? "wrap it in React.memo" + std::string(a.owner.empty() ? "" : " and keep the props " + a.owner + " passes stable (useCallback / useMemo)")
                                    : "find what changes in its " + std::string(a.causes.count(CContext) ? "context" : "state") + " without changing what it shows";
        push(finding("wasted-render", "warning",
                     "one " + a.type + " rendered " + std::to_string(a.renders) + " times during " + w.label + " and none of its " +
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
                           std::to_string(int(1000 / best)) + " ms) during " + w.label +
                           ": state updated at animation speed runs the JS thread each time; drive the motion with Animated (native driver) or Reanimated, or update less often.",
                       std::move(ev)),
               wi);
        }
      }
    }

    // Rendered only because its parent did (the same props: React.memo would skip it), with
    // components inside it, and nothing it shows changed.
    {
      struct Memo { int renders = 0, inside = 0; size_t views = 0; std::string owner; std::set<std::string> kids; };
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
          m.views += r.hosts.size();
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
                     kv.first + " rendered " + std::to_string(m.renders) + " times during " + w.label + " with the same props, only because " +
                         (m.owner.empty() ? std::string("its parent") : m.owner) + " rendered" +
                         (m.inside ? ", with " + std::to_string(m.inside) + " components inside it (" + joinKeys(m.kids, 3) + ")" : std::string()) +
                         ", and none of its " + std::to_string(m.views) + " views changed: React.memo(" + kv.first + ") would skip all of it.",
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
        push(finding("context-fan-out", "warning",
                     "one context change rendered " + std::to_string(ctx) + " consumers (" + joinKeys(names, 5) + ") and only " +
                         std::to_string(useful) + " changed anything: split the context, or select only what each consumer uses.",
                     std::move(ev)),
             wi);
        break;
      }
    }

    // Fabric commits: clones without effect, layout thrash, slow commits.
    std::map<double, int> perMount;
    for (auto *c : commits) {
      bool creates = false;
      for (auto &m : c->mutations) creates = creates || m.type == 1;
      if (c->source == 1 && c->cloned >= kUselessClones && c->mutations.empty()) {
        Json ev = Json::object();
        ev.set("cloned", Json::number(double(c->cloned)));
        push(finding("clone-without-effect", "info",
                     "a React commit during " + w.label + " cloned " + std::to_string(c->cloned) +
                         " existing shadow nodes and changed nothing on screen: a render that produced the same output (memoize the subtree).",
                     std::move(ev)),
             wi);
      }
      if (c->affected >= kLayoutNodes && !creates) {
        // What started it: the views whose props this commit changed.
        std::unordered_set<int> propTags;
        std::map<std::string, int> propViews;
        for (auto &m : c->mutations) {
          if (m.type != 16 || !(m.what & 1) || !propTags.insert(m.tag).second) continue;
          auto ho = hostOwner.find(m.tag);
          propViews[ho != hostOwner.end() ? ho->second + "'s " + m.component : m.component]++;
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
        std::string why;
        if (propTags.empty()) why = "a size change high in the tree (text, images or a container without a fixed size).";
        else if (animated)
          why = "an animation changed the props of " + std::to_string(propTags.size()) + " views (" + listed +
                ") in it: animating a size or position that takes part in layout (width, height, margin, padding, flex, top / left) lays the tree out again on every frame; animate a transform (scaleX, translateX) instead.";
        else
          why = "React changed the props of " + std::to_string(propTags.size()) + " views (" + listed +
                ") in it, and their new size moved the layout around them (text, images, or a container without a fixed size).";
        push(finding("layout-thrash", "info",
                     "one commit during " + w.label + " laid out " + std::to_string(c->affected) + " existing nodes again: " + why,
                     std::move(ev)),
             wi);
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
        push(finding("slow-commit", total > 100 ? "warning" : "info",
                     "a commit during " + w.label + " reached the screen " + fmt(total) + " ms after React started committing it (commit " +
                         fmt(c->t1 - c->t0) + " ms, then " + fmt(mount) + " ms until the mount: the JS work after the commit, layout effects, or a busy UI thread; uitq's own time left out). " +
                         std::to_string(c->mutations.size()) + " mutations, " + std::to_string(c->affected) + " layout nodes. A trace (uitq trace) shows whether frames dropped.",
                     std::move(ev)),
             wi);
      }
    }
    for (auto &kv : perMount) {
      if (kv.second >= 2) {
        Json ev = Json::object();
        ev.set("commits", Json::number(kv.second));
        push(finding("commits-before-mount", "info",
                     std::to_string(kv.second) + " React commits reached the screen in one mount during " + w.label +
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
                     std::to_string(flapping) + " native views (" + joinKeys(which, 4) + ") were created and destroyed again during " + w.label + why,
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
    iv.set("commits", Json::number(double(commits.size())));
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
    if (it == at.end()) {
      at[key] = merged.a.size();
      merged.push(f);
      seenIn.push_back({findingWindow[k]});
    } else {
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
