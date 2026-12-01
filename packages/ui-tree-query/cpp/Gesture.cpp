#include "Gesture.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace uitq::gesture {

namespace {

constexpr size_t kMaxStrokes = 10;
constexpr size_t kMaxPoints = 4000;
constexpr double kMaxDuration = 120000;
// Double tap: like UIKit and Android's GestureDetector, a tap that starts soon after the previous
// tap ended, near where it was, counts as its next tap.
// A touchscreen reports finger positions at about 120 Hz whatever the display does: between two
// frames the player emits the samples that fell in between, each at its own time, so a slow or
// late frame does not turn into one big jump (which scroll views lose to touch slop and edges).
constexpr int kMaxSamplesPerStep = 480;
constexpr double kTapMaxMs = 500, kTapSlop = 20, kDoubleTapGapMs = 350, kDoubleTapSlop = 40;

double ease(Ease e, double u) {
  switch (e) {
    case Ease::In: return u * u;
    case Ease::Out: return 1 - (1 - u) * (1 - u);
    case Ease::InOut: return u * u * (3 - 2 * u);
    default: return u;
  }
}

bool tapLike(const Stroke &s) {
  if (s.cancel || s.end() - s.start() > kTapMaxMs) return false;
  const Point &a = s.points.front();
  for (auto &p : s.points) if (std::hypot(p.x - a.x, p.y - a.y) > kTapSlop) return false;
  return true;
}

}  // namespace

bool parse(const Json &spec, Plan &out, std::string &error) {
  out = Plan{};
  const Json *strokes = spec.get("strokes");
  if (!strokes || !strokes->isArr() || strokes->a.empty()) { error = "gesture needs strokes: [{points: [{t, x, y}]}]"; return false; }
  if (strokes->a.size() > kMaxStrokes) { error = "at most 10 strokes"; return false; }
  for (size_t i = 0; i < strokes->a.size(); i++) {
    const Json &sj = strokes->a[i];
    const Json *pts = sj.get("points");
    std::string where = "strokes[" + std::to_string(i) + "]";
    if (!pts || !pts->isArr() || pts->a.empty()) { error = where + " needs points"; return false; }
    if (pts->a.size() > kMaxPoints) { error = where + " has more than 4000 points"; return false; }
    Stroke s;
    for (size_t k = 0; k < pts->a.size(); k++) {
      const Json &pj = pts->a[k];
      auto num = [&](const char *key, double &v) {
        const Json *n = pj.get(key);
        if (!n || !n->isNum() || !std::isfinite(n->n)) return false;
        v = n->n;
        return true;
      };
      Point p;
      if (!num("t", p.t) || !num("x", p.x) || !num("y", p.y)) { error = where + ".points[" + std::to_string(k) + "] needs numbers t, x, y"; return false; }
      if (p.t < 0 || p.t > kMaxDuration) { error = where + ": t must be between 0 and 120000 ms"; return false; }
      if (!s.points.empty() && p.t < s.points.back().t) { error = where + ": points must be in time order"; return false; }
      if (const Json *e = pj.get("ease")) {
        if (!e->isStr()) { error = where + ": ease must be a string"; return false; }
        if (e->s == "linear") p.ease = Ease::Linear;
        else if (e->s == "ease-in") p.ease = Ease::In;
        else if (e->s == "ease-out") p.ease = Ease::Out;
        else if (e->s == "ease-in-out") p.ease = Ease::InOut;
        else { error = where + ": ease must be linear, ease-in, ease-out or ease-in-out"; return false; }
      }
      s.points.push_back(p);
    }
    if (const Json *c = sj.get("cancel")) s.cancel = c->t == Json::T::Bool && c->b;
    out.strokes.push_back(std::move(s));
    out.duration = std::max(out.duration, out.strokes.back().end());
  }
  if (const Json *hz = spec.get("sampleHz")) {
    if (!hz->isNum() || !std::isfinite(hz->n) || hz->n < 30 || hz->n > 1000) { error = "sampleHz must be 30 to 1000"; return false; }
    out.sampleMs = 1000.0 / hz->n;
  }
  // Tap counts, in start order.
  std::vector<size_t> order(out.strokes.size());
  for (size_t i = 0; i < order.size(); i++) order[i] = i;
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return out.strokes[a].start() < out.strokes[b].start(); });
  for (size_t oi = 0; oi < order.size(); oi++) {
    Stroke &s = out.strokes[order[oi]];
    if (!tapLike(s)) continue;
    const Stroke *prev = nullptr;
    for (size_t oj = 0; oj < oi; oj++) {
      const Stroke &c = out.strokes[order[oj]];
      // An earlier tap: it started before this one (one landing with it is another finger).
      if (c.start() < s.start() && c.end() <= s.start() && (!prev || c.end() > prev->end())) prev = &c;
    }
    if (prev && tapLike(*prev) && s.start() - prev->end() <= kDoubleTapGapMs &&
        std::hypot(s.points.front().x - prev->points.front().x, s.points.front().y - prev->points.front().y) <= kDoubleTapSlop) {
      s.tapCount = prev->tapCount + 1;
    }
  }
  return true;
}

