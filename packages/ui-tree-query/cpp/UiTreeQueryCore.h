#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// Joins the native view snapshot with the raw React fiber dump and applies the query.
/// All arguments are JSON text except `cmd` and `error` (empty string means no error).
/// Returns a malloc'd JSON string; release it with UiTreeQueryFree.
char *UiTreeQueryBuild(const char *cmd, const char *params, const char *native, const char *react, const char *error);

void UiTreeQueryFree(char *result);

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

#ifdef __cplusplus
}
#endif
