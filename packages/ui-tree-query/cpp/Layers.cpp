#include "Layers.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace uitq::layers {

namespace {

const Json *get(const Json *n, const char *k) { return n ? n->get(k) : nullptr; }

double numOr(const Json *v, double d) { return v && v->isNum() && std::isfinite(v->n) ? v->n : d; }

std::optional<Box> box(const Json *r) {
  if (!r || !r->isObj()) return std::nullopt;
  Box b{numOr(r->get("x"), NAN), numOr(r->get("y"), NAN), numOr(r->get("w"), NAN), numOr(r->get("h"), NAN)};
  if (!std::isfinite(b.x) || !std::isfinite(b.y) || !(b.w > 0) || !(b.h > 0) || !std::isfinite(b.w) || !std::isfinite(b.h)) return std::nullopt;
  return b;
}

/// Alpha of a #RRGGBBAA color (0 when it is not one).
double hexAlpha(const Json *v) {
  if (!v || !v->isStr() || v->s.size() != 9 || v->s[0] != '#') return 0;
  std::string hex = v->s.substr(7, 2);
  char *end = nullptr;
  long a = std::strtol(hex.c_str(), &end, 16);
  return end == hex.c_str() + 2 ? double(a) / 255.0 : 0;
}

void visit(const Json &n, long parent, double parentAlpha, Model &m, int &counter, const std::vector<RoundClip> &clips) {
  Painted p;
  p.node = &n;
  p.parent = parent;
  p.pre = counter++;
  double ownAlpha = numOr(n.get("alpha"), 1);
  p.alpha = numOr(n.get("effectiveAlpha"), parentAlpha * ownAlpha);
  bool hidden = n.get("hidden") && n.get("hidden")->t == Json::T::Bool && n.get("hidden")->b;
  // A transparent view with a visible rect (Android only: iOS gives it none) paints nothing, but takes touches.
  if (!hidden) p.vis = box(n.get("screenVisibleRect"));
  const Json *style = n.get("style");
  double bg = std::max(hexAlpha(n.get("backgroundColor")), hexAlpha(get(style, "backgroundColor")));
  p.background = bg * p.alpha;
  p.contents = (n.get("contents") && n.get("contents")->t == Json::T::Bool && n.get("contents")->b) || n.get("textMetrics") ||
               get(style, "svg") || get(style, "effect");
  if (auto t = n.get("touch"); t && t->t == Json::T::Bool) p.touch = t->b;
  if (auto t = n.get("passThrough"); t && t->t == Json::T::Bool) p.passThrough = t->b;
  if (auto t = n.get("nativeHit"); t && t->t == Json::T::Bool) p.nativeHit = t->b;
  if (auto o = n.get("contentOpacity"); o && o->isStr()) {
    p.opaqueContent = o->s == "opaque";
    p.unknownContent = o->s == "unknown";
  }
  p.z = numOr(n.get("z"), 0);
  if (auto ti = n.get("ti"); ti && ti->isNum() && ti->n >= 0 && ti->n < 1e6) p.touchIndex = (int)ti->n;
  if (auto c = n.get("cls"); c && c->isStr()) p.cls = c->s;
  if (auto tag = n.get("tag"); tag && tag->isNum() && tag->n >= 0 && tag->n < 9e15) p.tag = (long long)tag->n;
  p.roundClips = clips;
  size_t index = m.nodes.size();
  m.nodes.push_back(p);
  // A container that clips with rounded corners: its subviews show only inside the rounded rect.
  std::vector<RoundClip> inner = clips;
  if (n.get("clips") && n.get("clips")->t == Json::T::Bool && n.get("clips")->b) {
    const Json *radii = get(style, "radii");
    auto sf = box(n.get("screenFrame"));
    if (radii && radii->isObj() && sf) {
      RoundClip rc{*sf, numOr(radii->get("topLeft"), 0), numOr(radii->get("topRight"), 0), numOr(radii->get("bottomRight"), 0),
                   numOr(radii->get("bottomLeft"), 0)};
      double half = std::min(sf->w, sf->h) / 2;
      for (double *r : {&rc.tl, &rc.tr, &rc.br, &rc.bl}) *r = std::clamp(*r, 0.0, half);
      if (rc.tl > 0 || rc.tr > 0 || rc.br > 0 || rc.bl > 0) inner.push_back(rc);
    }
  }
  if (m.nodes[index].tag >= 0) m.byTag.emplace(m.nodes[index].tag, index);
  if (auto kids = n.get("children"); kids && kids->isArr()) {
    for (auto &c : kids->a) visit(c, (long)index, m.nodes[index].alpha, m, counter, inner);
  }
  m.nodes[index].post = counter++;
  // Snapshots without paint order (older builds, tests): pre-order is the paint order.
  double order = numOr(n.get("order"), m.nodes[index].pre);
  m.nodes[index].order = order >= -2e9 && order <= 2e9 ? (int)order : m.nodes[index].pre;
}

} // namespace