void positionAt(const Stroke &s, double t, double &x, double &y) {
  const auto &p = s.points;
  if (t <= p.front().t) { x = p.front().x; y = p.front().y; return; }
  if (t >= p.back().t) { x = p.back().x; y = p.back().y; return; }
  size_t k = 1;
  while (k < p.size() && p[k].t < t) k++;
  const Point &a = p[k - 1], &b = p[k];
  double span = b.t - a.t;
  double u = span > 0 ? ease(b.ease, (t - a.t) / span) : 1;
  x = a.x + (b.x - a.x) * u;
  y = a.y + (b.y - a.y) * u;
}

Player::Player(Plan p) : plan_(std::move(p)), state_(plan_.strokes.size(), 0) {}

double Player::nextEventTime() const {
  double next = -1;
  for (size_t i = 0; i < plan_.strokes.size(); i++) {
    const Stroke &s = plan_.strokes[i];
    double t = state_[i] == 0 ? s.start() : state_[i] == 1 ? s.end() : -1;
    if (t >= 0 && (next < 0 || t < next)) next = t;
  }
  return next;
}

std::vector<Finger> Player::fingersAt(double t, int includeEnding) const {
  std::vector<Finger> out;
  for (size_t i = 0; i < plan_.strokes.size(); i++) {
    if (state_[i] != 1 && int(i) != includeEnding) continue;
    Finger f;
    f.id = int(i) + 1;
    positionAt(plan_.strokes[i], t, f.x, f.y);
    out.push_back(f);
  }
  return out;
}

std::vector<Action> Player::step(double elapsed) {
  std::vector<Action> out;
  // Downs and ends due by now, in time order (an end before a down at the same time: a finger
  // lifts before the next tap lands).
  struct Due { double t; int type; size_t stroke; };  // type 0 end, 1 down, 2 sample between frames
  std::vector<Due> due;
  for (size_t i = 0; i < plan_.strokes.size(); i++) {
    const Stroke &s = plan_.strokes[i];
    if (state_[i] == 0 && s.start() <= elapsed) due.push_back({s.start(), 1, i});
    if (state_[i] != 2 && s.end() <= elapsed) due.push_back({s.end(), 0, i});
  }
  // Samples on the digitizer's own clock (multiples of sampleMs), never at frame times: frames
  // jitter, and a sample a fraction of a millisecond after another makes velocity trackers (a scroll
  // view's fling) misjudge the speed.
  if (lastStep_ >= 0) {
    const double dt = plan_.sampleMs;
    double from = std::max(lastStep_, elapsed - dt * kMaxSamplesPerStep);
    for (double k = std::floor(from / dt + 1e-6) + 1; k * dt <= elapsed + 1e-6; k++) due.push_back({k * dt, 2, 0});
  }
  // At one moment: fingers already down lift first (the next tap lands after), then fingers land,
  // then strokes that also end at that moment lift (a one-point stroke; fingers landing together).
  auto rank = [&](const Due &d) {
    if (d.type == 2) return 3;
    if (d.type == 1) return 1;
    return plan_.strokes[d.stroke].start() < d.t ? 0 : 2;
  };
  std::stable_sort(due.begin(), due.end(), [&](const Due &a, const Due &b) { return a.t != b.t ? a.t < b.t : rank(a) < rank(b); });
  for (auto &d : due) {
    if (d.type == 2) {
      if (d.t <= lastStep_) continue;
      Action m;
      m.type = Action::Move;
      m.t = d.t;
      m.fingers = fingersAt(d.t, -1);
      if (!m.fingers.empty()) {
        out.push_back(std::move(m));
        lastStep_ = d.t;
      }
      continue;
    }
    const Stroke &s = plan_.strokes[d.stroke];
    Action a;
    a.t = d.t;
    a.pointer = int(d.stroke) + 1;
    a.tapCount = s.tapCount;
    if (d.type == 1) {
      state_[d.stroke] = 1;
      a.type = Action::Down;
      a.fingers = fingersAt(d.t, -1);
    } else {
      // The fingers reach the end of the stroke while still down (a move there), then this one lifts:
      // detectors that ignore the lift's position (Android's ScaleGestureDetector) see the full path.
      if (d.t > lastStep_) {
        Action m;
        m.type = Action::Move;
        m.t = d.t;
        m.fingers = fingersAt(d.t, -1);
        if (!m.fingers.empty()) out.push_back(std::move(m));
        lastStep_ = d.t;
      }
      a.type = s.cancel ? Action::Cancel : Action::Up;
      a.fingers = fingersAt(d.t, int(d.stroke));
      state_[d.stroke] = 2;
      emittedEnds_++;
    }
    out.push_back(std::move(a));
  }
  // A finger down keeps producing samples on that clock, moved or not, as a digitizer does: velocity
  // trackers see it stop (a release after a hold does not fling) instead of remembering the last motion.
  // The clock runs on from the last thing sent; with no finger down, from now.
  for (auto &a : out) lastStep_ = std::max(lastStep_, a.t);
  if (lastStep_ < 0 || fingersAt(elapsed, -1).empty()) lastStep_ = std::max(lastStep_, elapsed);
  return out;
}

