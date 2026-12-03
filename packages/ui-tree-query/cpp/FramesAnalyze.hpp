#pragma once
// `uitq frames`, the host's part: judges the raw rows a frames recording hands over (Frames.cpp).
// Pure: JSON in, JSON out.
#include "Json.hpp"

namespace uitq::frames {

/// recording: the `recording` object of a frames stop/read. The report: frame times (p50 … max),
/// janky frames (over the frame's deadline on Android, a missed vsync on iOS), missed vsyncs,
/// hitch time per second, the slowest frames and, on Android, the stage that holds janky frames back.
Json analyze(const Json &recording);

}  // namespace uitq::frames
