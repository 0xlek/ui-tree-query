#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// Joins the native view snapshot with the raw React fiber dump and applies the query.
/// All arguments are JSON text except `cmd` and `error` (empty string means no error).
/// Returns a malloc'd JSON string; release it with UiTreeQueryFree.
char *UiTreeQueryBuild(const char *cmd, const char *params, const char *native, const char *react, const char *error);

void UiTreeQueryFree(char *result);

/// The React side of a read (ReactWalk.cpp; builds with React Native only). On the JS thread, with
/// the jsi::Runtime*: walks the fiber tree natively and keeps the committed Fabric roots. Returns a
/// walk handle; pass it to UiTreeQueryBuildWalk (which frees it) or UiTreeQueryReactWalkFree.
void *UiTreeQueryReactWalk(void *jsiRuntime, const char *cmd);
/// Milliseconds the walk spent on the JS thread.
double UiTreeQueryReactWalkMs(void *walk);
void UiTreeQueryReactWalkFree(void *walk);
/// UiTreeQueryBuild with a walk handle instead of React JSON: adds layout from the shadow trees
/// (any thread) and applies the query. Frees the walk. Returns malloc'd JSON (UiTreeQueryFree).
char *UiTreeQueryBuildWalk(const char *cmd, const char *params, const char *native, void *walk, const char *error);
/// On the JS thread: {action: tap|scroll|route, testID?, tag?, index?, to?, x?, y?, animated?}.
/// tap calls the element's (or nearest ancestor's) onPress directly; scroll sends the ScrollView its
/// own command; route reads the navigation state. Returns malloc'd JSON (UiTreeQueryFree).
char *UiTreeQueryReactAction(void *jsiRuntime, const char *params);

/// `uitq perf` (Perf*.cpp). Recording is written as chunks to the app's storage (a background thread,
/// every few hundred ms) and sent to the server, which stores them and computes the report.
/// Once at startup, any thread: the directory for the chunks and the running recording's state
/// (excluded from backups; survives restarts). Starts the background thread.
void UiTreeQueryPerfConfigure(const char *directory);
/// On the JS thread: {action: start (session, tag?, force?) | stop | status | resume}. start installs the
/// render recorder and registers Fabric's commit / mount hooks; resume continues a stored recording
/// after a restart or a JS reload (call it when the module is created; it does nothing otherwise).
/// Returns malloc'd JSON.
char *UiTreeQueryPerfCommand(void *jsiRuntime, const char *params);
/// Any thread but JS and main: writes what is recorded so far as a chunk now (waiting up to timeoutMs)
/// and returns {ok, flushed, running, session?, last?: {session, proc, seq}, pending} as malloc'd JSON.
char *UiTreeQueryPerfFlush(int timeoutMs);
/// The sender's thread: the oldest chunk not yet sent, as malloc'd JSON to send as is, waiting up to
/// timeoutMs; NULL when there is none. It stays in flight until acknowledged or UiTreeQueryPerfResend.
char *UiTreeQueryPerfNextChunk(int timeoutMs);
/// The server's {"type":"perfAck",...} message: deletes the stored chunk. Returns 1 when the server says
/// this recording was stopped meanwhile: the client then runs {action: stop} on the JS thread.
int UiTreeQueryPerfAck(const char *message);
/// The connection was lost: the chunk in flight is sent again on the next connection.
void UiTreeQueryPerfResend(void);
/// Marks an interaction (a touch, a gesture, a tap) in the running perf recording, if any: its id (0 when
/// not recording).
unsigned long long UiTreeQueryPerfMark(const char *what);
/// Takes back a mark (by the id UiTreeQueryPerfMark returned) whose action then failed.
void UiTreeQueryPerfUnmark(unsigned long long id);
/// Whether a perf recording runs (the JS-thread probe runs only then).
int UiTreeQueryPerfActive(void);
/// The recorder's clock (ms), for UiTreeQueryPerfJsProbe.
double UiTreeQueryPerfNowMs(void);
/// On the JS thread: a probe queued at sentMs ran now. Late by kJsLagMs or more, it records a long task.
void UiTreeQueryPerfJsProbe(double sentMs);

// FPS meter and recorder. Call UiTreeQueryFpsFrame once per hardware vsync callback with the
// vsync timestamp in seconds and the wall clock in epoch milliseconds.
void UiTreeQueryFpsFrame(double vsyncSeconds, double nowEpochMs);
void UiTreeQueryFpsSetRefreshRate(double hz);
/// Frames per second over the last second of vsyncs.
double UiTreeQueryFpsCurrent(void);
/// 1 while a recording is running (the platform must keep delivering frames).
int UiTreeQueryFpsNeedsFrames(void);
/// Stops recordings past 30 minutes and drops stopped ones kept longer than 30 minutes; returns how many remain.
int UiTreeQueryFpsPurge(double nowEpochMs);
/// Marks a gap in frame delivery (the frame source was paused) so it is not counted as dropped frames.
void UiTreeQueryFpsPause(void);
/// Handles {"action":"start"|"stop"|"read"|"list"|"status", "id"?, "interval"?}; returns malloc'd JSON.
char *UiTreeQueryFpsCommand(const char *params, double nowEpochMs);
/// Clears all state (tests).
void UiTreeQueryFpsReset(void);

