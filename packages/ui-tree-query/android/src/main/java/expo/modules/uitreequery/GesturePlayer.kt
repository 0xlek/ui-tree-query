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
  // The gesture whose fingers are on the screen (0: none). Freed when they lift, before the settle
  // wait, as on iOS: another gesture can start while the screen still moves from this one.
  private var playing = 0
  private var played = 0

  fun play(activity: Activity?, spec: String, reply: (String) -> Unit) {
    if (activity == null) return reply(error("no activity"))
    if (playing != 0) return reply(error("a gesture is already playing"))
    UiTreeQueryCore.perfMark(try { JSONObject(spec).optString("label").ifEmpty { "gesture" } } catch (_: Throwable) { "gesture" })
    // The display's current refresh rate decides the touch sampling: a touchscreen samples at least
    // as fast as the screen draws (twice as fast on most phones: 120 Hz at 60, 240 Hz at 120).
    @Suppress("DEPRECATION")
    val refresh = (if (android.os.Build.VERSION.SDK_INT >= 30) activity.display?.refreshRate else activity.windowManager.defaultDisplay.refreshRate)
      ?.takeIf { it.isFinite() && it >= 30f } ?: 60f
    val sampleHz = Math.round(refresh * 2).coerceIn(120, 240)
    val planned = try { JSONObject(spec).put("sampleHz", sampleHz).toString() } catch (_: Throwable) { spec }
    val handle = try {
      UiTreeQueryCore.gestureCreate(planned)
    } catch (e: IllegalArgumentException) {
      return reply(error(e.message ?: "invalid gesture"))
    }
    val me = ++played
    playing = me
    val settleSpec = try { JSONObject(spec).optJSONObject("settle") } catch (_: Throwable) { null }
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
      if (playing == me) playing = 0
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
        for (i in 0 until actions.length()) {
          state.dispatch(actions.getJSONObject(i))
          state.sampleStates()
        }
        if (fromFrame) state.sampleStates()
        if (step.optBoolean("done")) {
          val result = JSONObject()
              .put("ok", true)
              .put("action", "gesture")
              .put("durationMs", now - state.start)
              .put("events", state.events)
              .put("frames", state.frames)
              .put("recognizers", state.takers())
              .put("recognizersWatched", state.watchedCount())
              .put("refreshHz", Math.round(refresh))
              .put("sampleHz", sampleHz)
              .put("window", state.root?.javaClass?.simpleName ?: JSONObject.NULL)
          val settle = settleSpec
          if (settle == null) {
            finish(result.toString())
          } else {
            // The fingers are up: wait natively, frame by frame, until nothing on screen moves.
            handler.removeCallbacks(timed)
            choreographer.removeFrameCallback(frameCallback)
            if (playing == me) playing = 0
            Settle(activity, d, settle).run { r -> finish(result.put("settle", r).toString()) }
          }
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
    // Who took the gesture: Gesture Handler handlers on the views under the first finger, and every
    // state each one went through.
    private val watched = ArrayList<Triple<Any, String, String>>()
    private val states = LinkedHashMap<Any, ArrayList<String>>()
    // A handler keeps its last state (ended, failed) until a touch reaches it again: one this
    // gesture never reached must not report the previous gesture's state.
    private val initial = HashMap<Any, String?>()

    // Every view under the finger (not only the topmost child: React Native's full-screen
    // DebuggingOverlay sits on top of the app and takes no touches).
    private fun watch(v: View, x: Float, y: Float, depth: Int = 0) {
      if (depth > 80 || !v.isShown) return
      val loc = IntArray(2).also { v.getLocationOnScreen(it) }
      if (x < loc[0] || y < loc[1] || x >= loc[0] + v.width || y >= loc[1] + v.height) return
      val label = (v.getTag(com.facebook.react.R.id.react_test_id) as? String) ?: v.javaClass.simpleName
      for ((h, kind) in Rngh.handlers(v)) {
        watched.add(Triple(h, "gesture handler $kind", label))
        initial[h] = Rngh.stateName(h)
      }
      if (v is android.view.ViewGroup) for (i in 0 until v.childCount) watch(v.getChildAt(i), x, y, depth + 1)
    }

    fun sampleStates() {
      for ((h, _, _) in watched) {
        val name = Rngh.stateName(h)
        if (name == null || (states[h] == null && name == initial[h])) {
          if (name != initial[h]) initial[h] = name
          continue
        }
        val list = states.getOrPut(h) { ArrayList() }
        if (list.lastOrNull() != name) list.add(name)
      }
    }

    fun watchedCount() = watched.size

    fun takers(): JSONArray {
      val out = JSONArray()
      for ((h, kind, view) in watched) {
        val st = states[h] ?: continue
        out.put(JSONObject().put("kind", kind).put("view", view).put("states", JSONArray(st)).put("took", "active" in st || ("ended" in st && kind == "gesture handler tap")))
      }
      return out
    }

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
        val fx = (f.getDouble("x") * density).toFloat()
        val fy = (f.getDouble("y") * density).toFloat()
        root = TouchInjector.windowAt(activity, fx, fy)
        if (watched.isEmpty()) root?.let { watch(it, fx, fy) }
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

/**
 * After a gesture: waits until the screen holds still, by a cheap per-frame fingerprint of every
 * view's geometry (position, size, translation, scale, rotation, alpha, scroll offset, child count)
 * in the app's windows, so a fling, a pager snapping, a screen transition or a re-render are waited
 * for. Quiet for `quietMs`, or `maxMs` at most. Also reads the scroll views asked for (`scroll`:
 * tags) when the fingers lifted and when it settled.
 */
class Settle(private val activity: Activity, private val density: Float, spec: JSONObject) {
  private val quietMs = spec.optLong("quietMs", 130).coerceIn(50, 1000)
  private val maxMs = spec.optLong("maxMs", 3000).coerceIn(100, 10000)
  private val tags = spec.optJSONArray("scroll")?.let { a -> (0 until a.length()).map { a.optInt(it) }.filter { it > 0 } } ?: emptyList()

  private fun roots(): List<View> = NativeTree.rootViews(activity).filter { it.isShown }

  private fun fingerprint(): Long {
    var h = 1125899906842597L
    fun mix(v: Long) { h = 31 * h + v }
    fun f(x: Float) = mix(Math.round(x * 2).toLong())  // half-pixel steps
    fun walk(v: View, depth: Int) {
      if (depth > 120) return
      mix(v.visibility.toLong())
      f(v.left.toFloat()); f(v.top.toFloat()); f(v.width.toFloat()); f(v.height.toFloat())
      f(v.translationX); f(v.translationY); f(v.scaleX * 100); f(v.scaleY * 100); f(v.rotation); f(v.alpha * 100)
      f(v.scrollX.toFloat()); f(v.scrollY.toFloat())
      if (v is android.view.ViewGroup) {
        mix(v.childCount.toLong())
        for (i in 0 until v.childCount) walk(v.getChildAt(i), depth + 1)
      }
    }
    for (r in roots()) walk(r, 0)
    return h
  }

  private fun offsets(): JSONArray {
    val out = JSONArray()
    if (tags.isEmpty()) return out
    for (r in roots()) {
      for (tag in tags) {
        val v = r.findViewById<View>(tag) ?: continue
        val id = v.getTag(com.facebook.react.R.id.react_test_id) as? String
        out.put(JSONObject().put("tag", tag).apply { if (!id.isNullOrEmpty()) put("testID", id) }.put("offset", JSONObject().put("x", Math.round(v.scrollX / density * 10) / 10.0).put("y", Math.round(v.scrollY / density * 10) / 10.0)))
      }
    }
    return out
  }

  fun run(done: (JSONObject) -> Unit) {
    val choreographer = Choreographer.getInstance()
    val start = SystemClock.uptimeMillis()
    val atRelease = offsets()
    var last = fingerprint()
    var quietSince = start
    lateinit var cb: Choreographer.FrameCallback
    cb = Choreographer.FrameCallback {
      val now = SystemClock.uptimeMillis()
      val fp = try { fingerprint() } catch (_: Throwable) { last }
      if (fp != last) { last = fp; quietSince = now }
      val still = now - quietSince >= quietMs
      if (still || now - start >= maxMs) {
        done(JSONObject().put("still", still).put("ms", now - start).put("scrollAtRelease", atRelease).put("scrollAfter", offsets()))
      } else {
        choreographer.postFrameCallback(cb)
      }
    }
    choreographer.postFrameCallback(cb)
  }
}

