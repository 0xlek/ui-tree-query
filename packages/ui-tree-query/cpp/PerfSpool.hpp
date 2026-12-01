#pragma once

// The app's storage for `uitq perf`: chunks waiting to be sent (each a file, written with tmp +
// rename, deleted once the server acknowledged it) and the running recording's state, so recording
// resumes after the app restarts. Sending is one chunk at a time, oldest first: when the final chunk
// is acknowledged, every earlier one was too. Pure C++ with file IO (unit-tested in a temp directory).
#include "PerfWire.hpp"

#include <chrono>
#include <condition_variable>
#include <optional>
#include <set>

namespace uitq::perf {

class Spool {
 public:
  static constexpr uint64_t kMaxBytes = 32ull << 20;
  static constexpr size_t kMaxFiles = 2000;

  /// Creates the directory, removes partial writes, finds chunks left by an earlier process.
  bool configure(const std::string &dir);
  bool configured();

  struct State {
    std::string session, tag;
    uint32_t proc = 0;
    double wall = 0;  // when this state was written (ms since the epoch)
  };
  std::optional<State> readState();
  bool writeState(const State &s);
  void clearState();

  /// Writes a chunk. When the storage is full the chunk is dropped and the next written one says how
  /// many were (`dropped`). Returns false when dropped.
  bool write(Chunk c);
  /// The oldest chunk not yet sent, waiting up to timeoutMs for one; it is then in flight until
  /// acknowledged or resend(). Returns false when there is none.
  bool next(int timeoutMs, std::string *body);
  /// The server stored this chunk: its file is deleted.
  void ack(const std::string &session, uint32_t proc, uint64_t seq);
  /// The connection was lost: what was in flight is sent again.
  void resend();
  /// A chunk in flight this long without an ack (the server could not store it) is sent again.
  void setAckTimeout(int ms) { ackTimeoutMs_ = ms; }
  size_t pending();
  /// The name of a chunk's file (sorts in sending order).
  static std::string nameOf(const std::string &session, uint32_t proc, uint64_t seq);

 private:
  std::mutex mu_;
  std::condition_variable cv_;
  std::string dir_;
  std::set<std::string> files_;  // pending chunk files, sorted = sending order
  std::string inFlight_;
  std::chrono::steady_clock::time_point inFlightAt_;
  int ackTimeoutMs_ = 15000;
  uint64_t bytes_ = 0, dropped_ = 0;
};

} // namespace uitq::perf