Json actionJson(const Action &a) {
  static const char *names[] = {"down", "move", "up", "cancel"};
  Json j = Json::object();
  j.set("type", Json::string(names[a.type]));
  j.set("t", Json::number(std::round(a.t * 100) / 100));
  if (a.type != Action::Move) {
    j.set("pointer", Json::number(a.pointer));
    j.set("tapCount", Json::number(a.tapCount));
  }
  Json fs = Json::array();
  for (auto &f : a.fingers) {
    Json o = Json::object();
    o.set("id", Json::number(f.id));
    o.set("x", Json::number(f.x));
    o.set("y", Json::number(f.y));
    fs.push(std::move(o));
  }
  j.set("fingers", std::move(fs));
  return j;
}

} // namespace uitq::gesture

// ---- C ABI ------------------------------------------------------------------------------------------

namespace {
char *copyOut(const std::string &s) {
  char *buf = static_cast<char *>(std::malloc(s.size() + 1));
  if (buf) std::memcpy(buf, s.c_str(), s.size() + 1);
  return buf;
}
}  // namespace

extern "C" void *UiTreeQueryGestureCreate(const char *json, char **errorOut) {
  if (errorOut) *errorOut = nullptr;
  std::string error;
  uitq::Json spec;
  try {
    spec = uitq::Json::parse(json ? json : "");
  } catch (...) {
    if (errorOut) *errorOut = copyOut("gesture is not valid JSON");
    return nullptr;
  }
  uitq::gesture::Plan plan;
  if (!uitq::gesture::parse(spec, plan, error)) {
    if (errorOut) *errorOut = copyOut(error);
    return nullptr;
  }
  return new uitq::gesture::Player(std::move(plan));
}

extern "C" void UiTreeQueryTraceGestureEvent(const char *json);

extern "C" char *UiTreeQueryGestureStep(void *player, double elapsedMs) {
  auto *p = static_cast<uitq::gesture::Player *>(player);
  if (!p) return copyOut("{\"actions\":[],\"done\":true}");
  uitq::Json out = uitq::Json::object();
  uitq::Json actions = uitq::Json::array();
  for (auto &a : p->step(elapsedMs)) {
    // The finger's timeline inside a running trace: downs and lifts (a lift with the speed it left
    // the glass at, pt/s, over its last 16 ms), at their planned times.
    if (a.type != uitq::gesture::Action::Move) {
      static const char *names[] = {"down", "move", "up", "cancel"};
      uitq::Json e = uitq::Json::object();
      e.set("phase", uitq::Json::string(names[a.type]));
      e.set("finger", uitq::Json::number(a.pointer));
      e.set("t", uitq::Json::number(std::round(a.t * 100) / 100));
      const auto &strokes = p->plan().strokes;
      if (a.pointer >= 1 && size_t(a.pointer) <= strokes.size()) {
        const auto &s = strokes[size_t(a.pointer) - 1];
        double x, y, px, py;
        uitq::gesture::positionAt(s, a.t, x, y);
        e.set("x", uitq::Json::number(std::round(x * 10) / 10));
        e.set("y", uitq::Json::number(std::round(y * 10) / 10));
        if (a.type != uitq::gesture::Action::Down) {
          uitq::gesture::positionAt(s, a.t - 16, px, py);
          e.set("vx", uitq::Json::number(std::round((x - px) / 0.016)));
          e.set("vy", uitq::Json::number(std::round((y - py) / 0.016)));
        }
      }
      UiTreeQueryTraceGestureEvent(e.dump().c_str());
    }
    actions.push(uitq::gesture::actionJson(a));
  }
  out.set("actions", std::move(actions));
  out.set("done", uitq::Json::boolean(p->done()));
  out.set("next", uitq::Json::number(p->nextEventTime()));
  return copyOut(out.dump());
}

extern "C" double UiTreeQueryGestureDuration(void *player) {
  auto *p = static_cast<uitq::gesture::Player *>(player);
  return p ? p->plan().duration : 0;
}

extern "C" void UiTreeQueryGestureFree(void *player) { delete static_cast<uitq::gesture::Player *>(player); }