// Frame timing recorder (Frames.cpp), raw rows for the host's analyzer. kind 1: iOS display link
// {vsync, targetTimestamp, resumed} in CACurrentMediaTime seconds (resumed: 1 on the first callback
// after the app came back from the background); kind 2: Android FrameMetrics {intended
// vsync, vsync, total, deadline, unknown delay, input, animation, layout, draw, sync, command issue,
// swap buffers, gpu, first draw} in System.nanoTime nanoseconds (0 where the API level lacks one).
/// 1 while a frames recording runs (the platform must keep delivering frames).
int UiTreeQueryFramesRunning(void);
/// One frame's row; lostReports: frames the platform reports it could not deliver since the last call.
void UiTreeQueryFramesAdd(int kind, const double *values, int count, int lostReports);
void UiTreeQueryFramesSetRefreshRate(double hz);
/// Drops expired recordings and stops ones past 10 minutes; returns how many remain.
int UiTreeQueryFramesPurge(double nowEpochMs);
/// Handles {"action":"start"|"stop"|"read"|"list"|"status", "id"?}; nowMonoSeconds is the clock of
/// the rows (CACurrentMediaTime / System.nanoTime in seconds), read together with nowEpochMs. malloc'd JSON.
char *UiTreeQueryFramesCommand(const char *params, double nowEpochMs, double nowMonoSeconds);
/// Clears all state (tests).
void UiTreeQueryFramesReset(void);

// Trace recorder (Trace.cpp). The JS API is installed into a JSI runtime on the JS thread;
// the native sampler resolves watched views and feeds one sample per view per vsync.
/// Installs `global.__uitqTrace` into the jsi::Runtime* (TraceJsi.cpp; only in builds with JSI).
void UiTreeQueryTraceInstall(void *jsiRuntime);
/// Call once on the main (UI) thread so entries are attributed to "ui".
void UiTreeQueryTraceSetMainThread(void);
/// {"action":"start"|"stop"|"list"|"dump"|"clear"|"watch", ...}; returns malloc'd JSON.
char *UiTreeQueryTraceCommand(const char *params, double nowEpochMs);
/// Changes whenever the set of watched patterns changes.
unsigned UiTreeQueryTraceWatchVersion(void);
/// JSON [{"pattern","props"}] of running recordings' watches; malloc'd.
char *UiTreeQueryTracePatterns(void);
/// Index of the watch entry for a view's testID (or -1); `propsOut` gets the union of requested props.
int UiTreeQueryTraceResolve(const char *testID, unsigned *propsOut);
/// One rendered sample (layout in Trace.hpp SampleField, NaN = not read); stored only when it changed.
void UiTreeQueryTraceSample(int index, const double *values);
void UiTreeQueryTraceSetScreen(double width, double height);
/// A native animation event on a watched view (e.g. a Core Animation animation was added).
void UiTreeQueryTraceNativeEvent(int index, const char *name, const char *json);
void UiTreeQueryTraceGestureEvent(const char *json);
void UiTreeQueryTraceReset(void);
/// One device pixel in pt/dp (1 / screen scale): motion slower than this per frame is not a stall.
void UiTreeQueryTraceSetPixel(double pt);
/// A watched view started (mounted, or a recycled view now carries the id) or stopped being on screen.
void UiTreeQueryTraceMounted(int index);
void UiTreeQueryTraceUnmounted(int index);
/// uitq's own read of the screen (a snapshot, a React walk) during a recording, ending now: uiMs on
/// the main thread, jsMs on the JS thread (negative = not measured). Lets drops be put down to it.
void UiTreeQueryTraceToolRead(const char *what, double uiMs, double jsMs);
// Gestures (Gesture.cpp): fingers as timed strokes, played by the platform on its display clock.
/// Parses {strokes: [{points: [{t, x, y, ease?}], cancel?}]}; NULL with a malloc'd *errorOut when invalid.
void *UiTreeQueryGestureCreate(const char *json, char **errorOut);
/// What happened up to elapsedMs: malloc'd {"actions": [{type, t, pointer, tapCount, fingers}], "done"}.
char *UiTreeQueryGestureStep(void *player, double elapsedMs);
double UiTreeQueryGestureDuration(void *player);
void UiTreeQueryGestureFree(void *player);

/// 1 while any trace recording runs (the platform samples watched views on each vsync).
int UiTreeQueryTraceRunning(void);
/// Reports how long one sampler tick took on the main thread (shown as "sampler" in trace dumps).
void UiTreeQueryTraceSamplerCost(double nanoseconds);
/// Called (on any thread) when a recording starts or its watches change, so the platform can start
/// its vsync source; the callback must only schedule work on the main thread.
typedef void (*UiTreeQueryTraceWakeFn)(void);
void UiTreeQueryTraceSetWake(UiTreeQueryTraceWakeFn fn);

/// `uitq startup` (Startup.cpp): raw timestamps of this launch, analysed by the server.
/// A named moment at tMs (UiTreeQueryPerfNowMs's clock), or now when tMs < 0. The first one of a name counts.
void UiTreeQueryStartupMark(const char *name, double tMs);
/// On the JS thread: records every mount of this runtime's UIManager for the first two minutes.
void UiTreeQueryStartupAttach(void *jsiRuntime);
/// Everything recorded so far, as JSON (UiTreeQueryFree).
char *UiTreeQueryStartupDump(void);

#ifdef __cplusplus
}
#endif
