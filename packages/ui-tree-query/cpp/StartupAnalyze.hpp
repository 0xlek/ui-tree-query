#pragma once
// `uitq startup`, the server's part: turns the raw launch records the app hands over (Startup.cpp)
// into milestones, phases, readiness and statistics across runs. Pure: JSON in, JSON out.
#include "Json.hpp"

#include <vector>

namespace uitq::startup {

struct Options {
  double quietMs = 1000;  // ready: the last mount before this long without one
};

/// runs: [{run, load?, warmup?, record: <UiTreeQueryStartupDump>}]. The report: milestones and
/// phases with median / mean / p90 / min / max over the runs that are not warm-ups, each run's
/// values, the outliers, and the phase that holds "ready" back most.
Json analyze(const std::vector<Json> &runs, const Options &o = {});

/// Two reports (before, after): per milestone and phase, how the medians moved, and whether "ready"
/// moved by more than the runs' own spread.
Json compare(const Json &before, const Json &after);

}  // namespace uitq::startup
