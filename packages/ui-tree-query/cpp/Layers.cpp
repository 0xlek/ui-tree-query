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

void visit(const Json &n, long parent, double parentAlpha, Model &m, int &counter) {
  Painted p;
  p.node = &n;
  p.parent = parent;
  p.pre = counter++;
  double ownAlpha = numOr(n.get("alpha"), 1);
  p.alpha = numOr(n.get("effectiveAlpha"), parentAlpha * ownAlpha);
  bool hidden = n.get("hidden") && n.get("hidden")->t == Json::T::Bool && n.get("hidden")->b;
  if (!hidden && p.alpha >= 0.01) p.vis = box(n.get("screenVisibleRect"));
  const Json *style = n.get("style");
  double bg = std::max(hexAlpha(n.get("backgroundColor")), hexAlpha(get(style, "backgroundColor")));
  p.background = bg * p.alpha;
  p.contents = (n.get("contents") && n.get("contents")->t == Json::T::Bool && n.get("contents")->b) || n.get("textMetrics") ||
               get(style, "svg") || get(style, "effect");
  if (auto t = n.get("touch"); t && t->t == Json::T::Bool) p.touch = t->b;
  p.z = numOr(n.get("z"), 0);
  if (auto c = n.get("cls"); c && c->isStr()) p.cls = c->s;
  if (auto tag = n.get("tag"); tag && tag->isNum() && tag->n >= 0 && tag->n < 9e15) p.tag = (long long)tag->n;
  size_t index = m.nodes.size();
  m.nodes.push_back(p);
  if (m.nodes[index].tag >= 0) m.byTag.emplace(m.nodes[index].tag, index);
  if (auto kids = n.get("children"); kids && kids->isArr()) {
    for (auto &c : kids->a) visit(c, (long)index, m.nodes[index].alpha, m, counter);
  }
  m.nodes[index].post = counter++;
  // Snapshots without paint order (older builds, tests): pre-order is the paint order.
  double order = numOr(n.get("order"), m.nodes[index].pre);
  m.nodes[index].order = order >= -2e9 && order <= 2e9 ? (int)order : m.nodes[index].pre;
}

} // namespace

Model build(const Json &native) {
  Model m;
  int counter = 0;
  if (auto windows = native.get("windows"); windows && windows->isArr()) {
    for (auto &w : windows->a) visit(w, -1, 1, m, counter);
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
  for (size_t j = 0; j < m.nodes.size(); j++) {
    const Painted &c = m.nodes[j];
    if (j == i || c.order <= t.order || !c.paints() || !c.vis->intersects(*t.vis) || m.inside(i, j) || m.inside(j, i)) continue;
    if (partOf && partOf(j)) continue;
    cand.push_back(j);
  }
  if (cand.empty()) return out;
  std::unordered_map<size_t, int> top;
  int opaque = 0, translucent = 0, total = grid * grid;
  for (int gy = 0; gy < grid; gy++) {
    for (int gx = 0; gx < grid; gx++) {
      double px = t.vis->x + (gx + 0.5) / grid * t.vis->w, py = t.vis->y + (gy + 0.5) / grid * t.vis->h;
      bool any = false, hidden = false;
      for (size_t j : cand) {
        const Painted &c = m.nodes[j];
        if (!c.vis->contains(px, py)) continue;
        any = true;
        if (c.opaque()) hidden = true;
        top[j]++;  // every view drawn over this point, so the one that actually hides it is named too
      }
      if (!any) continue;
      if (hidden) opaque++;
      else translucent++;
    }
  }
  out.opaque = double(opaque) / total;
  out.translucent = double(translucent) / total;
  for (auto &[j, n] : top) out.by.push_back({j, double(n) / total, m.nodes[j].opaque()});
  // Opaque views first (they are what hides the element), then by share, then topmost first.
  std::sort(out.by.begin(), out.by.end(), [&](const Coverer &a, const Coverer &b) {
    if (a.opaque != b.opaque) return a.opaque;
    return a.share != b.share ? a.share > b.share : m.nodes[a.index].order > m.nodes[b.index].order;
  });
  return out;
}

std::vector<size_t> stackAt(const Model &m, double x, double y) {
  std::vector<size_t> out;
  for (size_t j = 0; j < m.nodes.size(); j++) {
    if (m.nodes[j].vis && m.nodes[j].vis->contains(x, y)) out.push_back(j);
  }
  std::sort(out.begin(), out.end(), [&](size_t a, size_t b) { return m.nodes[a].order > m.nodes[b].order; });
  return out;
}

std::vector<size_t> touchStackAt(const Model &m, double x, double y) {
  std::vector<size_t> out;
  for (size_t j = 0; j < m.nodes.size(); j++) {
    const auto &n = m.nodes[j];
    if (!n.vis) continue;
    if (n.hit ? n.hit->contains(x, y) : n.vis->contains(x, y)) out.push_back(j);
  }
  std::sort(out.begin(), out.end(), [&](size_t a, size_t b) { return m.nodes[a].order > m.nodes[b].order; });
  return out;
}

} // namespace uitq::layers
