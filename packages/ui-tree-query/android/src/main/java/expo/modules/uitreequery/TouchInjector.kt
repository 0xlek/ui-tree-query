package expo.modules.uitreequery

import android.app.Activity
import android.os.SystemClock
import android.view.InputDevice
import android.view.MotionEvent
import android.view.View
import org.json.JSONObject

/**
 * Real touches: MotionEvents dispatched to the window under the finger, the way input arrives from
 * the screen. React Native's touch pipeline, Gesture Handler, native scrolling and Android's own
 * views all receive them exactly as a finger's. One call per phase (down, move, up, cancel), so a
 * caller can hold, drag and read the screen in between. Main thread only.
 */
object TouchInjector {
  private var downTime = 0L
  private var target: View? = null

  fun inject(activity: Activity?, params: JSONObject): String {
    activity ?: return error("no activity")
    val phase = params.optString("phase")
    val d = activity.resources.displayMetrics.density.takeIf { it > 0f } ?: 1f
    val sx = params.optDouble("x", Double.NaN).toFloat() * d
    val sy = params.optDouble("y", Double.NaN).toFloat() * d
    if (!sx.isFinite() || !sy.isFinite()) return error("x and y are required")
    val action = when (phase) {
      "down" -> MotionEvent.ACTION_DOWN
      "move" -> MotionEvent.ACTION_MOVE
      "up" -> MotionEvent.ACTION_UP
      "cancel" -> MotionEvent.ACTION_CANCEL
      else -> return error("phase must be down, move, up or cancel")
    }
    val now = SystemClock.uptimeMillis()
    if (action == MotionEvent.ACTION_DOWN) target?.let { old ->
      // A gesture left open (a caller that never sent up): cancel it before starting another.
      val e = MotionEvent.obtain(downTime, now, MotionEvent.ACTION_CANCEL, 0f, 0f, 0).apply { source = InputDevice.SOURCE_TOUCHSCREEN }
      try { old.dispatchTouchEvent(e) } finally { e.recycle() }
      target = null
    }
    if (action == MotionEvent.ACTION_DOWN) {
      // The window that is on top at the point receives the whole gesture (a Modal is its own window).
      target = windowAt(activity, sx, sy) ?: return error("no window at ${params.optDouble("x")},${params.optDouble("y")}")
      downTime = now
    }
    val root = target ?: return error("no touch in progress; send down first")
    val origin = IntArray(2).also { root.getLocationOnScreen(it) }
    val event = MotionEvent.obtain(downTime, now, action, sx - origin[0], sy - origin[1], 0).apply {
      source = InputDevice.SOURCE_TOUCHSCREEN
    }
    val handled = try { root.dispatchTouchEvent(event) } finally { event.recycle() }
    if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) target = null
    return JSONObject()
      .put("ok", true)
      .put("action", "touch")
      .put("phase", phase)
      .put("x", params.optDouble("x"))
      .put("y", params.optDouble("y"))
      .put("handled", handled)
      .put("window", root.javaClass.simpleName)
      .put("heldMs", now - downTime)
      .toString()
  }

  private fun windowAt(activity: Activity, sx: Float, sy: Float): View? {
    val roots = NativeTree.rootViews(activity)
    for (root in roots.asReversed()) {
      if (!root.isShown) continue
      val loc = IntArray(2).also { root.getLocationOnScreen(it) }
      if (sx >= loc[0] && sy >= loc[1] && sx < loc[0] + root.width && sy < loc[1] + root.height) return root
    }
    return null
  }

  private fun error(msg: String) = JSONObject().put("ok", false).put("error", msg).toString()
}
