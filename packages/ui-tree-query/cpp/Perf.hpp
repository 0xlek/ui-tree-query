#pragma once

// `uitq perf`: what the app renders and commits while uitq interacts with it. Three sources feed one
// recording:
// - React renders (PerfJsi.cpp, on the JS thread, from React's commit callback): which components
//   rendered and why (mounted, props, state, context, parent), their host views, their render time;
// - Fabric commits and mounts (PerfFabric.cpp, from UIManager commit / mount hooks): timing, layout
//   nodes affected, nodes cloned and the mutations the platform executed (computed when dumped);
// - marks (the native touch and gesture players, the tap action): which interaction is which.
// Recording copies a few values per event. A background thread in the app converts each commit to
// plain data once it reached the screen and writes what was recorded, every few hundred ms, as a
// chunk to the app's storage (PerfSpool); the client sends chunks to the server, which stores them
// and deletes nothing until acknowledged. The rules (PerfAnalyze.cpp) run on the server, in its
// analyzer program, over the stored chunks (PerfWire.cpp assembles them into one Session).
// This file, Perf.cpp, PerfAnalyze.cpp, PerfWire.cpp and PerfSpool.cpp are pure C++ (unit-tested);
// the JSI and Fabric parts live beside them.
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
/// Components of libraries (react-navigation, expo-router, react-native-screens, gesture handler, svg): their
/// renders are real, but an app cannot change them, so they are never a finding's subject.
bool isLibraryComponent(const std::string &name);
/// A component name without a route file suffix (expo-router's "BudgetsScreen(./budgets.tsx)").
std::string componentName(const std::string &name);

enum Cause : uint8_t { CMount = 1, CProps = 2, CState = 4, CContext = 8, CParent = 16 };

struct Render {
  std::string type;   // component name
  std::string owner;  // the app component that wrote the element (React's dev owner, past React Native's own)
  int kind = 0;       // React fiber tag (0 function, 1 class, 11 forwardRef, 14/15 memo, ...)
  uint8_t cause = 0;  // Cause bits
  std::vector<std::string> keys;  // changed prop keys, each prefixed with its value type: f function, o object, p other
  std::vector<int> hosts;         // native tags of the host views it renders (nearest ones, capped)
  std::vector<int> own;           // deeper host views it renders itself (through React Native's own components), capped
  double actualMs = -1;           // React's actualDuration: this render including its children's
  double selfMs = -1;             // React's selfBaseDuration: this component alone
  int parent = -1;                // index (in the same RenderCommit) of the nearest recorded component around it
  bool memo = false;              // inside React.memo: props are compared before rendering
};

struct RenderCommit {
  double t = 0;
  int surface = -1;  // the root's surface (its root tag), when known
  double walkMs = 0;  // what recording this commit cost on the JS thread
  bool truncated = false;  // the walk stopped at its cap
  bool dev = false;  // React Native's dev-only LogBox surface (its error inspector): not the app's
  bool devOnly = false;  // only LogBox rendered in this commit (its toast in the app's root)
  std::vector<int> devTags;  // LogBox's views in the app's root (its toast): their changes are not the app's
  std::vector<Render> renders;
  std::vector<std::string> origins;  // the outermost components that rendered (recorded or not): where the update started
};

struct Mutation {
  uint8_t type = 0;  // ShadowViewMutation::Type: 1 create, 2 delete, 4 insert, 8 remove, 16 update
  int tag = 0;
  int parent = -1;   // insert / remove: the view it went into or out of
  std::string component;
  uint8_t what = 0;  // for updates: 1 props, 2 layout, 4 state
  float move = -1;   // for a View's update: how far it moved or resized on screen, in points; -1 when it changed something else
  float dx = 0, dy = 0;  // with move: which way its position moved (frame origin and translation), in points
  float dw = 0, dh = 0;  // with move: how its size changed (frame size and scale), in points
};

struct Commit {
  double t0 = 0, t1 = 0, mountT = -1;
  int surface = 0;
  int source = 0;  // ShadowTreeCommitSource: 0 unknown (a native or animation commit), 1 React, 2/3 other
  size_t affected = 0, cloned = 0, nodes = 0;
  double toolMs = 0;  // uitq's own JS-thread time inside this commit's commit-to-screen span
  std::vector<Mutation> mutations;
  std::vector<int> touched;  // tags of views that changed or have a changed view inside them
  std::vector<int> touchedContent;  // the same, leaving out updates that only moved a view (layout only)
};

struct Mark {
  double t = 0;
  std::string what;
  uint64_t id = 0;
};

/// The app restarted (a new process) or its JS reloaded while recording: recording resumed at `t`.
struct Restart {
  double t = 0;
  double downMs = 0;  // how long nothing was recorded (the app was not running, or reloading)
  std::string reason;  // "restart" or "reload"
};

/// The app components around the views on screen, each with its own views (for naming views no
/// recorded render names: their component never rendered while recording).
using ViewNames = std::vector<std::pair<std::string, std::vector<int>>>;

// A stretch the JS thread was busy (a long task): a probe queued at t ran ms later.
struct JsLag {
  double t = 0, ms = 0;
};

struct Session {
  std::string tag;
  double start = 0, stop = -1;
  bool running = false;
  std::vector<Mark> marks;
  std::vector<RenderCommit> renders;
  std::vector<Commit> commits;
  std::vector<Restart> restarts;
  std::vector<JsLag> jsLags;
  bool truncated = false;
  bool reloaded = false;  // recording could not resume after the app's JS runtime was replaced
  std::unordered_map<int, std::string> names;  // view tag -> the app component around it, when recording began (or resumed)
};

