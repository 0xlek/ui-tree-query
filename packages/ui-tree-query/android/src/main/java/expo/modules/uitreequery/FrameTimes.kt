package expo.modules.uitreequery

import android.app.Activity
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.view.FrameMetrics
import android.view.View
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

  /** Handles a command; `done` gets the reply (a stop replies a moment later, see below). */
  fun command(params: JSONObject, done: (String) -> Unit) {
    val payload = JSONObject(params.toString()).apply { remove("cmd") }
    if (payload.optString("action") == "start" && Build.VERSION.SDK_INT < 26) {
      return done(JSONObject().put("error", "frames needs Android 8.0 (API 26) or newer").toString())
    }
    if (payload.optString("action") == "stop" && UiTreeQueryCore.framesRunning()) {
      // A frame's metrics arrive a few ms after it was drawn (more when the GPU lags): stop once the
      // frames drawn before this moment are in. Frames that began after it are left out.
      payload.put("untilMono", System.nanoTime() / 1e9)
      // The recording to stop is the one running now, not whichever is newest 250 ms later.
      if (!payload.has("id")) {
        val list = JSONObject(UiTreeQueryCore.framesCommand("{\"action\":\"list\"}", System.currentTimeMillis().toDouble(), System.nanoTime() / 1e9)).optJSONArray("recordings")
        for (i in (list?.length() ?: 0) - 1 downTo 0) {
          val r = list!!.optJSONObject(i) ?: continue
          if (r.optString("status") == "recording") {
            payload.put("id", r.optString("id"))
            break
          }
        }
      }
      main.postDelayed({ done(run(payload)) }, 250)
      return
    }
    done(run(payload))
  }

  private fun run(payload: JSONObject): String {
    val activity = activityProvider()
    val display = if (Build.VERSION.SDK_INT >= 30) activity?.display else @Suppress("DEPRECATION") activity?.windowManager?.defaultDisplay
    display?.refreshRate?.toDouble()?.takeIf { it.isFinite() && it > 0 }?.let { UiTreeQueryCore.framesSetRefreshRate(it) }
    if (payload.optString("action") == "start") {
      // Windows still shown and already listened to (another recording runs) count for this one too.
      windowsSeen = listeners.keys.count { it.peekDecorView()?.isAttachedToWindow == true }
      // While another recording runs, its unreachable dialogs stay counted (for both: the safe side).
      if (!UiTreeQueryCore.framesRunning()) {
        windowsUnreachable = 0
        unreachable.clear()
      }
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
      hookWindowList(false)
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
      hookWindowList(true)
      val t = thread ?: HandlerThread("uitq-frames").also { it.start(); thread = it }
      val handler = Handler(t.looper)
      for (w in windows(activity)) attach(w, handler)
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

  private fun attach(w: Window, handler: Handler) {
    if (listeners.containsKey(w)) return
    val l = Window.OnFrameMetricsAvailableListener { _, m, dropped -> record(m, dropped) }
    runCatching { w.addOnFrameMetricsAvailableListener(l, handler) }.onSuccess {
      listeners[w] = l
      windowsSeen++
    }
  }

  /**
   * While recording, WindowManagerGlobal's list of windows is swapped for one that reports each new
   * window as it is added, before its first traversal: a dialog's first frames, often its slowest,
   * are recorded too (a listener added before the view is attached is registered on attach). Restored
   * on stop. When the platform refuses, the focus listener and the rescan still find the window later.
   */
  private var hookedGlobal: Any? = null
  private var originalList: ArrayList<View>? = null  // put back on stop: another library may have installed its own
  private var hookRefused = false  // the platform refused the swap once: do not try again on every scan

  /** Mirrors every change into the list it replaced, which goes back in place on stop. */
  private class WindowList(private val original: ArrayList<View>) : ArrayList<View>(original) {
    override fun add(element: View): Boolean {
      val added = super.add(element)
      original.add(element)
      if (Looper.myLooper() == Looper.getMainLooper()) onWindowAdded(element) else main.post { onWindowAdded(element) }
      return added
    }

    override fun add(index: Int, element: View) {
      super.add(index, element)
      original.add(index, element)
    }

    // The same index in both: they hold the same views in the same order. The original's own
    // removeAt runs, so a list another library installed sees the removal as it would have.
    override fun removeAt(index: Int): View {
      val v = super.removeAt(index)
      if (index < original.size && original[index] === v) original.removeAt(index) else original.remove(v)
      return v
    }

    override fun remove(element: View): Boolean {
      original.remove(element)
      return super.remove(element)
    }
  }

  private fun onWindowAdded(root: View) {
    if (!UiTreeQueryCore.framesRunning()) return
    val t = thread ?: return
    val w = runCatching { root.javaClass.getDeclaredField("mWindow").apply { isAccessible = true }.get(root) as? Window }.getOrNull() ?: return
    attach(w, Handler(t.looper))
  }

  @Suppress("UNCHECKED_CAST")
  private fun hookWindowList(on: Boolean) {
    if (on == (hookedGlobal != null) || (on && hookRefused)) return
    runCatching {
      val cls = Class.forName("android.view.WindowManagerGlobal")
      val global = cls.getMethod("getInstance").invoke(null)
      val views = cls.getDeclaredField("mViews").apply { isAccessible = true }
      val lock = cls.getDeclaredField("mLock").apply { isAccessible = true }.get(global)!!
      synchronized(lock) {
        if (on) {
          val current = views.get(global) as ArrayList<View>
          views.set(global, WindowList(current))
          originalList = current
        } else {
          // Only our list goes back out: when something swapped it again since, its list stays.
          if (views.get(global) is WindowList) originalList?.let { views.set(global, it) }
          originalList = null
        }
      }
      hookedGlobal = if (on) global else null
    }.onFailure {
      hookedGlobal = null
      hookRefused = true
    }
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
