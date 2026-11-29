package expo.modules.uitreequery

import android.app.Activity
import android.os.SystemClock
import android.view.Choreographer
import android.view.InputDevice
import android.view.MotionEvent
import android.view.View
import org.json.JSONArray
import org.json.JSONObject

/**
 * Plays a gesture (fingers as timed strokes, see cpp/Gesture.hpp) as touchscreen input: on every
 * frame the core says what the fingers did since the last frame, and each change becomes a
 * MotionEvent with all fingers down (ACTION_DOWN / POINTER_DOWN / MOVE / POINTER_UP / UP). Event
 * times come from the plan, so VelocityTracker, flings and double-tap timeouts see exactly the
 * planned speed and timing even when a frame is late. Main thread only.
 */
object GesturePlayer {
  private var running = false

  fun play(activity: Activity?, spec: String, reply: (String) -> Unit) {
    if (activity == null) return reply(error("no activity"))
    if (running) return reply(error("a gesture is already playing"))
    val handle = try {
      UiTreeQueryCore.gestureCreate(spec)
    } catch (e: IllegalArgumentException) {
      return reply(error(e.message ?: "invalid gesture"))
    }
    running = true
    val d = activity.resources.displayMetrics.density.takeIf { it > 0f } ?: 1f
    val state = State(activity, d)
    val choreographer = Choreographer.getInstance()
    val handler = android.os.Handler(android.os.Looper.getMainLooper())
    var finished = false
    lateinit var frameCallback: Choreographer.FrameCallback
    lateinit var timed: Runnable

    fun finish(result: String) {
      if (finished) return
      finished = true
      handler.removeCallbacks(timed)
      choreographer.removeFrameCallback(frameCallback)
      UiTreeQueryCore.gestureFree(handle)
      running = false
      reply(result)
    }

    // One step of the core at `now`: dispatches what happened, then schedules the next finger
    // down or lift at its exact time (moves follow the display's frames).
    fun step(now: Long, fromFrame: Boolean) {
      if (finished) return
      try {
        if (state.start < 0) state.start = now
        val step = JSONObject(UiTreeQueryCore.gestureStep(handle, (now - state.start).toDouble()))
        if (fromFrame) state.frames++
        val actions = step.optJSONArray("actions") ?: JSONArray()
        for (i in 0 until actions.length()) state.dispatch(actions.getJSONObject(i))
        if (step.optBoolean("done")) {
          finish(
            JSONObject()
              .put("ok", true)
              .put("action", "gesture")
              .put("durationMs", now - state.start)
              .put("events", state.events)
              .put("frames", state.frames)
              .put("window", state.root?.javaClass?.simpleName ?: JSONObject.NULL)
              .toString()
          )
          return
        }
        val next = step.optDouble("next", -1.0)
        handler.removeCallbacks(timed)
        if (next >= 0) handler.postAtTime(timed, state.start + Math.round(next))
      } catch (t: Throwable) {
        // Never leave fingers down or the player locked.
        state.cancelAll()
        finish(error("gesture failed: ${t.message ?: t}"))
      }
    }

    timed = Runnable { step(SystemClock.uptimeMillis(), false) }
    frameCallback = Choreographer.FrameCallback {
      step(SystemClock.uptimeMillis(), true)
      if (!finished) choreographer.postFrameCallback(frameCallback)
    }
    choreographer.postFrameCallback(frameCallback)
  }

  private class State(val activity: Activity, val density: Float) {
    var start = -1L
    var downTime = 0L
    var root: View? = null
    var frames = 0
    var events = 0
    private var active = 0

    fun cancelAll() {
      val target = root ?: return
      if (active == 0) return
      val e = MotionEvent.obtain(downTime, SystemClock.uptimeMillis(), MotionEvent.ACTION_CANCEL, 0f, 0f, 0).apply { source = InputDevice.SOURCE_TOUCHSCREEN }
      try { target.dispatchTouchEvent(e) } finally { e.recycle() }
      active = 0
    }

