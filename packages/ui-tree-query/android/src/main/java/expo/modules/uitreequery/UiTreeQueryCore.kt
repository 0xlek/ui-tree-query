package expo.modules.uitreequery

object UiTreeQueryCore {
  init {
    System.loadLibrary("uitreequery")
  }

  private external fun build(cmd: ByteArray, params: ByteArray, native: ByteArray, react: ByteArray, error: ByteArray): ByteArray?

  fun build(cmd: String, params: String, native: String, react: String?, error: String?): String? =
    build(cmd.utf8(), params.utf8(), native.utf8(), (react ?: "null").utf8(), (error ?: "").utf8())?.toString(Charsets.UTF_8)

  /** The native React walk (ReactWalk.cpp), on the JS thread with the jsi::Runtime pointer: a handle. */
  external fun reactWalk(runtime: Long, cmd: String): Long
  /** tap / scroll / route natively on the JS thread (ReactWalk.cpp): the JSON reply. */
  fun reactAction(runtime: Long, params: String): String? = reactAction(runtime, params.utf8())?.toString(Charsets.UTF_8)
  private external fun reactAction(runtime: Long, params: ByteArray): ByteArray?
  fun perfCommand(runtime: Long, params: String): String? = perfCommand(runtime, params.utf8())?.toString(Charsets.UTF_8)
  private external fun perfCommand(runtime: Long, params: ByteArray): ByteArray?
  fun perfConfigure(dir: String) = perfConfigure(dir.utf8())
  private external fun perfConfigure(dir: ByteArray)
  fun perfFlush(timeoutMs: Int): String? = perfFlushRaw(timeoutMs)?.toString(Charsets.UTF_8)
  private external fun perfFlushRaw(timeoutMs: Int): ByteArray?
  fun perfNextChunk(timeoutMs: Int): String? = perfNextChunkRaw(timeoutMs)?.toString(Charsets.UTF_8)
  private external fun perfNextChunkRaw(timeoutMs: Int): ByteArray?
  fun perfAck(message: String): Int = perfAck(message.utf8())
  private external fun perfAck(message: ByteArray): Int
  external fun perfResend()
  /** The mark's id, 0 when no recording runs. */
  external fun perfMark(what: String): Long
  external fun perfUnmark(id: Long)
  /** Whether a perf recording runs (the JS-thread probe runs only then). */
  external fun perfActive(): Boolean
  /** The recorder's clock (ms), for perfJsProbe. */
  external fun perfNowMs(): Double
  /** On the JS thread: a probe queued at sentMs ran now (late: a long task). */
  external fun perfJsProbe(sentMs: Double)
  /** `uitq startup`: a named moment at tMs (perfNowMs's clock), now when tMs < 0. */
  external fun startupMark(name: String, tMs: Double)
  /** On the JS thread: records the UIManager's mounts during startup. */
  external fun startupAttach(runtime: Long)
  /** The raw startup record (JSON). */
  fun startupDump(): String? = startupDumpRaw()?.toString(Charsets.UTF_8)
  private external fun startupDumpRaw(): ByteArray?
  external fun reactWalkMs(walk: Long): Double
  external fun reactWalkFree(walk: Long)
  private external fun buildWalk(cmd: ByteArray, params: ByteArray, native: ByteArray, walk: Long, error: ByteArray): ByteArray?

  /** Joins a walk (freed here) with the native snapshot and applies the query. */
  fun buildWalk(cmd: String, params: String, native: String, walk: Long, error: String?): String? =
    buildWalk(cmd.utf8(), params.utf8(), native.utf8(), walk, (error ?: "").utf8())?.toString(Charsets.UTF_8)

  external fun fpsFrame(vsyncSeconds: Double, nowEpochMs: Double)
  external fun fpsSetRefreshRate(hz: Double)
  external fun fpsCurrent(): Double
  external fun fpsNeedsFrames(): Boolean
  external fun fpsPurge(nowEpochMs: Double): Int
  external fun fpsPause()
  external fun fpsReset()
  private external fun fpsCommand(params: ByteArray, nowEpochMs: Double): ByteArray?

  fun fpsCommand(params: String, nowEpochMs: Double): String =
    fpsCommand(params.utf8(), nowEpochMs)?.toString(Charsets.UTF_8) ?: "{}"

  // Frame timing recorder (raw FrameMetrics rows).
  external fun framesRunning(): Boolean
  external fun framesAdd(kind: Int, values: DoubleArray, lostReports: Int)
  external fun framesSetRefreshRate(hz: Double)
  external fun framesPurge(nowEpochMs: Double): Int
  private external fun framesCommand(params: ByteArray, nowEpochMs: Double, nowMonoSeconds: Double): ByteArray?

  fun framesCommand(params: String, nowEpochMs: Double, nowMonoSeconds: Double): String =
    framesCommand(params.utf8(), nowEpochMs, nowMonoSeconds)?.toString(Charsets.UTF_8) ?: "{}"

  // Trace recorder.
  private external fun traceInit()
  external fun traceInstall(runtime: Long)
  external fun traceSetMainThread()
  external fun traceRunning(): Boolean
  external fun traceWatchVersion(): Int
  private external fun tracePatterns(): ByteArray?
  private external fun traceCommand(params: ByteArray, nowEpochMs: Double): ByteArray?
  external fun traceResolve(testID: String): Long
  external fun traceSample(index: Int, values: DoubleArray)
  external fun traceSetScreen(width: Double, height: Double)
  external fun traceSamplerCost(nanoseconds: Double)
  external fun traceSetPixel(pt: Double)
  external fun traceToolRead(what: String, uiMs: Double, jsMs: Double)
  external fun traceNativeEvent(index: Int, name: String, json: String)
  /** Throws IllegalArgumentException with the reason when the gesture is invalid. */
  external fun gestureCreate(json: String): Long
  external fun gestureStep(handle: Long, elapsedMs: Double): String
  external fun gestureFree(handle: Long)
  external fun traceMounted(index: Int)
  external fun traceUnmounted(index: Int)

  fun tracePatternsJson(): String = tracePatterns()?.toString(Charsets.UTF_8) ?: "[]"
  fun traceCommand(params: String, nowEpochMs: Double): String =
    traceCommand(params.utf8(), nowEpochMs)?.toString(Charsets.UTF_8) ?: "{}"

  /** Called from C++ when a recording starts or its watches change; starts the frame source on main. */
  @JvmStatic
  fun onTraceWake() {
    TraceSampler.wake()
  }

  init {
    traceInit()
  }

  private fun String.utf8() = toByteArray(Charsets.UTF_8)
}