namespace {

constexpr double kCell = 64;
constexpr long long kMaxCells = 256;

long long cellKey(long long cx, long long cy) { return (cx << 32) ^ (cy & 0xFFFFFFFFLL); }

bool cellRange(const Box &b, long long &x0, long long &y0, long long &x1, long long &y1) {
  if (!std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.w) || !std::isfinite(b.h)) return false;
  double lo = -1e9, hi = 1e9;
  x0 = (long long)std::floor(std::clamp(b.x, lo, hi) / kCell);
  y0 = (long long)std::floor(std::clamp(b.y, lo, hi) / kCell);
  x1 = (long long)std::floor(std::clamp(b.x + b.w, lo, hi) / kCell);
  y1 = (long long)std::floor(std::clamp(b.y + b.h, lo, hi) / kCell);
  return true;
}

} // namespace

std::vector<size_t> Model::paintersNear(const Box &b) const {
  std::vector<size_t> out(large);
  long long x0, y0, x1, y1;
  if (!cellRange(b, x0, y0, x1, y1)) return out;
  if ((x1 - x0 + 1) * (y1 - y0 + 1) > kMaxCells * 4) {
    // A huge query box: scan everything that paints.
    out.clear();
    for (size_t j = 0; j < nodes.size(); j++) if (nodes[j].paints()) out.push_back(j);
    return out;
  }
  for (long long cy = y0; cy <= y1; cy++) {
    for (long long cx = x0; cx <= x1; cx++) {
      auto it = cells.find(cellKey(cx, cy));
      if (it != cells.end()) out.insert(out.end(), it->second.begin(), it->second.end());
    }
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

std::vector<size_t> Model::viewsNear(double x, double y) const {
  std::vector<size_t> out(allLarge);
  if (!std::isfinite(x) || !std::isfinite(y)) return out;
  long long cx = (long long)std::floor(std::clamp(x, -1e9, 1e9) / kCell), cy = (long long)std::floor(std::clamp(y, -1e9, 1e9) / kCell);
  auto it = allCells.find(cellKey(cx, cy));
  if (it != allCells.end()) out.insert(out.end(), it->second.begin(), it->second.end());
  return out;
}

Model build(const Json &native) {
  Model m;
  int counter = 0;
  if (auto windows = native.get("windows"); windows && windows->isArr()) {
    for (auto &w : windows->a) visit(w, -1, 1, m, counter, {});
  }
  for (size_t j = 0; j < m.nodes.size(); j++) {
    const Painted &p = m.nodes[j];
    if (!p.vis) continue;
    long long ax0, ay0, ax1, ay1;
    if (!cellRange(*p.vis, ax0, ay0, ax1, ay1) || (ax1 - ax0 + 1) * (ay1 - ay0 + 1) > kMaxCells) {
      m.allLarge.push_back(j);
    } else {
      for (long long cy = ay0; cy <= ay1; cy++) {
        for (long long cx = ax0; cx <= ax1; cx++) m.allCells[cellKey(cx, cy)].push_back(j);
      }
    }
    if (!p.paints()) continue;
    long long x0, y0, x1, y1;
    if (!cellRange(*p.vis, x0, y0, x1, y1) || (x1 - x0 + 1) * (y1 - y0 + 1) > kMaxCells) {
      m.large.push_back(j);
      continue;
    }
    for (long long cy = y0; cy <= y1; cy++) {
      for (long long cx = x0; cx <= x1; cx++) m.cells[cellKey(cx, cy)].push_back(j);
    }
  }
  if (auto s = native.get("screen"); s && s->isObj()) {
    Box b{0, 0, numOr(s->get("w"), 0), numOr(s->get("h"), 0)};
    if (b.w > 0 && b.h > 0) m.screen = b;
  }
  return m;
}

Coverage coverage(const Model &m, size_t i, int grid, const std::function<bool(size_t)> &partOf) {
  Coverage out;
  const Painted &t = m.nodes[i];
  if (!t.vis || grid < 1) return out;
  // Candidates: drawn later, drawing something, overlapping, and not part of the element itself.
  std::vector<size_t> cand;
  for (size_t j : m.paintersNear(*t.vis)) {
    const Painted &c = m.nodes[j];
    if (j == i || c.order <= t.order || !c.paints() || !c.vis->intersects(*t.vis) || m.inside(i, j) || m.inside(j, i)) continue;
    if (partOf && partOf(j)) continue;
    cand.push_back(j);
  }
  if (cand.empty()) return out;
  std::unordered_map<size_t, int> top;
  // Shares are of what shows of it: a point its container's rounded corners cut off is not counted
  // (a clip it fills, an image in a round avatar, is its shape and cuts nothing).
  auto fills = [&](const RoundClip &c) {
    return std::fabs(c.box.x - t.vis->x) <= 1 && std::fabs(c.box.y - t.vis->y) <= 1 && std::fabs(c.box.w - t.vis->w) <= 2 && std::fabs(c.box.h - t.vis->h) <= 2;
  };
  auto showsOwn = [&](double px, double py) {
    for (auto &c : t.roundClips) if (!fills(c) && !c.contains(px, py)) return false;
    return true;
  };
  int opaque = 0, unknown = 0, translucent = 0, total = 0;
  for (int gy = 0; gy < grid; gy++) {
    for (int gx = 0; gx < grid; gx++) {
      double px = t.vis->x + (gx + 0.5) / grid * t.vis->w, py = t.vis->y + (gy + 0.5) / grid * t.vis->h;
      if (!showsOwn(px, py)) continue;  // cut off by a rounded clip: nothing of it to cover there
      total++;
      bool any = false, hidden = false, maybe = false;
      for (size_t j : cand) {
        const Painted &c = m.nodes[j];
        if (!c.shows(px, py)) continue;
        any = true;
        if (c.opaque()) hidden = true;
        else if (c.unknown()) maybe = true;
        top[j]++;  // every view drawn over this point, so the one that actually hides it is named too
      }
      if (!any) continue;
      if (hidden) opaque++;
      else if (maybe) unknown++;
      else translucent++;
    }
  }
  if (total == 0) return out;
  out.opaque = double(opaque) / total;
  out.unknown = double(unknown) / total;
  out.translucent = double(translucent) / total;
  for (auto &[j, n] : top) out.by.push_back({j, double(n) / total, m.nodes[j].opaque()});
  // Opaque views first (they are what hides the element), then by share, then topmost first.
  std::sort(out.by.begin(), out.by.end(), [&](const Coverer &a, const Coverer &b) {
    if (a.opaque != b.opaque) return a.opaque;
    return a.share != b.share ? a.share > b.share : m.nodes[a.index].order > m.nodes[b.index].order;
  });
  return out;
}

double shownShare(const Model &m, size_t i) {
  const Painted &t = m.nodes[i];
  if (!t.vis || t.roundClips.empty()) return 1;
  // A clip the view fills (an image in a round avatar, a card's background) is its shape, not a cut.
  auto fills = [&](const RoundClip &c) {
    return std::fabs(c.box.x - t.vis->x) <= 1 && std::fabs(c.box.y - t.vis->y) <= 1 && std::fabs(c.box.w - t.vis->w) <= 2 && std::fabs(c.box.h - t.vis->h) <= 2;
  };
  const int g = 24;
  int in = 0;
  for (int gy = 0; gy < g; gy++) {
    for (int gx = 0; gx < g; gx++) {
      double px = t.vis->x + (gx + 0.5) / g * t.vis->w, py = t.vis->y + (gy + 0.5) / g * t.vis->h;
      bool shows = true;
      for (auto &c : t.roundClips) shows = shows && (fills(c) || c.contains(px, py));
      in += shows;
    }
  }
  return double(in) / (g * g);
}

std::vector<size_t> stackAt(const Model &m, double x, double y) {
  std::vector<size_t> out;
  for (size_t j : m.viewsNear(x, y)) {
    if (m.nodes[j].shows(x, y)) out.push_back(j);
  }
  std::sort(out.begin(), out.end(), [&](size_t a, size_t b) { return m.nodes[a].order > m.nodes[b].order; });
  return out;
}

std::vector<size_t> touchStackAt(const Model &m, double x, double y) {
  std::vector<size_t> out;
  std::vector<size_t> near = m.viewsNear(x, y);
  // Views with a hit rect (hitSlop) reach beyond their cells: few, so checked separately.
  for (size_t j = 0; j < m.nodes.size(); j++) if (m.nodes[j].hit) near.push_back(j);
  std::sort(near.begin(), near.end());
  near.erase(std::unique(near.begin(), near.end()), near.end());
  for (size_t j : near) {
    const auto &n = m.nodes[j];
    if (!n.vis) continue;
    if (n.hit ? n.hit->contains(x, y) : n.vis->contains(x, y)) out.push_back(j);
  }
  // Which of two views a touch reaches first. Android hit-tests siblings by their touch order (zIndex),
  // not by elevation, which draws one over another: compare where their branches part.
  auto above = [&](size_t a, size_t b) {
    if (m.inside(a, b)) return false;  // a subview is reached before its container
    if (m.inside(b, a)) return true;
    long ca = (long)a, cb = (long)b;
    while (m.nodes[(size_t)ca].parent >= 0 && !m.inside((size_t)m.nodes[(size_t)ca].parent, b)) ca = m.nodes[(size_t)ca].parent;
    while (m.nodes[(size_t)cb].parent >= 0 && m.nodes[(size_t)cb].parent != m.nodes[(size_t)ca].parent) cb = m.nodes[(size_t)cb].parent;
    const Painted &pa = m.nodes[(size_t)ca], &pb = m.nodes[(size_t)cb];
    if (pa.parent == pb.parent && pa.touchIndex >= 0 && pb.touchIndex >= 0 && pa.touchIndex != pb.touchIndex) return pa.touchIndex > pb.touchIndex;
    return m.nodes[a].order > m.nodes[b].order;
  };
  std::sort(out.begin(), out.end(), above);
  return out;
}

} // namespace uitq::layers