    fun dispatch(a: JSONObject) {
      val type = a.getString("type")
      val fingers = a.getJSONArray("fingers")
      val n = fingers.length()
      if (n == 0) return
      val eventTime = start + Math.round(a.getDouble("t"))
      if (type == "down" && active == 0) {
        // The window on top under the first finger receives the whole contact (a Modal is its own window).
        val f = fingers.getJSONObject(0)
        root = TouchInjector.windowAt(activity, (f.getDouble("x") * density).toFloat(), (f.getDouble("y") * density).toFloat())
        downTime = eventTime
      }
      val target = root ?: return
      val origin = IntArray(2).also { target.getLocationOnScreen(it) }
      val event = motionEvent(a, downTime, eventTime, density, origin[0], origin[1])
      try {
        target.dispatchTouchEvent(event)
      } finally {
        event.recycle()
      }
      events++
      when (type) {
        "down" -> active++
        "up", "cancel" -> active = maxOf(0, active - 1)
      }
    }
  }

  /** One finger action of the core as a MotionEvent: every finger down, in view coordinates. */
  internal fun motionEvent(a: JSONObject, downTime: Long, eventTime: Long, density: Float, originX: Int, originY: Int): MotionEvent {
    val type = a.getString("type")
    val fingers = a.getJSONArray("fingers")
    val n = fingers.length()
    val props = Array(n) { MotionEvent.PointerProperties() }
    val coords = Array(n) { MotionEvent.PointerCoords() }
    var index = 0
    for (i in 0 until n) {
      val f = fingers.getJSONObject(i)
      props[i].id = f.getInt("id") - 1
      props[i].toolType = MotionEvent.TOOL_TYPE_FINGER
      coords[i].x = (f.getDouble("x") * density).toFloat() - originX
      coords[i].y = (f.getDouble("y") * density).toFloat() - originY
      coords[i].pressure = 1f
      coords[i].size = 1f
      if (f.getInt("id") == a.optInt("pointer")) index = i
    }
    var flags = 0
    val action = when (type) {
      "down" -> if (n == 1) MotionEvent.ACTION_DOWN else MotionEvent.ACTION_POINTER_DOWN or (index shl MotionEvent.ACTION_POINTER_INDEX_SHIFT)
      "up" -> if (n == 1) MotionEvent.ACTION_UP else MotionEvent.ACTION_POINTER_UP or (index shl MotionEvent.ACTION_POINTER_INDEX_SHIFT)
      "cancel" -> if (n == 1) MotionEvent.ACTION_CANCEL else {
        flags = 0x20  // FLAG_CANCELED: this finger's touch was cancelled, the others continue
        MotionEvent.ACTION_POINTER_UP or (index shl MotionEvent.ACTION_POINTER_INDEX_SHIFT)
      }
      else -> MotionEvent.ACTION_MOVE
    }
    return MotionEvent.obtain(downTime, eventTime, action, n, props, coords, 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, flags)
  }

  /**
   * Tests: the MotionEvents a gesture produces when stepped at `times` (ms), in px with origin 0.
   * The caller recycles them.
   */
  internal fun eventsForTesting(spec: String, times: DoubleArray, density: Float = 1f, start: Long = 1_000L): List<MotionEvent> {
    val handle = UiTreeQueryCore.gestureCreate(spec)
    val out = ArrayList<MotionEvent>()
    var downTime = start
    var active = 0
    try {
      for (t in times) {
        val actions = JSONObject(UiTreeQueryCore.gestureStep(handle, t)).getJSONArray("actions")
        for (i in 0 until actions.length()) {
          val a = actions.getJSONObject(i)
          val eventTime = start + Math.round(a.getDouble("t"))
          if (a.getString("type") == "down" && active == 0) downTime = eventTime
          out.add(motionEvent(a, downTime, eventTime, density, 0, 0))
          when (a.getString("type")) {
            "down" -> active++
            "up", "cancel" -> active = maxOf(0, active - 1)
          }
        }
      }
    } finally {
      UiTreeQueryCore.gestureFree(handle)
    }
    return out
  }

  private fun error(msg: String) = JSONObject().put("ok", false).put("error", msg).toString()
}
