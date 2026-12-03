#include "UiTreeQueryCore.h"
#include "Glob.hpp"
#include "Json.hpp"
#include "Layers.hpp"
#include "Perf.hpp"
#include "Query.hpp"
namespace layers = uitq::layers;
#include "Styles.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <unordered_set>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <optional>
#include <unordered_map>
#include <unordered_set>

using uitq::Json;

namespace {

constexpr int kRoot = 3;
constexpr int kHost = 5;
constexpr int kText = 6;
constexpr double kEps = 0.5;
constexpr int kMaxTreeDepth = 400;

double num(const Json *j, double def = 0) { return j && j->isNum() ? j->n : def; }

// Where a Gesture Handler handler takes touches: its view's rect `b` changed by its hitSlop
// ({left, top, right, bottom} widen, negative shrinks; width / height fix the size), as
// react-native-gesture-handler computes it on both platforms.
uitq::layers::Box slopRect(const uitq::layers::Box &b, const Json &hs) {
  auto edge = [&](const char *k) { auto v = hs.get(k); return v && v->isNum() ? std::optional<double>(v->n) : std::nullopt; };
  auto l = edge("left"), t = edge("top"), r = edge("right"), bo = edge("bottom"), w = edge("width"), h = edge("height");
  double x0 = b.x - l.value_or(0), y0 = b.y - t.value_or(0), x1 = b.x + b.w + r.value_or(0), y1 = b.y + b.h + bo.value_or(0);
  if (w) {
    if (!l) x0 = x1 - *w;
    else if (!r) x1 = x0 + *w;
  }
  if (h) {
    if (!t) y0 = y1 - *h;
    else if (!bo) y1 = y0 + *h;
  }
  return {x0, y0, std::max(0.0, x1 - x0), std::max(0.0, y1 - y0)};
}

// Integers arrive as JSON doubles from untrusted producers; only whole, finite values within
// the exactly-representable range are accepted, so the cast below can never overflow.
std::optional<long long> asInt(const Json *j) {
  if (!j || !j->isNum() || !std::isfinite(j->n) || std::floor(j->n) != j->n) return std::nullopt;
  if (std::fabs(j->n) > 9007199254740992.0) return std::nullopt;
  return static_cast<long long>(j->n);
}

const std::string *str(const Json *j) { return j && j->isStr() ? &j->s : nullptr; }

bool truthy(const Json *j) { return j && j->t == Json::T::Bool && j->b; }

double round1(double v) { return std::round(v * 10) / 10; }

std::string fmtNum(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%g", std::round(v * 1000) / 1000);
  return b;
}

/// Length in UTF-16 code units (what NSString and Java strings index by) of UTF-8 text.
size_t utf16Length(const std::string &s) {
  size_t n = 0;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = (unsigned char)s[i];
    size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
    n += len == 4 ? 2 : 1;
    i += len;
  }
  return n;
}

bool isTextHost(const std::string *type) {
  if (!type || type->find("TextInput") != std::string::npos) return false;
  return *type == "RCTText" || *type == "RCTVirtualText" ||
         (type->size() >= 4 && type->compare(type->size() - 4, 4, "Text") == 0);
}

struct Rect {
  double x = 0, y = 0, w = 0, h = 0;

  double right() const { return x + w; }
  double bottom() const { return y + h; }
  double area() const { return w * h; }

  static std::optional<Rect> from(const Json *j) {
    if (!j) return std::nullopt;
    if (j->isObj()) return Rect{num(j->get("x")), num(j->get("y")), num(j->get("w")), num(j->get("h"))};
    if (j->isArr() && j->a.size() == 4) return Rect{num(&j->a[0]), num(&j->a[1]), num(&j->a[2]), num(&j->a[3])};
    return std::nullopt;
  }

  Rect offset(double dx, double dy) const { return {x + dx, y + dy, w, h}; }

  Rect unite(const Rect &o) const {
    double l = std::min(x, o.x), t = std::min(y, o.y);
    return {l, t, std::max(right(), o.right()) - l, std::max(bottom(), o.bottom()) - t};
  }

  Json json() const {
    Json j = Json::object();
    j.set("x", Json::number(round1(x)));
    j.set("y", Json::number(round1(y)));
    j.set("w", Json::number(round1(w)));
    j.set("h", Json::number(round1(h)));
    return j;
  }
};

const Json *at(const Json &j, const char *a, const char *b) {
  auto x = j.get(a);
  return x ? x->get(b) : nullptr;
}

Json size(double w, double h) {
  Json j = Json::object();
  j.set("w", Json::number(round1(w)));
  j.set("h", Json::number(round1(h)));
  return j;
}

void flattenStyle(const Json *s, Json &out) {
  if (!s) return;
  if (s->isArr()) {
    for (auto &x : s->a) flattenStyle(&x, out);
  } else if (s->isObj()) {
    for (auto &kv : s->o) out.set(kv.first, kv.second);
  }
}

bool isHidden(const Json &n) { return truthy(n.get("hidden")) || num(n.get("alpha"), 1) < 0.01; }

struct NativeIndex {
  std::unordered_map<long long, const Json *> byTag;
  // Every native view that claims a tag: an app's own native view can carry an id or tag that
  // equals a React tag (Android generateViewId, iOS view.tag), so a tag may have several.
  std::unordered_map<long long, std::vector<const Json *>> candidates;
  std::vector<const Json *> withTestID;  // native views carrying a test id, in tree order
  // The window each native view is in (screen coordinates): what "off screen" is judged against
  // (an iPad split-view app's window is narrower than the screen).
  std::unordered_map<const Json *, Rect> windowOf;
  std::optional<Rect> currentWindow;

  void index(const Json &node) {
    if (currentWindow) windowOf.emplace(&node, *currentWindow);
    if (auto t = asInt(node.get("tag"))) {
      auto &c = candidates[*t];
      c.push_back(&node);
      if (c.size() == 1) byTag[*t] = &node;
    }
    if (auto id = str(node.get("testID")); id && !id->empty()) withTestID.push_back(&node);
    if (auto kids = node.get("children"); kids && kids->isArr()) {
      for (auto &c : kids->a) index(c);
    }
  }
};

double overlap(const Rect &a, const Rect &b) {
  double w = std::min(a.right(), b.right()) - std::max(a.x, b.x);
  double h = std::min(a.bottom(), b.bottom()) - std::max(a.y, b.y);
  return w > 0 && h > 0 ? w * h : 0;
}

// "keyboard": on screen, but every visible point is behind the on-screen keyboard (screen coordinates).
std::string statusOf(const Json *n, bool hasTag, const std::optional<Rect> &keyboard = std::nullopt, const Json *rn = nullptr) {
  if (!n) {
    if (rn && truthy(rn->get("clippedAway"))) return "offscreen";
    return !hasTag || (rn && truthy(rn->get("mounting"))) ? "not-mounted" : rn && truthy(rn->get("detached")) ? "detached" : "flattened";
  }
  if (truthy(n->get("hidden"))) return "hidden";
  // Transparent, or inside a transparent ancestor (a screen fading in): not drawn, though in view.
  // Android still delivers touches to it and keeps its visible rect ("invisible": a finger there
  // presses it); iOS hit testing skips it and gives it no visible rect.
  if (num(n->get("alpha"), 1) < 0.01 || num(n->get("effectiveAlpha"), 1) < 0.01) {
    auto sv = Rect::from(n->get("screenVisibleRect"));
    return sv && sv->area() > 0 ? "invisible" : "hidden";
  }
  // No area to touch or see, wherever it is (scaled to 0, a 0x0 box, turned edge-on with rotateY):
  // scrolling would not help, so it is not "offscreen". Less than a third of a pixel on a 3x screen.
  if (auto sf = Rect::from(n->get("screenFrame")); sf && (sf->w < 0.1 || sf->h < 0.1)) return "zero-size";
  auto vis = Rect::from(n->get("visibleRect"));
  if (!vis) {
    // Out of view where the keyboard is (a scroll view that shrank for it): the keyboard is what hides it.
    auto sf = Rect::from(n->get("screenFrame"));
    if (keyboard && sf && overlap(*sf, *keyboard) > 0) return "keyboard";
    return "offscreen";
  }
  if (keyboard) {
    auto sv = Rect::from(n->get("screenVisibleRect"));
    if (sv && sv->area() > 0 && overlap(*sv, *keyboard) + kEps >= sv->area()) return "keyboard";
  }
  auto frame = Rect::from(n->get("frame"));
  return frame && vis->area() + kEps < frame->area() ? "clipped" : "visible";
}

// Text field state reported by the platform: on the tagged view, or (iOS) on the UITextField /
// UITextView the RN component view wraps.
const Json *inputOf(const Json *n, int depth = 0) {
  if (!n) return nullptr;
  if (auto in = n->get("input"); in && in->isObj()) return in;
  if (depth >= 3) return nullptr;
  if (auto kids = n->get("children"); kids && kids->isArr()) {
    for (auto &c : kids->a) {
      if (auto in = inputOf(&c, depth + 1)) return in;
    }
  }
  return nullptr;
}

bool shownStatus(const std::string &s) { return s == "visible" || s == "clipped" || s == "keyboard" || s == "covered"; }

// Rendered styles of a host's native view. iOS text inputs keep font and color on the UITextField /
// UITextView inside the component view, so a TextInput host takes "text" from there.
Json nativeStyleOf(const Json *nv, const std::string *type) {
  Json out = Json::object();
  if (!nv) return out;
  if (auto s = nv->get("style"); s && s->isObj()) out = *s;
  // The first descendant (within a few levels) whose rendered style has `key`.
  std::function<const Json *(const Json *, const char *, int)> find = [&](const Json *n, const char *key, int depth) -> const Json * {
    if (depth > 3 || !n) return nullptr;
    if (auto kids = n->get("children"); kids && kids->isArr()) {
      for (auto &c : kids->a) {
        if (auto st = c.get("style"); st && st->isObj() && st->get(key)) return st->get(key);
        if (auto hit = find(&c, key, depth + 1)) return hit;
      }
    }
    return nullptr;
  };
  if (type && type->find("TextInput") != std::string::npos && !out.get("text")) {
    if (auto t = find(nv, "text", 0)) out.set("text", *t);
  }
  // Blur / glass components wrap the UIVisualEffectView that carries the effect.
  if (!out.get("effect")) {
    if (auto e = find(nv, "effect", 0)) out.set("effect", *e);
  }
  return out;
}

bool matches(const Json &rn, const Json *m) {
  if (!m || !m->isObj()) return true;
  if (auto t = m->get("tag"); t && t->isNum() && num(rn.get("tag"), -1) != t->n) return false;
  if (auto want = str(m->get("testID"))) {
    auto have = str(rn.get("testID"));
    if (!have || !uitq::globMatch(*want, *have)) return false;
  }
  if (auto want = str(m->get("type"))) {
    auto have = str(rn.get("type"));
    if (!have || *have != *want) return false;
  }
  if (auto want = str(m->get("owner"))) {
    bool found = false;
    if (auto owners = rn.get("owners"); owners && owners->isArr()) {
      for (auto &o : owners->a) found = found || (o.isStr() && o.s == *want);
    }
    if (!found) return false;
  }
  if (auto want = str(m->get("text"))) {
    auto have = str(rn.get("text"));
    if (!have || have->find(*want) == std::string::npos) return false;
  }
  return true;
}

// Ordered from most to least severe; the verdict is the most severe issue found.
const char *const kSeverity[] = {"invisible-text", "truncated", "squeezed", "under-keyboard", "exceeds-screen", "clipping-content", "letters-cut", "overflowing", "wraps"};

int severity(const std::string &kind) {
  int i = 0;
  for (const char *k : kSeverity) {
    if (kind == k) return i;
    i++;
  }
  return 99;
}

Json issue(const char *kind, std::initializer_list<std::pair<const char *, Json>> fields) {
  Json j = Json::object();
  j.set("kind", Json::string(kind));
  for (auto &f : fields) j.set(f.first, f.second);
  return j;
}

// Axes along which an ancestor scroll view scrolls: content past the screen on those axes is scrolled
// out of view, not laid out wrong.
constexpr int kScrollX = 1, kScrollY = 2;

Json analyzeFit(const Json *nv, const Json &style, const Json &props, const std::optional<Rect> &reactBox, const std::optional<Rect> &frame,
                bool clips, bool scroll, const std::optional<Rect> &painted, const std::optional<Rect> &screen, int scrollAxes,
                const Json *input = nullptr, const std::optional<Rect> &keyboard = std::nullopt, bool moved = false) {
  Json issues = Json::array();
  Json fit = Json::object();
  std::optional<Rect> assigned = reactBox ? reactBox : frame;
  if (assigned) fit.set("assigned", size(assigned->w, assigned->h));

  if (assigned) {
    for (auto axis : {std::pair<const char *, double>{"width", assigned->w}, {"height", assigned->h}}) {
      auto declared = style.get(axis.first);
      if (declared && declared->isNum() && axis.second + kEps < declared->n) {
        issues.push(issue("squeezed", {{"axis", Json::string(axis.first)},
                                       {"declared", Json::number(declared->n)},
                                       {"assigned", Json::number(round1(axis.second))}}));
      }
    }
  }

  if (frame && painted && !scroll) {
    const Rect &c = *painted;
    double l = std::max(0.0, frame->x - c.x), t = std::max(0.0, frame->y - c.y);
    double r = std::max(0.0, c.right() - frame->right()), b = std::max(0.0, c.bottom() - frame->bottom());
    if (l > kEps || t > kEps || r > kEps || b > kEps) {
      Json by = Json::object();
      by.set("left", Json::number(round1(l)));
      by.set("top", Json::number(round1(t)));
      by.set("right", Json::number(round1(r)));
      by.set("bottom", Json::number(round1(b)));
      issues.push(issue(clips ? "clipping-content" : "overflowing", {{"by", std::move(by)}}));
    }
  }

  if (nv && frame) {
    if (auto tm = nv->get("textMetrics"); tm && tm->isObj()) {
      auto natural = Rect::from(tm->get("natural"));
      auto wrapped = Rect::from(tm->get("wrapped"));
      if (natural) fit.set("natural", size(natural->w, natural->h));
      if (wrapped) fit.set("wrapped", size(wrapped->w, wrapped->h));
      for (const char *k : {"lines", "renderedLines", "textFrame"}) {
        if (auto v = tm->get(k)) fit.set(k, *v);
      }
      if (truthy(tm->get("truncated"))) {
        bool ellipsized;
        const char *source;
        if (auto e = tm->get("ellipsized"); e && e->t == Json::T::Bool) {
          ellipsized = e->b;
          source = "native-layout";
        } else {
          // RN iOS draws an ellipsis only when numberOfLines > 0 and ellipsizeMode is not "clip"; otherwise it clips.
          auto mode = str(props.get("ellipsizeMode"));
          ellipsized = num(props.get("numberOfLines")) > 0 && !(mode && *mode == "clip");
          source = "rn-rule";
        }
        auto mode = str(props.get("ellipsizeMode"));
        issues.push(issue("truncated", {{"needsHeight", Json::number(wrapped ? round1(wrapped->h) : 0)},
                                        {"hasHeight", Json::number(round1(frame->h))},
                                        {"ellipsized", Json::boolean(ellipsized)},
                                        // a single rendered line is cut along its width: the width it would need
                                        // (only when it is wider than the box: otherwise the line is cut by height)
                                        {"needsWidth", num(tm->get("renderedLines")) == 1 && natural && natural->w > frame->w + kEps ? Json::number(round1(natural->w)) : Json()},
                                        {"hasWidth", Json::number(round1(frame->w))},
                                        {"ellipsizeMode", ellipsized ? Json::string(mode ? *mode : "tail") : Json()},
                                        {"ellipsisSource", Json::string(source)}}));
      } else if (natural && natural->w > frame->w + kEps) {
        issues.push(issue("wraps", {{"naturalWidth", Json::number(round1(natural->w))},
                                    {"hasWidth", Json::number(round1(frame->w))}}));
      }
      // Lines lower than the letters (lineHeight well below fontSize): both platforms cut the letters
      // at the line box (their tops, or tops and bottoms).
      if (auto lh = num(style.get("lineHeight")), fs = num(style.get("fontSize")); lh > 0 && fs > 0 && lh < 0.8 * fs) {
        issues.push(issue("letters-cut", {{"lineHeight", Json::number(round1(lh))}, {"fontSize", Json::number(round1(fs))}}));
      }
    }

    auto sf = Rect::from(nv->get("screenFrame"));
    // Content moved by a transform or an animation (a sheet at a snap point, a drawer peek, a
    // carousel neighbour) is placed off screen on purpose: not a layout problem.
    if (sf && screen && !moved && !isHidden(*nv) && sf->area() > 0) {
      bool outsideX = sf->x < screen->x - kEps || sf->right() > screen->right() + kEps;
      bool outsideY = sf->y < screen->y - kEps || sf->bottom() > screen->bottom() + kEps;
      bool outside = (outsideX && !(scrollAxes & kScrollX)) || (outsideY && !(scrollAxes & kScrollY));
      bool fullyOff = sf->right() <= screen->x || sf->x >= screen->right() || sf->bottom() <= screen->y ||
                      sf->y >= screen->bottom();
      if (outside && !fullyOff) issues.push(issue("exceeds-screen", {{"screenFrame", sf->json()}}));
    }
    // A text field the keyboard covers: the user cannot see what they type.
    if (input && keyboard && sf && sf->area() > 0 && !isHidden(*nv)) {
      double covered = overlap(*sf, *keyboard) / sf->area();
      if (covered > 0.01) {
        issues.push(issue("under-keyboard", {{"covered", Json::number(std::round(covered * 100) / 100)},
                                             {"focused", Json::boolean(truthy(input->get("focused")))},
                                             {"keyboard", keyboard->json()}}));
      }
    }
  }

  std::string verdict = "fits";
  for (auto &i : issues.a) {
    auto k = str(i.get("kind"));
    if (k && severity(*k) < severity(verdict)) verdict = *k;
  }
  fit.set("verdict", Json::string(verdict));
  fit.set("issues", std::move(issues));
  return fit;
}

using NativeLookup = std::function<const Json *(const Json *)>;

