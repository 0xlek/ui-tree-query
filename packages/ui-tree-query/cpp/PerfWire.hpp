#pragma once

// `uitq perf` chunks: what the app wrote to its storage and sent to the server, as JSON, and the
// assembly of a session's chunks back into one Session for the rules. Pure C++ (unit-tested); the
// server's analyzer program (uitq-analyze) is this plus PerfAnalyze.cpp.
#include "Perf.hpp"

namespace uitq::perf {

struct Chunk {
  std::string session, tag;
  uint32_t proc = 0;   // the app process within the recording: 0, then one more per restart
  uint64_t seq = 0;    // per process, from 0
  double t0 = 0, t1 = 0;  // what it covers, on this process's steady clock
  double wall = 0;        // wall clock (ms since the epoch) at t1
  std::string begins;     // "start" (the recording's first chunk), "restart" (a new process), "reload"
  double beganT = -1;     // when it resumed (restart, reload), on this process's clock
  double stopT = -1;      // the final chunk: when the recording stopped
  bool final = false;
  bool truncated = false;
  uint64_t dropped = 0;   // chunks lost before this one (the app's storage was full)
  std::vector<Mark> marks;
  std::vector<uint64_t> unmarks;
  std::vector<RenderCommit> renders;
  std::vector<Commit> commits;
  std::vector<JsLag> jsLags;  // key "jl": [[t, ms], ...]
  ViewNames names;  // a key of its own: an older reader ignores it (never counted as renders)
};

Json toJson(const Chunk &c);
/// Throws std::runtime_error when the chunk is malformed.
Chunk chunkFromJson(const Json &j);

/// One session from its chunks, in any order: ordered by (proc, seq), duplicates dropped, marks
/// taken back. Steady clocks are per process: each process's times are shifted to follow the
/// previous one's, and a restart or reload opens an interaction ("app restarted, recording resumed").
/// `gaps` counts missing seqs and dropped chunks.
Session assemble(std::vector<Chunk> chunks, uint64_t *gaps = nullptr);

} // namespace uitq::perf
