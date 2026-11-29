#pragma once

// Gestures as a person performs them: one or more fingers, each a stroke of timed points (down at
// the first, up at the last). The platform plays a gesture on its display clock and asks, on each
// frame, what happened since the last frame; this module answers with the ordered finger actions
// (down, move, up, cancel) and every finger's position at that moment. Timing, interpolation,
// easing and double-tap counting live here, so both platforms behave the same.

#include "Json.hpp"

#include <string>
#include <vector>

namespace uitq::gesture {

enum class Ease { Linear, In, Out, InOut };

struct Point {
  double t = 0, x = 0, y = 0;
  Ease ease = Ease::Linear;  // easing of the segment that ends at this point
};

struct Stroke {
  std::vector<Point> points;
  bool cancel = false;  // ends with a cancel (the system took the touch) instead of a lift
  int tapCount = 1;     // 2 for the second tap of a double tap, ...
  double start() const { return points.front().t; }
  double end() const { return points.back().t; }
};

struct Plan {
  std::vector<Stroke> strokes;
  double duration = 0;
  // The touchscreen's sample interval: the platform sets sampleHz from the display (a digitizer
  // samples at least as fast as the screen draws; twice as fast on most phones).
  double sampleMs = 1000.0 / 120;
};

/// Parses and validates {strokes: [{points: [{t, x, y, ease?}], cancel?}]}; error is set on failure.
bool parse(const Json &spec, Plan &out, std::string &error);

/// Position of a stroke at time t (clamped to its first and last points).
void positionAt(const Stroke &s, double t, double &x, double &y);

struct Finger {
  int id = 0;  // stroke index + 1: stable for the whole stroke
  double x = 0, y = 0;
};

struct Action {
  enum Type { Down, Move, Up, Cancel } type = Move;
  double t = 0;                 // ms since the gesture started
  int pointer = 0;              // the finger going down or up (0 for a move)
  int tapCount = 1;
  std::vector<Finger> fingers;  // every finger touching at that moment (the lifting one included)
};

class Player {
 public:
  explicit Player(Plan p);
  /// Everything that happened up to `elapsedMs`, in order. A stroke shorter than a frame still
  /// produces its down and its up.
  std::vector<Action> step(double elapsedMs);
  bool done() const { return emittedEnds_ == plan_.strokes.size(); }
  /// When the next finger goes down or lifts (ms), or -1 when none is left: the platform dispatches
  /// those at that exact time, not at the next frame (a digitizer does not wait for frames).
  double nextEventTime() const;
  const Plan &plan() const { return plan_; }

 private:
  Plan plan_;
  std::vector<int> state_;  // 0 waiting, 1 down, 2 ended
  size_t emittedEnds_ = 0;
  double lastStep_ = -1;
  std::vector<Finger> fingersAt(double t, int includeEnding) const;
};

Json actionJson(const Action &a);

} // namespace uitq::gesture