/// Every test id on screen: React hosts (with the native view they map to) plus native views that
/// carry a test id but have no React host. Sorted top-to-bottom, left-to-right; repeats are counted.
Json testIDs(const std::vector<size_t> &hosts, std::unordered_map<size_t, Json> &reactNodes, const NativeIndex &idx,
             const NativeLookup &nativeOf, bool visibleOnly, const Json *match, const std::optional<Rect> &keyboard) {
  struct Entry {
    Json json;
    std::string id;
    std::optional<Rect> frame;
  };
  std::vector<Entry> entries;
  std::unordered_set<const Json *> claimed;
  auto add = [&](Json e, const std::string &id, const std::string &status, std::optional<Rect> frame) {
    if (visibleOnly && !shownStatus(status)) return;
    if (!matches(e, match)) return;
    entries.push_back({std::move(e), id, frame});
  };

  for (size_t i : hosts) {
    const Json &rn = reactNodes[i];
    const Json *nv = nativeOf(rn.get("tag"));
    if (nv) claimed.insert(nv);
    auto id = str(rn.get("testID"));
    if (!id) continue;
    std::string status = statusOf(nv, rn.get("tag") != nullptr, keyboard, &rn);
    Json e = Json::object();
    e.set("testID", Json::string(*id));
    auto source = str(rn.get("testIDSource"));
    e.set("source", Json::string(source ? *source : "react"));
    for (const char *k : {"type", "tag", "text", "owners"}) {
      if (auto v = rn.get(k)) e.set(k, *v);
    }
    e.set("status", Json::string(status));
    auto frame = nv ? Rect::from(nv->get("screenFrame")) : Rect::from(rn.get("screenLayout"));
    if (frame) e.set("screenFrame", frame->json());
    if (nv && nv->get("screenVisibleRect")) e.set("screenVisibleRect", *nv->get("screenVisibleRect"));
    add(std::move(e), *id, status, frame);
  }

  // React Native also sets the id on a component's inner native views (iOS: the RCTUITextField inside
  // a TextInput's wrapper). An id React already reports is that element, not another one.
  std::unordered_set<std::string> reactIDs;
  for (auto &e : entries) reactIDs.insert(e.id);
  for (size_t i : hosts) {
    if (auto id = str(reactNodes[i].get("testID"))) reactIDs.insert(*id);
  }
  for (const Json *nv : idx.withTestID) {
    if (claimed.count(nv)) continue;
    auto id = str(nv->get("testID"));
    if (id && reactIDs.count(*id)) continue;
    std::string status = statusOf(nv, true, keyboard);
    Json e = Json::object();
    e.set("testID", Json::string(*id));
    e.set("source", Json::string("native-only"));
    if (auto cls = nv->get("cls")) e.set("type", *cls);
    if (auto tag = nv->get("tag")) e.set("tag", *tag);
    if (auto label = str(nv->get("label"))) e.set("text", Json::string(*label));
    e.set("status", Json::string(status));
    auto frame = Rect::from(nv->get("screenFrame"));
    if (frame) e.set("screenFrame", frame->json());
    if (auto v = nv->get("screenVisibleRect")) e.set("screenVisibleRect", *v);
    add(std::move(e), *id, status, frame);
  }

  // Reading order: rows top to bottom (tops within kEps of the row's first are one row), left to
  // right in a row. Rows are numbered first so the order is a strict weak ordering.
  std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    if (a.frame.has_value() != b.frame.has_value()) return a.frame.has_value();
    return a.frame && a.frame->y < b.frame->y;
  });
  std::vector<int> row(entries.size(), 0);
  for (size_t k = 1, start = 0; k < entries.size(); k++) {
    bool same = entries[k].frame && entries[start].frame && entries[k].frame->y - entries[start].frame->y <= kEps;
    if (!same) start = k;
    row[k] = same ? row[k - 1] : row[k - 1] + 1;
  }
  {
    std::vector<size_t> order(entries.size());
    for (size_t k = 0; k < order.size(); k++) order[k] = k;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
      if (row[a] != row[b]) return row[a] < row[b];
      if (!entries[a].frame || !entries[b].frame) return false;
      return entries[a].frame->x < entries[b].frame->x;
    });
    std::vector<Entry> sorted;
    sorted.reserve(entries.size());
    for (size_t k : order) sorted.push_back(std::move(entries[k]));
    entries = std::move(sorted);
  }
  std::unordered_map<std::string, int> counts;
  for (auto &e : entries) counts[e.id]++;
  Json out = Json::array();
  for (auto &e : entries) {
    e.json.set("count", Json::number(counts[e.id]));
    out.push(std::move(e.json));
  }
  return out;
}

