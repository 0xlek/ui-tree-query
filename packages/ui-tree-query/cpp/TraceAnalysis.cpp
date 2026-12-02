// Dump-time analysis of a trace recording. Nothing here runs while the traced code executes.
//
// Series: every numeric field of a log / style / rendered-view entry over time.
// Segments: a run of changes until the value settles (the animation), with its curve, overshoot,
// velocity and frame pacing against the display's vsync.
// Joins: declared (worklet style) vs rendered (native view sample) for the same element and property.
// Interpolations: input/output of interpolate / interpolateColor calls, extrapolation and clamping.
#include "Styles.hpp"
#include "Trace.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace uitq::trace {

namespace {

constexpr double kPi = 3.14159265358979323846;

double r2(double v) { return std::round(v * 100) / 100; }
double r3(double v) { return std::round(v * 1000) / 1000; }

struct Pt {
  double t;
  double v;
  uint8_t thread;
};

struct Series {
  std::string name;    // e.g. style:box.opacity
  std::string source;  // log | style | view
  std::string target;  // box
  std::string prop;    // opacity
  std::vector<Pt> pts;
};

struct Seg {
  size_t i0, i1;  // indices into pts: i0 = value before the first change, i1 = last change
  double t0, t1;
};

struct Finding {
  std::string severity, kind, target, message;
  double t = -1;
};

Json findingJson(const Finding &f) {
  Json j = Json::object();
  j.set("severity", Json::string(f.severity));
  j.set("kind", Json::string(f.kind));
  if (!f.target.empty()) j.set("target", Json::string(f.target));
  j.set("message", Json::string(f.message));
  if (f.t >= 0) j.set("t", Json::number(r2(f.t)));
  return j;
}

std::string fmt(double v) {
  char b[48];
  std::snprintf(b, sizeof b, "%.4g", v);
  return b;
}

bool parseHex8(const std::string &s, double rgba[4]) {
  if (s.size() != 9 || s[0] != '#') return false;
  for (int i = 0; i < 4; i++) rgba[i] = double(std::stoi(s.substr(1 + i * 2, 2), nullptr, 16));
  rgba[3] /= 255.0;
  return true;
}

bool colorOf(const Value &v, double rgba[4]) {
  Json j = v.type == FStr ? Json::string(v.str) : v.type == FNum ? Json::number(v.num) : Json();
  auto c = normalizeColor(&j);
  return c && parseHex8(*c, rgba);
}

double chroma(const double rgb[3]) {
  auto lin = [](double c) { c /= 255; return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
  double R = lin(rgb[0]), G = lin(rgb[1]), B = lin(rgb[2]);
  double X = (R * 0.4124 + G * 0.3576 + B * 0.1805) / 0.95047, Y = R * 0.2126 + G * 0.7152 + B * 0.0722,
         Z = (R * 0.0193 + G * 0.1192 + B * 0.9505) / 1.08883;
  auto f = [](double t) { return t > 216.0 / 24389 ? std::cbrt(t) : (24389.0 / 27 * t + 16) / 116; };
  double a = 500 * (f(X) - f(Y)), b = 200 * (f(Y) - f(Z));
  return std::hypot(a, b);
}

double angle(const Value &v) {
  if (v.type == FNum) return v.num;  // RN only accepts strings; a bare number is read as degrees
  double n = std::atof(v.str.c_str());
  if (v.str.find("rad") != std::string::npos) return n * 180 / kPi;
  if (v.str.find("turn") != std::string::npos) return n * 360;
  return n;  // deg
}

// Composes a declared RN transform array (flattened as transform.<i>.<op>) into a 2D affine matrix
// in the order RN applies it, then decomposes it the same way the native sample is decomposed.
struct Affine {
  double a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
  void mul(const Affine &o) {
    Affine m = *this;
    a = m.a * o.a + m.c * o.b;
    b = m.b * o.a + m.d * o.b;
    c = m.a * o.c + m.c * o.d;
    d = m.b * o.c + m.d * o.d;
    tx = m.a * o.tx + m.c * o.ty + m.tx;
    ty = m.b * o.tx + m.d * o.ty + m.ty;
  }
};

struct Declared {
  bool has = false;
  bool translateAfterRotateOrScale = false;
  bool threeD = false;
  double tx = 0, ty = 0, sx = 1, sy = 1, rot = 0;
};

Declared composeTransform(const Event &e) {
  std::map<int, std::vector<std::pair<std::string, const Value *>>> ops;
  for (auto &[k, v] : e.fields) {
    if (k.rfind("transform.", 0) != 0) continue;
    size_t dot = k.find('.', 10);
    if (dot == std::string::npos) continue;
    ops[std::atoi(k.c_str() + 10)].emplace_back(k.substr(dot + 1), &v);
  }
  Declared out;
  if (ops.empty()) return out;
  out.has = true;
  Affine m;
  bool sawRotScale = false;
  for (auto &[i, list] : ops) {
    for (auto &[op, v] : list) {
      double n = v->type == FNum ? v->num : std::atof(v->str.c_str());
      Affine o;
      if (op == "translateX") { o.tx = n; if (sawRotScale) out.translateAfterRotateOrScale = true; }
      else if (op == "translateY") { o.ty = n; if (sawRotScale) out.translateAfterRotateOrScale = true; }
      else if (op == "scale") { o.a = o.d = n; sawRotScale = true; }
      else if (op == "scaleX") { o.a = n; sawRotScale = true; }
      else if (op == "scaleY") { o.d = n; sawRotScale = true; }
      else if (op == "rotate" || op == "rotateZ") {
        double r = angle(*v) * kPi / 180;
        o.a = std::cos(r); o.b = std::sin(r); o.c = -std::sin(r); o.d = std::cos(r);
        sawRotScale = true;
      } else if (op == "skewX") { o.c = std::tan(angle(*v) * kPi / 180); }
      else if (op == "skewY") { o.b = std::tan(angle(*v) * kPi / 180); }
      else { out.threeD = true; continue; }  // perspective, rotateX/Y, matrix: not composed
      m.mul(o);
    }
  }
  out.tx = m.tx;
  out.ty = m.ty;
  out.sx = std::hypot(m.a, m.b);
  out.rot = std::atan2(m.b, m.a) * 180 / kPi;
  out.sy = out.sx > 1e-9 ? (m.a * m.d - m.b * m.c) / out.sx : 0;
  return out;
}

double tolerance(const std::string &prop) {
  if (prop == "opacity" || prop.find("scale") != std::string::npos) return 0.01;
  if (prop == "rotate") return 0.5;
  if (prop.size() >= 2 && (prop.compare(prop.size() - 2, 2, ".a") == 0 || prop == "bgA")) return 0.02;
  if (prop.find("bg") == 0 || (prop.size() >= 2 && prop[prop.size() - 2] == '.')) return 2;  // color channels
  return 0.5;  // points
}

// Below this a change is float noise, never seen on screen (Android's matrix gives scaleX 1.0000001,
// a width 29.99999): half a pixel for points, a thousandth for scale and opacity.
double noiseFloor(const std::string &prop, double pixel) {
  double tol = tolerance(prop);
  if (tol == 0.5 && prop != "rotate") return std::max(pixel, 1e-3) / 2;
  return tol / 10;
}

double median(std::vector<double> v) {
  if (v.empty()) return 0;
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  return v[v.size() / 2];
}

// Segments, in stages:
// 1. stretches of changes, closed after a rest longer than the settle window (which grows with the
//    stretch's own update gaps, so a slowing eased tail stays in) or at a view (re)mount;
// 2. split at jumps: a one-frame step far larger than the stretch's typical step (back-to-back
//    animations, a value set before the next animation starts);
// 3. split at pauses: the motion comes to rest while frames keep arriving and resumes calmly
//    (a planned delay; a hitch resumes with a catch-up step instead and stays one segment);
// 4. split round trips at the turning point (net change small next to the excursion; a spring
//    ends near its target and is not split);
// 5. merge small tails that settle where the previous segment ended (a spring's or count's tail).
std::vector<Seg> segments(const std::vector<Pt> &p, double interval, const std::vector<double> &mounts = {},
                          const std::vector<double> *vsyncs = nullptr) {
  std::vector<Seg> out;
  if (p.size() < 2) return out;
  double lo = p[0].v, hi = p[0].v;
  for (auto &x : p) { lo = std::min(lo, x.v); hi = std::max(hi, x.v); }
  double eps = std::max(1e-9, (hi - lo) * 1e-6);
  auto mountBetween = [&](double a, double b) {
    for (double m : mounts) if (m > a && m <= b) return true;
    return false;
  };

  // 1. Stretches as [first, last] point indices; `first` is the value before the first change.
  std::vector<std::pair<size_t, size_t>> stretches;
  long open = -1;
  size_t lastChange = 0;
  double lastGap = 0;
  std::vector<double> stretchSteps;
  for (size_t i = 1; i < p.size(); i++) {
    bool changed = std::fabs(p[i].v - p[i - 1].v) > eps;
    if (open >= 0) {
      double settle = std::clamp(std::max({100.0, 6 * interval, 3 * lastGap}), 100.0, 500.0);
      double gap = p[i].t - p[lastChange].t;
      // A hitch, not a rest: the value was moving at speed when it froze and resumes with a
      // catch-up step (a real rest is approached by slowing down).
      bool hitch = false;
      if (gap > settle && gap <= 500 && changed && lastChange >= 1 && !stretchSteps.empty()) {
        double medSoFar = median(stretchSteps);
        double beforeSigned = p[lastChange].v - p[lastChange - 1].v;
        double velocity = beforeSigned / std::max(1e-6, p[lastChange].t - p[lastChange - 1].t);
        double expected = velocity * gap, actual = p[i].v - p[lastChange].v;
        // The motion kept going while frozen: the value lands about where its speed would have taken
        // it. A new motion after a rest moves only one frame's worth (an ease-in that stopped at speed,
        // then an ease-out, is two motions).
        hitch = std::fabs(beforeSigned) >= 0.6 * medSoFar && expected * actual > 0 && std::fabs(actual - expected) <= 0.5 * std::fabs(expected);
      }
      // The device delivered no frames for most of the gap: the value could not update, so this is
      // a drop inside one motion, not a rest between two.
      if (gap > settle && !hitch && changed && vsyncs && !vsyncs->empty()) {
        auto x = std::upper_bound(vsyncs->begin(), vsyncs->end(), p[lastChange].t + 0.25 * interval);
        auto y = std::lower_bound(vsyncs->begin(), vsyncs->end(), p[i].t - 0.25 * interval);
        hitch = double(y - x) < 0.5 * (gap / interval - 1);
      }
      if ((gap > settle && !hitch) || mountBetween(p[lastChange].t, p[i].t)) {
        stretches.push_back({(size_t)open, lastChange});
        open = -1;
      }
    }
    if (!changed) continue;
    if (open < 0) {
      // After a (re)mount the value before the first change belongs to the old view: start at i.
      open = mountBetween(p[i - 1].t, p[i].t) ? (long)i : (long)i - 1;
      lastGap = 0;
      stretchSteps.clear();
    } else {
      lastGap = p[i].t - p[lastChange].t;
    }
    stretchSteps.push_back(std::fabs(p[i].v - p[i - 1].v));
    lastChange = i;
  }
  if (open >= 0) stretches.push_back({(size_t)open, lastChange});

  auto steps = [&](size_t a, size_t b) {
    std::vector<double> d;
    for (size_t k = a + 1; k <= b; k++) if (std::fabs(p[k].v - p[k - 1].v) > eps) d.push_back(std::fabs(p[k].v - p[k - 1].v));
    return d;
  };

  std::vector<std::pair<size_t, size_t>> parts;
  for (auto [a, b] : stretches) {
    // 2 + 3. Jumps and pauses.
    double med = median(steps(a, b));
    // The stretch's own rhythm: a slow motion on a pixel grid changes only every few frames.
    std::vector<double> gaps;
    for (size_t k = a + 1; k <= b; k++) gaps.push_back(p[k].t - p[k - 1].t);
    double medGap = median(gaps);
    size_t cur = a;
    for (size_t k = a + 1; k <= b; k++) {
      double step = std::fabs(p[k].v - p[k - 1].v);
      double dt = p[k].t - p[k - 1].t;
      // A discontinuity: much larger than the steps right around it (motion is locally smooth, even a
      // spring's), and not just the first step of a fast start.
      double prevSigned = k - 1 > cur ? p[k - 1].v - p[k - 2].v : 0;
      double prevStep = std::fabs(prevSigned);
      double nextStep = k + 1 <= b ? std::fabs(p[k + 1].v - p[k].v) : 0;
      double local = std::max({prevStep, 0.25 * med, eps});
      // Spread over the frames it spans, a catch-up after dropped frames looks like normal motion; a
      // discontinuity stays far larger. A short hold (unchanged frames are not reported) is allowed.
      // It is also larger than the step after it: an ease-out that starts fast keeps taking large steps.
      double frames = std::max(1.0, std::round(dt / interval));
      double signedStep = p[k].v - p[k - 1].v;
      double nextSigned = k + 1 <= b ? p[k + 1].v - p[k].v : 0;
      bool reversal = (prevSigned != 0 && signedStep * prevSigned < 0) || (nextSigned != 0 && signedStep * nextSigned < 0);
      double neighbor = std::max(prevStep, nextStep);
      // Smooth motion changes its step size gradually (an ease-out's first steps differ by ~1.2x); a
      // step over twice the next one, or a large step next to a reversal (a value set, then animated
      // the other way), is a discontinuity. A spring's turning point has small steps on both sides.
      // The step the motion after k predicts for k (its own trend, extrapolated one frame back).
      double nextNext = k + 2 <= b ? std::fabs(p[k + 2].v - p[k + 1].v) : 0;
      double predicted = k + 2 <= b ? std::max(nextStep, nextStep + (nextStep - nextNext)) : 2 * nextStep;
      bool reversalAfter = nextSigned != 0 && signedStep * nextSigned < 0;
      // Frames the device did not deliver: the step covers all of them, so it is held against the
      // trend per frame (a long drop ends in a large catch-up step that is still on the trend).
      bool framesMissing = false;
      if (frames >= 2 && vsyncs && !vsyncs->empty()) {
        auto x = std::upper_bound(vsyncs->begin(), vsyncs->end(), p[k - 1].t + 0.25 * interval);
        auto y = std::lower_bound(vsyncs->begin(), vsyncs->end(), p[k].t - 0.25 * interval);
        framesMissing = double(y - x) < 0.5 * (frames - 1);
      }
      // So is a step after a held frame (the value did not change for a frame, so it was not stored):
      // a view that rendered one frame late catches up over two.
      bool heldThenCaughtUp = frames == 2 && !reversal && prevSigned != 0 && nextSigned != 0;
      double trendStep = framesMissing || heldThenCaughtUp ? step / frames : step;
      bool jump = k - 1 > cur && step / frames > 2 * local &&
                  ((trendStep > 5 * local && trendStep > 1.25 * std::max(predicted, eps)) ||  // off its own trend
                   (reversal && step > 1.2 * neighbor && step > 0.5 * med) ||             // a big step at a turn
                   (reversalAfter && step > 2 * local && nextStep > 2 * local));         // a spike: set, then animated back
      bool pause = false;
      if (!jump && dt >= std::max({3 * interval, 45.0, 4 * medGap}) && k >= 2 && k - 1 > cur) {
        // Came to rest (decelerated into the hold), then moved again: a new motion, however it starts.
        // A stall is entered at speed and stays one segment.
        double before = std::fabs(p[k - 1].v - p[k - 2].v);
        // Frames must have kept coming while the value held; missing vsyncs make it a hitch.
        bool delivered = true;
        if (vsyncs && !vsyncs->empty()) {
          auto x = std::upper_bound(vsyncs->begin(), vsyncs->end(), p[k - 1].t + 0.25 * interval);
          auto y = std::lower_bound(vsyncs->begin(), vsyncs->end(), p[k].t - 0.25 * interval);
          delivered = double(y - x) >= 0.75 * (dt / interval - 1);
        }
        pause = delivered && before <= 0.6 * med;
      }
      if (jump) {
        parts.push_back({cur, k - 1});
        cur = k;  // the jumped-to value starts the next segment
      } else if (pause) {
        parts.push_back({cur, k - 1});
        cur = k - 1;
      }
    }
    if (b > cur) parts.push_back({cur, b});
  }

  // 4. Round trips.
  std::vector<std::pair<size_t, size_t>> trips;
  std::function<void(size_t, size_t, int)> split = [&](size_t a, size_t b, int depth) {
    double from = p[a].v, net = std::fabs(p[b].v - from), excursion = 0;
    size_t turn = a;
    for (size_t k = a; k <= b; k++) {
      if (std::fabs(p[k].v - from) > excursion) { excursion = std::fabs(p[k].v - from); turn = k; }
    }
    if (depth < 4 && excursion > eps && net < 0.35 * excursion && turn > a && turn < b) {
      split(a, turn, depth + 1);
      split(turn, b, depth + 1);
    } else {
      trips.push_back({a, b});
    }
  };
  for (auto [a, b] : parts) split(a, b, 0);

  // 5. Tails.
  std::vector<std::pair<size_t, size_t>> merged;
  for (auto pr : trips) {
    if (!merged.empty()) {
      auto &prev = merged.back();
      double amp = std::fabs(p[prev.second].v - p[prev.first].v);
      double tailAmp = std::fabs(p[pr.second].v - p[pr.first].v);
      bool near = std::fabs(p[pr.first].v - p[prev.second].v) <= 0.08 * amp && std::fabs(p[pr.second].v - p[prev.second].v) <= 0.08 * amp;
      // The tail's first point is usually the previous motion's last one: time it by its first change.
      size_t firstChange = std::min(pr.first + 1, pr.second);
      if (p[firstChange].t - p[prev.second].t <= 250 && tailAmp <= 0.08 * amp && near && !mountBetween(p[prev.second].t, p[pr.first].t)) {
        prev.second = pr.second;
        continue;
      }
    }
    merged.push_back(pr);
  }

  for (auto [a, b] : merged) {
    if (b <= a) continue;
    Seg sg;
    sg.i0 = a;
    sg.i1 = b;
    // The motion starts one frame before its first change (the value before it may be much older).
    sg.t0 = p[a + 1].t - p[a].t <= 2 * interval ? p[a].t : p[a + 1].t - interval;
    sg.t1 = p[b].t;
    out.push_back(sg);
  }
  return out;
}

double progressAt(const std::vector<Pt> &p, const Seg &s, double u) {
  double from = p[s.i0].v, to = p[s.i1].v, span = s.t1 - s.t0;
  if (to == from || span <= 0) return 1;
  double t = s.t0 + u * span;
  double prevT = s.t0, prevV = from;
  for (size_t i = s.i0 + 1; i <= s.i1; i++) {
    if (p[i].t >= t) {
      double k = p[i].t > prevT ? (t - prevT) / (p[i].t - prevT) : 1;
      return (prevV + k * (p[i].v - prevV) - from) / (to - from);
    }
    prevT = p[i].t;
    prevV = p[i].v;
  }
  return 1;
}

struct Pacing {
  int frames = 0, expected = 0, dropped = 0;
  double longestFrameGap = 0;
  int updates = 0;
  double fps = 0, slowest = 0;
  std::map<std::string, int> stallCauses;
  double worstStall = 0, worstStallAt = -1;
  std::string worstCause;
};

Pacing pacing(const std::vector<Pt> &p, const Seg &s, const std::vector<double> &vs, double interval, const std::string &source,
              double pixel, const std::string &prop) {
  Pacing r;
  auto lb = std::lower_bound(vs.begin(), vs.end(), s.t0);
  auto ub = std::upper_bound(vs.begin(), vs.end(), s.t1 + 0.5);
  r.frames = int(ub - lb);
  r.expected = int(std::round((s.t1 - s.t0) / interval)) + 1;
  for (auto it = lb; it != ub; ++it) {
    if (it == vs.begin()) continue;
    double gap = *it - *(it - 1);
    r.longestFrameGap = std::max(r.longestFrameGap, gap);
    if (gap > 1.5 * interval) r.dropped += int(std::lround(gap / interval)) - 1;
  }
  r.updates = int(s.i1 - s.i0);
  double first = p[s.i0 + 1].t, last = p[s.i1].t;
  r.fps = r.updates > 1 && last > first ? (r.updates - 1) * 1000.0 / (last - first) : 0;
  std::vector<double> gaps, stepSizes;
  for (size_t i = s.i0 + 1; i <= s.i1; i++) stepSizes.push_back(std::fabs(p[i].v - p[i - 1].v));
  double medStep = median(stepSizes);
  for (size_t i = s.i0 + 2; i <= s.i1; i++) {
    double gap = p[i].t - p[i - 1].t;
    gaps.push_back(gap);
    if (gap <= 1.5 * interval) continue;
    // Were vsyncs delivered during the gap? Then frames ran but this value was not updated.
    auto a = std::upper_bound(vs.begin(), vs.end(), p[i - 1].t + 0.25 * interval);
    auto b = std::lower_bound(vs.begin(), vs.end(), p[i].t - 0.25 * interval);
    int inGap = std::max(0, int(b - a));
    int expectedInGap = std::max(1, int(std::lround(gap / interval)) - 1);
    std::string cause;
    if (vs.empty()) cause = "unknown";
    else if (inGap * 4 >= expectedInGap * 3) {
      // Frames ran and the value held. Not a stall when the motion is slower than what can change
      // between frames (a slow move on a pixel grid only changes every few frames), or when it
      // resumes calmly (a planned delay). A hitch resumes with a catch-up step.
      double vBefore = i >= 2 && i - 2 >= s.i0 ? std::fabs(p[i - 1].v - p[i - 2].v) / std::max(1e-6, p[i - 1].t - p[i - 2].t) : 0;
      double vAfter = i + 1 <= s.i1 ? std::fabs(p[i + 1].v - p[i].v) / std::max(1e-6, p[i + 1].t - p[i].t) : vBefore;
      double expectedMove = std::min(vBefore, vAfter) * gap;
      // The pixel grid only quantizes positions and sizes (in points), not opacity, scale or colors.
      double resolution = source == "view" && tolerance(prop) == 0.5 && prop != "rotate" ? pixel : 0;
      bool tooSlow = expectedMove < std::max(resolution, 1e-9) * (gap / interval);
      bool catchUp = std::fabs(p[i].v - p[i - 1].v) >= 1.8 * medStep;
      if (tooSlow || !catchUp) continue;
      uint8_t th = p[i].thread;
      cause = source == "view" ? "screen-not-updated" : th == TJs ? "js-thread-late" : th == TMain ? "ui-update-skipped" : "update-skipped";
    } else cause = "frame-dropped";
    r.stallCauses[cause]++;
    if (gap > r.worstStall) { r.worstStall = gap; r.worstStallAt = p[i - 1].t; r.worstCause = cause; }
  }
  if (!gaps.empty()) {
    std::sort(gaps.begin(), gaps.end());
    r.slowest = gaps[std::min(gaps.size() - 1, size_t(std::ceil(gaps.size() * 0.99)) - 1)];
  }
  return r;
}

double cubicBezier(double x1, double y1, double x2, double y2, double x) {
  double lo = 0, hi = 1, t = x;
  for (int i = 0; i < 40; i++) {
    t = (lo + hi) / 2;
    double cx = 3 * (1 - t) * (1 - t) * t * x1 + 3 * (1 - t) * t * t * x2 + t * t * t;
    (cx < x ? lo : hi) = t;
  }
  return 3 * (1 - t) * (1 - t) * t * y1 + 3 * (1 - t) * t * t * y2 + t * t * t;
}

struct CurveFit {
  std::string family, fit;
  double error = 0;
};

// Best fit of the segment's progress (sampled at 10 % steps of its time) against the standard easings.
CurveFit curveOf(const std::vector<Pt> &p, const Seg &s, double overshoot, int reversals) {
  if (s.i1 - s.i0 < 3) return {"step", "step", 0};
  if (overshoot > 0.01) return {reversals >= 2 ? "spring-oscillating" : "spring", "spring", 0};
  struct Ref {
    const char *family, *name;
    double (*f)(double);
  };
  static const Ref refs[] = {
      {"linear", "linear", [](double u) { return u; }},
      {"ease", "css ease", [](double u) { return cubicBezier(0.25, 0.1, 0.25, 1, u); }},
      {"ease-in", "css ease-in", [](double u) { return cubicBezier(0.42, 0, 1, 1, u); }},
      {"ease-out", "css ease-out", [](double u) { return cubicBezier(0, 0, 0.58, 1, u); }},
      {"ease-in-out", "css ease-in-out", [](double u) { return cubicBezier(0.42, 0, 0.58, 1, u); }},
      {"ease-in", "quad-in", [](double u) { return u * u; }},
      {"ease-out", "quad-out", [](double u) { return 1 - (1 - u) * (1 - u); }},
      {"ease-in-out", "quad-in-out", [](double u) { return u < 0.5 ? 2 * u * u : 1 - 2 * (1 - u) * (1 - u); }},
      {"ease-in", "cubic-in", [](double u) { return u * u * u; }},
      {"ease-out", "cubic-out", [](double u) { return 1 - std::pow(1 - u, 3); }},
      {"ease-in-out", "cubic-in-out", [](double u) { return u < 0.5 ? 4 * u * u * u : 1 - std::pow(-2 * u + 2, 3) / 2; }},
      {"ease-out", "expo-out", [](double u) { return u >= 1 ? 1 : 1 - std::pow(2, -10 * u); }},
  };
  double got[9];
  for (int k = 0; k < 9; k++) got[k] = progressAt(p, s, (k + 1) / 10.0);
  CurveFit best{"custom", "custom", 1e9};
  for (auto &r : refs) {
    double e = 0;
    for (int k = 0; k < 9; k++) e += std::pow(got[k] - r.f((k + 1) / 10.0), 2);
    e = std::sqrt(e / 9);
    if (e < best.error) best = {r.family, r.name, e};
  }
  if (best.error > 0.08) best.family = "custom";
  return best;
}

Json segJson(const Series &ser, const Seg &s, const std::vector<double> &vs, double interval, double refreshHz, double durationMs,
             std::vector<Finding> &findings, double pixel = 1.0 / 3, bool followsRotation = false) {
  const auto &p = ser.pts;
  double from = p[s.i0].v, to = p[s.i1].v, lo = from, hi = from, peakV = 0;
  int reversals = 0;
  double prevD = 0;
  for (size_t i = s.i0 + 1; i <= s.i1; i++) {
    lo = std::min(lo, p[i].v);
    hi = std::max(hi, p[i].v);
    double d = p[i].v - p[i - 1].v;
    double dt = p[i].t - (i - 1 == s.i0 ? s.t0 : p[i - 1].t);
    if (dt > 0) peakV = std::max(peakV, std::fabs(d) / dt * 1000);
    if (d != 0) {
      if (prevD != 0 && (d > 0) != (prevD > 0)) reversals++;
      prevD = d;
    }
  }
  double amp = std::fabs(to - from);
  double overshoot = 0, anticipation = 0;
  if (amp > 0 && !followsRotation) {
    overshoot = std::max(0.0, to > from ? hi - to : to - lo) / amp;
    anticipation = std::max(0.0, to > from ? from - lo : hi - from) / amp;
  }
  Pacing pc = pacing(p, s, vs, interval, ser.source, pixel, ser.prop);
  Json j = Json::object();
  j.set("start", Json::number(r2(s.t0)));
  j.set("end", Json::number(r2(s.t1)));
  j.set("durationMs", Json::number(r2(s.t1 - s.t0)));
  j.set("from", Json::number(r3(from)));
  j.set("to", Json::number(r3(to)));
  j.set("min", Json::number(r3(lo)));
  j.set("max", Json::number(r3(hi)));
  j.set("overshoot", Json::number(r3(overshoot)));
  if (anticipation > 0) j.set("anticipation", Json::number(r3(anticipation)));
  j.set("reversals", Json::number(reversals));
  j.set("peakVelocity", Json::number(r2(peakV)));
  // Still changing when the recording ended: "to", overshoot and curve describe an unfinished motion.
  bool settled = durationMs - s.t1 > std::max(100.0, 6 * interval);
  CurveFit cf = curveOf(p, s, overshoot, reversals);
  // A rotating view's frame (its bounding box on screen) grows and shrinks with the angle: that is
  // the rotation, not a curve of its own.
  if (followsRotation) cf = {"follows-rotation", "follows-rotation", 0};
  j.set("curve", Json::string(cf.family));
  if (cf.family != "step" && cf.fit != "spring" && !followsRotation) {
    j.set("curveFit", Json::string(cf.fit));
    j.set("curveError", Json::number(r3(cf.error)));
  }
  if (!settled) {
    j.set("settled", Json::boolean(false));
    findings.push_back({"info", "still-moving", ser.name, "still changing when the recording ended; record longer to see where it settles", s.t1});
  }
  j.set("updates", Json::number(pc.updates));
  j.set("fps", Json::number(r2(pc.fps)));
  j.set("frames", Json::number(pc.frames));
  j.set("expectedFrames", Json::number(pc.expected));
  j.set("dropped", Json::number(pc.dropped));
  j.set("longestFrameGapMs", Json::number(r2(pc.longestFrameGap)));
  j.set("slowestUpdateMs", Json::number(r2(pc.slowest)));
  if (!pc.stallCauses.empty()) {
    Json st = Json::object();
    int total = 0;
    for (auto &[c, n] : pc.stallCauses) { st.set(c, Json::number(n)); total += n; }
    Json stalls = Json::object();
    stalls.set("count", Json::number(total));
    stalls.set("causes", std::move(st));
    stalls.set("worstMs", Json::number(r2(pc.worstStall)));
    stalls.set("worstAt", Json::number(r2(pc.worstStallAt)));
    stalls.set("worstCause", Json::string(pc.worstCause));
    j.set("stalls", std::move(stalls));
  }
  if (pc.dropped > 0) {
    findings.push_back({"warning", "dropped-frames", ser.name,
                        std::to_string(pc.dropped) + " frame(s) dropped during the animation (" + fmt(r2(s.t1 - s.t0)) + " ms), longest frame gap " +
                            fmt(r2(pc.longestFrameGap)) + " ms",
                        s.t0});
  }
  if (pc.worstStall > 0 && pc.worstCause != "frame-dropped") {
    findings.push_back({"warning", "stall", ser.name,
                        "value not updated for " + fmt(r2(pc.worstStall)) + " ms while frames were rendered (" + pc.worstCause + ")",
                        pc.worstStallAt});
  }
  if (pc.updates >= 6 && pc.fps > 0 && pc.fps < 0.85 * refreshHz && pc.dropped == 0 && pc.stallCauses.empty()) {
    findings.push_back({"info", "low-update-rate", ser.name,
                        "updates at " + fmt(r2(pc.fps)) + " fps on a " + fmt(refreshHz) + " Hz display", s.t0});
  }
  return j;
}

// Declared style property -> rendered view sample property.
const std::map<std::string, std::string> &viewProps() {
  static const std::map<std::string, std::string> m = {
      {"opacity", "opacity"}, {"translateX", "translateX"}, {"translateY", "translateY"}, {"scaleX", "scaleX"},
      {"scaleY", "scaleY"},   {"rotate", "rotate"},         {"backgroundColor.r", "bgR"}, {"backgroundColor.g", "bgG"},
      {"backgroundColor.b", "bgB"}, {"backgroundColor.a", "bgA"}, {"borderRadius", "radius"}};
  return m;
}

} // namespace

Json analyze(const Decoded &d) {
  double interval = 1000.0 / std::max(1.0, d.refreshHz);
  std::vector<Finding> findings;
  std::vector<Series> series;
  std::map<std::string, size_t> index;
  auto add = [&](const std::string &source, const std::string &target, const std::string &prop, double t, double v, uint8_t th) {
    std::string name = source + ":" + target + (prop.empty() ? "" : "." + prop);
    auto it = index.find(name);
    if (it == index.end()) {
      it = index.emplace(name, series.size()).first;
      series.push_back({name, source, target, prop, {}});
    }
    auto &pts = series[it->second].pts;
    // Angles are unwrapped: a decomposed matrix reports (-180, 180], so 179.99 then -180 is one turn on.
    if (!pts.empty() && prop.size() >= 6 && prop.compare(prop.size() - 6, 6, "rotate") == 0) {
      v += 360 * std::round((pts.back().v - v) / 360);
    }
    pts.push_back({t, v, th});
  };
  // "180deg", "0.5rad", "68%", "12px": the number, angles in degrees.
  auto withUnit = [](const std::string &s, double &out) {
    char *end = nullptr;
    double n = std::strtod(s.c_str(), &end);
    if (!end || end == s.c_str() || !std::isfinite(n)) return false;
    std::string unit(end);
    while (!unit.empty() && unit.front() == ' ') unit.erase(0, 1);
    if (unit == "rad") n = n * 180 / kPi;
    else if (unit == "turn") n *= 360;
    else if (!(unit.empty() || unit == "deg" || unit == "%" || unit == "px" || unit == "pt" || unit == "dp")) return false;
    out = n;
    return true;
  };
  // View lifetimes from the native sampler: a (re)mount starts fresh values, an unmount ends them.
  std::map<std::string, std::vector<double>> mounts, unmounts;
  for (const Event &e : d.events) {
    if (e.kind != KNative) continue;
    if (const Value *ev = e.get("event"); ev && ev->type == FStr) {
      if (ev->str == "mounted") mounts[e.name].push_back(e.t);
      if (ev->str == "left-window" || ev->str == "unmounted") unmounts[e.name].push_back(e.t);
    }
  }

  Json marks = Json::array(), natives = Json::array();
  std::map<std::string, std::vector<const Event *>> interps;
  std::map<std::string, bool> orderWarned;
  Json offscreen = Json::array();
  std::map<std::string, bool> wasInside;

  for (const Event &e : d.events) {
    if (e.kind == KMark || e.kind == KNative) {
      Json m = Json::object();
      m.set("t", Json::number(r2(e.t)));
      m.set("name", Json::string(e.name));
      m.set("thread", Json::string(threadName(e.thread)));
      Json data = Json::object();
      for (auto &[k, v] : e.fields) {
        if (v.type == FNum) data.set(k, Json::number(v.num));
        else if (v.type == FStr) data.set(k, Json::string(v.str));
        else if (v.type == FBool) data.set(k, Json::boolean(v.num != 0));
      }
      if (!data.o.empty()) m.set("data", std::move(data));
      (e.kind == KMark ? marks : natives).push(std::move(m));
      continue;
    }
    if (e.kind == KInterp) {
      interps[e.name].push_back(&e);
      continue;
    }
    const char *source = e.kind == KLog ? "log" : e.kind == KStyle ? "style" : "view";
    for (auto &[k, v] : e.fields) {
      if (e.kind == KStyle && k.rfind("transform.", 0) == 0) continue;  // composed below
      std::string prop = e.kind == KLog && k == "value" ? "" : k;
      bool colorKey = k == "color" || (k.size() > 5 && k.compare(k.size() - 5, 5, "Color") == 0);
      double parsed = 0;
      if ((v.type == FNum && !colorKey) || v.type == FBool) add(source, e.name, prop, e.t, v.num, e.thread);
      else if (v.type == FStr && !colorKey && withUnit(v.str, parsed)) add(source, e.name, prop, e.t, parsed, e.thread);
      else if ((v.type == FStr || v.type == FNum) && e.kind != KLog) {
        double c[4];
        if (colorOf(v, c)) {
          add(source, e.name, prop + ".r", e.t, c[0], e.thread);
          add(source, e.name, prop + ".g", e.t, c[1], e.thread);
          add(source, e.name, prop + ".b", e.t, c[2], e.thread);
          add(source, e.name, prop + ".a", e.t, c[3], e.thread);
        }
      }
    }
    if (e.kind == KStyle) {
      Declared dt = composeTransform(e);
      if (dt.has) {
        add("style", e.name, "translateX", e.t, dt.tx, e.thread);
        add("style", e.name, "translateY", e.t, dt.ty, e.thread);
        add("style", e.name, "scaleX", e.t, dt.sx, e.thread);
        add("style", e.name, "scaleY", e.t, dt.sy, e.thread);
        add("style", e.name, "rotate", e.t, dt.rot, e.thread);
        if (dt.translateAfterRotateOrScale && !orderWarned[e.name]) {
          orderWarned[e.name] = true;
          findings.push_back({"info", "transform-order", e.name,
                              "translate comes after rotate/scale in the transform array, so it moves along the rotated/scaled axes", e.t});
        }
      }
    }
    if (e.kind == KSample && d.screenW > 0 && d.screenH > 0) {
      const Value *x = e.get("x"), *y = e.get("y"), *w = e.get("width"), *h = e.get("height");
      if (x && y && w && h) {
        bool inside = x->num < d.screenW && y->num < d.screenH && x->num + w->num > 0 && y->num + h->num > 0;
        auto it = wasInside.find(e.name);
        if (it != wasInside.end() && it->second != inside) {
          Json o = Json::object();
          o.set("t", Json::number(r2(e.t)));
          o.set("target", Json::string(e.name));
          o.set("event", Json::string(inside ? "entered-screen" : "left-screen"));
          offscreen.push(std::move(o));
        }
        wasInside[e.name] = inside;
      }
    }
  }

  // Series + segments.
  Json seriesJson = Json::array();
  std::map<std::string, std::vector<Seg>> segsByName;
  for (auto &s : series) {
    std::stable_sort(s.pts.begin(), s.pts.end(), [](const Pt &a, const Pt &b) { return a.t < b.t; });
    auto segs = segments(s.pts, interval, s.source == "view" ? mounts[s.target] : std::vector<double>{}, &d.vsyncMs);
    double floor = noiseFloor(s.prop, d.pixel);
    segs.erase(std::remove_if(segs.begin(), segs.end(), [&](const Seg &sg) {
                 double lo = s.pts[sg.i0].v, hi = lo;
                 for (size_t k = sg.i0; k <= sg.i1 && k < s.pts.size(); k++) { lo = std::min(lo, s.pts[k].v); hi = std::max(hi, s.pts[k].v); }
                 return hi - lo < floor;
               }), segs.end());
    segsByName[s.name] = segs;
    // The view's own rotation, for its frame: x, y, width and height follow the angle while it turns.
    std::vector<Seg> turns;
    if (s.source == "view" && (s.prop == "x" || s.prop == "y" || s.prop == "width" || s.prop == "height")) {
      if (auto ri = index.find("view:" + s.target + ".rotate"); ri != index.end()) {
        const Series &rot = series[ri->second];
        for (auto &r : segments(rot.pts, interval, mounts[s.target], &d.vsyncMs)) {
          double lo = rot.pts[r.i0].v, hi = lo;
          for (size_t k = r.i0; k <= r.i1 && k < rot.pts.size(); k++) { lo = std::min(lo, rot.pts[k].v); hi = std::max(hi, rot.pts[k].v); }
          if (hi - lo >= noiseFloor("rotate", d.pixel)) turns.push_back(r);
        }
      }
    }
    auto followsRotation = [&](const Seg &sg) {
      double covered = 0;
      for (auto &r : turns) {
        double a = std::max(r.t0, sg.t0), b = std::min(r.t1, sg.t1);
        if (b > a) covered += b - a;
      }
      return sg.t1 > sg.t0 && covered >= 0.8 * (sg.t1 - sg.t0);
    };
    Json j = Json::object();
    j.set("name", Json::string(s.name));
    j.set("source", Json::string(s.source));
    j.set("target", Json::string(s.target));
    j.set("prop", Json::string(s.prop));
    int counts[3] = {};
    for (auto &p : s.pts) counts[std::min<int>(p.thread, 2)]++;
    j.set("thread", Json::string(threadName(uint8_t(std::max_element(counts, counts + 3) - counts))));
    j.set("samples", Json::number(double(s.pts.size())));
    j.set("first", Json::number(r3(s.pts.front().v)));
    j.set("last", Json::number(r3(s.pts.back().v)));
    Json sj = Json::array();
    for (auto &sg : segs) {
      Json seg = segJson(s, sg, d.vsyncMs, interval, d.refreshHz, d.durationMs, findings, d.pixel, followsRotation(sg));
      // Worklets and logs only report values while they change, so a recording often begins with the
      // motion already underway. The rendered view, sampled from the start, knows where it began.
      bool underway = sg.i0 == 0 && s.pts.size() > 1 && s.pts[1].t - s.pts[0].t <= 2 * interval && s.source != "view";
      if (underway) {
        const Series *view = nullptr;
        if (auto vp = viewProps().find(s.prop); vp != viewProps().end()) {
          auto vi = index.find("view:" + s.target + "." + vp->second);
          if (vi != index.end()) view = &series[vi->second];
        }
        const Pt *before = nullptr;
        if (view) for (auto &p : view->pts) if (p.t <= s.pts[0].t) before = &p;
        if (before) {
          seg.set("from", Json::number(r3(before->v)));
          seg.set("fromSource", Json::string("view"));
        } else {
          seg.set("startedBeforeFirstSample", Json::boolean(true));
        }
      }
      sj.push(std::move(seg));
    }
    j.set("segments", std::move(sj));
    // A rendered view first seen already moving (mounted mid-transition, or found late) or removed
    // while still moving (a native transition animates a snapshot of it): its motion was not all seen.
    if (s.source == "view" && s.pts.size() >= 2) {
      double eps = std::max(d.pixel, 1e-3);
      const Pt &p0 = s.pts[0], &p1 = s.pts[1];
      // Sampled from the frame it appeared in (a pushed screen starts at 390, its first sample):
      // its motion was seen from the start.
      bool fromMount = false;
      for (double t : mounts[s.target]) fromMount = fromMount || (p0.t >= t - 1e-6 && p0.t - t <= 2.5 * interval);
      if (!fromMount && std::fabs(p1.v - p0.v) > eps && p1.t - p0.t <= 3 * interval && p0.t > 2 * interval) {
        j.set("firstSeenMoving", Json::boolean(true));
        findings.push_back({"info", "first-seen-moving", s.target + "." + s.prop,
                            "first seen already moving (at " + fmt(r3(p0.v)) + "): the start of its motion was not recorded", p0.t});
      }
      const Pt &q1 = s.pts.back(), &q0 = s.pts[s.pts.size() - 2];
      bool goneSoon = false;
      for (double t : unmounts[s.target]) goneSoon = goneSoon || (t >= q1.t && t - q1.t <= 3 * interval);
      if (goneSoon && std::fabs(q1.v - q0.v) > eps && q1.t - q0.t <= 3 * interval) {
        j.set("removedMoving", Json::boolean(true));
        findings.push_back({"warning", "removed-while-moving", s.target + "." + s.prop,
                            "removed while still moving (last " + fmt(r3(q1.v)) + "): the rest of its motion was drawn by something else, e.g. a native screen transition animating a snapshot", q1.t});
      }
    }
    seriesJson.push(std::move(j));
  }

  // Declared (style) vs rendered (view) for the same element and property.
  Json joins = Json::array();
  std::map<std::string, bool> watched;
  for (auto &w : d.watched) watched[w] = true;
  for (auto &s : series) {
    if (s.source != "style") continue;
    auto vp = viewProps().find(s.prop);
    if (vp == viewProps().end()) continue;
    std::string viewName = "view:" + s.target + "." + vp->second;
    auto vi = index.find(viewName);
    double tol = tolerance(s.prop);
    auto &ssegs = segsByName[s.name];
    if (vi == index.end()) {
      if (watched.count(s.target) && !ssegs.empty()) {
        findings.push_back({"warning", "no-visible-change", s.target + "." + s.prop,
                            "the style changed " + fmt(r3(s.pts.front().v)) + " -> " + fmt(r3(s.pts.back().v)) + " but the rendered view never reported " + vp->second,
                            ssegs.front().t0});
      }
      continue;
    }
    const Series &v = series[vi->second];
    Json j = Json::object();
    j.set("target", Json::string(s.target));
    j.set("prop", Json::string(s.prop));
    j.set("declared", Json::number(r3(s.pts.back().v)));
    j.set("rendered", Json::number(r3(v.pts.back().v)));
    // Applied: judged only once the declared value has settled and while the view is still there
    // (a recording that stops mid-motion, or a view that unmounts, says nothing about it).
    double settle = std::max(100.0, 6 * interval);
    // When the declared value last changed (a worklet may log the same value every frame).
    double lastDeclared = s.pts.front().t;
    for (size_t k = s.pts.size(); k-- > 1;) {
      if (std::fabs(s.pts[k].v - s.pts[k - 1].v) > 1e-9) { lastDeclared = s.pts[k].t; break; }
    }
    if (!ssegs.empty()) lastDeclared = std::max(lastDeclared, ssegs.back().t1);
    bool unmounted = false;
    double lastStart = ssegs.empty() ? lastDeclared : ssegs.back().t0;
    for (double t : unmounts[s.target]) unmounted = unmounted || t >= lastStart - settle;
    if (d.durationMs - lastDeclared < settle) {
      j.set("applied", Json());
      j.set("why", Json::string("still moving when the recording ended"));
    } else if (unmounted) {
      j.set("applied", Json());
      j.set("why", Json::string("the view left the window (unmounted, or its screen was detached)"));
    } else {
      bool applied = std::fabs(s.pts.back().v - v.pts.back().v) <= tol;
      j.set("applied", Json::boolean(applied));
      if (!applied) {
        findings.push_back({"error", "not-applied", s.target + "." + s.prop,
                            "declared " + fmt(r3(s.pts.back().v)) + " but rendered " + fmt(r3(v.pts.back().v)), v.pts.back().t});
      }
    }
    // Lag, matched by value: for each declared value, when the screen reaches it. A declared step the
    // screen never shows (a value replaced before it rendered) has no match and is left out.
    Json lags = Json::array();
    double worst = 0;
    for (auto &ss : ssegs) {
      std::vector<double> found;
      size_t declaredSteps = 0;
      for (size_t k = ss.i0 + 1; k <= ss.i1; k++) {
        double target = s.pts[k].v, t = s.pts[k].t;
        if (std::fabs(target - s.pts[k - 1].v) < 1e-9) continue;
        declaredSteps++;
        for (size_t m = 1; m < v.pts.size(); m++) {
          const Pt &a = v.pts[m - 1], &b = v.pts[m];
          if (b.t < t - 2 * interval) continue;
          if (b.t > t + 800) break;
          if (a.v == b.v || (a.v - target) * (b.v - target) > 0) continue;
          double at = a.t + (target - a.v) / (b.v - a.v) * (b.t - a.t);
          found.push_back(std::max(at, b.t - (b.t - a.t)) - t);
          break;
        }
      }
      if (found.size() < 3) continue;
      double med = median(found);
      std::sort(found.begin(), found.end());
      double p90 = found[std::min(found.size() - 1, size_t(found.size() * 0.9))];
      Json l = Json::object();
      l.set("at", Json::number(r2(ss.t0)));
      l.set("lagMs", Json::number(r2(med)));
      l.set("lagFrames", Json::number(r2(med / interval)));
      l.set("p90Ms", Json::number(r2(p90)));
      l.set("p90Frames", Json::number(r2(p90 / interval)));
      l.set("matched", Json::number(double(found.size())));
      l.set("declaredSteps", Json::number(double(declaredSteps)));
      lags.push(std::move(l));
      worst = std::max(worst, med);
    }
    if (!lags.a.empty()) j.set("lag", std::move(lags));
    if (worst > 2.5 * interval) {
      findings.push_back({"warning", "render-lag", s.target + "." + s.prop,
                          "the screen trails the declared value by " + fmt(r2(worst)) + " ms (" + fmt(r2(worst / interval)) + " frames, median)", -1});
    }
    joins.push(std::move(j));
  }

  // Interpolations.
  Json interpJson = Json::array();
  for (auto &[label, calls] : interps) {
    const Event &first = *calls.front();
    std::vector<double> in, outN;
    std::vector<const Value *> outV;
    for (int i = 0;; i++) {
      const Value *v = first.get("in." + std::to_string(i));
      if (!v) break;
      in.push_back(v->num);
    }
    for (int i = 0;; i++) {
      const Value *v = first.get("out." + std::to_string(i));
      if (!v) break;
      outV.push_back(v);
      outN.push_back(v->num);
    }
    const Value *extL = first.get("extrapolateLeft"), *extR = first.get("extrapolateRight"), *cs = first.get("colorSpace");
    std::string el = extL && extL->type == FStr ? extL->str : "extend", er = extR && extR->type == FStr ? extR->str : "extend";
    bool isColor = first.get("color") && first.get("color")->num != 0;
    Json j = Json::object();
    j.set("label", Json::string(label));
    j.set("calls", Json::number(double(calls.size())));
    Json ir = Json::array(), orr = Json::array();
    for (double x : in) ir.push(Json::number(x));
    for (auto *v : outV) orr.push(v->type == FStr ? Json::string(v->str) : Json::number(v->num));
    j.set("inputRange", std::move(ir));
    j.set("outputRange", std::move(orr));
    Json ex = Json::object();
    ex.set("left", Json::string(el));
    ex.set("right", Json::string(er));
    j.set("extrapolate", std::move(ex));
    Json lf = Json::array();
    auto local = [&](const std::string &sev, const std::string &kind, const std::string &msg, double t) {
      Finding f{sev, kind, label, msg, t};
      lf.push(findingJson(f));
      findings.push_back(f);
    };
    if (in.size() != outV.size()) local("error", "range-length-mismatch", "inputRange has " + std::to_string(in.size()) + " values, outputRange " + std::to_string(outV.size()), first.t);
    for (size_t i = 1; i < in.size(); i++) {
      if (!(in[i] > in[i - 1])) { local("warning", "input-range-not-increasing", "inputRange must increase: " + fmt(in[i - 1]) + " then " + fmt(in[i]), first.t); break; }
    }
    double xmin = 1e300, xmax = -1e300, worstOver = 0, firstExtT = -1;
    int extLn = 0, extRn = 0, clampL = 0, clampR = 0;
    double pinnedStart = -1, longestPinned = 0;
    for (const Event *e : calls) {
      const Value *x = e->get("x");
      if (!x) continue;
      xmin = std::min(xmin, x->num);
      xmax = std::max(xmax, x->num);
      if (in.empty()) continue;
      bool left = x->num < in.front(), right = x->num > in.back();
      bool clamped = (left && el == "clamp") || (right && er == "clamp");
      if (clamped) {
        if (pinnedStart < 0) pinnedStart = e->t;
        longestPinned = std::max(longestPinned, e->t - pinnedStart);
        (left ? clampL : clampR)++;
      } else pinnedStart = -1;
      if ((left && el == "extend") || (right && er == "extend")) {
        (left ? extLn : extRn)++;
        const Value *y = e->get("y");
        if (y && y->type == FNum && !outN.empty() && !isColor) {
          double lo = *std::min_element(outN.begin(), outN.end()), hi = *std::max_element(outN.begin(), outN.end());
          double over = std::max(y->num - hi, lo - y->num);
          if (over > worstOver) worstOver = over;
          if (firstExtT < 0) firstExtT = e->t;
        }
      }
    }
    Json xr = Json::object();
    xr.set("min", Json::number(r3(xmin)));
    xr.set("max", Json::number(r3(xmax)));
    j.set("input", std::move(xr));
    if (extLn || extRn) {
      Json o = Json::object();
      o.set("left", Json::number(extLn));
      o.set("right", Json::number(extRn));
      o.set("maxBeyondOutput", Json::number(r3(worstOver)));
      j.set("extrapolated", std::move(o));
      if (worstOver > 0) local("warning", "extrapolated", "input left the inputRange with extrapolation 'extend' (" + std::to_string(extLn + extRn) + " calls); output went " + fmt(r3(worstOver)) + " beyond outputRange", firstExtT);
    }
    if (clampL || clampR) {
      Json o = Json::object();
      o.set("left", Json::number(clampL));
      o.set("right", Json::number(clampR));
      o.set("longestPinnedMs", Json::number(r2(longestPinned)));
      j.set("clamped", std::move(o));
      if (longestPinned > 100) local("info", "clamped", "output pinned at the range edge for " + fmt(r2(longestPinned)) + " ms while the input kept moving", -1);
    }
    if (isColor && (!cs || cs->str == "RGB" || cs->str.empty())) {
      for (size_t i = 1; i < outV.size(); i++) {
        double a[4], b[4];
        if (!colorOf(*outV[i - 1], a) || !colorOf(*outV[i], b)) continue;
        double mid[3] = {(a[0] + b[0]) / 2, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2};
        double ca = chroma(a), cb = chroma(b), cm = chroma(mid);
        if (ca > 20 && cb > 20 && cm < 0.25 * std::min(ca, cb)) {
          local("info", "gray-midpoint", "RGB interpolation between outputRange[" + std::to_string(i - 1) + "] and [" + std::to_string(i) +
                "] passes through a gray midpoint (chroma " + fmt(std::round(cm)) + " vs " + fmt(std::round(ca)) + " and " + fmt(std::round(cb)) +
                "); try colorSpace 'HSV' or 'LAB'", -1);
          break;
        }
      }
    }
    j.set("findings", std::move(lf));
    interpJson.push(std::move(j));
  }

  // Frame pacing over the whole recording.
  // Legacy View animations (Android) the sampler cannot see: spans per view.
  {
    std::map<std::string, double> started;
    for (const Event &e : d.events) {
      if (e.kind != KNative) continue;
      const Value *ev = e.get("event"), *running = e.get("running");
      if (!ev || ev->type != FStr || ev->str != "viewAnimation" || !running) continue;
      if (running->num != 0) started[e.name] = e.t;
      else if (auto it = started.find(e.name); it != started.end()) {
        findings.push_back({"warning", "view-animation", e.name,
                            "a View animation (such as a screen transition) moved it from " + fmt(r2(it->second)) + " to " + fmt(r2(e.t)) +
                                " ms; the sampler cannot see those transforms, so its values in that span are not where it was drawn",
                            it->second});
        started.erase(it);
      }
    }
    for (auto &[name, t0] : started) {
      findings.push_back({"warning", "view-animation", name,
                          "a View animation (such as a screen transition) moved it from " + fmt(r2(t0)) +
                              " ms to the end of the recording; the sampler cannot see those transforms", t0});
    }
  }
  // uitq's own reads during the recording: [start, end] on the main thread.
  std::vector<std::tuple<double, double, std::string>> toolReads;
  for (const Event &e : d.events) {
    if (e.kind != KNative || e.name != "uitq") continue;
    const Value *ui = e.get("uiMs"), *rd = e.get("read");
    double ms = ui && ui->type == FNum ? ui->num : 0;
    toolReads.emplace_back(e.t - ms, e.t, rd && rd->type == FStr ? rd->str : std::string("read"));
  }
  int droppedByTool = 0;
  Json frames = Json::object();
  int dropped = 0;
  double longest = 0;
  Json drops = Json::array();  // when: the frame before each gap, its length and the frames it lost
  for (size_t i = 1; i < d.vsyncMs.size(); i++) {
    double gap = d.vsyncMs[i] - d.vsyncMs[i - 1];
    longest = std::max(longest, gap);
    if (gap > 1.5 * interval) {
      int lostFrames = int(std::lround(gap / interval)) - 1;
      dropped += lostFrames;
      if (drops.a.size() < 200) {
        Json g = Json::object();
        g.set("at", Json::number(r2(d.vsyncMs[i - 1])));
        g.set("gapMs", Json::number(r2(gap)));
        g.set("frames", Json::number(lostFrames));
        // A drop during uitq's own read of the screen: the tool caused it, not the app.
        for (auto &[a0, a1, what] : toolReads) {
          if (a0 < d.vsyncMs[i] && a1 > d.vsyncMs[i - 1] && a1 - a0 > 0.5 * interval) {
            g.set("uitqRead", Json::string(what));
            droppedByTool += lostFrames;
            break;
          }
        }
        drops.push(std::move(g));
      }
    }
  }
  if (!drops.a.empty()) frames.set("drops", std::move(drops));
  if (!toolReads.empty()) {
    frames.set("uitqReads", Json::number(double(toolReads.size())));
    frames.set("droppedDuringUitqReads", Json::number(droppedByTool));
    if (droppedByTool > 0) {
      findings.push_back({"info", "dropped-by-uitq", "", std::to_string(droppedByTool) + " of the " + std::to_string(dropped) +
                          " dropped frames happened while uitq itself was reading the screen; they are the tool's, not the app's", -1});
    }
  }
  frames.set("count", Json::number(double(d.vsyncMs.size())));
  frames.set("dropped", Json::number(dropped));
  frames.set("longestGapMs", Json::number(r2(longest)));
  double span = d.vsyncMs.size() > 1 ? d.vsyncMs.back() - d.vsyncMs.front() : 0;
  frames.set("avgFps", Json::number(span > 0 ? r2((double(d.vsyncMs.size()) - 1) * 1000 / span) : 0));
  frames.set("refreshHz", Json::number(d.refreshHz));

  if (d.lost > 0) findings.push_back({"warning", "lost-entries", "", std::to_string(d.lost) + " entries did not fit in the buffer; start with a larger capacity or keep: 'last'", -1});
  if (d.vsyncMs.empty() && !d.events.empty()) findings.push_back({"info", "no-frames", "", "no vsync timestamps were recorded, so frame pacing is unknown", -1});

  // One hitch is seen by every value that was moving: report it once, naming how many it affected.
  {
    std::vector<Finding> kept;
    std::vector<std::pair<size_t, int>> merged;  // index in kept, extra count
    for (auto &f : findings) {
      bool timing = f.kind == "dropped-frames" || f.kind == "stall";
      long same = -1;
      if (timing && f.t >= 0) {
        for (size_t i = 0; i < kept.size(); i++) {
          if (kept[i].kind == f.kind && kept[i].t >= 0 && std::fabs(kept[i].t - f.t) <= 2 * interval) same = (long)i;
        }
      }
      if (same >= 0) {
        bool found = false;
        for (auto &m : merged) if (m.first == (size_t)same) { m.second++; found = true; }
        if (!found) merged.push_back({(size_t)same, 1});
        continue;
      }
      kept.push_back(f);
    }
    for (auto &[i, n] : merged) kept[i].message += " (also seen on " + std::to_string(n) + " other value" + (n == 1 ? "" : "s") + ")";
    findings = std::move(kept);
  }

  Json fj = Json::array();
  static const std::map<std::string, int> rank = {{"error", 0}, {"warning", 1}, {"info", 2}};
  std::stable_sort(findings.begin(), findings.end(), [](const Finding &a, const Finding &b) { return rank.at(a.severity) < rank.at(b.severity); });
  for (auto &f : findings) fj.push(findingJson(f));

  Json out = Json::object();
  out.set("frames", std::move(frames));
  out.set("marks", std::move(marks));
  if (!natives.a.empty()) out.set("nativeEvents", std::move(natives));
  out.set("series", std::move(seriesJson));
  out.set("joins", std::move(joins));
  out.set("interpolations", std::move(interpJson));
  if (!offscreen.a.empty()) out.set("screenEvents", std::move(offscreen));
  out.set("findings", std::move(fj));
  return out;
}

} // namespace uitq::trace