/// Recording state (thread-safe). begin() clears the previous recording.
bool active();
void begin(const std::string &tag);
void end();
/// Mark ids carry the app process's number in a recording (`proc`), so ids stay unique across restarts.
void setProc(uint32_t proc);
/// Marks an interaction; returns its id (0 when not recording).
uint64_t mark(const std::string &what);
/// The mark a Fast Refresh (a hot update of the app's code) leaves: nothing before it continues into it.
inline constexpr const char *kFastRefreshMark = "app code refreshed (Fast Refresh)";
/// A probe the platform queued on the JS thread at sentMs (nowMs's clock) runs: a late one is a long task.
void jsProbe(double sentMs);
/// uitq's own work on the JS thread (a walk, an action, the render recorder) from start to end (nowMs's
/// clock): not the app's, so a probe's lag leaves it out.
void toolSpan(double start, double end);
/// A JS-thread probe this late (or later) records a long task.
inline constexpr double kJsLagMs = 50;
/// Takes back a mark (its action then failed). A mark already taken by takeBatch is taken back in
/// the next batch (its chunk then carries the id in `unmarks`).
void unmark(uint64_t id);
void addRenders(RenderCommit &&rc);
/// The components on screen when recording began or resumed (sent once, in the next chunk).
void addNames(ViewNames &&names);

/// What was recorded since the previous call: the next chunk's marks and renders.
struct Batch {
  std::vector<JsLag> jsLags;
  std::vector<Mark> marks;
  std::vector<uint64_t> unmarks;
  std::vector<RenderCommit> renders;
  ViewNames names;
  bool truncated = false;
  bool empty() const { return marks.empty() && unmarks.empty() && renders.empty() && names.empty() && jsLags.empty() && !truncated; }
};
Batch takeBatch();
void reset();

// ---- Pure helpers of the Fabric side (unit-tested) ----

/// Will-commit / did-commit pairs: both run on the committing thread, so a pending commit (its id) is
/// kept per (thread, surface). A will-commit with no did-commit (a commit that failed) stays unmatched.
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

/// uitq's own JS-thread time inside each commit's commit-to-screen span: the render recorder runs in
/// the JS task that committed, before the mount, so only the first walk after the commit counts.
void attributeToolTime(Session &s);

/// The Fabric side's recording, without Fabric types (unit-tested): commits with their old and new
/// trees (opaque here) and the will / did pairing. A commit is settled when the mount that put it on
/// screen arrives (a mount shows one root: earlier commits of the surface not yet mounted were
/// coalesced into it), or after kSettleMs without one (a commit that changed nothing on screen).
/// drain() converts settled commits to plain data and releases their trees, unless the app's
/// runtime is gone (`runtimeAlive` false) or the commit was recorded before a reload: those trees
/// hold handles of a dead runtime, so they are kept (read, never released).
using Tree = std::shared_ptr<const void>;

struct RawCommit {
  double t0 = 0, t1 = -1, mountT = -1;
  int surface = 0, source = 0;
  size_t affected = 0;
  bool done = false;     // did-commit seen (a commit that failed never gets one)
  bool settled = false;  // its mount is known (or it never will be)
  bool keep = false;     // recorded before a reload: never released
  uint64_t id = 0;       // pairs the did-commit with its will-commit
  Tree oldRoot, newRoot;
};

class CommitRecorder {
 public:
  using Convert = std::function<std::vector<Commit>(const std::vector<RawCommit> &)>;
  static constexpr size_t kMaxPending = 400;  // commits waiting to settle
  static constexpr double kSettleMs = 2000;

  explicit CommitRecorder(Convert convert) : convert_(std::move(convert)) {}

  void willCommit(uint64_t thread, int surface, int source, Tree oldRoot, double t);
  void didCommit(uint64_t thread, int surface, Tree root, size_t affected, double t);
  void mounted(int surface, uintptr_t root, double t);

  /// A new recording: what the previous one left unsettled is dropped (released).
  void start();
  /// No more commits are recorded; the next drain settles and converts what is left.
  void stop();
  /// The app's JS runtime was replaced: what is recorded is settled now and its trees are kept.
  void reloaded();

  /// Settled commits (all of them once `all` or after stop), converted, removed from the recorder.
  /// One caller at a time (the drain thread). `truncated` is set when commits were dropped at the cap.
  std::vector<Commit> drain(double now, bool all, const std::function<bool()> &runtimeAlive, bool *truncated = nullptr);
  size_t pendingCommits();
  size_t keptCommits();

 private:
  Convert convert_;
  std::mutex mu_;
  std::vector<RawCommit> raw_;
  CommitPairing pairing_;
  bool truncated_ = false;
  bool recording_ = false;  // set by start, cleared by stop: a commit racing stop is not recorded
  uint64_t generation_ = 0, nextId_ = 0;
  // Kept after a reload (or when the runtime died during a conversion): never released.
  std::shared_ptr<std::vector<RawCommit>> kept_ = std::make_shared<std::vector<RawCommit>>();
};

/// The report: per interaction (between marks), what rendered and committed, how long the screen
/// took to finish updating, and findings with their evidence.
Json analyze(const Session &s);

} // namespace uitq::perf