Json build(const std::string &cmd, const Json &params, Json native, const Json &raw, const std::string &error) {
  const std::string platformName = str(native.get("platform")) ? *str(native.get("platform")) : std::string();
  Json out = Json::object();
  auto visibleOnlyJ = params.get("visibleOnly");
  bool visibleOnly = !(visibleOnlyJ && visibleOnlyJ->t == Json::T::Bool && !visibleOnlyJ->b);
  bool fitCmd = cmd == "fits" || cmd == "squeezed";
  bool stylesCmd = cmd == "styles";
  auto wrapsJ = params.get("wraps");
  bool wraps = wrapsJ && wrapsJ->t == Json::T::Bool && wrapsJ->b;  // squeezed: also list text that wraps

  if (auto e = str(raw.get("error"))) out.set("reactError", Json::string(*e));
  if (auto je = raw.get("jsErrors"); je && je->isArr()) out.set("jsErrors", *je);
  if (!error.empty()) out.set("error", Json::string(error));
  if (auto fs = native.get("fontScale"); fs && fs->isNum() && fs->n > 0 && std::fabs(fs->n - 1) > 0.01) out.set("fontScale", *fs);
  // React Native's native RedBox (a fatal native error in development) over the app: it has no React
  // host, so it is named from the native views (its testID or class), with the first of its texts.
  {
    std::function<const Json *(const Json &, int)> findBox = [&](const Json &n, int depth) -> const Json * {
      if (depth > 60) return nullptr;
      auto id = str(n.get("testID")), cls = str(n.get("cls"));
      if ((id && *id == "redbox-error") || (cls && cls->rfind("RCTRedBox", 0) == 0)) return &n;
      if (auto kids = n.get("children"); kids && kids->isArr()) for (auto &c : kids->a) if (auto f = findBox(c, depth + 1)) return f;
      return nullptr;
    };
    const Json *box = nullptr;
    if (auto ws = native.get("windows"); ws && ws->isArr()) for (auto &w : ws->a) if (!box) box = findBox(w, 0);
    if (box) {
      std::string text;
      std::function<void(const Json &, int)> texts = [&](const Json &n, int depth) {
        if (depth > 40 || text.size() > 300) return;
        const Json *t = at(n, "textMetrics", "text");
        if (!t || !t->isStr()) t = n.get("label");
        if (t && t->isStr() && !t->s.empty()) text += (text.empty() ? "" : " · ") + t->s;
        if (auto kids = n.get("children"); kids && kids->isArr()) for (auto &c : kids->a) texts(c, depth + 1);
      };
      texts(*box, 0);
      Json rb = Json::object();
      rb.set("message", Json::string(uitq::utf8Prefix(text, 300)));
      out.set("redBox", std::move(rb));
    }
  }

  static const Json empty = Json::array();
  auto nodesJ = raw.get("nodes");
  const std::vector<Json> &fibers = nodesJ && nodesJ->isArr() ? nodesJ->a : empty.a;
  size_t n = fibers.size();

  NativeIndex idx;
  if (auto windows = native.get("windows"); windows && windows->isArr()) {
    for (auto &w : windows->a) {
      auto wr = Rect::from(w.get("screenFrame"));
      idx.currentWindow = wr && wr->w > 0 && wr->h > 0 ? wr : std::nullopt;
      idx.index(w);
    }
    idx.currentWindow.reset();
  }
  std::optional<Rect> screen;
  if (auto s = native.get("screen"); s && s->isObj()) screen = Rect{0, 0, num(s->get("w")), num(s->get("h"))};
  std::optional<Rect> keyboard;
  if (auto k = Rect::from(native.get("keyboard")); k && k->w > 0 && k->h > 0 && std::isfinite(k->area())) keyboard = k;

  // A tag claimed by several native views: the one whose size matches React's layout of that host
  // is React's view. Every command (join, coverage, touches) uses this same choice.
  Json duplicateTags = Json::array();
  for (auto &[tag, list] : idx.candidates) {
    if (list.size() < 2) continue;
    duplicateTags.push(Json::number(double(tag)));
    const Json *rect = nullptr;
    for (auto &f : fibers) {
      if (auto ft = asInt(f.get("tag")); ft && *ft == tag) { rect = f.get("rect"); break; }
    }
    auto r = Rect::from(rect);
    if (!r) continue;
    double best = INFINITY;
    for (const Json *c : list) {
      auto fr = Rect::from(c->get("frame"));
      double d = fr ? std::fabs(fr->w - r->w) + std::fabs(fr->h - r->h) : INFINITY;
      if (d < best) { best = d; idx.byTag[tag] = c; }
    }
  }
  if (!duplicateTags.a.empty()) out.set("duplicateTags", std::move(duplicateTags));

  auto nativeOf = [&](const Json *tag) -> const Json * {
    auto t = asInt(tag);
    if (!t) return nullptr;
    auto it = idx.byTag.find(*t);
    return it == idx.byTag.end() ? nullptr : it->second;
  };

  std::vector<long> hostParent(n, -1);
  std::vector<size_t> rootOf(n, 0);
  std::vector<std::vector<std::string>> owners(n);
  std::unordered_map<long, std::string> texts;
  // UTF-16 range of every Text host inside its paragraph (the outermost Text, which owns the native
  // view), in fiber order: the same offsets the native attributed string / Spanned uses.
  std::unordered_map<long, size_t> paragraphLength;
  std::unordered_map<long, std::pair<size_t, size_t>> textRange;
  std::unordered_map<long, long> paragraphOf;
  std::unordered_map<long, std::vector<size_t>> hostChildren;
  std::vector<size_t> hosts;

  auto kindOf = [&](size_t i) {
    auto k = asInt(fibers[i].get("kind"));
    return k && *k >= 0 && *k < 1000 ? int(*k) : -1;
  };

  for (size_t i = 0; i < n; i++) {
    auto parentJ = asInt(fibers[i].get("parent"));
    long p = parentJ && *parentJ >= 0 && *parentJ < (long long)i ? long(*parentJ) : -1;
    rootOf[i] = i;
    if (p >= 0) {
      rootOf[i] = rootOf[p];
      if (kindOf(p) == kHost) {
        hostParent[i] = p;
      } else {
        hostParent[i] = hostParent[p];
        owners[i] = owners[p];
        if (kindOf(p) != kRoot) {
          if (auto name = str(fibers[p].get("type"))) owners[i].push_back(*name);
        }
      }
    }
    int kind = kindOf(i);
    if (kind == kHost) {
      hosts.push_back(i);
      hostChildren[hostParent[i]].push_back(i);
    } else if (kind == kText) {
      if (auto t = str(fibers[i].get("text"))) {
        long outer = -1;
        for (long h = hostParent[i]; h >= 0 && isTextHost(str(fibers[h].get("type"))); h = hostParent[h]) {
          texts[h] += *t;
          outer = h;
        }
        if (outer >= 0) {
          size_t len = utf16Length(*t), at = paragraphLength[outer];
          for (long h = hostParent[i]; h >= 0; h = hostParent[h]) {
            auto it = textRange.find(h);
            if (it == textRange.end()) textRange[h] = {at, at + len};
            else it->second.second = at + len;
            paragraphOf[h] = outer;
            if (h == outer) break;
          }
          paragraphLength[outer] = at + len;
        }
      }
    }
  }

  // React layout is relative to its surface root view; that view's native frame places it in window and screen space.
  struct RootPlacement {
    double wx = 0, wy = 0, sx = 0, sy = 0;
  };
  std::unordered_map<size_t, RootPlacement> placement;
  std::unordered_map<size_t, std::pair<double, double>> nativeShift;  // host -> offset its native container adds
  auto placementOf = [&](size_t root) -> RootPlacement {
    if (auto it = placement.find(root); it != placement.end()) return it->second;
    RootPlacement p;
    if (auto nv = nativeOf(fibers[root].get("rootTag"))) {
      auto f = Rect::from(nv->get("frame"));
      auto s = Rect::from(nv->get("screenFrame"));
      if (f) { p.wx = f->x; p.wy = f->y; }
      if (s) { p.sx = s->x; p.sy = s->y; }
    }
    placement[root] = p;
    return p;
  };

  std::unordered_map<size_t, Json> reactNodes;
  for (size_t i : hosts) {
    const Json &f = fibers[i];
    Json node = Json::object();
    node.set("type", f.get("type") ? *f.get("type") : Json());
    Json ownerList = Json::array();
    size_t from = owners[i].size() > 6 ? owners[i].size() - 6 : 0;
    for (size_t k = from; k < owners[i].size(); k++) ownerList.push(Json::string(owners[i][k]));
    node.set("owners", std::move(ownerList));
    if (auto t = f.get("tag"); t && t->isNum()) node.set("tag", *t);

    Json props = Json::object();
    Json style = Json::object();
    if (auto p = f.get("props"); p && p->isObj()) {
      for (auto &kv : p->o) {
        if (kv.first == "style") flattenStyle(&kv.second, style);
        else props.set(kv.first, kv.second);
      }
    }
    // React's testID wins; a native test id (accessibilityIdentifier / react_test_id) fills in when React has none.
    if (auto s = str(props.get("testID")); s && !s->empty()) {
      node.set("testID", Json::string(*s));
      node.set("testIDSource", Json::string("react"));
    } else if (auto nv = nativeOf(f.get("tag"))) {
      if (auto ns = str(nv->get("testID")); ns && !ns->empty()) {
        node.set("testID", Json::string(*ns));
        node.set("testIDSource", Json::string("native"));
      }
    }
    if (auto s = str(props.get("nativeID"))) node.set("nativeID", Json::string(*s));
    // The Pressability state of the component that renders this host (Pressable, Touchable*):
    // RESPONDER_ACTIVE_PRESS_IN while it holds a touch, NOT_RESPONDER otherwise.
    // Parents always come before their children; a chain that does not strictly decrease is
    // malformed and would loop.
    for (long long cur = (long long)i, pj = asInt(f.get("parent")).value_or(-1); pj >= 0 && pj < cur;
         cur = pj, pj = asInt(fibers[(size_t)pj].get("parent")).value_or(-1)) {
      if (kindOf((size_t)pj) == kHost) break;
      if (auto ps = str(fibers[(size_t)pj].get("pressState"))) {
        node.set("pressState", Json::string(*ps));
        break;
      }
    }
    node.set("style", std::move(style));
    node.set("props", std::move(props));
    if (auto it = texts.find((long)i); it != texts.end()) node.set("text", Json::string(it->second));

    RootPlacement rp = placementOf(rootOf[i]);
    // Containers the platform positions itself (an iOS page sheet sits 47 pt down, a screen moves
    // during its transition): Yoga does not know, so everything inside is shifted by the container's
    // native offset from its React layout.
    std::pair<double, double> shift{0, 0};
    if (long hp = hostParent[i]; hp >= 0) {
      if (auto it = nativeShift.find((size_t)hp); it != nativeShift.end()) shift = it->second;
    }
    // React Native's Modal: its host view stays where it is declared, and the platform moves its
    // children into the presented window or sheet, so the offset is taken at the first child.
    // (the first host inside it that has a native view: RN wraps the content in a View that may be flattened).
    bool modalChild = false;
    if (nativeOf(f.get("tag"))) {
      for (long a = hostParent[i]; a >= 0; a = hostParent[(size_t)a]) {
        auto aty = str(fibers[(size_t)a].get("type"));
        if (aty && (*aty == "RCTModalHostView" || *aty == "ModalHostView")) { modalChild = true; break; }
        if (nativeOf(fibers[(size_t)a].get("tag"))) break;
      }
    }
    if (auto ty = str(f.get("type")); modalChild || (ty && (ty->rfind("RNSModalScreen", 0) == 0 || ty->rfind("RNSScreen", 0) == 0 || ty->rfind("RNSFullWindowOverlay", 0) == 0))) {
      auto nv = nativeOf(f.get("tag"));
      auto nf = nv ? Rect::from(nv->get("frame")) : std::nullopt;
      auto r = Rect::from(f.get("rect"));
      if (nf && r) {
        double dx = nf->x - (r->x + rp.wx), dy = nf->y - (r->y + rp.wy);
        if (std::fabs(dx) > kEps || std::fabs(dy) > kEps) {
          shift = {dx, dy};
          node.set("nativeOffset", Rect{dx, dy, 0, 0}.json());
        }
      }
    }
    if (shift.first != 0 || shift.second != 0) nativeShift[i] = shift;
    rp.wx += shift.first;
    rp.wy += shift.second;
    rp.sx += shift.first;
    rp.sy += shift.second;
    if (auto r = Rect::from(f.get("rect"))) {
      Rect w = r->offset(rp.wx, rp.wy);
      node.set("layout", w.json());
      node.set("screenLayout", r->offset(rp.sx, rp.sy).json());
    }
    if (auto b = Rect::from(f.get("box"))) {
      double sx = 0, sy = 0;
      if (auto nv = nativeOf(f.get("tag"))) {
        auto so = Rect::from(nv->get("scrollOffset"));
        if (so) { sx = so->x; sy = so->y; }
      } else {
        for (long h = hostParent[i]; h >= 0; h = hostParent[h]) {
          if (auto anv = nativeOf(fibers[h].get("tag"))) {
            auto so = Rect::from(anv->get("scrollOffset"));
            auto co = Rect::from(anv->get("contentOffset"));
            sx = (so ? so->x : 0) + (co ? co->x : 0);
            sy = (so ? so->y : 0) + (co ? co->y : 0);
            break;
          }
        }
      }
      node.set("box", b->offset(rp.wx - sx, rp.wy - sy).json());
    }
    reactNodes.emplace(i, std::move(node));
  }

  // A host without a native view is flattened (merged into a drawn ancestor) only when every host
  // between it and its nearest drawn ancestor can be flattened (plain views, Text inside Text). A
  // screen that is not in the window (an inactive tab, a screen under a pushed one) has its views
  // removed: its elements are "detached", not flattened.
  {
    // Fabric never flattens a View that forms a view or a stacking context (ViewShadowNode.cpp):
    // a test id, a background, a border, opacity, a transform, clipping, handlers, ... Such a View
    // without a native view is not merged into an ancestor: it is gone (detached, mounting, scrolled away).
    auto mustBeNative = [&](size_t h) {
      const Json &rn = reactNodes[h];
      if (auto id = str(rn.get("testID")); id && !id->empty()) return true;
      if (auto v = str(at(rn, "props", "nativeID")); v && !v->empty()) return true;
      if (auto c = at(rn, "props", "collapsable"); c && c->t == Json::T::Bool && !c->b) return true;
      if (truthy(at(rn, "props", "accessible"))) return true;
      const Json *st = rn.get("style");
      auto sv = [&](const char *k) { return st ? st->get(k) : nullptr; };
      if (auto b = sv("backgroundColor"); b && b->t != Json::T::Null && !(b->isStr() && (b->s == "transparent" || b->s.empty())) &&
                                          !(b->isNum() && (uint32_t(int64_t(b->n)) >> 24) == 0)) return true;
      for (const char *k : {"borderWidth", "borderTopWidth", "borderBottomWidth", "borderLeftWidth", "borderRightWidth", "borderStartWidth", "borderEndWidth"}) {
        if (auto b = sv(k); b && b->isNum()) return true;
      }
      if (auto o = sv("opacity"); o && o->isNum() && o->n != 1) return true;
      if (auto t = sv("transform"); t && ((t->isArr() && !t->a.empty()) || (t->isStr() && !t->s.empty() && t->s != "none"))) return true;
      if (auto ov = str(sv("overflow")); ov && (*ov == "hidden" || *ov == "scroll")) return true;
      if (auto e = sv("elevation"); e && e->isNum() && e->n != 0) return true;
      if (auto hs = fibers[h].get("handlers"); hs && hs->isArr() && !hs->a.empty()) return true;
      for (const char *k : {"pointerEvents"}) {
        for (const Json *pe : {at(rn, "props", k), sv(k)}) {
          if (pe && pe->isStr() && (pe->s == "box-only" || pe->s == "none")) return true;
        }
      }
      return false;
    };
    auto flattenable = [&](size_t h) {
      auto ty = str(reactNodes[h].get("type"));
      if (!ty || *ty == "RCTView" || *ty == "View") return !mustBeNative(h);
      long p = hostParent[h];
      return isTextHost(ty) && p >= 0 && isTextHost(str(reactNodes[(size_t)p].get("type")));
    };
    // A screen container (react-native-screens) whose own view is gone: the screen is not shown.
    auto isScreen = [&](size_t h) {
      auto ty = str(reactNodes[h].get("type"));
      if (!ty || ty->rfind("RNS", 0) != 0 || ty->find("Screen") == std::string::npos) return false;
      // The screen itself (RNSScreen, RNSModalScreen, RNSStackScreen, RNSTabsScreen..., RNSSplitScreen),
      // not the stack, container, header or footer around or inside it.
      for (const char *part : {"ScreenStack", "Container", "Header", "Footer", "ContentWrapper", "Subview"}) {
        if (ty->find(part) != std::string::npos) return false;
      }
      return true;
    };
    auto clipsSubviews = [&](size_t h) { return truthy(at(reactNodes[h], "props", "removeClippedSubviews")); };
    for (size_t i : hosts) {
      if (!reactNodes[i].get("tag") || nativeOf(reactNodes[i].get("tag"))) continue;
      bool unflattenable = !flattenable(i), screenGone = isScreen(i), clipped = false;
      long a = hostParent[i];
      for (; a >= 0 && !nativeOf(reactNodes[(size_t)a].get("tag")); a = hostParent[(size_t)a]) {
        if (!flattenable((size_t)a)) unflattenable = true;
        if (isScreen((size_t)a)) screenGone = true;
      }
      // Under a list that removes its off-screen rows (removeClippedSubviews), and outside the list's
      // frame: scrolled away. Inside it, the row is still mounting.
      for (long b = a; b >= 0 && !clipped; b = hostParent[(size_t)b]) {
        if (!clipsSubviews((size_t)b)) continue;
        // Both in screen coordinates: the row where React laid it out (scroll offsets included, as
        // getBoundingClientRect gives it, plus its window's offset), the list where it is drawn.
        const Json *lv = nativeOf(reactNodes[(size_t)b].get("tag"));
        auto lf = lv ? Rect::from(lv->get("screenFrame")) : std::nullopt;
        auto rf = Rect::from(reactNodes[i].get("screenLayout"));
        clipped = lf && rf && overlap(*lf, *rf) <= 0;
      }
      if (unflattenable && !screenGone && clipped) {
        reactNodes[i].set("clippedAway", Json::boolean(true));
        continue;
      }
      // Without a missing screen on the way, a view that must exist is not created yet: still mounting
      // (Android mounts a commit a moment after React has it).
      if (unflattenable && screenGone) reactNodes[i].set("detached", Json::boolean(true));
      else if (unflattenable) reactNodes[i].set("mounting", Json::boolean(true));
    }
  }
  // React Native's dev overlays (the LogBox toast and inspector): not the app's views.
  for (size_t i : hosts) {
    for (auto &o : owners[i]) {
      if (o.find("LogBox") != std::string::npos) {
        reactNodes[i].set("devOverlay", Json::string("React Native LogBox toast (dev only)"));
        break;
      }
    }
    // Its icon, text and close button are part of it (their owners are plain Views and Texts).
    for (long a = hostParent[i]; a >= 0 && !reactNodes[i].get("devOverlay"); a = hostParent[(size_t)a]) {
      if (auto dv = reactNodes[(size_t)a].get("devOverlay")) reactNodes[i].set("devOverlay", *dv);
    }
  }
  // React Native's LogBox inspector open over the app (dev only): a JS error the app did not handle,
  // such as a render error at launch. Its title ("Render Error") and message, from its body.
  for (size_t i : hosts) {
    bool body = false;
    for (auto &o : owners[i]) body = body || o == "LogBoxInspectorBody";
    if (!body) continue;
    // In reading order (depth first): the title ("Render Error"), then the message.
    std::vector<std::string> texts;
    std::vector<long> todo{(long)i};
    for (size_t seen = 0; !todo.empty() && seen < 200 && texts.size() < 2; seen++) {
      long h = todo.back();
      todo.pop_back();
      if (auto t = str(reactNodes[(size_t)h].get("text")); t && !t->empty()) texts.push_back(*t);
      if (auto ch = hostChildren.find(h); ch != hostChildren.end()) todo.insert(todo.end(), ch->second.rbegin(), ch->second.rend());
    }
    Json fe = Json::object();
    fe.set("by", Json::string("LogBox"));
    if (!texts.empty()) fe.set("title", Json::string(uitq::utf8Prefix(texts[0], 120)));
    if (texts.size() > 1) fe.set("message", Json::string(uitq::utf8Prefix(texts[1], 300)));
    out.set("fatalError", std::move(fe));
    break;
  }

  // Hidden from screen readers (VoiceOver, TalkBack), though drawn and touchable: the prop that hides
  // it, on this platform. aria-hidden hides on both; accessibilityElementsHidden only on iOS and
  // importantForAccessibility "no-hide-descendants" only on Android (each for the subtree); "no"
  // only the element itself, on Android.
  auto a11yHidden = [&](size_t i) -> std::string {
    bool android = platformName == "android", ios = platformName == "ios";
    for (long h = (long)i; h >= 0; h = hostParent[(size_t)h]) {
      const Json &rn = reactNodes[(size_t)h];
      auto who = [&]() {
        auto id = str(rn.get("testID"));
        return h == (long)i ? std::string() : " on " + (id ? *id : std::string("an ancestor"));
      };
      // aria-hidden as written, on the host or on a component that rendered it (React Native's View
      // maps it to the platform prop before the host).
      bool aria = truthy(at(rn, "props", "aria-hidden"));
      // Parents come before their children: each step goes to a smaller index, so it ends.
      for (long long cur = h, k = asInt(fibers[(size_t)h].get("parent")).value_or(-1); !aria && k >= 0 && k < cur && k != hostParent[(size_t)h];
           cur = k, k = asInt(fibers[(size_t)k].get("parent")).value_or(-1)) {
        aria = truthy(fibers[(size_t)k].get("ariaHidden"));
      }
      if (aria) return "aria-hidden" + who();
      if (!android && truthy(at(rn, "props", "accessibilityElementsHidden"))) return "accessibilityElementsHidden" + who();
      auto ifa = str(at(rn, "props", "importantForAccessibility"));
      if (!ios && ifa && *ifa == "no-hide-descendants") return "importantForAccessibility no-hide-descendants" + who();
      if (!ios && ifa && *ifa == "no" && h == (long)i) return "importantForAccessibility no";
    }
    return "";
  };

  struct HostGeom {
    std::optional<Rect> frame;
    bool hidden = false, clips = false, scroll = false;
    bool inSvg = false;  // drawn inside a react-native-svg canvas: vector shapes, not layout
    int scrollAxes = 0;  // kScrollX/kScrollY of every scroll view above this node
    std::optional<Rect> painted;
    // Where its children themselves sit: a child that spills past its own frame reports that itself,
    // so a host overflows only where a child's own frame is outside it (said once, at the innermost).
    // A host that clips cuts everything inside it off, however deep: it is judged on `painted`.
    std::optional<Rect> placed;
  };
  auto isSvg = [](const std::string *type) { return type && type->rfind("RNSVG", 0) == 0; };
  std::unordered_map<size_t, HostGeom> geom;
  for (size_t i : hosts) {
    const Json &rn = reactNodes[i];
    const Json *nv = nativeOf(rn.get("tag"));
    const Json *style = rn.get("style");
    HostGeom g;
    g.frame = nv ? Rect::from(nv->get("frame")) : Rect::from(rn.get("layout"));
    auto overflow = str(style->get("overflow"));
    auto display = str(style->get("display"));
    g.hidden = (nv && isHidden(*nv)) || (display && *display == "none") || num(style->get("opacity"), 1) < 0.01;
    g.clips = (nv && truthy(nv->get("clips"))) || (overflow && *overflow != "visible");
    auto type = str(rn.get("type"));
    g.scroll = (nv && truthy(nv->get("scroll"))) || (type && type->find("ScrollView") != std::string::npos);
    // hosts are in pre-order, so the parent's flags are already set.
    if (long p = hostParent[i]; p >= 0) {
      const HostGeom &pg = geom[(size_t)p];
      auto ptype = str(reactNodes[(size_t)p].get("type"));
      g.inSvg = pg.inSvg || isSvg(ptype);
      g.scrollAxes = pg.scrollAxes;
      if (pg.scroll) {
        bool horizontal = truthy(reactNodes[(size_t)p].get("props")->get("horizontal")) ||
                          (ptype && ptype->find("Horizontal") != std::string::npos);
        g.scrollAxes |= horizontal ? kScrollX : kScrollY;
      }
    }
    geom[i] = g;
  }
  for (auto it = hosts.rbegin(); it != hosts.rend(); ++it) {
    HostGeom &g = geom[*it];
    // Nested Text is laid out inside its paragraph, and SVG shapes inside their canvas; neither has a
    // layout box of its own that could overflow the parent.
    if (isTextHost(str(reactNodes[*it].get("type")))) continue;
    // A Modal's content is drawn in the presented window, not around its placeholder.
    if (auto mty = str(reactNodes[*it].get("type")); mty && (*mty == "ModalHostView" || *mty == "RCTModalHostView")) continue;
    // A host that moves its content itself (a bottom sheet's card slid to its detent or parked below
    // the screen): the content is where the host put it, not an overflow of the host.
    if (!g.scroll && fibers[*it].get("originOffset")) continue;
    for (size_t c : hostChildren[(long)*it]) {
      const HostGeom &cg = geom[c];
      if (cg.hidden || !cg.frame || cg.inSvg) continue;
      Rect extent = *cg.frame;
      if (cg.painted && !cg.clips) extent = extent.unite(*cg.painted);
      g.painted = g.painted ? g.painted->unite(extent) : extent;
      g.placed = g.placed ? g.placed->unite(*cg.frame) : *cg.frame;
    }
  }

  // Boxes of a nested Text: the native runs of its paragraph that overlap its UTF-16 range, placed
  // on screen with the paragraph view's frame.
  auto nestedTextSpan = [&](size_t i) -> std::optional<Json> {
    auto range = textRange.find((long)i);
    auto para = paragraphOf.find((long)i);
    if (range == textRange.end() || para == paragraphOf.end() || para->second == (long)i) return std::nullopt;
    const Json *pv = nativeOf(fibers[(size_t)para->second].get("tag"));
    auto origin = pv ? Rect::from(pv->get("screenFrame")) : std::nullopt;
    const Json *tm = pv ? pv->get("textMetrics") : nullptr;
    const Json *runs = tm ? tm->get("runs") : nullptr;
    if (!origin || !runs || !runs->isArr()) return std::nullopt;
    auto [s0, e0] = range->second;
    Json rects = Json::array();
    std::optional<Rect> all;
    for (auto &run : runs->a) {
      double rs = num(run.get("start")), re = num(run.get("end"));
      if (re <= double(s0) || rs >= double(e0)) continue;
      if (auto rl = run.get("rects"); rl && rl->isArr()) {
        for (auto &r : rl->a) {
          auto local = Rect::from(&r);
          if (!local) continue;
          Rect onScreen{origin->x + local->x, origin->y + local->y, local->w, local->h};
          rects.push(onScreen.json());
          all = all ? all->unite(onScreen) : onScreen;
        }
      }
    }
    if (!all) return std::nullopt;
    Json out = Json::object();
    out.set("screenFrame", all->json());
    out.set("rects", std::move(rects));
    out.set("start", Json::number(double(s0)));
    out.set("end", Json::number(double(e0)));
    if (auto pt = fibers[(size_t)para->second].get("tag")) out.set("paragraphTag", *pt);
    return out;
  };

  // ---- z-order ---------------------------------------------------------------------------------
  layers::Model lm = layers::build(native);
  // The layer model indexes the same views: point its tags at the views chosen above.
  for (auto &[tag, chosen] : idx.byTag) {
    if (idx.candidates[tag].size() < 2) continue;
    for (size_t v = 0; v < lm.nodes.size(); v++) {
      if (lm.nodes[v].node == chosen) { lm.byTag[tag] = v; break; }
    }
  }
  std::unordered_map<long long, size_t> hostByTag;
  for (size_t i : hosts) {
    if (auto t = asInt(fibers[i].get("tag"))) hostByTag.emplace(*t, i);
  }
  // hitSlop widens where a view takes touches (a number, or {top, left, bottom, right}).
  for (size_t i : hosts) {
    auto t = asInt(fibers[i].get("tag"));
    auto it = t ? lm.byTag.find(*t) : lm.byTag.end();
    if (it == lm.byTag.end() || !lm.nodes[it->second].vis) continue;
    const Json *hs = at(reactNodes[i], "props", "hitSlop");
    if (!hs) continue;
    double top = 0, left = 0, bottom = 0, right = 0;
    auto clampSlop = [](double v) { return std::isfinite(v) ? std::clamp(v, 0.0, 200.0) : 0.0; };
    if (hs->isNum()) top = left = bottom = right = clampSlop(hs->n);
    else if (hs->isObj()) {
      auto side = [&](const char *k) { auto v = hs->get(k); return v && v->isNum() ? clampSlop(v->n) : 0.0; };
      top = side("top"), left = side("left"), bottom = side("bottom"), right = side("right");
    }
    if (top == 0 && left == 0 && bottom == 0 && right == 0) continue;
    layers::Box b = *lm.nodes[it->second].vis;
    layers::Box h{b.x - left, b.y - top, b.w + left + right, b.h + top + bottom};
    // A clipping container (a scroll view) cuts the slop too: no touch beyond its edge reaches it.
    for (long k = lm.nodes[it->second].parent; k >= 0; k = lm.nodes[(size_t)k].parent) {
      const layers::Painted &a = lm.nodes[(size_t)k];
      if (!a.node || !truthy(a.node->get("clips")) || !a.vis) continue;
      double x0 = std::max(h.x, a.vis->x), y0 = std::max(h.y, a.vis->y);
      double x1 = std::min(h.x + h.w, a.vis->x + a.vis->w), y1 = std::min(h.y + h.h, a.vis->y + a.vis->h);
      h = layers::Box{x0, y0, std::max(0.0, x1 - x0), std::max(0.0, y1 - y0)};
    }
    lm.nodes[it->second].hit = h;
  }
  // The React host a native view belongs to: its own tag, or the nearest tagged ancestor's.
  auto hostOfView = [&](size_t v) -> long {
    for (long k = (long)v; k >= 0; k = lm.nodes[(size_t)k].parent) {
      if (auto it = hostByTag.find(lm.nodes[(size_t)k].tag); lm.nodes[(size_t)k].tag >= 0 && it != hostByTag.end()) return (long)it->second;
    }
    return -1;
  };
  std::function<bool(size_t)> takesTouch;  // `hittable`, defined below (describeView runs after it)
  auto describeView = [&](size_t v) {
    const layers::Painted &p = lm.nodes[v];
    Json d = Json::object();
    long h = hostOfView(v);
    if (h >= 0) {
      const Json &rn = reactNodes[(size_t)h];
      if (auto id = rn.get("testID")) d.set("testID", *id);
      if (auto t = rn.get("type")) d.set("type", *t);
      if (auto t = rn.get("tag")) d.set("tag", *t);
      if (auto t = rn.get("text"); t && t->isStr() && !t->s.empty()) d.set("text", Json::string(uitq::utf8Prefix(t->s, 60)));
      if (auto dv = rn.get("devOverlay")) d.set("devOverlay", *dv);
    } else if (auto id = p.node->get("testID")) {
      d.set("testID", *id);
    }
    // A view without a test id is named by the first test id inside it (a sheet's content wrapper),
    // else by the first one inside its parent or grandparent (a sheet's card or scrim, a sibling of the
    // content): "around" and "near".
    auto firstIdIn = [&](long root, long skip) -> const std::string * {
      std::vector<long> todo{root};
      for (size_t at = 0; at < todo.size() && at < 300; at++) {
        if (todo[at] == skip) continue;
        if (todo[at] != root) {
          if (auto id = str(reactNodes[(size_t)todo[at]].get("testID")); id && !id->empty()) return id;
        }
        if (auto ch = hostChildren.find(todo[at]); ch != hostChildren.end()) todo.insert(todo.end(), ch->second.begin(), ch->second.end());
      }
      return nullptr;
    };
    if (h >= 0 && !d.get("testID")) {
      if (auto id = firstIdIn(h, -1)) d.set("around", Json::string(*id));
      // "near" only for a view that draws or takes touches (a sheet's card or scrim): not React
      // Native's debugging overlay or a pointerEvents none container, which a sibling does not name.
      else if (!d.get("devOverlay") && (p.paints() || (takesTouch && takesTouch(v)))) {
        long a = h;
        for (int up = 0; up < 2 && !d.get("near"); up++) {
          long parent = hostParent[(size_t)a];
          if (parent < 0) break;
          if (auto pid = str(reactNodes[(size_t)parent].get("testID")); pid && !pid->empty()) {
            d.set("near", Json::string(*pid));
            break;
          }
          if (auto id = firstIdIn(parent, a)) d.set("near", Json::string(*id));
          a = parent;
        }
      }
    }
    d.set("view", Json::string(p.cls));
    d.set("order", Json::number(p.order));
    if (p.z != 0) d.set("z", Json::number(p.z));
    if (p.vis) d.set("rect", Rect{p.vis->x, p.vis->y, p.vis->w, p.vis->h}.json());
    d.set("alpha", Json::number(std::round(p.alpha * 100) / 100));
    if (p.background > 0) d.set("background", Json::number(std::round(p.background * 100) / 100));
    if (p.contents) d.set("contents", Json::boolean(true));
    d.set("opaque", Json::boolean(p.opaque()));
    if (p.unknown()) d.set("unknown", Json::boolean(true));
    return d;
  };
  auto coverageJson = [&](const layers::Coverage &c) {
    Json j = Json::object();
    j.set("opaque", Json::number(std::round(c.opaque * 1000) / 1000));
    j.set("translucent", Json::number(std::round(c.translucent * 1000) / 1000));
    if (c.unknown > 0) j.set("unknown", Json::number(std::round(c.unknown * 1000) / 1000));
    Json by = Json::array();
    for (size_t k = 0; k < c.by.size() && k < 6; k++) {
      Json d = describeView(c.by[k].index);
      d.set("share", Json::number(std::round(c.by[k].share * 1000) / 1000));
      by.push(std::move(d));
    }
    j.set("by", std::move(by));
    return j;
  };
  // Coverage of host h's view, not counting views of its own React children (Fabric may move them
  // out of its native view, but they are still part of the element).
  auto coverageOf = [&](size_t h, size_t view, int grid) {
    return layers::coverage(lm, view, grid, [&](size_t j) {
      for (long a = hostOfView(j); a >= 0; a = hostParent[(size_t)a]) {
        if ((size_t)a == h) return true;
      }
      return false;
    });
  };
  auto pointerEvents = [&](size_t h) -> std::string {
    const Json &rn = reactNodes[h];
    if (auto p = str(at(rn, "props", "pointerEvents"))) return *p;
    if (auto p = str(at(rn, "style", "pointerEvents"))) return *p;
    return "auto";
  };
  // Whether a touch can land on native view v, given the platform flag and React's pointerEvents
  // (none: not it nor its children; box-none: its children only; box-only: it, not its children).
  auto hittable = [&](size_t v) {
    if (!lm.nodes[v].touch || lm.nodes[v].passThrough) return false;
    // iOS: a container with user interaction off (a screen mid-transition) takes its subviews out too.
    for (long k = lm.nodes[v].parent; k >= 0; k = lm.nodes[(size_t)k].parent) if (!lm.nodes[(size_t)k].touch) return false;
    long h = hostOfView(v);
    if (h < 0) return true;
    std::string own = pointerEvents((size_t)h);
    if (own == "none" || own == "box-none") return false;
    for (long a = hostParent[(size_t)h]; a >= 0; a = hostParent[(size_t)a]) {
      if (kindOf((size_t)a) != kHost) continue;
      std::string pe = pointerEvents((size_t)a);
      if (pe == "none" || pe == "box-only") return false;
    }
    return true;
  };
  takesTouch = hittable;
  auto isDisabled = [&](size_t h) {
    const Json &rn = reactNodes[h];
    bool d = truthy(at(rn, "props", "disabled")) || truthy(at(rn, "props", "aria-disabled"));
    if (auto st = at(rn, "props", "accessibilityState"); st && st->isObj()) d = d || truthy(st->get("disabled"));
    return d;
  };
  auto touchAt = [&](double x, double y, long forced = -1) -> Json {
    Json t = Json::object();
    std::vector<size_t> candidates = forced >= 0 ? std::vector<size_t>{(size_t)forced} : layers::touchStackAt(lm, x, y);
    for (size_t v : candidates) {
      if (forced < 0 && !hittable(v)) continue;
      t.set("hit", describeView(v));
      // Taken through hitSlop: the view is not under the point, but its touch area reaches it.
      if (lm.nodes[v].vis && !lm.nodes[v].vis->contains(x, y)) t.set("viaHitSlop", Json::boolean(true));
      // The responder React Native's negotiation would pick, from the handlers each element has:
      // capture from the root down (onStartShouldSetResponderCapture), then bubble from the hit
      // element up (onStartShouldSetResponder). Elements with other touch handlers along the way are
      // listed as competitors: a press on the hit element may reach one of them instead.
      std::vector<size_t> chain;  // hit element first, root last
      const long paragraph = hostOfView(v);
      long start = paragraph;
      // A finger on a run of nested Text (<Text onPress> inside a paragraph): React Native's text hit
      // test makes the innermost run under the point the touch target, not the paragraph.
      if (paragraph >= 0) {
        size_t best = SIZE_MAX;
        for (auto &[run, para] : paragraphOf) {
          if (para != paragraph || run == paragraph) continue;
          auto range = textRange.find(run);
          if (range == textRange.end()) continue;
          size_t len = range->second.second - range->second.first;
          // The shorter run is the inner one; at equal length (a run wrapping one run), the deeper.
          auto inside = [&](long a, long b) { for (long h = hostParent[(size_t)a]; h >= 0; h = hostParent[(size_t)h]) if (h == b) return true; return false; };
          if (len > best || (len == best && !inside(run, start))) continue;
          auto span = nestedTextSpan((size_t)run);
          const Json *rects = span ? span->get("rects") : nullptr;
          bool under = false;
          if (rects && rects->isArr()) for (auto &r : rects->a) if (auto rr = Rect::from(&r); rr && x >= rr->x && x < rr->right() && y >= rr->y && y < rr->bottom()) under = true;
          if (!under) continue;
          best = len;
          start = run;
        }
      }
      for (long h = start; h >= 0; h = hostParent[(size_t)h]) {
        if (kindOf((size_t)h) == kHost) chain.push_back((size_t)h);
      }
      // Gesture Handler's own host views (detectors, buttons) carry responder props that never claim
      // the JS responder (they return false); their touches are native, read from the snapshot below.
      auto isRngh = [&](size_t h) {
        auto ty = str(reactNodes[h].get("type"));
        return ty && ty->rfind("RNGestureHandler", 0) == 0;
      };
      auto has = [&](size_t h, const char *name) {
        if (isRngh(h)) return false;
        auto hs = fibers[h].get("handlers");
        if (!hs || !hs->isArr()) return false;
        for (auto &x : hs->a) if (x.isStr() && x.s == name) return true;
        return false;
      };
      auto jsHandlers = [&](size_t h) {
        auto hs = fibers[h].get("handlers");
        return !isRngh(h) && hs && hs->isArr() && !hs->a.empty();
      };
      auto who = [&](size_t h) {
        Json r = Json::object();
        if (auto id = reactNodes[h].get("testID")) r.set("testID", *id);
        else {
          // No test id (a Gesture Handler detector, a wrapper): named by the first one inside it.
          std::vector<size_t> stack;
          if (auto hc = hostChildren.find((long)h); hc != hostChildren.end()) stack.assign(hc->second.rbegin(), hc->second.rend());
          for (int guard = 0; !stack.empty() && guard < 200; guard++) {
            size_t c = stack.back();
            stack.pop_back();
            if (auto id = str(reactNodes[c].get("testID")); id && !id->empty()) {
              r.set("label", Json::string(*id));
              break;
            }
            if (auto hc = hostChildren.find((long)c); hc != hostChildren.end()) stack.insert(stack.end(), hc->second.rbegin(), hc->second.rend());
          }
        }
        if (auto ty = reactNodes[h].get("type")) r.set("type", *ty);
        if (auto tg = reactNodes[h].get("tag")) r.set("tag", *tg);
        if (auto dv = reactNodes[h].get("devOverlay")) r.set("devOverlay", *dv);
        if (auto o = reactNodes[h].get("owners"); o && o->isArr() && !o->a.empty()) r.set("owner", o->a.back());
        if (auto hs = fibers[h].get("handlers")) r.set("handlers", *hs);
        if (isDisabled(h)) r.set("disabled", Json::boolean(true));
        return r;
      };
      // Capture handlers answer at run time (a ScrollView captures only while it is scrolling), so
      // they are listed as possible takers; scroll containers are left out.
      Json mayCapture = Json::array();
      for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        auto ty = str(reactNodes[*it].get("type"));
        if (has(*it, "onStartShouldSetResponderCapture") && !(ty && ty->find("ScrollView") != std::string::npos)) mayCapture.push(who(*it));
      }
      if (!mayCapture.a.empty()) t.set("mayCapture", std::move(mayCapture));
      // With the keyboard up, a ScrollView whose keyboardShouldPersistTaps is "never" (the default)
      // takes the first tap inside it to dismiss the keyboard: the element under it gets nothing.
      if (keyboard) {
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
          auto ty = str(reactNodes[*it].get("type"));
          if (!ty || ty->find("ScrollView") == std::string::npos) continue;
          const Json *kp = at(reactNodes[*it], "props", "keyboardShouldPersistTaps");
          bool persists = kp && ((kp->isStr() && (kp->s == "always" || kp->s == "handled")) || (kp->t == Json::T::Bool && kp->b));
          if (!persists) {
            t.set("keyboardDismiss", who(*it));
            break;
          }
        }
      }
      // A ScrollView answers onStartShouldSetResponder only while it is scrolling (or to dismiss the
      // keyboard): it is the responder for a press only when nothing else on the way is.
      auto isScroll = [&](size_t h) {
        auto ty = str(reactNodes[h].get("type"));
        return ty && ty->find("ScrollView") != std::string::npos;
      };
      long responder = -1;
      std::string decided;
      for (int pass = 0; pass < 2 && responder < 0; pass++) {
        for (size_t k = 0; k < chain.size() && responder < 0; k++) {
          if ((pass == 1 || !isScroll(chain[k])) && has(chain[k], "onStartShouldSetResponder")) { responder = (long)chain[k]; decided = "bubble"; }
        }
        for (size_t k = 0; k < chain.size() && responder < 0; k++) {
          if ((pass == 1 || !isScroll(chain[k])) && jsHandlers(chain[k])) { responder = (long)chain[k]; decided = "handlers"; }
        }
      }
      // Native touch takers on the way from the hit view up (Gesture Handler, native controls). A tap
      // taker (an RNGH button or single tap, a native control) receives the tap natively; measured on
      // both platforms, the JS responder above or below it fires too. Continuous gestures (pan,
      // pinch, long press, ...) never take a quick tap: they are listed as drag takers.
      long nativeTap = -1;
      std::string nativeKind;
      Json dragTakers = Json::array();
      for (long k = (long)v; k >= 0; k = lm.nodes[(size_t)k].parent) {
        const Json *gs = lm.nodes[(size_t)k].node ? lm.nodes[(size_t)k].node->get("gestures") : nullptr;
        if (!gs || !gs->isArr()) continue;
        long h = hostOfView((size_t)k);
        for (auto &g : gs->a) {
          if (!truthy(g.get("enabled")) && g.get("enabled")) continue;
          // A hitSlop that leaves the point out: this handler never sees the touch.
          if (auto hs = g.get("hitSlop"); hs && hs->isObj() && lm.nodes[(size_t)k].vis && !slopRect(*lm.nodes[(size_t)k].vis, *hs).contains(x, y)) continue;
          auto ks = str(g.get("kind"));
          std::string kind = ks ? *ks : "other";
          bool continuous = truthy(g.get("continuous"));
          double taps = num(g.get("taps"), 1), pointers = num(g.get("pointers"), 1);
          bool tapTaker = kind == "button" || (kind == "tap" && taps <= 1 && pointers <= 1) || (kind == "control" && !continuous);
          if (tapTaker && nativeTap < 0 && h >= 0) {
            nativeTap = h;
            nativeKind = kind;
          } else if (!tapTaker && h >= 0 && kind != "native") {
            Json d = who((size_t)h);
            d.set("gesture", Json::string(kind));
            dragTakers.push(std::move(d));
          }
        }
      }
      auto depth = [&](long h) {
        for (size_t k = 0; k < chain.size(); k++) if ((long)chain[k] == h) return (long)k;
        return (long)chain.size();
      };
      long receiver = responder;
      long also = -1;
      std::string jsDecided = decided;
      if (nativeTap >= 0) {
        if (responder < 0 || depth(nativeTap) <= depth(responder)) {
          receiver = nativeTap;
          // A scroll view is only the fallback responder: on a tap it fires nothing.
          also = responder == nativeTap || (responder >= 0 && isScroll((size_t)responder)) ? -1 : responder;
          decided = nativeKind == "button" ? "rngh-button" : nativeKind == "tap" ? "rngh-tap" : "native-control";
        } else {
          also = nativeTap;
        }
      }
      if (receiver >= 0) {
        Json r = who((size_t)receiver);
        r.set("decidedIn", Json::string(decided));
        t.set("receiver", std::move(r));
        if (also >= 0) {
          Json a = who((size_t)also);
          a.set("decidedIn", Json::string(also == nativeTap ? (nativeKind == "button" ? "rngh-button" : nativeKind == "tap" ? "rngh-tap" : "native-control") : jsDecided));
          t.set("alsoFires", std::move(a));
        }
        Json comp = Json::array();
        for (size_t h : chain) {
          if ((long)h != receiver && (long)h != also && jsHandlers(h)) comp.push(who(h));
        }
        if (!comp.a.empty()) t.set("competitors", std::move(comp));
      }
      if (!dragTakers.a.empty()) t.set("dragTakers", std::move(dragTakers));
      break;
    }
    return t;
  };

  if (cmd == "layers") {
    auto atJ = params.get("at");
    double x = num(atJ ? atJ->get("x") : nullptr, NAN), y = num(atJ ? atJ->get("y") : nullptr, NAN);
    if (!std::isfinite(x) || !std::isfinite(y)) {
      out.set("error", Json::string("layers needs at: {x, y}"));
      return out;
    }
    Json stack = Json::array();
    for (size_t v : layers::stackAt(lm, x, y)) {
      Json d = describeView(v);
      d.set("paints", Json::boolean(lm.nodes[v].paints()));
      d.set("takesTouch", Json::boolean(hittable(v)));
      if (lm.nodes[v].passThrough) d.set("passThrough", Json::boolean(true));
      if (long h = hostOfView(v); h >= 0) {
        std::string pe = pointerEvents((size_t)h);
        if (pe != "auto") d.set("pointerEvents", Json::string(pe));
      }
      stack.push(std::move(d));
    }
    Json p = Json::object();
    p.set("x", Json::number(x));
    p.set("y", Json::number(y));
    out.set("at", std::move(p));
    out.set("stack", std::move(stack));
    Json touch = touchAt(x, y);
    // iOS reports where UIKit's own hitTest put a finger at this point: that is what a finger hits.
    // When the model disagrees (a native container that passes touches in a way the snapshot cannot
    // show), the platform's answer wins and the model's is kept for comparison.
    long nativeHit = -1;
    for (size_t v = 0; v < lm.nodes.size(); v++) if (lm.nodes[v].nativeHit) nativeHit = (long)v;
    if (nativeHit >= 0) {
      Json platform = touchAt(x, y, nativeHit);
      auto viewOf = [](const Json &t) { auto h = t.get("hit"); return h ? h->get("order") ? h->get("order")->n : -1 : -1; };
      if (viewOf(platform) != viewOf(touch)) {
        Json model = touch;
        touch = std::move(platform);
        touch.set("source", Json::string("platform hit test"));
        touch.set("model", std::move(model));
      } else {
        touch.set("source", Json::string("platform hit test (the model agrees)"));
      }
    }
    // With a target (a test id): how the hit view and the receiver relate to it, so a caller can tell
    // a press on the element (or inside it) from one that lands on something drawn over it.
    if (auto tid = str(params.get("target")); tid && !tid->empty()) {
      // Several elements can share a test id (list rows): `targetIndex` picks one, in tree order.
      long target = -1;
      long want = std::max(0LL, asInt(params.get("targetIndex")).value_or(0));
      auto wantTag = asInt(params.get("targetTag"));  // an exact element (touches knows each row's tag)
      long count = 0;
      for (size_t i : hosts) {
        if (auto id = str(reactNodes[i].get("testID")); id && *id == *tid) {
          if (wantTag ? asInt(reactNodes[i].get("tag")) == wantTag : count == want) target = (long)i;
          count++;
        }
      }
      Json tj = Json::object();
      tj.set("testID", Json::string(*tid));
      tj.set("count", Json::number(double(count)));
      tj.set("found", Json::boolean(target >= 0));
      if (target >= 0) {
        if (auto tg = reactNodes[(size_t)target].get("tag")) tj.set("tag", *tg);
        if (isDisabled((size_t)target)) tj.set("disabled", Json::boolean(true));
        auto relation = [&](const Json *who) -> const char * {
          auto tg = who ? asInt(who->get("tag")) : std::nullopt;
          auto it = tg ? hostByTag.find(*tg) : hostByTag.end();
          if (it == hostByTag.end()) return "unrelated";
          long h = (long)it->second;
          if (h == target) return "self";
          for (long a = hostParent[(size_t)h]; a >= 0; a = hostParent[(size_t)a]) if (a == target) return "inside";
          for (long a = hostParent[(size_t)target]; a >= 0; a = hostParent[(size_t)a]) if (a == h) return "ancestor";
          return "unrelated";
        };
        for (const char *k : {"hit", "receiver"}) {
          if (auto w = touch.get(k)) {
            Json copy = *w;
            copy.set("relation", Json::string(relation(w)));
            touch.set(k, std::move(copy));
          }
        }
      }
      out.set("target", std::move(tj));
    }
    out.set("touch", std::move(touch));
    if (screen) out.set("screen", size(screen->w, screen->h));
    out.set("keyboard", keyboard ? keyboard->json() : Json());
    return out;
  }

  // Who holds a touch: the Pressability state of Pressable / Touchable* hosts, from the React tree
  // alone. The platform sends no native snapshot for this command, so reading it while a finger is
  // down (and a trace records) costs no UI-thread time.
  if (cmd == "pressstate") {
    auto match = params.get("match");
    Json list = Json::array();
    for (size_t i : hosts) {
      const Json &rn = reactNodes[i];
      auto ps = rn.get("pressState");
      if (!ps || !matches(rn, match)) continue;
      Json e = Json::object();
      for (const char *k : {"testID", "type", "tag", "pressState"}) {
        if (auto x = rn.get(k)) e.set(k, *x);
      }
      list.push(std::move(e));
    }
    out.set("nodes", std::move(list));
    // The JS responder (any element, Pressable or a plain View with onStartShouldSetResponder), from
    // the native side: iOS isJSResponder, Android's JSResponderHandler.
    if (auto rt = asInt(native.get("jsResponderTag"))) out.set("responderReadable", Json::boolean(true));
    if (auto rt = asInt(native.get("jsResponderTag")); rt && *rt > 0) {
      if (auto it = hostByTag.find(*rt); it != hostByTag.end()) {
        Json r = Json::object();
        for (const char *k : {"testID", "type", "tag"}) {
          if (auto x = reactNodes[it->second].get(k)) r.set(k, *x);
        }
        out.set("responder", std::move(r));
      } else {
        Json r = Json::object();
        r.set("tag", Json::number(double(*rt)));
        out.set("responder", std::move(r));
      }
    }
    return out;
  }

  // `uitq perf nodes`: what the screen costs in nodes. Every host element is a shadow node (and a
  // Yoga node); a View becomes a native view only when Fabric's rule says it must (ViewShadowNode:
  // it forms a view or a stacking context). The reasons are read from the props React passed, so
  // a wrapper that forms a native view for one removable reason can be named.
  if (cmd == "perfnodes") {
    // The app's component that renders a host: the nearest owner that is not React Native's own
    // wrapper (View, Text, ScrollView, ...) or a context / provider.
    auto appOwner = [&](size_t i) -> std::string {
      // Owners stop at the nearest host above: keep climbing through host ancestors.
      for (long h = (long)i, guard = 0; h >= 0 && guard < 400; h = hostParent[(size_t)h], guard++) {
        for (size_t k = owners[(size_t)h].size(); k-- > 0;) {
          const std::string &o = owners[(size_t)h][k];
          if (!uitq::perf::isBuiltinComponent(o) && !uitq::perf::isLibraryComponent(o)) return uitq::perf::componentName(o);
        }
      }
      return "(root)";
    };
    auto styleOf = [&](size_t i) -> const Json * { return reactNodes[i].get("style"); };
    auto propOf = [&](size_t i, const char *k) -> const Json * { return at(reactNodes[i], "props", k); };
    auto sv = [&](size_t i, const char *k) -> const Json * {
      const Json *st = styleOf(i);
      return st ? st->get(k) : nullptr;
    };
    auto nonZero = [](const Json *v) { return v && v->isNum() && v->n != 0; };
    auto colorShown = [](const Json *v) {
      if (!v || v->t == Json::T::Null) return false;
      if (v->isStr()) return v->s != "transparent" && !v->s.empty();
      if (v->isNum()) return (uint32_t(int64_t(v->n)) >> 24) != 0;  // processed ARGB
      return true;
    };
    auto platform = str(native.get("platform"));
    bool android = platform && *platform == "android";
    size_t natives = 0, views = 0, viewsFormed = 0, testIdOnly = 0, notShown = 0;
    Json removable = Json::array();
    Json testIdOnlyList = Json::array();
    std::map<std::string, int> reasonCounts;
    std::map<std::string, std::pair<int, int>> byOwner;  // owner -> {hosts, native views}
    for (size_t i : hosts) {
      // Elements of a screen that is not shown (under a pushed one, an inactive tab) are not this
      // screen's cost, and their missing views are not "flattened".
      if (truthy(reactNodes[i].get("detached"))) {
        notShown++;
        continue;
      }
      bool isNative = nativeOf(reactNodes[i].get("tag")) != nullptr;
      natives += isNative;
      std::string owner = appOwner(i);
      auto &bo = byOwner[owner];
      bo.first++;
      bo.second += isNative;
      auto ty = str(reactNodes[i].get("type"));
      if (!ty || (*ty != "RCTView" && *ty != "View")) continue;
      views++;
      if (!isNative) continue;
      viewsFormed++;
      std::vector<std::string> reasons;
      bool paints = false;
      const Json *collapsable = propOf(i, "collapsable");
      if (collapsable && collapsable->t == Json::T::Bool && !collapsable->b) reasons.push_back("collapsable={false}");
      for (const Json *pe : {propOf(i, "pointerEvents"), sv(i, "pointerEvents")}) {
        if (pe && pe->isStr() && (pe->s == "box-only" || pe->s == "none")) reasons.push_back("pointerEvents " + pe->s);
      }
      if (auto v = str(propOf(i, "nativeID")); v && !v->empty()) reasons.push_back("nativeID");
      if (truthy(propOf(i, "accessible"))) reasons.push_back("accessible");
      if (auto o = sv(i, "opacity"); o && o->isNum() && o->n != 1) reasons.push_back("opacity " + Json::number(o->n).dump());
      if (auto t = sv(i, "transform"); t && ((t->isArr() && !t->a.empty()) || (t->isStr() && !t->s.empty() && t->s != "none"))) reasons.push_back("transform");
      if (auto z = sv(i, "zIndex"); z && z->isNum()) {
        auto pos = str(sv(i, "position"));
        if (!pos || *pos != "static") reasons.push_back("zIndex");
      }
      if (auto d = str(sv(i, "display")); d && *d == "none") reasons.push_back("display none");
      if (auto ov = str(sv(i, "overflow")); ov && (*ov == "hidden" || *ov == "scroll")) reasons.push_back("overflow " + *ov);
      // Fabric's event bits: any of these handlers (onLayout is not one).
      static const std::set<std::string> kEventBits = {"onClick", "onClickCapture", "onGotPointerCapture", "onLostPointerCapture",
          "onMoveShouldSetResponder", "onMoveShouldSetResponderCapture", "onPointerDown", "onPointerDownCapture", "onPointerEnter",
          "onPointerEnterCapture", "onPointerLeave", "onPointerLeaveCapture", "onPointerMove", "onPointerMoveCapture", "onPointerOut",
          "onPointerOutCapture", "onPointerOver", "onPointerOverCapture", "onPointerUp", "onPointerUpCapture", "onResponderEnd",
          "onResponderGrant", "onResponderMove", "onResponderReject", "onResponderRelease", "onResponderStart", "onResponderTerminate",
          "onResponderTerminationRequest", "onShouldBlockNativeResponder", "onStartShouldSetResponder", "onStartShouldSetResponderCapture",
          "onTouchCancel", "onTouchEnd", "onTouchMove", "onTouchStart"};
      {
        bool ev = false;
        for (const char *k : {"events", "handlers"}) {
          if (auto hs = fibers[i].get(k); hs && hs->isArr()) {
            for (auto &h : hs->a) ev = ev || (h.isStr() && kEventBits.count(h.s));
          }
        }
        if (ev) reasons.push_back("event handlers");
      }
      // Android's own (HostPlatformViewTraitsInitializer): elevation, native ripples, focus, layers.
      // iOS has none of these traits (Pressable passes focusable there too, without effect).
      if (android) {
        bool elevated = false;
        for (const Json *e : {sv(i, "elevation"), propOf(i, "elevation")}) elevated = elevated || (e && e->isNum() && e->n != 0);
        if (elevated) reasons.push_back("elevation");
        for (const char *k : {"nativeBackgroundAndroid", "nativeForegroundAndroid"}) {
          if (auto v = propOf(i, k); v && v->t != Json::T::Null) reasons.push_back(k);
        }
        for (const char *k : {"focusable", "hasTVPreferredFocus", "needsOffscreenAlphaCompositing", "renderToHardwareTextureAndroid", "screenReaderFocusable"}) {
          if (truthy(propOf(i, k))) reasons.push_back(k);
        }
      }
      if (auto ao = propOf(i, "experimental_accessibilityOrder"); ao && ao->isArr() && !ao->a.empty()) reasons.push_back("accessibilityOrder");
      if (auto ao = propOf(i, "accessibilityOrder"); ao && ao->isArr() && !ao->a.empty()) reasons.push_back("accessibilityOrder");
      if (colorShown(sv(i, "shadowColor"))) reasons.push_back("shadowColor");
      for (const char *k : {"accessibilityElementsHidden", "accessibilityViewIsModal", "removeClippedSubviews"}) {
        if (truthy(propOf(i, k))) reasons.push_back(k);
      }
      if (auto ia = str(propOf(i, "importantForAccessibility")); ia && *ia != "auto") reasons.push_back("importantForAccessibility");
      for (const char *k : {"cursor", "filter", "mixBlendMode", "isolation"}) {
        if (auto v = sv(i, k); v && v->t != Json::T::Null && !(v->isStr() && (v->s == "auto" || v->s == "normal" || v->s.empty()))) reasons.push_back(k);
      }
      if (colorShown(sv(i, "backgroundColor"))) { reasons.push_back("backgroundColor"); paints = true; }
      // Fabric checks that a border width is defined, not that it is above zero.
      for (const char *k : {"borderWidth", "borderTopWidth", "borderBottomWidth", "borderLeftWidth", "borderRightWidth", "borderStartWidth", "borderEndWidth"}) {
        if (auto b = sv(i, k); b && b->isNum()) {
          reasons.push_back("border");
          paints = paints || b->n > 0;
          break;
        }
      }
      if (auto b = sv(i, "boxShadow"); b && b->t != Json::T::Null && !(b->isArr() && b->a.empty())) { reasons.push_back("boxShadow"); paints = true; }
      for (const char *k : {"backgroundImage", "experimental_backgroundImage"}) {
        if (auto b = sv(i, k); b && b->t != Json::T::Null && !(b->isArr() && b->a.empty())) { reasons.push_back("backgroundImage"); paints = true; }
      }
      if (nonZero(sv(i, "outlineWidth"))) { reasons.push_back("outline"); paints = true; }
      bool hasTestId = false;
      if (auto id = str(reactNodes[i].get("testID")); id && !id->empty()) { reasons.push_back("testID"); hasTestId = true; }
      // Counted by reason, without its value ("opacity", not "opacity 0.4").
      for (auto &r : reasons) {
        bool valued = r.rfind("pointerEvents ", 0) == 0 || r.rfind("opacity ", 0) == 0 || r.rfind("overflow ", 0) == 0;
        reasonCounts[valued ? r.substr(0, r.find(' ')) : r]++;
      }
      if (hasTestId && reasons.size() == 1) {
        testIdOnly++;
        if (testIdOnlyList.a.size() < 1000) testIdOnlyList.push(*reactNodes[i].get("testID"));
      }
      // A wrapper (one child, paints nothing) kept as a native view only by a prop it may not need.
      // Only props that are about the native view itself: accessibility props and nativeID are
      // needed by screen readers and native code, so they are never advice.
      static const std::set<std::string> kRemovable = {"collapsable={false}", "removeClippedSubviews"};
      std::vector<std::string> real;
      for (auto &r : reasons) if (r != "testID") real.push_back(r);
      size_t kids = hostChildren.count((long)i) ? hostChildren[(long)i].size() : 0;
      // Animated components set collapsable={false} themselves (the native driver needs the view).
      bool animated = false;
      for (auto &o : owners[i]) animated = animated || o.rfind("Animated", 0) == 0;
      // Written by the app: React Native's own Views (a ScrollView's content container sets
      // collapsable={false} itself) are not the app's to change.
      bool byApp = owners[i].empty() || !uitq::perf::isBuiltinComponent(owners[i].back());
      if (!paints && !hasTestId && !animated && byApp && kids == 1 && real.size() == 1 && kRemovable.count(real[0]) && removable.a.size() < 50) {
        Json e = Json::object();
        if (auto id = reactNodes[i].get("testID")) e.set("testID", *id);
        if (auto t = reactNodes[i].get("tag")) e.set("tag", *t);
        e.set("owner", Json::string(owner));
        e.set("reason", Json::string(real[0]));
        removable.push(std::move(e));
      }
    }
    // Chains of single-child host elements: each level is a shadow node and a Yoga layout pass.
    Json chains = Json::array();
    {
      std::vector<std::pair<size_t, size_t>> found;  // (top, length)
      std::unordered_set<size_t> inside;
      for (size_t i : hosts) {
        if (inside.count(i)) continue;
        size_t len = 0, cur = i;
        while (hostChildren.count((long)cur) && hostChildren[(long)cur].size() == 1 && len < 200) {
          cur = hostChildren[(long)cur][0];
          inside.insert(cur);
          len++;
        }
        if (len >= 4) found.push_back({i, len + 1});
      }
      std::sort(found.begin(), found.end(), [](auto &a, auto &b) { return a.second > b.second; });
      for (size_t k = 0; k < found.size() && k < 10; k++) {
        Json c = Json::object();
        size_t top = found[k].first;
        c.set("length", Json::number(double(found[k].second)));
        c.set("owner", Json::string(appOwner(top)));
        if (auto id = reactNodes[top].get("testID")) c.set("testID", *id);
        if (auto t = reactNodes[top].get("tag")) c.set("tag", *t);
        chains.push(std::move(c));
      }
    }
    std::vector<std::pair<std::string, std::pair<int, int>>> owners2(byOwner.begin(), byOwner.end());
    std::sort(owners2.begin(), owners2.end(), [](auto &a, auto &b) { return a.second.first > b.second.first; });
    Json top = Json::array();
    for (size_t k = 0; k < owners2.size() && k < 15; k++) {
      Json o = Json::object();
      o.set("owner", Json::string(owners2[k].first));
      o.set("hosts", Json::number(owners2[k].second.first));
      o.set("nativeViews", Json::number(owners2[k].second.second));
      top.push(std::move(o));
    }
    out.set("hosts", Json::number(double(hosts.size() - notShown)));  // the shown screen's, like every count here
    out.set("nativeViews", Json::number(double(natives)));
    out.set("views", Json::number(double(views)));
    out.set("viewsFlattened", Json::number(double(views - viewsFormed)));
    out.set("viewsForTestIDOnly", Json::number(double(testIdOnly)));
    out.set("testIDOnly", std::move(testIdOnlyList));
    out.set("notShown", Json::number(double(notShown)));
    // Why the native Views are native: how many have each reason (a View can have several).
    std::vector<std::pair<std::string, int>> rc(reasonCounts.begin(), reasonCounts.end());
    std::sort(rc.begin(), rc.end(), [](auto &a, auto &b) { return a.second > b.second; });
    Json reasonsJ = Json::array();
    for (auto &kv : rc) {
      Json e = Json::object();
      e.set("reason", Json::string(kv.first));
      e.set("views", Json::number(kv.second));
      reasonsJ.push(std::move(e));
    }
    out.set("reasons", std::move(reasonsJ));
    out.set("removable", std::move(removable));
    out.set("chains", std::move(chains));
    out.set("byOwner", std::move(top));
    return out;
  }

  // Alignment of elements inside a parent, judged in device pixels. Measured on React's layout box
  // (Yoga's frame: exact, on the pixel grid, without transforms), relative to the parent's content
  // box (inside its border and padding). For each axis and each node: its offset from the content
  // box's start edge, centre and end edge; which of them hold; which one the nodes share.
  if (cmd == "align") {
    auto tid = str(params.get("target"));
    if (!tid || tid->empty()) {
      out.set("error", Json::string("align needs a parent test id"));
      return out;
    }
    double scale = 1;
    if (auto sc = native.get("screen"); sc && sc->isObj()) scale = num(sc->get("scale"), 1);
    if (!(scale > 0) || !std::isfinite(scale)) scale = 1;
    long want = std::max(0LL, asInt(params.get("targetIndex")).value_or(0));
    long parent = -1, count = 0;
    for (size_t i : hosts) {
      if (auto id = str(reactNodes[i].get("testID")); id && *id == *tid) {
        if (count == want) parent = (long)i;
        count++;
      }
    }
    if (parent < 0) {
      out.set("error", Json::string("no element has testID \"" + *tid + "\""));
      return out;
    }
    out.set("count", Json::number(double(count)));
    auto styleNum = [&](size_t h, std::initializer_list<const char *> keys) -> std::optional<double> {
      const Json *st = reactNodes[h].get("style");
      if (!st) return std::nullopt;
      for (const char *k : keys) {
        if (auto v = st->get(k); v && v->isNum() && std::isfinite(v->n)) return v->n;
      }
      return std::nullopt;
    };
    auto styleStr = [&](size_t h, const char *k) -> std::string {
      const Json *st = reactNodes[h].get("style");
      auto v = st ? str(st->get(k)) : nullptr;
      return v ? *v : std::string();
    };
    // React Native's precedence: the side, then the axis shorthand, then the all-sides value.
    auto side = [&](size_t h, const char *prefix, const char *edge, const char *axisKey) {
      std::string p(prefix);
      std::string e = p + edge, a = p + axisKey;
      const char *s1 = e.c_str(), *s2 = a.c_str(), *s3 = p.c_str();
      return styleNum(h, {s1, s2, s3}).value_or(0.0);
    };
    auto border = [&](size_t h, const char *edge) {
      std::string k = std::string("border") + edge + "Width";
      return styleNum(h, {k.c_str(), "borderWidth"}).value_or(0.0);
    };
    auto boxOf = [&](size_t h) { return Rect::from(fibers[h].get("box")); };
    auto pb = boxOf((size_t)parent);
    if (!pb) {
      out.set("error", Json::string(*tid + " has no layout"));
      return out;
    }
    Rect content{pb->x + border((size_t)parent, "Left") + side((size_t)parent, "padding", "Left", "Horizontal"),
                 pb->y + border((size_t)parent, "Top") + side((size_t)parent, "padding", "Top", "Vertical"), 0, 0};
    content.w = pb->right() - border((size_t)parent, "Right") - side((size_t)parent, "padding", "Right", "Horizontal") - content.x;
    content.h = pb->bottom() - border((size_t)parent, "Bottom") - side((size_t)parent, "padding", "Bottom", "Vertical") - content.y;

    // The nodes: matching descendants (--nodes), or the parent's own in-flow children.
    std::vector<std::string> globs;
    if (auto ns = params.get("nodes"); ns && ns->isArr()) {
      for (auto &g : ns->a) if (g.isStr() && !g.s.empty()) globs.push_back(g.s);
    }
    auto inside = [&](size_t h) {
      for (long a = hostParent[h]; a >= 0; a = hostParent[(size_t)a]) if (a == parent) return true;
      return false;
    };
    std::vector<size_t> nodes;
    Json skipped = Json::array();
    for (size_t i : hosts) {
      if ((long)i == parent) continue;
      if (globs.empty()) {
        if (hostParent[i] != parent) continue;
      } else {
        auto id = str(reactNodes[i].get("testID"));
        bool hit = false;
        for (auto &g : globs) hit = hit || (id && uitq::globMatch(g, *id));
        if (!hit || !inside(i)) continue;
      }
      auto b = boxOf(i);
      std::string why;
      if (styleStr(i, "position") == "absolute" && globs.empty()) why = "absolutely positioned (not laid out by the parent)";
      else if (styleStr(i, "display") == "none") why = "display none";
      else if (!b || b->w <= 0 || b->h <= 0) why = "zero size";
      if (!why.empty()) {
        Json sk = Json::object();
        if (auto id = reactNodes[i].get("testID")) sk.set("testID", *id);
        sk.set("type", reactNodes[i].get("type") ? *reactNodes[i].get("type") : Json());
        sk.set("why", Json::string(why));
        skipped.push(std::move(sk));
        continue;
      }
      nodes.push_back(i);
    }
    for (auto &g : globs) {
      bool any = false;
      for (size_t i : nodes) if (auto id = str(reactNodes[i].get("testID")); id && uitq::globMatch(g, *id)) any = true;
      if (!any) {
        Json sk = Json::object();
        sk.set("testID", Json::string(g));
        sk.set("why", Json::string("no element with this test id inside " + *tid));
        skipped.push(std::move(sk));
      }
    }

    auto px = [&](double pt) { return std::round(pt * scale * 1000) / 1000; };
    auto fractional = [&](double pt) { double v = pt * scale; return std::fabs(v - std::round(v)) > 0.01; };
    auto r3 = [](double v) { return std::round(v * 1000) / 1000; };
    std::string flexDir = styleStr((size_t)parent, "flexDirection");
    if (flexDir.empty()) flexDir = "column";
    bool rowDir = flexDir.rfind("row", 0) == 0;

    // A wrapping parent (flexWrap wrap) lays its children out in lines: each line is its own row (or
    // column). Cross-axis alignment is judged within each line, and gaps between neighbours on it.
    std::unordered_map<size_t, std::pair<double, double>> lineSpanOf;  // node -> its line's cross extent
    std::unordered_map<size_t, int> lineOf;
    int lineCount = 1;
    {
      std::string wrap = styleStr((size_t)parent, "flexWrap");
      if (globs.empty() && (wrap == "wrap" || wrap == "wrap-reverse") && nodes.size() >= 2) {
        std::vector<size_t> byCross(nodes);
        auto cs = [&](size_t i) { Rect b = *boxOf(i); return rowDir ? b.y : b.x; };
        auto ce = [&](size_t i) { Rect b = *boxOf(i); return rowDir ? b.bottom() : b.right(); };
        std::sort(byCross.begin(), byCross.end(), [&](size_t a, size_t b) { return cs(a) < cs(b); });
        std::vector<std::vector<size_t>> lines;
        double end = -INFINITY;
        for (size_t i : byCross) {
          if (lines.empty() || cs(i) >= end - 0.5) {
            lines.push_back({});
            end = -INFINITY;
          }
          lines.back().push_back(i);
          end = std::max(end, ce(i));
        }
        lineCount = (int)lines.size();
        if (lineCount > 1) {
          for (size_t l = 0; l < lines.size(); l++) {
            double a = INFINITY, b = -INFINITY;
            for (size_t i : lines[l]) a = std::min(a, cs(i)), b = std::max(b, ce(i));
            for (size_t i : lines[l]) lineSpanOf[i] = {a, b}, lineOf[i] = (int)l;
          }
        }
      }
    }

    Json axes = Json::object();
    // A parent's own children are stacked along its main axis, so by default only the cross axis
    // is an alignment question (the main axis is spacing); named nodes are checked on both.
    std::string axisParam = str(params.get("axis")) ? *str(params.get("axis")) : globs.empty() ? (rowDir ? "y" : "x") : "both";
    for (int ax = 0; ax < 2; ax++) {
      bool isX = ax == 0;
      if ((axisParam == "x" && !isX) || (axisParam == "y" && isX)) continue;
      const char *names[3] = {isX ? "left" : "top", "center", isX ? "right" : "bottom"};
      const char *startEdge = isX ? "Left" : "Top", *endEdge = isX ? "Right" : "Bottom", *axisKey = isX ? "Horizontal" : "Vertical";
      const double pc0 = isX ? content.x : content.y, pc1 = isX ? content.right() : content.bottom();
      const bool perLine = lineCount > 1 && isX != rowDir;  // the cross axis of a wrapped parent
      Json list = Json::array();
      int holds[3] = {0, 0, 0};
      double lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
      bool allText = true;
      for (size_t i : nodes) {
        Rect b = *boxOf(i);
        double c0 = pc0, c1 = pc1;  // what it is aligned in: the parent's content, or its flex line
        if (perLine) {
          if (auto it = lineSpanOf.find(i); it != lineSpanOf.end()) c0 = it->second.first, c1 = it->second.second;
        }
        // Text is aligned by its type, not its box: the box holds line height and font padding
        // above and below the letters, and a stretched Text with textAlign center has its box at
        // the start but its letters in the middle. Horizontally: the extent of its drawn lines;
        // vertically: the first line's cap height to the last line's baseline (what designers align).
        std::optional<Rect> textBody;
        if (auto nv = nativeOf(fibers[i].get("tag"))) {
          if (auto tm = nv->get("textMetrics"); tm && tm->isObj()) {
            auto lines = tm->get("lineBoxes");
            auto font = tm->get("font");
            if (lines && lines->isArr() && !lines->a.empty() && font && font->isObj()) {
              double l = INFINITY, r = -INFINITY;
              for (auto &ln : lines->a) {
                l = std::min(l, num(ln.get("left"), INFINITY));
                r = std::max(r, num(ln.get("right"), -INFINITY));
              }
              double firstBase = num(lines->a.front().get("baseline"), NAN), lastBase = num(lines->a.back().get("baseline"), NAN);
              double cap = num(font->get("capHeight"), NAN);
              if (std::isfinite(l) && std::isfinite(r) && r > l && std::isfinite(firstBase) && std::isfinite(lastBase) && cap > 0) {
                textBody = Rect{b.x + l, b.y + firstBase - cap, r - l, lastBase - (firstBase - cap)};
              }
            }
          }
        }
        Rect m = textBody ? *textBody : b;
        double n0 = isX ? m.x : m.y, n1 = isX ? m.right() : m.bottom();
        // Offsets in device pixels: start edge, centre, end edge (positive = towards the end).
        double d[3] = {px(n0) - px(c0), (px(n0) + px(n1)) / 2 - (px(c0) + px(c1)) / 2, px(n1) - px(c1)};
        for (int k = 0; k < 3; k++) {
          lo[k] = std::min(lo[k], d[k]);
          hi[k] = std::max(hi[k], d[k]);
        }
        allText = allText && textBody.has_value();
        double bd[3] = {px(isX ? b.x : b.y) - px(c0), (px(isX ? b.x : b.y) + px(isX ? b.right() : b.bottom())) / 2 - (px(c0) + px(c1)) / 2,
                        px(isX ? b.right() : b.bottom()) - px(c1)};
        // Rounding: Yoga rounds every edge to the pixel grid, so a 1 px difference is rounding
        // when the ideal position was not on a pixel (a fractional padding, margin, border or free
        // space in pixels); a half pixel off centre is rounding when the free space is odd.
        double margin0 = side(i, "margin", startEdge, axisKey), margin1 = side(i, "margin", endEdge, axisKey);
        bool frac0 = fractional(c0) || fractional(margin0) || fractional(side((size_t)parent, "padding", startEdge, axisKey));
        bool frac1 = fractional(c1) || fractional(margin1) || fractional(side((size_t)parent, "padding", endEdge, axisKey));
        double freePx = px(c1) - px(c0) - (px(n1) - px(n0));
        bool oddFree = std::fabs(std::fmod(std::fabs(freePx), 2.0) - 1.0) < 0.01 || std::fabs(freePx - std::round(freePx)) > 0.01;
        Json n = Json::object();
        if (auto id = reactNodes[i].get("testID")) n.set("testID", *id);
        if (auto ty = reactNodes[i].get("type")) n.set("type", *ty);
        if (auto t = reactNodes[i].get("text"); t && t->isStr() && !t->s.empty()) n.set("text", Json::string(uitq::utf8Prefix(t->s, 40)));
        Json rel = Json::object();
        n.set("measuredOn", Json::string(textBody ? (isX ? "text lines (the letters' extent)" : "text (cap height to baseline)") : "layout box"));
        for (int k = 0; k < 3; k++) {
          double a = std::fabs(d[k]);
          bool roundingOk = k == 1 ? (a <= 0.5 + 1e-6 && oddFree) || (a <= 1 + 1e-6 && (frac0 || frac1)) : a <= 1 + 1e-6 && (k == 0 ? frac0 : frac1);
          // Glyphs are not snapped to pixels: half a pixel is the same place.
          // Its box is snapped to the pixel grid (Yoga floors a text's position), so up to 1 px is rounding.
          std::string verdict = a < 0.01 ? "ok" : textBody ? (a <= 0.5 + 1e-6 ? "subpixel" : a <= 1 + 1e-6 ? "rounding" : "off") : roundingOk ? "rounding" : "off";
          if (verdict != "off") holds[k]++;
          Json r = Json::object();
          r.set("px", Json::number(r3(d[k])));
          r.set("pt", Json::number(r3(d[k] / scale)));
          r.set("verdict", Json::string(verdict));
          rel.set(names[k], std::move(r));
        }
        n.set("offsets", std::move(rel));
        if (textBody) {
          // The box's own offsets, so "box at the start, letters centred" is explicit.
          Json boxRel = Json::object();
          for (int k = 0; k < 3; k++) {
            Json r = Json::object();
            r.set("px", Json::number(r3(bd[k])));
            r.set("pt", Json::number(r3(bd[k] / scale)));
            boxRel.set(names[k], std::move(r));
          }
          n.set("boxOffsets", std::move(boxRel));
        }
        // What moves it, so a report can say why.
        Json causes = Json::array();
        if (margin0 != 0) causes.push(Json::string(std::string("margin") + startEdge + " " + fmtNum(margin0)));
        if (margin1 != 0) causes.push(Json::string(std::string("margin") + endEdge + " " + fmtNum(margin1)));
        if (auto as = styleStr(i, "alignSelf"); !as.empty()) causes.push(Json::string("alignSelf " + as));
        if (styleStr(i, "position") == "absolute") causes.push(Json::string("position absolute"));
        if (textBody) {
          if (auto ta = styleStr(i, "textAlign"); !ta.empty() && isX) causes.push(Json::string("textAlign " + ta));
          if (auto lh = styleNum(i, {"lineHeight"}); lh && !isX) causes.push(Json::string("lineHeight " + fmtNum(*lh) + " (space above and below the letters)"));
          if (!isX) {
            const Json *nvt = nativeOf(fibers[i].get("tag"));
            if (auto fp = nvt ? at(*nvt, "textMetrics", "fontPadding") : nullptr; fp && fp->isObj()) {
              causes.push(Json::string("Android font padding (includeFontPadding) adds " + fmtNum(num(fp->get("top"))) + " pt above and " +
                                       fmtNum(num(fp->get("bottom"))) + " pt below the letters"));
            }
          }
        }
        if (auto t = at(reactNodes[i], "style", "transform"); t && t->isArr() && !t->a.empty()) causes.push(Json::string("transform (the drawn position differs from the layout)"));
        // Wrappers between the parent and the node that shift it.
        for (long a = hostParent[i]; a >= 0 && a != parent; a = hostParent[(size_t)a]) {
          double off = side((size_t)a, "padding", startEdge, axisKey) + side((size_t)a, "margin", startEdge, axisKey) + border((size_t)a, startEdge);
          if (off != 0) {
            auto wid = str(reactNodes[(size_t)a].get("testID"));
            auto wty = str(reactNodes[(size_t)a].get("type"));
            causes.push(Json::string("inside " + (wid ? *wid : wty ? *wty : std::string("a view")) + " with " + fmtNum(off) + " pt of padding/margin/border at the " +
                                     std::string(isX ? "left" : "top")));
          }
        }
        if (!causes.a.empty()) n.set("causes", std::move(causes));
        list.push(std::move(n));
      }
      Json a = Json::object();
      a.set("nodes", std::move(list));
      // The relation most nodes share (ties: start, centre, end).
      int best = 0;
      for (int k = 1; k < 3; k++) if (holds[k] > holds[best]) best = k;
      std::string expect = str(params.get("expect")) ? *str(params.get("expect")) : "";
      if (expect == "start") expect = names[0];
      if (expect == "end") expect = names[2];
      int chosen = best;
      for (int k = 0; k < 3; k++) if (expect == names[k]) chosen = k;
      a.set("shared", Json::string(names[chosen]));
      a.set("sharedBy", Json::number(holds[chosen]));
      a.set("aligned", Json::boolean(!nodes.empty() && holds[chosen] == (int)nodes.size()));
      // Aligned with each other, wherever that line is in the parent (texts on one baseline, icons
      // centred on one line): the edge whose offsets agree best.
      if (nodes.size() >= 2) {
        int k = 0;
        for (int j = 1; j < 3; j++) if (hi[j] - lo[j] < hi[k] - lo[k] - 1e-9) k = j;
        double spread = hi[k] - lo[k];
        Json line = Json::object();
        line.set("edge", Json::string(names[k]));
        line.set("spreadPx", Json::number(r3(spread)));
        line.set("atPx", Json::number(r3((hi[k] + lo[k]) / 2)));
        line.set("verdict", Json::string(spread < 0.01 ? "ok" : spread <= 0.5 + 1e-6 ? "subpixel" : spread <= 1 + 1e-6 ? "rounding" : "off"));
        // Texts measured cap height to baseline: their bottom is the (last) baseline.
        if (allText && !isX && k == 2) line.set("edge", Json::string("baseline"));
        a.set("together", std::move(line));
      }
      axes.set(isX ? "x" : "y", std::move(a));
    }
    out.set("axes", std::move(axes));

    // Spacing along the parent's main axis between its in-flow children (when they are direct).
    if (globs.empty() && nodes.size() >= 2) {
      std::vector<std::tuple<int, double, double>> spans;  // line, start, end on the main axis (pt)
      for (size_t i : nodes) {
        Rect b = *boxOf(i);
        int l = lineOf.count(i) ? lineOf[i] : 0;
        spans.push_back(rowDir ? std::make_tuple(l, b.x, b.right()) : std::make_tuple(l, b.y, b.bottom()));
      }
      std::sort(spans.begin(), spans.end());
      Json gaps = Json::array();
      double lo = INFINITY, hi = -INFINITY;
      for (size_t k = 1; k < spans.size(); k++) {
        if (std::get<0>(spans[k]) != std::get<0>(spans[k - 1])) continue;  // the next flex line
        double g = px(std::get<1>(spans[k])) - px(std::get<2>(spans[k - 1]));
        lo = std::min(lo, g);
        hi = std::max(hi, g);
        gaps.push(Json::number(r3(g)));
      }
      const bool anyGap = !gaps.a.empty();
      Json sp = Json::object();
      sp.set("axis", Json::string(rowDir ? "x" : "y"));
      sp.set("gapsPx", std::move(gaps));
      double declared = styleNum((size_t)parent, {rowDir ? "columnGap" : "rowGap", "gap"}).value_or(NAN);
      if (std::isfinite(declared)) sp.set("declaredGap", Json::number(declared));
      if (lineCount > 1) sp.set("lines", Json::number(lineCount));
      double spread = anyGap ? hi - lo : 0;
      sp.set("spreadPx", Json::number(r3(spread)));
      sp.set("verdict", Json::string(spread < 0.01 ? "ok" : spread <= 1 + 1e-6 ? "rounding" : "off"));
      out.set("spacing", std::move(sp));
    }

    Json pj = Json::object();
    pj.set("testID", Json::string(*tid));
    pj.set("box", pb->json());
    pj.set("content", content.json());
    pj.set("scale", Json::number(scale));
    Json flex = Json::object();
    flex.set("flexDirection", Json::string(flexDir));
    for (const char *k : {"justifyContent", "alignItems", "flexWrap"}) {
      auto v = styleStr((size_t)parent, k);
      if (!v.empty()) flex.set(k, Json::string(v));
    }
    if (auto g = styleNum((size_t)parent, {"gap"})) flex.set("gap", Json::number(*g));
    pj.set("flex", std::move(flex));
    out.set("parent", std::move(pj));
    if (!skipped.a.empty()) out.set("skipped", std::move(skipped));
    return out;
  }

  // Every element with touch handlers that is on screen: the point a finger would press (the middle
  // of its visible part) and the view that point hits after paint order and pointerEvents.
  if (cmd == "touchmap") {
    auto match = params.get("match");
    // Hosts that take a tap natively (an RNGH button or single tap, a native control).
    std::unordered_map<size_t, std::string> nativeTapHosts;
    std::unordered_map<size_t, std::vector<std::string>> dragKinds;
    std::unordered_map<size_t, const Json *> dragOffsets;
    std::unordered_map<size_t, std::pair<const Json *, uitq::layers::Box>> dragSlop;
    for (size_t k = 0; k < lm.nodes.size(); k++) {
      const Json *gs = lm.nodes[k].node ? lm.nodes[k].node->get("gestures") : nullptr;
      if (!gs || !gs->isArr()) continue;
      long h = hostOfView(k);
      if (h < 0) continue;
      for (auto &g : gs->a) {
        auto ks = str(g.get("kind"));
        std::string kind = ks ? *ks : "";
        bool tapTaker = kind == "button" || (kind == "tap" && num(g.get("taps"), 1) <= 1 && num(g.get("pointers"), 1) <= 1) ||
                        (kind == "control" && !truthy(g.get("continuous")));
        if (tapTaker && (!g.get("enabled") || truthy(g.get("enabled")))) nativeTapHosts.emplace((size_t)h, kind);
        else if (!tapTaker && !kind.empty() && (!g.get("enabled") || truthy(g.get("enabled")))) {
          dragKinds[(size_t)h].push_back(kind);
          if (auto off = g.get("offsets"); off && off->isObj()) dragOffsets[(size_t)h] = off;
          if (auto hs = g.get("hitSlop"); hs && hs->isObj() && lm.nodes[k].vis) dragSlop[(size_t)h] = {hs, slopRect(*lm.nodes[k].vis, *hs)};
        }
      }
    }
    // Elements that take drags (Gesture Handler pans and pinches, sliders): not tap targets, listed
    // so a swipe there is known to go to them.
    Json dragHosts = Json::array();
    for (size_t i : hosts) {
      auto dk = dragKinds.find(i);
      if (dk == dragKinds.end() || !matches(reactNodes[i], match)) continue;
      Json e = Json::object();
      for (const char *k : {"testID", "type", "tag"}) {
        if (auto x = reactNodes[i].get(k)) e.set(k, *x);
      }
      // A Gesture Handler detector has no test id of its own: name it by the first one inside.
      if (!e.get("testID")) {
        std::vector<size_t> stack{i};
        while (!stack.empty() && !e.get("label")) {
          size_t h = stack.back();
          stack.pop_back();
          if (h != i) {
            if (auto id = str(reactNodes[h].get("testID")); id && !id->empty()) e.set("label", Json::string(*id));
          }
          if (auto hc = hostChildren.find((long)h); hc != hostChildren.end()) {
            for (auto it = hc->second.rbegin(); it != hc->second.rend(); ++it) stack.push_back(*it);
          }
        }
      }
      Json ks = Json::array();
      for (auto &k : dk->second) ks.push(Json::string(k));
      e.set("gestures", std::move(ks));
      if (auto it = dragOffsets.find(i); it != dragOffsets.end()) e.set("offsets", *it->second);
      // Inside a scroll view, a drag goes to one of the two: the pan's offsets decide which.
      for (long a = hostParent[i]; a >= 0; a = hostParent[(size_t)a]) {
        auto aty = str(reactNodes[(size_t)a].get("type"));
        if (aty && aty->find("ScrollView") != std::string::npos) {
          auto aid = str(reactNodes[(size_t)a].get("testID"));
          e.set("inScrollView", Json::string(aid ? *aid : *aty));
          break;
        }
      }
      if (auto t = asInt(reactNodes[i].get("tag")); t) {
        if (auto it = lm.byTag.find(*t); it != lm.byTag.end() && lm.nodes[it->second].vis) {
          auto &v = *lm.nodes[it->second].vis;
          e.set("visibleRect", Rect{v.x, v.y, v.w, v.h}.json());
          // Where it takes a drag that starts there: the visible part its hitSlop leaves.
          if (auto sl = dragSlop.find(i); sl != dragSlop.end()) {
            e.set("hitSlop", *sl->second.first);
            auto &b = sl->second.second;
            double x0 = std::max(v.x, b.x), y0 = std::max(v.y, b.y), x1 = std::min(v.x + v.w, b.x + b.w), y1 = std::min(v.y + v.h, b.y + b.h);
            e.set("hitRect", Rect{x0, y0, std::max(0.0, x1 - x0), std::max(0.0, y1 - y0)}.json());
          }
        }
      }
      dragHosts.push(std::move(e));
    }
    if (!dragHosts.a.empty()) out.set("dragHosts", std::move(dragHosts));
    Json list = Json::array();
    for (size_t i : hosts) {
      const Json &rn = reactNodes[i];
      auto handlersJ = fibers[i].get("handlers");
      auto ty = str(rn.get("type"));
      bool rngh = ty && ty->rfind("RNGestureHandler", 0) == 0;  // its React handler props never take the touch
      bool js = !rngh && handlersJ && handlersJ->isArr() && !handlersJ->a.empty();
      auto nt = nativeTapHosts.find(i);
      if ((!js && nt == nativeTapHosts.end()) || !matches(rn, match)) continue;
      if (auto dv = rn.get("devOverlay")) {
        // Not one of the app's touchables (no a11y or conflict findings): said once, with where it is.
        if (auto t = asInt(rn.get("tag")); t && !out.get("devOverlay")) {
          if (auto it = lm.byTag.find(*t); it != lm.byTag.end() && lm.nodes[it->second].vis) {
            auto &v = *lm.nodes[it->second].vis;
            Json o = Json::object();
            o.set("what", *dv);
            o.set("rect", Rect{v.x, v.y, v.w, v.h}.json());
            out.set("devOverlay", std::move(o));
          }
        }
        continue;
      }
      Json nativeHandlers = Json::array();
      if (nt != nativeTapHosts.end()) nativeHandlers.push(Json::string((nt->second == "control" ? "native:" : "rngh:") + nt->second));
      const Json *handlers = js ? handlersJ : &nativeHandlers;
      // Scroll containers handle gestures over their content; their middle is just content.
      if (auto ty = str(rn.get("type")); ty && ty->find("ScrollView") != std::string::npos) continue;
      auto t = asInt(rn.get("tag"));
      auto it = t ? lm.byTag.find(*t) : lm.byTag.end();
      if (it == lm.byTag.end() || !lm.nodes[it->second].vis) continue;
      auto v = *lm.nodes[it->second].vis;
      double cx = v.x + v.w / 2, cy = v.y + v.h / 2;
      // pointerEvents on it or an ancestor that keeps touches off it: not a touch target at all.
      if (!hittable(it->second)) continue;
      Json e = Json::object();
      if (isDisabled(i)) e.set("disabled", Json::boolean(true));
      if (auto hid = a11yHidden(i); !hid.empty()) e.set("a11yHidden", Json::string(hid));
      for (const char *k : {"testID", "type", "tag", "text", "pressState"}) {
        if (auto x = rn.get(k)) e.set(k, *x);
      }
      if (auto o = rn.get("owners"); o && o->isArr() && !o->a.empty()) e.set("owner", o->a.back());
      e.set("handlers", *handlers);
      // What assistive technology sees: role and label. An accessible element without a label is
      // announced by the text inside it (React Native joins its descendants' text), and text fields,
      // switches and sliders have a role of their own.
      auto role = str(at(rn, "props", "accessibilityRole"));
      if (!role) role = str(at(rn, "props", "role"));
      if (role) e.set("role", Json::string(*role));
      else if (auto ty = str(rn.get("type")); ty && (ty->find("TextInput") != std::string::npos || ty->find("Switch") != std::string::npos ||
                                                     ty->find("Slider") != std::string::npos)) {
        e.set("role", Json::string("implicit"));
      }
      {
        std::string content;
        std::function<void(size_t)> collect = [&](size_t h) {
          if (content.size() >= 120) return;
          if (auto it = texts.find((long)h); it != texts.end() && !it->second.empty()) {
            if (!content.empty()) content += ", ";
            content += it->second;
          } else if (auto l = str(at(reactNodes[h], "props", "accessibilityLabel")); l && !l->empty() && h != i) {
            if (!content.empty()) content += ", ";
            content += *l;
            return;
          }
          if (auto hc = hostChildren.find((long)h); hc != hostChildren.end()) {
            for (size_t c : hc->second) collect(c);
          }
        };
        collect(i);
        if (!content.empty()) e.set("contentText", Json::string(uitq::utf8Prefix(content, 120)));
      }
      auto label = str(at(rn, "props", "accessibilityLabel"));
      if (!label) label = str(at(rn, "props", "aria-label"));
      if (label) e.set("label", Json::string(*label));
      // The point to press: the middle of the visible part, unless the touch there goes to something
      // else (a nested button, a header drawn over it); then the point nearest the middle, on a 7x7
      // grid over the visible part, where the element itself takes the touch.
      auto receiverTag = [](const Json &t) -> std::optional<long long> {
        auto r = t.get("receiver");
        return r ? asInt(r->get("tag")) : std::nullopt;
      };
      Json touch = touchAt(cx, cy);
      auto ownTag = asInt(rn.get("tag"));
      // What takes the middle instead, by name; React Native's dev overlay (LogBox) said as such.
      auto takerName = [&](const Json &t) {
        const Json *w = t.get("receiver") ? t.get("receiver") : t.get("hit");
        if (!w) return std::string("nothing that handles touches");
        if (auto tg = asInt(w->get("tag")); tg) {
          if (auto it = hostByTag.find(*tg); it != hostByTag.end()) {
            for (auto &o : owners[it->second]) if (o.find("LogBox") != std::string::npos) return std::string("the dev overlay (LogBox)");
          }
        }
        if (auto id = str(w->get("testID"))) return *id;
        if (auto ty = str(w->get("type"))) return *ty;
        return std::string("another element");
      };
      if (ownTag && receiverTag(touch) != ownTag) {
        std::string taker = takerName(touch);
        std::vector<std::pair<double, std::pair<double, double>>> grid;
        for (int gy = 0; gy < 7; gy++) {
          for (int gx = 0; gx < 7; gx++) {
            double px = v.x + (gx + 0.5) / 7 * v.w, py = v.y + (gy + 0.5) / 7 * v.h;
            grid.push_back({std::hypot(px - cx, py - cy), {px, py}});
          }
        }
        std::sort(grid.begin(), grid.end(), [](auto &a, auto &b) { return a.first < b.first; });
        for (auto &[d, pt] : grid) {
          Json t2 = touchAt(pt.first, pt.second);
          if (receiverTag(t2) == ownTag) {
            e.set("atReason", Json::string("the middle goes to " + taker + "; pressed where this one takes the touch"));
            cx = pt.first;
            cy = pt.second;
            touch = std::move(t2);
            break;
          }
        }
      }
      Json c = Json::object();
      c.set("x", Json::number(std::round(cx * 10) / 10));
      c.set("y", Json::number(std::round(cy * 10) / 10));
      e.set("at", std::move(c));
      // The touch lands on something that is not part of this element and not an ancestor of it:
      // the element is under another one (a sheet, a scrim, a header), not in a responder conflict.
      if (auto hit = touch.get("hit")) {
        auto ht = asInt(hit->get("tag"));
        auto hh = ht ? hostByTag.find(*ht) : hostByTag.end();
        long hitHost = hh == hostByTag.end() ? -1 : (long)hh->second;
        bool related = false;
        for (long a = hitHost; a >= 0 && !related; a = hostParent[(size_t)a]) related = (size_t)a == i;
        for (long a = hostParent[i]; a >= 0 && hitHost >= 0 && !related; a = hostParent[(size_t)a]) related = a == hitHost;
        if (!related) e.set("coveredBy", *hit);
      }
      e.set("touch", std::move(touch));
      list.push(std::move(e));
    }
    out.set("nodes", std::move(list));
    return out;
  }

  if (cmd == "covered") {
    double minShare = num(params.get("min"), 0.01);
    auto match = params.get("match");
    Json list = Json::array();
    for (size_t i : hosts) {
      const Json &rn = reactNodes[i];
      if (!matches(rn, match)) continue;
      auto t = asInt(rn.get("tag"));
      auto it = t ? lm.byTag.find(*t) : lm.byTag.end();
      if (it == lm.byTag.end() || !lm.nodes[it->second].vis) continue;
      if (!rn.get("testID") && !truthy(params.get("all"))) continue;
      layers::Coverage c = coverageOf(i, it->second, 10);
      if (c.opaque + c.unknown + c.translucent < minShare) continue;
      Json e = Json::object();
      for (const char *k : {"testID", "type", "tag", "text"}) {
        if (auto v = rn.get(k)) e.set(k, *v);
      }
      e.set("status", Json::string(statusOf(nativeOf(rn.get("tag")), true, keyboard, &rn)));
      auto v = lm.nodes[it->second].vis;
      e.set("rect", Rect{v->x, v->y, v->w, v->h}.json());
      e.set("coverage", coverageJson(c));
      // An intentional stack (avatars with marginLeft -8, stacked cards): covered only by its own
      // siblings, which overlap their neighbours by the same amount along one axis.
      if (long par = hostParent[i]; par >= 0 && !c.by.empty()) {
        auto insideSibling = [&](size_t view) {
          for (long h = hostOfView(view); h >= 0; h = hostParent[(size_t)h]) {
            if (hostParent[(size_t)h] == par) return (size_t)h != i;
          }
          return false;
        };
        bool siblingsOnly = true;
        for (auto &b : c.by) siblingsOnly = siblingsOnly && insideSibling(b.index);
        std::vector<Rect> boxes;
        if (siblingsOnly) {
          for (size_t k : hostChildren[par]) {
            if (auto b = Rect::from(fibers[k].get("box")); b && b->w > 0 && b->h > 0) boxes.push_back(*b);
          }
        }
        for (int ax = 0; ax < 2 && boxes.size() >= 2; ax++) {
          bool horizontal = ax == 0;
          auto sorted = boxes;
          std::sort(sorted.begin(), sorted.end(), [&](const Rect &a, const Rect &b) { return horizontal ? a.x < b.x : a.y < b.y; });
          double lo = INFINITY, hi = -INFINITY;
          for (size_t k = 1; k < sorted.size(); k++) {
            double o = horizontal ? sorted[k - 1].right() - sorted[k].x : sorted[k - 1].bottom() - sorted[k].y;
            lo = std::min(lo, o);
            hi = std::max(hi, o);
          }
          if (lo > kEps && hi - lo <= kEps) {
            Json st = Json::object();
            st.set("overlap", Json::number(round1((lo + hi) / 2)));
            st.set("count", Json::number(double(sorted.size() - 1)));
            st.set("axis", Json::string(horizontal ? "x" : "y"));
            e.set("stack", std::move(st));
            break;
          }
        }
      }
      list.push(std::move(e));
    }
    out.set("nodes", std::move(list));

    // Overlays: views that cover (nearly) the whole screen and are drawn over other content.
    Json overlays = Json::array();
    if (lm.screen) {
      const int g = 20;
      std::unordered_map<size_t, int> hides;
      for (int gy = 0; gy < g; gy++) {
        for (int gx = 0; gx < g; gx++) {
          auto st = layers::stackAt(lm, lm.screen->x + (gx + 0.5) / g * lm.screen->w, lm.screen->y + (gy + 0.5) / g * lm.screen->h);
          long top = -1;
          for (size_t v : st) {
            if (top < 0) {
              if (lm.nodes[v].paints()) top = (long)v;
              continue;
            }
            // Something that paints below the top view and is not one of its ancestors: hidden content.
            if (lm.nodes[v].paints() && !lm.inside(v, (size_t)top)) {
              hides[(size_t)top]++;
              break;
            }
          }
        }
      }
      double screenArea = lm.screen->area();
      std::set<size_t> listed;
      for (auto &[v, n] : hides) {
        const layers::Painted &p = lm.nodes[v];
        if (!p.vis || p.vis->area() < 0.9 * screenArea || n < g * g / 4) continue;
        Json d = describeView(v);
        d.set("coversScreen", Json::number(std::round(p.vis->area() / screenArea * 1000) / 1000));
        d.set("drawnOverContent", Json::number(std::round(double(n) / (g * g) * 1000) / 1000));
        // Does a touch in the middle of the screen land on the overlay (or something inside it)?
        bool blocks = false;
        // Inside it natively, or in React's tree (Fabric's native views need not nest like React's: a
        // Modal's card is not a native child of its backdrop).
        auto reactInside = [&](size_t outer, size_t inner) {
          long ho = hostOfView(outer);
          if (ho < 0) return false;
          for (long h = hostOfView(inner); h >= 0; h = hostParent[(size_t)h]) if (h == ho) return true;
          return false;
        };
        for (size_t w : layers::stackAt(lm, lm.screen->w / 2, lm.screen->h / 2)) {
          if (!hittable(w)) continue;
          blocks = w == v || lm.inside(v, w) || reactInside(v, w);
          break;
        }
        d.set("blocksTouches", Json::boolean(blocks));
        overlays.push(std::move(d));
        listed.insert(v);
      }
      // A full-screen layer that draws nothing but takes the touches over the app (a modal sheet's
      // transparent scrim): nothing is drawn over the content, yet a finger reaches none of it.
      double cx = lm.screen->x + lm.screen->w / 2, cy = lm.screen->y + lm.screen->h / 2;
      // What takes a touch there: React's hit test, or a native taker (a control, or a library
      // container that intercepts touches itself, as a bottom sheet's host does with its scrim).
      auto nativeTaker = [&](size_t v) {
        const Json *gs = lm.nodes[v].node ? lm.nodes[v].node->get("gestures") : nullptr;
        if (!gs || !gs->isArr()) return false;
        for (auto &g : gs->a) {
          auto k = str(g.get("kind"));
          if (k && (*k == "control" || *k == "button" || *k == "intercept" || *k == "tap")) return true;
        }
        return false;
      };
      long first = -1;
      // iOS answers with UIKit's own hit test at the middle (nativeHit): that view takes the finger.
      for (size_t v = 0; v < lm.nodes.size() && first < 0; v++) if (lm.nodes[v].nativeHit) first = (long)v;
      if (first < 0) {
        for (size_t w : layers::touchStackAt(lm, cx, cy)) {
          if (hittable(w) || nativeTaker(w)) {
            first = (long)w;
            break;
          }
        }
      }
      // The view that takes the finger is the catcher itself, when it spans most of the screen (not
      // all of it: a sheet's scrim spans the app's body between its header and the home indicator,
      // 83 % of a phone screen) over something painted below it and outside it. Not a large container
      // around a smaller view that took it: that container takes touches only where its child is (an
      // inline sheet's host around its card).
      long catcher = -1;
      if (first >= 0) {
        const layers::Painted &p = lm.nodes[(size_t)first];
        if (p.vis && p.vis->area() >= 0.6 * screenArea) {
          for (size_t q : layers::stackAt(lm, cx, cy)) {
            if (q == (size_t)first || lm.inside((size_t)first, q) || lm.inside(q, (size_t)first) || !lm.nodes[q].paints()) continue;
            if (lm.nodes[q].order < p.order) catcher = first;
          }
        }
      }
      bool covered = false;
      for (size_t v : listed) covered = covered || catcher == (long)v || (catcher >= 0 && (lm.inside(v, (size_t)catcher) || lm.inside((size_t)catcher, v)));
      if (catcher >= 0 && !covered && !lm.nodes[(size_t)catcher].paints()) {
        Json d = describeView((size_t)catcher);
        d.set("coversScreen", Json::number(std::round(lm.nodes[(size_t)catcher].vis->area() / screenArea * 1000) / 1000));
        d.set("drawnOverContent", Json::number(0));
        d.set("transparent", Json::boolean(true));
        d.set("blocksTouches", Json::boolean(true));
        overlays.push(std::move(d));
      }
    }
    out.set("overlays", std::move(overlays));

    // zIndex that does not decide the order: siblings that overlap but draw in another order than
    // zIndex (then source order) says, e.g. Android elevation beating zIndex.
    Json conflicts = Json::array();
    for (auto &[parent, kids] : hostChildren) {
      if (kids.size() < 2 || kids.size() > 200) continue;
      bool anyZ = false;
      for (size_t c : kids) anyZ = anyZ || at(reactNodes[c], "style", "zIndex") || [&] {
        auto t = asInt(reactNodes[c].get("tag"));
        auto it = t ? lm.byTag.find(*t) : lm.byTag.end();
        return it != lm.byTag.end() && lm.nodes[it->second].z != 0;
      }();
      if (!anyZ) continue;
      for (size_t a = 0; a < kids.size(); a++) {
        for (size_t b = a + 1; b < kids.size(); b++) {
          size_t A = kids[a], B = kids[b];
          auto ta = asInt(reactNodes[A].get("tag")), tb = asInt(reactNodes[B].get("tag"));
          auto ia = ta ? lm.byTag.find(*ta) : lm.byTag.end(), ib = tb ? lm.byTag.find(*tb) : lm.byTag.end();
          if (ia == lm.byTag.end() || ib == lm.byTag.end()) continue;
          const layers::Painted &pa = lm.nodes[ia->second], &pb = lm.nodes[ib->second];
          if (!pa.vis || !pb.vis || !pa.vis->intersects(*pb.vis)) continue;
          double za = num(at(reactNodes[A], "style", "zIndex"), 0), zb = num(at(reactNodes[B], "style", "zIndex"), 0);
          bool bShouldBeAbove = zb > za || (zb == za);  // B comes later in source order
          bool bIsAbove = pb.order > pa.order;
          if (bShouldBeAbove == bIsAbove) continue;
          size_t drawnAbove = bIsAbove ? B : A, declaredAbove = bIsAbove ? A : B;
          Json cf = Json::object();
          Json up = describeView(bIsAbove ? ib->second : ia->second), down = describeView(bIsAbove ? ia->second : ib->second);
          up.set("zIndex", Json::number(num(at(reactNodes[drawnAbove], "style", "zIndex"), 0)));
          down.set("zIndex", Json::number(num(at(reactNodes[declaredAbove], "style", "zIndex"), 0)));
          cf.set("drawnAbove", std::move(up));
          cf.set("declaredAbove", std::move(down));
          cf.set("reason", Json::string(lm.nodes[bIsAbove ? ib->second : ia->second].z != lm.nodes[bIsAbove ? ia->second : ib->second].z
                                            ? "native z (elevation / translationZ / zPosition) differs and wins over zIndex"
                                            : "drawing order differs from zIndex"));
          conflicts.push(std::move(cf));
        }
      }
    }
    out.set("zConflicts", std::move(conflicts));
    if (screen) out.set("screen", size(screen->w, screen->h));
    return out;
  }

  Json joined = Json::array();
  std::unordered_set<size_t> shown;
  auto match = params.get("match");
  for (size_t i : hosts) {
    const Json &rn = reactNodes[i];
    auto tagJ = rn.get("tag");
    const Json *nv = nativeOf(tagJ);
    std::string status = statusOf(nv, tagJ != nullptr, keyboard, &rn);
    // On screen, but hidden behind opaque views drawn over it (a header, a sheet, another screen).
    if (status == "visible" && cmd != "tree") {
      if (auto t = asInt(tagJ); t) {
        if (auto it = lm.byTag.find(*t); it != lm.byTag.end() && coverageOf(i, it->second, 6).opaque >= 0.99) status = "covered";
      }
    }
    // Cut by a container's rounded corners (overflow hidden with borderRadius): part of it is not drawn.
    std::optional<double> drawnShare;
    if ((status == "visible" || status == "clipped" || status == "covered") && cmd != "tree") {
      if (auto t = asInt(tagJ); t) {
        if (auto it = lm.byTag.find(*t); it != lm.byTag.end() && !lm.nodes[it->second].roundClips.empty()) {
          double share = layers::shownShare(lm, it->second);
          if (share < 0.995) {
            drawnShare = std::round(share * 1000) / 1000;
            if (status == "visible") status = "clipped";
          }
        }
      }
    }
    if (shownStatus(status)) shown.insert(i);
    // Only a text input host takes the state of the field it wraps; containers never inherit it.
    auto hostType = str(rn.get("type"));
    const Json *input = hostType && hostType->find("TextInput") != std::string::npos ? inputOf(nv)
                        : (nv && nv->get("input") && nv->get("input")->isObj() ? nv->get("input") : nullptr);
    if (visibleOnly && !shown.count(i)) continue;
    if (!matches(rn, match)) continue;

    auto layout = Rect::from(rn.get("layout"));
    auto box = Rect::from(rn.get("box"));
    const HostGeom &g = geom[i];
    // Moved: this element or an ancestor is transformed (natively, or by a declared transform) or
    // driven by Animated / Reanimated.
    bool moved = false;
    for (long h = (long)i; h >= 0 && !moved; h = hostParent[(size_t)h]) {
      if (kindOf((size_t)h) != kHost) continue;
      const Json &hn = reactNodes[(size_t)h];
      if (auto tr = at(hn, "style", "transform"); tr && ((tr->isArr() && !tr->a.empty()) || tr->isStr())) moved = true;
      if (auto o = hn.get("owners"); o && o->isArr()) {
        for (auto &ow : o->a) moved = moved || (ow.isStr() && (ow.s.rfind("AnimatedComponent(", 0) == 0 || ow.s.rfind("Animated(", 0) == 0));
      }
      if (auto hv = nativeOf(fibers[(size_t)h].get("tag")); hv && truthy(hv->get("transformed"))) moved = true;
      // Inside a host that moves its content (a sheet's card at its detent): placed there on purpose.
      if (h != (long)i && fibers[(size_t)h].get("originOffset") && !geom[(size_t)h].scroll) moved = true;
    }
    std::optional<Rect> bounds = screen;
    if (nv) {
      if (auto w = idx.windowOf.find(nv); w != idx.windowOf.end()) bounds = w->second;
    }
    Json fit = analyzeFit(nv, *rn.get("style"), *rn.get("props"), box ? box : layout, g.frame, g.clips, g.scroll,
                          g.inSvg ? std::nullopt : g.clips ? g.painted : g.placed, bounds, g.inSvg ? kScrollX | kScrollY : g.scrollAxes, input, keyboard, moved);
    // Text nobody can read: drawn fully transparent (wherever it is scrolled), or in the colour of the
    // opaque background under it on screen (its own, or the first opaque view below its middle).
    bool onScreen = status == "visible" || status == "clipped" || status == "covered";
    if (nv && nv->get("textMetrics") && (onScreen || status == "offscreen" || status == "keyboard")) {
      auto rgba = [](const Json *c) -> std::optional<std::array<int, 4>> {
        auto s = str(c);
        if (!s || s->size() != 9 || (*s)[0] != '#') return std::nullopt;
        std::array<int, 4> v{};
        for (int k = 0; k < 4; k++) {
          char *end = nullptr;
          std::string part = s->substr(1 + 2 * k, 2);
          long x = std::strtol(part.c_str(), &end, 16);
          if (end != part.c_str() + 2) return std::nullopt;
          v[k] = (int)x;
        }
        return v;
      };
      const Json *ts = at(*nv, "style", "text");
      auto tc = rgba(ts ? ts->get("color") : nullptr);
      std::string why;
      if (tc && (*tc)[3] < 5) why = "its color is fully transparent (" + *str(ts->get("color")) + ")";
      else if (tc && onScreen) {
        auto t = asInt(rn.get("tag"));
        auto it = t ? lm.byTag.find(*t) : lm.byTag.end();
        if (it != lm.byTag.end() && lm.nodes[it->second].vis) {
          const layers::Painted &self = lm.nodes[it->second];
          double cx = self.vis->x + self.vis->w / 2, cy = self.vis->y + self.vis->h / 2;
          auto bgOf = [&](const layers::Painted &p) -> const Json * {
            if (!p.node || p.opaqueContent) return nullptr;  // an image drawn over its background
            if (auto b = at(*p.node, "style", "backgroundColor")) return b;
            return p.node->get("backgroundColor");
          };
          // The first thing drawn under its middle, when it is opaque. A translucent background (a dark
          // scrim over a white page), an image or other content there has no single colour: nothing is
          // compared.
          const Json *under = nullptr;
          if (self.opaque()) under = bgOf(self);
          else {
            for (size_t q : layers::stackAt(lm, cx, cy)) {
              if (lm.nodes[q].order >= self.order || !lm.nodes[q].paints()) continue;
              if (lm.nodes[q].opaque()) under = bgOf(lm.nodes[q]);
              break;
            }
          }
          auto bc = rgba(under);
          if (bc && (*tc)[3] >= 5) {
            int d = std::max({std::abs((*tc)[0] - (*bc)[0]), std::abs((*tc)[1] - (*bc)[1]), std::abs((*tc)[2] - (*bc)[2])});
            if (d <= 8) why = "its color " + *str(ts->get("color")) + " is the same as the background under it (" + *str(under) + ")";
          }
        }
      }
      if (!why.empty()) {
        Json is = Json::object();
        is.set("kind", Json::string("invisible-text"));
        is.set("why", Json::string(why));
        if (auto iss = fit.get("issues"); iss && iss->isArr()) {
          Json copy = *iss;
          copy.push(std::move(is));
          fit.set("issues", std::move(copy));
        }
        fit.set("verdict", Json::string("invisible-text"));
      }
    }
    // A screen that is not shown (an inactive tab, under a pushed screen) has no native views: its
    // layout says nothing about what a user sees, so it is not judged.
    if (status == "detached") {
      fit = Json::object();
      fit.set("verdict", Json::string("not-judged"));
      fit.set("why", Json::string("its screen is not shown (an inactive tab, or under another screen)"));
      fit.set("issues", Json::array());
    }
    std::string verdict = *str(fit.get("verdict"));
    if (cmd == "squeezed" && (verdict == "fits" || verdict == "not-judged" || (verdict == "wraps" && !wraps))) continue;
    // React Native's dev overlay (the LogBox toast's message and views) is not the app's layout.
    if (cmd == "squeezed" && rn.get("devOverlay")) continue;

    Json j = Json::object();
    for (const char *k : {"tag", "type", "testID", "text", "pressState"}) {
      if (auto v = rn.get(k)) j.set(k, *v);
    }
    if (auto hs = fibers[i].get("handlers"); hs && hs->isArr() && !hs->a.empty()) j.set("handlers", *hs);
    for (const char *k : {"accessibilityRole", "role", "accessibilityLabel", "aria-label", "accessible"}) {
      if (auto v = at(rn, "props", k)) j.set(k, *v);
    }
    if (auto hid = a11yHidden(i); !hid.empty()) j.set("a11yHidden", Json::string(hid));
    if (auto oo = fibers[i].get("originOffset")) j.set("originOffset", *oo);  // it moves its children (scroll, sheet card)
    if (truthy(fibers[i].get("rtl"))) j.set("rtl", Json::boolean(true));  // a scroll view laid out right to left
    // A library's modal (a modal bottom sheet's host) while it is open: Back closes it, as it closes a
    // Modal. A sheet kept mounted while closed sits at index 0 (its closed detent): not shown.
    if (truthy(at(rn, "props", "modal"))) {
      const Json *index = at(rn, "props", "index");
      if (!(index && index->isNum() && index->n <= 0)) {
        j.set("modal", Json::boolean(true));
        // What is in it, by the first test id inside (the host itself is the library's view).
        std::vector<long> todo{(long)i};
        for (size_t seen = 0; !todo.empty() && seen < 2000; seen++) {
          long h = todo.front();
          todo.erase(todo.begin());
          if (h != (long)i) {
            if (auto id = str(reactNodes[(size_t)h].get("testID")); id && !id->empty()) {
              j.set("modalContent", Json::string(*id));
              break;
            }
          }
          if (auto ch = hostChildren.find(h); ch != hostChildren.end()) todo.insert(todo.end(), ch->second.begin(), ch->second.end());
        }
      }
    }
    j.set("status", Json::string(status));
    if (drawnShare) j.set("drawnShare", Json::number(*drawnShare));
    if (input) j.set("input", *input);
    // A nested Text has no view of its own: measure its run inside the paragraph that draws it.
    if (!nv && isTextHost(hostType)) {
      if (auto span = nestedTextSpan(i)) j.set("textSpan", *span);
    }

    // Declared (React) vs rendered (native) styles, normalized to one schema, with the differences.
    Json styles = Json::object();
    {
      std::vector<const Json *> chain;
      for (long h = hostParent[i]; h >= 0 && isTextHost(str(fibers[h].get("type"))); h = hostParent[h]) {
        chain.insert(chain.begin(), reactNodes[(size_t)h].get("style"));
      }
      auto type = str(rn.get("type"));
      // Text inputs draw text too: their declared text styles are compared like a Text's.
      bool isText = isTextHost(type) || (type && type->find("TextInput") != std::string::npos);
      auto size = layout ? layout : box;
      Json react = reactStyles(*rn.get("style"), chain, isText, size ? size->w : 0, size ? size->h : 0, rn.get("props"), type);
      Json native = nativeStyleOf(nv, type);
      styles.set("react", react);
      styles.set("native", native);
      // Reanimated / Animated drive the native view directly; React's props keep the initial style, so
      // a declared value that differs from the rendered one is stale, not a mismatch. `owners` is the
      // chain of components between the nearest host above and this host: the ones that render it
      // (Animated.View, or createAnimatedComponent(Pressable) -> Pressable -> View).
      bool animated = false;
      if (auto o = rn.get("owners"); o && o->isArr()) {
        for (size_t k = 0; k < o->a.size(); k++) {
          animated = animated || (o->a[k].isStr() && (o->a[k].s.rfind("AnimatedComponent(", 0) == 0 || o->a[k].s.rfind("Animated(", 0) == 0));
        }
      }
      if (animated) styles.set("animated", Json::boolean(true));
      styles.set("diffs", nv && !animated ? styleDiffs(react, native, isText, platformName) : Json::array());
      // A container's visible text is usually a child Text (a button label, a tab title): report the
      // first Text descendant's declared and rendered text styles with the container.
      if (!isText && !react.get("text")) {
        std::vector<std::pair<size_t, int>> queue;
        for (size_t c : hostChildren[(long)i]) queue.push_back({c, 1});
        for (size_t qi = 0; qi < queue.size() && qi < 200; qi++) {
          auto [c, depth] = queue[qi];
          auto ct = str(reactNodes[c].get("type"));
          if (isTextHost(ct)) {
            std::vector<const Json *> cchain;
            for (long h = hostParent[c]; h >= 0 && isTextHost(str(fibers[h].get("type"))); h = hostParent[h]) cchain.insert(cchain.begin(), reactNodes[(size_t)h].get("style"));
            auto cl = Rect::from(reactNodes[c].get("layout"));
            Json cr = reactStyles(*reactNodes[c].get("style"), cchain, true, cl ? cl->w : 0, cl ? cl->h : 0);
            Json cn = nativeStyleOf(nativeOf(reactNodes[c].get("tag")), ct);
            Json dt = Json::object();
            if (auto id = reactNodes[c].get("testID")) dt.set("testID", *id);
            if (auto t = cr.get("text")) dt.set("react", *t);
            if (auto t = cn.get("text")) dt.set("native", *t);
            if (dt.get("react") || dt.get("native")) styles.set("descendantText", std::move(dt));
            break;
          }
          if (depth < 4) for (size_t g : hostChildren[(long)c]) queue.push_back({g, depth + 1});
        }
      }
    }

    if (stylesCmd) {
      // Elements with a test id are always listed (a design reference may check them); others only
      // when they carry styles.
      if (!rn.get("testID") && styles.get("react")->o.empty() && styles.get("native")->o.empty()) continue;
      if (params.get("diffsOnly") && truthy(params.get("diffsOnly")) && styles.get("diffs")->a.empty()) continue;
      for (auto &kv : styles.o) j.set(kv.first, kv.second);
      if (nv && nv->get("screenFrame")) j.set("screenFrame", *nv->get("screenFrame"));
      if (nv && nv->get("screenVisibleRect")) j.set("screenVisibleRect", *nv->get("screenVisibleRect"));
      joined.push(std::move(j));
      continue;
    }

    if (fitCmd) {
      j.set("verdict", Json::string(verdict));
      for (auto &kv : fit.o) {
        if (kv.first != "verdict") j.set(kv.first, kv.second);
      }
      if (nv && nv->get("screenFrame")) j.set("screenFrame", *nv->get("screenFrame"));
      joined.push(std::move(j));
      continue;
    }

    j.set("owners", *rn.get("owners"));
    if (auto s = rn.get("style"); s && !s->o.empty()) j.set("style", *s);

    Json react = Json::object();
    for (const char *k : {"layout", "box", "screenLayout"}) {
      if (auto v = rn.get(k)) react.set(k, *v);
    }
    j.set("react", std::move(react));

    if (nv) {
      Json nat = Json::object();
      for (const char *k : {"cls", "frame", "screenFrame", "visibleRect", "screenVisibleRect", "clips", "scroll", "contentSize", "contentOffset", "zoomScale"}) {
        if (auto v = nv->get(k)) nat.set(k, *v);
      }
      // iOS tags a wrapper component view; the UIScrollView with the offset is its direct child.
      if (!truthy(nv->get("scroll"))) {
        if (auto kids = nv->get("children"); kids && kids->isArr()) {
          for (auto &c : kids->a) {
            if (!truthy(c.get("scroll"))) continue;
            nat.set("scroll", Json::boolean(true));
            for (const char *k : {"contentSize", "contentOffset", "zoomScale"}) {
              if (auto v = c.get(k)) nat.set(k, *v);
            }
            break;
          }
        }
      }
      // SVG shapes: the geometry (fill path bounds without stroke) is the platform-independent frame.
      if (auto st = nv->get("style")) {
        if (auto svg = st->get("svg")) {
          if (auto g = svg->get("geometry"); g && Rect::from(g)) nat.set("geometry", *g);
        }
      }
      j.set("native", std::move(nat));

      auto frame = Rect::from(nv->get("frame"));
      // Inside an SVG canvas React lays every shape out at the canvas size while the native view is
      // the shape itself: no layout comparison there.
      if (layout && frame && !g.inSvg) {
        Json delta = Json::object();
        bool mismatch = false;
        for (auto [k, d] : {std::pair<const char *, double>{"x", frame->x - layout->x},
                            {"y", frame->y - layout->y},
                            {"w", frame->w - layout->w},
                            {"h", frame->h - layout->h}}) {
          delta.set(k, Json::number(round1(d)));
          mismatch = mismatch || std::fabs(round1(d)) > kEps;
        }
        j.set("delta", std::move(delta));
        j.set("mismatch", Json::boolean(mismatch));
      }
    }
    if (g.frame && g.painted) j.set("contentRect", g.frame->unite(*g.painted).json());
    if (cmd == "measure") {
      // Ancestor host tags, nearest first: lets a client tell an element's parents from its children.
      Json anc = Json::array();
      for (long h = hostParent[i]; h >= 0 && anc.a.size() < 64; h = hostParent[(size_t)h]) {
        if (auto t = reactNodes[(size_t)h].get("tag")) anc.push(*t);
      }
      if (!anc.a.empty()) j.set("ancestors", std::move(anc));
    }
    // What is drawn over this element (overlays, headers, siblings with a higher z).
    if (auto t = asInt(rn.get("tag")); t && cmd == "measure") {
      if (auto it = lm.byTag.find(*t); it != lm.byTag.end() && lm.nodes[it->second].vis) {
        layers::Coverage c = coverageOf(i, it->second, 10);
        // Unknown cover too (a view whose pixels cannot be judged: Skia, video, a web view).
        if (c.opaque + c.translucent + c.unknown > 0) j.set("coveredBy", coverageJson(c));
      }
    }
    j.set("fit", std::move(fit));
    j.set("styles", std::move(styles));
    joined.push(std::move(j));
  }

  if (cmd == "tree") {
    // Output nesting is capped so the reply stays parseable (and the stack bounded) for pathological trees.
    std::function<bool(size_t, Json &, int)> tree = [&](size_t i, Json &into, int depth) {
      Json kids = Json::array();
      auto &children = hostChildren[(long)i];
      if (depth < kMaxTreeDepth) {
        for (size_t c : children) tree(c, kids, depth + 1);
      }
      if (visibleOnly && !shown.count(i) && kids.a.empty()) return false;
      Json node = reactNodes[i];
      if (depth >= kMaxTreeDepth && !children.empty()) node.set("childrenOmitted", Json::number(double(children.size())));
      node.set("children", std::move(kids));
      into.push(std::move(node));
      return true;
    };
    Json react = Json::array();
    for (size_t c : hostChildren[-1]) tree(c, react, 0);
    out.set("react", std::move(react));
    out.set("native", std::move(native));
  }
  if (screen) out.set("screen", size(screen->w, screen->h));
  out.set("keyboard", keyboard ? keyboard->json() : Json());

  // Test ids used by more than one mounted React host make selectors ambiguous; report them.
  std::unordered_map<std::string, int> testIDCount;
  for (size_t i : hosts) {
    if (auto id = str(reactNodes[i].get("testID"))) testIDCount[*id]++;
  }
  Json duplicates = Json::array();
  for (size_t i : hosts) {
    auto id = str(reactNodes[i].get("testID"));
    if (id && testIDCount[*id] > 1) {
      bool seen = false;
      for (auto &d : duplicates.a) seen = seen || d.s == *id;
      if (!seen) duplicates.push(Json::string(*id));
    }
  }
  if (!duplicates.a.empty()) out.set("duplicateTestIDs", duplicates);

  if (cmd == "testids") {
    out.set("testIDs", testIDs(hosts, reactNodes, idx, nativeOf, visibleOnly, params.get("match"), keyboard));
    return out;
  }
  out.set(fitCmd || stylesCmd ? "nodes" : "joined", std::move(joined));
  return out;
}

} // namespace

uitq::Json uitq::buildQuery(const std::string &cmd, const Json &params, Json native, const Json &raw, const std::string &error) {
  return build(cmd, params, std::move(native), raw, error);
}

extern "C" char *UiTreeQueryBuild(const char *cmd, const char *params, const char *native, const char *react, const char *error) {
  std::string result;
  try {
    result = build(cmd ? cmd : "", Json::parse(params ? params : "{}"), Json::parse(native ? native : "null"), Json::parse(react ? react : "null"),
                   error ? error : "")
                 .dump();
  } catch (...) {
    result = "{\"error\":\"query failed\"}";  // never into the app (a JNI caller would abort)
  }
  char *buf = static_cast<char *>(std::malloc(result.size() + 1));
  if (buf) std::memcpy(buf, result.c_str(), result.size() + 1);
  return buf;
}

extern "C" void UiTreeQueryFree(char *result) { std::free(result); }
