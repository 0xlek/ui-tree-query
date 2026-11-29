#pragma once

// `uitq perf`: what the app renders and commits while uitq interacts with it. Three sources feed one
// recording:
// - React renders (PerfJsi.cpp, on the JS thread, from React's commit callback): which components
//   rendered and why (mounted, props, state, context, parent), their host views, their render time;
// - Fabric commits and mounts (PerfFabric.cpp, from UIManager commit / mount hooks): timing, layout
//   nodes affected, nodes cloned and the mutations the platform executed (computed when dumped);
// - marks (the native touch and gesture players, the tap action): which interaction is which.
// Recording copies a few values per event; the joins and the rules run when the recording is dumped.
// This file and Perf.cpp are pure C++ (unit-tested); the JSI and Fabric parts live beside them.
#include "Json.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace uitq::perf {

double nowMs();  // steady clock, shared by every source

/// React Native's own components (View, Text, ScrollView, ...) and contexts / providers: not what an
/// app can change, so renders are attributed to the app component around them.
bool isBuiltinComponent(const std::string &name);

enum Cause : uint8_t { CMount = 1, CProps = 2, CState = 4, CContext = 8, CParent = 16 };

struct Render {
  std::string type;   // component name
  std::string owner;  // the app component that wrote the element (React's dev owner, past React Native's own)
  int kind = 0;       // React fiber tag (0 function, 1 class, 11 forwardRef, 14/15 memo, ...)
  uint8_t cause = 0;  // Cause bits
  std::vector<std::string> keys;  // changed prop keys, each prefixed with its value type: f function, o object, p other
  std::vector<int> hosts;         // native tags of the host views it renders (nearest ones, capped)
  double actualMs = -1;           // React's actualDuration when the build profiles
  int parent = -1;                // index (in the same RenderCommit) of the nearest recorded component around it
  bool memo = false;              // inside React.memo: props are compared before rendering
};

struct RenderCommit {
  double t = 0;
  int surface = -1;  // the root's surface (its root tag), when known
  double walkMs = 0;  // what recording this commit cost on the JS thread
  bool truncated = false;  // the walk stopped at its cap
  std::vector<Render> renders;
};

struct Mutation {
  uint8_t type = 0;  // ShadowViewMutation::Type: 1 create, 2 delete, 4 insert, 8 remove, 16 update
  int tag = 0;
  int parent = -1;   // insert / remove: the view it went into or out of
  std::string component;
  uint8_t what = 0;  // for updates: 1 props, 2 layout, 4 state
};

struct Commit {
  double t0 = 0, t1 = 0, mountT = -1;
  int surface = 0;
  int source = 0;  // ShadowTreeCommitSource: 0 unknown (a native or animation commit), 1 React, 2/3 other
  size_t affected = 0, cloned = 0, nodes = 0;
  double toolMs = 0;  // uitq's own JS-thread time inside this commit's commit-to-screen span
  std::vector<Mutation> mutations;
  std::vector<int> touched;  // tags of views that changed or have a changed view inside them
};

struct Mark {
  double t = 0;
  std::string what;
  uint64_t id = 0;
};

struct Session {
  std::string tag;
  double start = 0, stop = -1;
  std::vector<Mark> marks;
  std::vector<RenderCommit> renders;
  std::vector<Commit> commits;
  bool truncated = false;
  bool reloaded = false;  // the app's JS runtime was replaced while recording
};

/// Recording state (thread-safe). begin() clears the previous recording.
bool active();
void begin(const std::string &tag);
void end();
/// Marks an interaction; returns its id (0 when not recording).
uint64_t mark(const std::string &what);
/// Takes back a mark (its action then failed).
void unmark(uint64_t id);
/// The app's JS runtime was replaced while recording (kept in the recording's report).
void setReloaded();
void addRenders(RenderCommit &&rc);
/// A copy of the marks and renders recorded so far (commits are added by the Fabric side at dump).
Session snapshot();
void reset();

// ---- Pure helpers of the Fabric side (unit-tested) ----

