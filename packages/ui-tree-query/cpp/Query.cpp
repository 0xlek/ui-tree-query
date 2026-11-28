#include "UiTreeQueryCore.h"
#include "Glob.hpp"
#include "Json.hpp"
#include "Styles.hpp"

#include <algorithm>
#include <cmath>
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
  std::vector<const Json *> withTestID;  // native views carrying a test id, in tree order

  void index(const Json &node) {
    if (auto t = asInt(node.get("tag"))) byTag[*t] = &node;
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
std::string statusOf(const Json *n, bool hasTag, const std::optional<Rect> &keyboard = std::nullopt) {
  if (!n) return hasTag ? "flattened" : "not-mounted";
  if (isHidden(*n)) return "hidden";
  auto vis = Rect::from(n->get("visibleRect"));
  if (!vis) return "offscreen";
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

bool shownStatus(const std::string &s) { return s == "visible" || s == "clipped" || s == "keyboard"; }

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
const char *const kSeverity[] = {"truncated", "squeezed", "under-keyboard", "exceeds-screen", "clipping-content", "overflowing", "wraps"};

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
                const Json *input = nullptr, const std::optional<Rect> &keyboard = std::nullopt) {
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
                                        {"needsWidth", num(tm->get("renderedLines")) == 1 && natural ? Json::number(round1(natural->w)) : Json()},
                                        {"hasWidth", Json::number(round1(frame->w))},
                                        {"ellipsizeMode", ellipsized ? Json::string(mode ? *mode : "tail") : Json()},
                                        {"ellipsisSource", Json::string(source)}}));
      } else if (natural && natural->w > frame->w + kEps) {
        issues.push(issue("wraps", {{"naturalWidth", Json::number(round1(natural->w))},
                                    {"hasWidth", Json::number(round1(frame->w))}}));
      }
    }

    auto sf = Rect::from(nv->get("screenFrame"));
    if (sf && screen && !isHidden(*nv) && sf->area() > 0) {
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
    std::string status = statusOf(nv, rn.get("tag") != nullptr, keyboard);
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

  std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    if (a.frame.has_value() != b.frame.has_value()) return a.frame.has_value();
    if (!a.frame) return false;
    if (std::fabs(a.frame->y - b.frame->y) > kEps) return a.frame->y < b.frame->y;
    return a.frame->x < b.frame->x;
  });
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
  Json out = Json::object();
  auto visibleOnlyJ = params.get("visibleOnly");
  bool visibleOnly = !(visibleOnlyJ && visibleOnlyJ->t == Json::T::Bool && !visibleOnlyJ->b);
  bool fitCmd = cmd == "fits" || cmd == "squeezed";
  bool stylesCmd = cmd == "styles";
  auto wrapsJ = params.get("wraps");
  bool wraps = wrapsJ && wrapsJ->t == Json::T::Bool && wrapsJ->b;  // squeezed: also list text that wraps

  if (auto e = str(raw.get("error"))) out.set("reactError", Json::string(*e));
  if (!error.empty()) out.set("error", Json::string(error));

  static const Json empty = Json::array();
  auto nodesJ = raw.get("nodes");
  const std::vector<Json> &fibers = nodesJ && nodesJ->isArr() ? nodesJ->a : empty.a;
  size_t n = fibers.size();

  NativeIndex idx;
  if (auto windows = native.get("windows"); windows && windows->isArr()) {
    for (auto &w : windows->a) idx.index(w);
  }
  std::optional<Rect> screen;
  if (auto s = native.get("screen"); s && s->isObj()) screen = Rect{0, 0, num(s->get("w")), num(s->get("h"))};
  std::optional<Rect> keyboard;
  if (auto k = Rect::from(native.get("keyboard")); k && k->w > 0 && k->h > 0 && std::isfinite(k->area())) keyboard = k;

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
    node.set("style", std::move(style));
    node.set("props", std::move(props));
    if (auto it = texts.find((long)i); it != texts.end()) node.set("text", Json::string(it->second));

    RootPlacement rp = placementOf(rootOf[i]);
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

  struct HostGeom {
    std::optional<Rect> frame;
    bool hidden = false, clips = false, scroll = false;
    bool inSvg = false;  // drawn inside a react-native-svg canvas: vector shapes, not layout
    int scrollAxes = 0;  // kScrollX/kScrollY of every scroll view above this node
    std::optional<Rect> painted;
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
    for (size_t c : hostChildren[(long)*it]) {
      const HostGeom &cg = geom[c];
      if (cg.hidden || !cg.frame || cg.inSvg) continue;
      Rect extent = *cg.frame;
      if (cg.painted && !cg.clips) extent = extent.unite(*cg.painted);
      g.painted = g.painted ? g.painted->unite(extent) : extent;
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

  Json joined = Json::array();
  std::unordered_set<size_t> shown;
  auto match = params.get("match");
  for (size_t i : hosts) {
    const Json &rn = reactNodes[i];
    auto tagJ = rn.get("tag");
    const Json *nv = nativeOf(tagJ);
    std::string status = statusOf(nv, tagJ != nullptr, keyboard);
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
    Json fit = analyzeFit(nv, *rn.get("style"), *rn.get("props"), box ? box : layout, g.frame, g.clips, g.scroll,
                          g.inSvg ? std::nullopt : g.painted, screen, g.inSvg ? kScrollX | kScrollY : g.scrollAxes, input, keyboard);
    std::string verdict = *str(fit.get("verdict"));
    if (cmd == "squeezed" && (verdict == "fits" || (verdict == "wraps" && !wraps))) continue;

    Json j = Json::object();
    for (const char *k : {"tag", "type", "testID", "text"}) {
      if (auto v = rn.get(k)) j.set(k, *v);
    }
    j.set("status", Json::string(status));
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
      styles.set("diffs", nv ? styleDiffs(react, native, isText) : Json::array());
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
      for (const char *k : {"cls", "frame", "screenFrame", "visibleRect", "screenVisibleRect", "clips", "scroll", "contentSize", "contentOffset"}) {
        if (auto v = nv->get(k)) nat.set(k, *v);
      }
      // iOS tags a wrapper component view; the UIScrollView with the offset is its direct child.
      if (!truthy(nv->get("scroll"))) {
        if (auto kids = nv->get("children"); kids && kids->isArr()) {
          for (auto &c : kids->a) {
            if (!truthy(c.get("scroll"))) continue;
            nat.set("scroll", Json::boolean(true));
            for (const char *k : {"contentSize", "contentOffset"}) {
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

extern "C" char *UiTreeQueryBuild(const char *cmd, const char *params, const char *native, const char *react, const char *error) {
  std::string result = build(cmd ? cmd : "",
                             Json::parse(params ? params : "{}"),
                             Json::parse(native ? native : "null"),
                             Json::parse(react ? react : "null"),
                             error ? error : "")
                           .dump();
  char *buf = static_cast<char *>(std::malloc(result.size() + 1));
  if (buf) std::memcpy(buf, result.c_str(), result.size() + 1);
  return buf;
}

extern "C" void UiTreeQueryFree(char *result) { std::free(result); }
