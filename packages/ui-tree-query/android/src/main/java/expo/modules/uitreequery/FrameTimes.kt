package expo.modules.uitreequery

import android.app.Activity
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.view.FrameMetrics
import android.view.ViewTreeObserver
import android.view.Window
import org.json.JSONObject
import java.util.WeakHashMap

/**
 * `uitq frames` on Android: FrameMetrics (the data behind `dumpsys gfxinfo`) from every window of the
 * app, the activity's and its dialogs' (React Native's Modal), handed raw to the C++ recorder. The
 * listeners are attached only while a recording runs. Commands run on the main thread.
 */
object FrameTimes {
  private val main = Handler(Looper.getMainLooper())
  private var thread: HandlerThread? = null
  private val listeners = WeakHashMap<Window, Window.OnFrameMetricsAvailableListener>()
  private val scan = Runnable { sync() }
  private val unreachable = java.util.Collections.newSetFromMap(WeakHashMap<android.view.View, Boolean>())
  private var purgeScheduled = false
  private var windowsSeen = 0  // windows attached during the current recording
  private var windowsUnreachable = 0  // dialog windows whose Window could not be reached (reflection refused)
  private val focusWatched = WeakHashMap<android.view.View, ViewTreeObserver.OnWindowFocusChangeListener>()
  var activityProvider: () -> Activity? = { null }

  fun command(params: JSONObject): String {
    val payload = JSONObject(params.toString()).apply { remove("cmd") }
    if (payload.optString("action") == "start" && Build.VERSION.SDK_INT < 26) {
      return JSONObject().put("error", "frames needs Android 8.0 (API 26) or newer").toString()
    }
    val activity = activityProvider()
    val display = if (Build.VERSION.SDK_INT >= 30) activity?.display else @Suppress("DEPRECATION") activity?.windowManager?.defaultDisplay
    display?.refreshRate?.toDouble()?.takeIf { it.isFinite() && it > 0 }?.let { UiTreeQueryCore.framesSetRefreshRate(it) }
    if (payload.optString("action") == "start") {
      windowsSeen = 0
      windowsUnreachable = 0
      unreachable.clear()
    }
    val reply = UiTreeQueryCore.framesCommand(payload.toString(), System.currentTimeMillis().toDouble(), System.nanoTime() / 1e9)
    sync()
    schedulePurge()
    return UiTreeQueryClient.withField(UiTreeQueryClient.withField(reply, "windows", windowsSeen.toString()), "windowsUnreachable", windowsUnreachable.toString())
  }

  /** A new activity resumed: attach to its window now. */
  fun onActivityResumed() {
    if (UiTreeQueryCore.framesRunning()) sync()
  }

  /** Attaches to windows that appeared and detaches everything once no recording runs. */
  private fun sync() {
    if (!UiTreeQueryCore.framesRunning()) {
      for ((w, l) in listeners) runCatching { w.removeOnFrameMetricsAvailableListener(l) }
      listeners.clear()
      for ((v, l) in focusWatched) runCatching { v.viewTreeObserver.removeOnWindowFocusChangeListener(l) }
      focusWatched.clear()
      thread?.quitSafely()
      thread = null
      main.removeCallbacks(scan)
      return
    }
    if (Build.VERSION.SDK_INT < 26) return
    val activity = activityProvider()
    if (activity != null) {
      val t = thread ?: HandlerThread("uitq-frames").also { it.start(); thread = it }
      val handler = Handler(t.looper)
      for (w in windows(activity)) {
        if (listeners.containsKey(w)) continue
        val l = Window.OnFrameMetricsAvailableListener { _, m, dropped -> record(m, dropped) }
        runCatching { w.addOnFrameMetricsAvailableListener(l, handler) }.onSuccess {
          listeners[w] = l
          windowsSeen++
        }
      }
      // A window losing the focus means a new one (a dialog, also one opened from a dialog) took it:
      // attach to it now rather than at the next scan.
      for (w in listeners.keys) {
        val decor = w.peekDecorView() ?: continue
        if (focusWatched.containsKey(decor)) continue
        val l = ViewTreeObserver.OnWindowFocusChangeListener { main.post { sync() } }
        runCatching { decor.viewTreeObserver.addOnWindowFocusChangeListener(l) }.onSuccess { focusWatched[decor] = l }
      }
    }
    // Dialogs (React Native's Modal) and a new activity open later: look again while recording.
    main.removeCallbacks(scan)
    main.postDelayed(scan, 250)
  }

  /** The activity's window and those of its dialogs (each dialog's decor view holds its PhoneWindow). */
  private fun windows(activity: Activity): List<Window> {
    val out = mutableListOf<Window>()
    activity.window?.let { out.add(it) }
    for (root in NativeTree.rootViews(activity)) {
      if (root === activity.window?.decorView) continue
      val w = runCatching {
        root.javaClass.getDeclaredField("mWindow").apply { isAccessible = true }.get(root) as? Window
      }.getOrNull()
      if (w == null) {
        // Only a decor view (a dialog's) has a Window; popups and toasts have none to record.
        if (root.javaClass.name == "com.android.internal.policy.DecorView" && unreachable.add(root)) windowsUnreachable++
        continue
      }
      if (w !in out) out.add(w)
    }
    return out
  }

  private fun record(m: FrameMetrics, dropped: Int) {
    if (Build.VERSION.SDK_INT < 26) return
    val gpu = if (Build.VERSION.SDK_INT >= 31) m.getMetric(FrameMetrics.GPU_DURATION).toDouble() else 0.0
    val deadline = if (Build.VERSION.SDK_INT >= 31) m.getMetric(FrameMetrics.DEADLINE).toDouble() else 0.0
    val row = doubleArrayOf(
      m.getMetric(FrameMetrics.INTENDED_VSYNC_TIMESTAMP).toDouble(),
      m.getMetric(FrameMetrics.VSYNC_TIMESTAMP).toDouble(),
      m.getMetric(FrameMetrics.TOTAL_DURATION).toDouble(),
      deadline,
      m.getMetric(FrameMetrics.UNKNOWN_DELAY_DURATION).toDouble(),
      m.getMetric(FrameMetrics.INPUT_HANDLING_DURATION).toDouble(),
      m.getMetric(FrameMetrics.ANIMATION_DURATION).toDouble(),
      m.getMetric(FrameMetrics.LAYOUT_MEASURE_DURATION).toDouble(),
      m.getMetric(FrameMetrics.DRAW_DURATION).toDouble(),
      m.getMetric(FrameMetrics.SYNC_DURATION).toDouble(),
      m.getMetric(FrameMetrics.COMMAND_ISSUE_DURATION).toDouble(),
      m.getMetric(FrameMetrics.SWAP_BUFFERS_DURATION).toDouble(),
      gpu,
      m.getMetric(FrameMetrics.FIRST_DRAW_FRAME).toDouble(),
    )
    UiTreeQueryCore.framesAdd(2, row, dropped)
  }

  private fun schedulePurge() {
    if (purgeScheduled) return
    purgeScheduled = true
    main.postDelayed({
      purgeScheduled = false
      val remaining = UiTreeQueryCore.framesPurge(System.currentTimeMillis().toDouble())
      sync()
      if (remaining > 0) schedulePurge()
    }, 60_000)
  }
}
