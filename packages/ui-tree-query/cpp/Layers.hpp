#pragma once

// Z-order: what is drawn on top of what. The platform snapshot gives every native view its paint
// order (`order`, larger = drawn later = on top; windows by level, a view before its subviews,
// siblings by zPosition on iOS and by Z then drawing order on Android), its effective alpha and
// whether it draws a background or content of its own. From that this module answers:
// - which views cover an element, and how much of it (sampled over its visible area);
// - the stack of views under a point, top first;
// - which view a touch at a point hits.

#include "Json.hpp"

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace uitq::layers {

struct Box {
  double x = 0, y = 0, w = 0, h = 0;
  bool contains(double px, double py) const { return px >= x && py >= y && px < x + w && py < y + h; }
  bool intersects(const Box &o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
  double area() const { return w * h; }
};

// A clipping container's rounded rect (overflow hidden with borderRadius): what is inside shows.
struct RoundClip {
  Box box;
  double tl = 0, tr = 0, br = 0, bl = 0;  // corner radii
  bool contains(double px, double py) const {
    if (!box.contains(px, py)) return false;
    auto corner = [&](double cx, double cy, double r) { return (px - cx) * (px - cx) + (py - cy) * (py - cy) <= r * r; };
    double l = box.x, t = box.y, r = box.x + box.w, b = box.y + box.h;
    if (tl > 0 && px < l + tl && py < t + tl) return corner(l + tl, t + tl, tl);
    if (tr > 0 && px > r - tr && py < t + tr) return corner(r - tr, t + tr, tr);
    if (br > 0 && px > r - br && py > b - br) return corner(r - br, b - br, br);
    if (bl > 0 && px < l + bl && py > b - bl) return corner(l + bl, b - bl, bl);
    return true;
  }
};

struct Painted {
  const Json *node = nullptr;
  int order = 0;
  int pre = 0, post = 0;  // subtree interval: b is inside a when a.pre < b.pre && b.post < a.post
  long parent = -1;       // index into Model::nodes
  long long tag = -1;
  std::optional<Box> vis;  // on-screen visible rect (screen coordinates), absent when not visible
  std::optional<Box> hit;  // where it takes touches when that differs from vis (hitSlop)
  double alpha = 1;        // effective alpha (own x ancestors)
  double background = 0;   // background alpha x effective alpha
  bool contents = false;   // text, image, vector or effect content of its own
  bool touch = true;       // the platform lets it receive touches (iOS isUserInteractionEnabled)
  bool passThrough = false;  // takes no touches itself, but its subviews do (a pass-through container)
  bool nativeHit = false;    // the platform's own hit test at the queried point returned this view
  bool opaqueContent = false;   // what it draws fills it and has no transparency (an opaque image)
  bool unknownContent = false;  // it draws something whose transparency is not known (Skia, video, web)
  double z = 0;
  int touchIndex = -1;  // Android: its place among its siblings for touches (zIndex order, not elevation)
  std::string cls;
  std::vector<RoundClip> roundClips;  // rounded clips of the containers around it

  /// Shows at the point: inside its visible rect and every rounded clip around it.
  bool shows(double px, double py) const {
    if (!vis || !vis->contains(px, py)) return false;
    for (auto &c : roundClips) if (!c.contains(px, py)) return false;
    return true;
  }

  /// Draws anything at all where it is.
  bool paints() const { return vis && alpha >= 0.01 && (background >= 0.02 || contents); }
  /// Hides what is under it completely.
  bool opaque() const { return vis && (background >= 0.95 || (opaqueContent && alpha >= 0.95)); }
  /// Draws something that may or may not hide what is under it.
  bool unknown() const { return vis && !opaque() && unknownContent && alpha >= 0.01; }
};

struct Model {
  std::vector<Painted> nodes;  // pre-order
  std::unordered_map<long long, size_t> byTag;
  std::optional<Box> screen;
  // Views that draw something, bucketed by 64 pt cells (views spanning many cells are kept in
  // `large`), so finding what is drawn over an element does not scan every view.
  std::unordered_map<long long, std::vector<size_t>> cells;
  std::vector<size_t> large;
  // Every visible view (painting or not), for hit stacks at a point.
  std::unordered_map<long long, std::vector<size_t>> allCells;
  std::vector<size_t> allLarge;
  /// Painting views whose visible rect may intersect `b`, each once (a superset; callers test it).
  std::vector<size_t> paintersNear(const Box &b) const;
  /// Visible views whose rect (or hit rect) may contain the point (a superset; callers test it).
  std::vector<size_t> viewsNear(double x, double y) const;
  bool inside(size_t outer, size_t inner) const {
    return nodes[outer].pre < nodes[inner].pre && nodes[inner].post < nodes[outer].post;
  }
};

Model build(const Json &native);

/// The share of a view's visible rect that its containers' rounded clips leave showing (1 without any).
double shownShare(const Model &m, size_t i);

struct Coverer {
  size_t index;
  double share;  // of the element's visible area this view is drawn over
  bool opaque;
};

struct Coverage {
  double opaque = 0;       // share of the visible area hidden by opaque views drawn above
  double unknown = 0;      // share under views whose content's transparency is not known (no opaque one)
  double translucent = 0;  // share under translucent views only (tinted, still visible)
  std::vector<Coverer> by;  // opaque first, then largest
};

/// What is drawn over node `i` (not counting its own subviews, which are part of it).
/// `partOf(j)` may exclude more views that belong to the element (React children that Fabric moved
/// out of its native view).
Coverage coverage(const Model &m, size_t i, int grid = 10, const std::function<bool(size_t)> &partOf = nullptr);

/// Views whose visible rect contains the point, topmost first.
std::vector<size_t> stackAt(const Model &m, double x, double y);
/// Views that would take a touch at the point (their hit rect, hitSlop included), topmost first.
std::vector<size_t> touchStackAt(const Model &m, double x, double y);

} // namespace uitq::layers
