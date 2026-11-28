package expo.modules.uitreequery

import android.app.Activity
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.TypedValue
import android.view.Choreographer
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.TextView
import org.json.JSONObject
import java.lang.ref.WeakReference

/**
 * Feeds hardware vsync timestamps (Choreographer frameTimeNanos) to the shared C++ FPS recorder and
 * draws the optional on-screen counter. Frame callbacks run only while the counter is shown or a
 * recording is active, so the meter costs nothing when unused. Main thread only.
 */
object FpsMeter : Choreographer.FrameCallback {
  const val OVERLAY_TAG = "__uitq_fps"

  private val main = Handler(Looper.getMainLooper())
  private var running = false
  private var overlayShown = false
  private var overlay: WeakReference<TextView> = WeakReference(null)
  private var lastLabelUpdateNs = 0L
  private var purgeScheduled = false
  var activityProvider: () -> Activity? = { null }

  fun command(params: JSONObject): String {
    when (params.optString("action", "status")) {
      "show" -> {
        overlayShown = true
        attachOverlay()
      }
      "hide" -> {
        overlayShown = false
        detachOverlay()
      }
    }
    val payload = JSONObject(params.toString()).apply { remove("cmd") }
    val reply = UiTreeQueryCore.fpsCommand(payload.toString(), System.currentTimeMillis().toDouble())
    updateFrameSource()
    schedulePurge()
    return UiTreeQueryClient.withField(reply, "overlay", overlayShown.toString())
  }

  private fun refreshRate(activity: Activity?): Double {
    val display = if (Build.VERSION.SDK_INT >= 30) activity?.display else @Suppress("DEPRECATION") activity?.windowManager?.defaultDisplay
    return display?.refreshRate?.toDouble()?.takeIf { it.isFinite() && it > 0 } ?: 60.0
  }

  /** Starts or stops frame callbacks to match what the overlay and recordings need. */
  fun ensureFrameSource() = updateFrameSource()

  private fun updateFrameSource() {
    val needed = overlayShown || UiTreeQueryCore.fpsNeedsFrames()
    if (needed && !running) {
      UiTreeQueryCore.fpsSetRefreshRate(refreshRate(activityProvider()))
      running = true
      Choreographer.getInstance().postFrameCallback(this)
    } else if (!needed && running) {
      running = false
      Choreographer.getInstance().removeFrameCallback(this)
      UiTreeQueryCore.fpsPause()
    }
  }

  /** Drops expired recordings every minute for as long as any are stored. */
  private fun schedulePurge() {
    if (purgeScheduled) return
    purgeScheduled = true
    main.postDelayed({
      purgeScheduled = false
      val remaining = UiTreeQueryCore.fpsPurge(System.currentTimeMillis().toDouble())
      updateFrameSource()
      if (remaining > 0) schedulePurge()
    }, 60_000)
  }

  override fun doFrame(frameTimeNanos: Long) {
    if (!running) return
    UiTreeQueryCore.fpsFrame(frameTimeNanos / 1e9, System.currentTimeMillis().toDouble())
    if (UiTreeQueryCore.traceRunning()) TraceSampler.tick()
    if (overlayShown && frameTimeNanos - lastLabelUpdateNs >= 250_000_000L) {
      lastLabelUpdateNs = frameTimeNanos
      val view = overlay.get()
      if (view == null || !view.isAttachedToWindow) attachOverlay()
      overlay.get()?.text = Math.round(UiTreeQueryCore.fpsCurrent()).toString()
    }
    if (!overlayShown && !UiTreeQueryCore.fpsNeedsFrames()) {
      updateFrameSource()
      return
    }
    Choreographer.getInstance().postFrameCallback(this)
  }

  private fun attachOverlay() {
    val activity = activityProvider() ?: return
    val decor = activity.window?.decorView as? ViewGroup ?: return
    overlay.get()?.let { if (it.parent === decor) return else (it.parent as? ViewGroup)?.removeView(it) }
    val dm = activity.resources.displayMetrics
    val label = TextView(activity).apply {
      tag = OVERLAY_TAG
      text = "--"
      setTextColor(Color.WHITE)
      setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f)
      typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
      gravity = Gravity.CENTER
      background = GradientDrawable().apply {
        setColor(Color.argb(153, 0, 0, 0))
        cornerRadius = 4 * dm.density
      }
      isClickable = false
      isFocusable = false
      importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS
      val pad = (4 * dm.density).toInt()
      setPadding(pad, 0, pad, 0)
    }
    val top = (decor.rootWindowInsets?.systemWindowInsetTop ?: 0).coerceAtLeast((4 * dm.density).toInt())
    val params = FrameLayout.LayoutParams((44 * dm.density).toInt(), (18 * dm.density).toInt(), Gravity.TOP or Gravity.END).apply {
      topMargin = top
      rightMargin = (8 * dm.density).toInt()
    }
    decor.addView(label, params)
    overlay = WeakReference(label)
  }

  private fun detachOverlay() {
    overlay.get()?.let { (it.parent as? ViewGroup)?.removeView(it) }
    overlay = WeakReference(null)
  }
}