/// Will-commit / did-commit pairs: both run on the committing thread, so a pending commit is kept
/// per (thread, surface). A will-commit with no did-commit (a commit that failed) stays unmatched.
class CommitPairing {
 public:
  void will(uint64_t thread, int surface, size_t index) { pending_[{thread, surface}] = index; }
  /// The index of the commit this did-commit ends, or -1.
  long did(uint64_t thread, int surface) {
    auto it = pending_.find({thread, surface});
    if (it == pending_.end()) return -1;
    long i = long(it->second);
    pending_.erase(it);
    return i;
  }
  void clear() { pending_.clear(); }

 private:
  std::map<std::pair<uint64_t, int>, size_t> pending_;
};

/// Views changed by mutations, and every view around them in the new tree (parentOf: tag -> parent
/// tag). An insert or remove also changes the view it went into or out of.
std::vector<int> touchedTags(const std::unordered_map<int, int> &parentOf, const std::vector<Mutation> &mutations);

/// Joins commits to the mount that put them on screen: a mount shows one root; commits whose own
/// root was never mounted (coalesced into a later one) take the mount of the next commit on the
/// same surface that was. rootIds[i] is commit i's root identity; mounts are (surface, root id, t).
struct MountRecord {
  int surface;
  uintptr_t root;
  double t;
};
void joinMounts(std::vector<Commit> &commits, const std::vector<uintptr_t> &rootIds, const std::vector<MountRecord> &mounts);

/// uitq's own JS-thread time inside each commit's commit-to-screen span: the render recorder runs in
/// the JS task that committed, before the mount, so only the first walk after the commit counts.
void attributeToolTime(Session &s);

/// The Fabric side's recording, without Fabric types (unit-tested): commits with their old and new
/// trees (opaque here), mounts, the will / did pairing, and the recording's lifecycle. At stop the
/// trees are converted to plain data by `convert` on `executor` (a background thread in the app)
/// and released, unless the app's runtime is gone (`runtimeAlive` false) or it reloaded while
/// recording: then they are kept (never released), since they hold handles of that runtime.
using Tree = std::shared_ptr<const void>;

struct RawCommit {
  double t0 = 0, t1 = -1;
  int surface = 0, source = 0;
  size_t affected = 0;
  bool done = false;  // did-commit seen (a commit that failed never gets one)
  Tree oldRoot, newRoot;
};

class CommitRecorder {
 public:
  using Convert = std::function<std::vector<Commit>(const std::vector<RawCommit> &, const std::vector<MountRecord> &)>;
  using Executor = std::function<void(std::function<void()>)>;
  static constexpr size_t kMaxCommits = 400;

  CommitRecorder(Convert convert, Executor executor) : convert_(std::move(convert)), executor_(std::move(executor)) {}

  void willCommit(uint64_t thread, int surface, int source, Tree oldRoot, double t);
  void didCommit(uint64_t thread, int surface, Tree root, size_t affected, double t);
  void mounted(int surface, uintptr_t root, double t);

  /// A new recording: the previous one's data is dropped (a conversion still running for it never
  /// publishes); kept trees stay kept.
  void start();
  /// Ends the recording: converts and releases (on the executor), or keeps everything after a reload.
  void stop(bool reloaded, std::function<bool()> runtimeAlive);

  struct Result {
    std::vector<Commit> commits;
    bool truncated = false, converting = false;
  };
  /// The recording's commits: converted at stop, or converted now from what is recorded so far (or
  /// from the trees kept after a reload, which are read, not released).
  Result commits();
  size_t keptCommits();

 private:
  Convert convert_;
  Executor executor_;
  std::mutex mu_;
  std::vector<RawCommit> raw_;
  std::vector<MountRecord> mounts_;
  CommitPairing pairing_;
  bool truncated_ = false, frozen_ = false, freezing_ = false;
  bool recording_ = false;  // set by start, cleared by stop: a commit racing stop is not recorded
  uint64_t generation_ = 0;
  std::vector<Commit> frozenCommits_;
  // Kept after a reload (or when the runtime died during a conversion): never released.
  std::shared_ptr<std::vector<RawCommit>> kept_ = std::make_shared<std::vector<RawCommit>>();
  std::vector<RawCommit> lastAbandoned_;  // this recording's, kept: converted (read) for the report
  std::vector<MountRecord> lastAbandonedMounts_;
};

/// The report: per interaction (between marks), what rendered and committed, how long the screen
/// took to finish updating, and findings with their evidence.
Json analyze(const Session &s);

} // namespace uitq::perf
