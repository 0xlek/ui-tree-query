package expo.modules.uitreequery

import android.graphics.RectF
import android.os.Handler
import android.os.Looper
import android.view.View
import android.view.ViewGroup
import com.facebook.react.uimanager.BackgroundStyleApplicator
import com.facebook.react.uimanager.style.BorderRadiusProp
import org.json.JSONArray
import java.lang.ref.WeakReference

/**
 * Reads what is on screen for the views a trace recording watches, once per vsync: the view's
 * applied transform (translation, scale, rotation, pivot), alpha, transformed screen frame and,
 * when asked, background colour and radius. Views are resolved by testID only when the watch set
 * changes, or every 30 frames while a pattern has no view yet. The per-frame work is a few field
 * reads per watched view into a reused array; C++ stores a sample only when a value changed.
 * Main thread only.
 */
object TraceSampler {
  private class Entry(val index: Int, view: View, val props: Int) {
    val view = WeakReference(view)
    val identity = System.identityHashCode(view)
    var skip = 1  // a new or recycled view's first frame may still show its old values
    var gone = false
    var tween = false  // a legacy View Animation runs on it or an ancestor (invisible to the sampler)
  }

  // Field indices: keep in sync with SampleField in cpp/Trace.hpp.
  private const val X = 0; private const val Y = 1; private const val W = 2; private const val H = 3
  private const val OPACITY = 4; private const val TX = 5; private const val TY = 6; private const val SX = 7
  private const val SY = 8; private const val ROT = 9; private const val OX = 10; private const val OY = 11
  private const val BG_R = 12; private const val BG_G = 13; private const val BG_B = 14; private const val BG_A = 15
  private const val RADIUS = 16; private const val HIDDEN = 17
  private const val SHADOW_OPACITY = 18; private const val SHADOW_RADIUS = 19; private const val ELEVATION = 20

  private const val P_FRAME = 1; private const val P_OPACITY = 2; private const val P_TRANSFORM = 4
  private const val P_BACKGROUND = 8; private const val P_RADIUS = 16; private const val P_SHADOW = 32

  private val main = Handler(Looper.getMainLooper())
  private var entries: List<Entry> = emptyList()
  private var version = 0
  private var patternCount = 0
  private var framesSinceResolve = 0
  private val values = DoubleArray(21)
  // Set by a global layout pass while recording (views mounted, moved, re-laid out): re-resolve soon.
  private var dirty = false
  private val listening = java.util.WeakHashMap<View, Boolean>()
  private val layoutListener = android.view.ViewTreeObserver.OnGlobalLayoutListener { dirty = true }
  private val rect = RectF()
  private val loc = IntArray(2)

  fun install() {
    main.post { UiTreeQueryCore.traceSetMainThread() }
  }

  fun wake() {
    main.post { FpsMeter.ensureFrameSource() }
  }

  /** From the Choreographer frame callback, only while a recording runs. */
  fun tick() {
    val start = System.nanoTime()
    try {
      tickInner()
    } finally {
      UiTreeQueryCore.traceSamplerCost((System.nanoTime() - start).toDouble())
    }
  }

  private fun tickInner() {
    val v = UiTreeQueryCore.traceWatchVersion()
    framesSinceResolve++
    val activity = FpsMeter.activityProvider()
    // Watch every window's layout (a Modal is its own window): views mounting there re-resolve too.
    activity?.let { act ->
      for (root in NativeTree.rootViews(act)) {
        if (!listening.containsKey(root)) {
          root.viewTreeObserver.addOnGlobalLayoutListener(layoutListener)
          listening[root] = true
        }
      }
    }
    if (v != version || (dirty && framesSinceResolve >= 3) || (entries.size < patternCount && framesSinceResolve >= 30)) {
      // A new watch set (a recording started): views of earlier recordings did not unmount.
      if (v != version) entries = emptyList()
      version = v
      dirty = false
      resolve()
    }
    if (entries.isEmpty() || activity == null) return
    val d = activity.resources.displayMetrics.density.takeIf { it > 0f } ?: 1f
    for (e in entries) {
      val view = e.view.get()
      if (view == null || !view.isAttachedToWindow) {
        if (!e.gone) {
          e.gone = true
          UiTreeQueryCore.traceUnmounted(e.index)
          dirty = true
        }
        continue
      }
      if (e.skip > 0) {
        e.skip--
        continue
      }
      // A legacy View Animation (some screen transitions) moves pixels without changing the view's
      // matrix or position, so the sampler cannot see it: say when one runs, instead of reporting
      // still values as if nothing moved.
      val tween = tweenRunning(view)
      if (tween != e.tween) {
        e.tween = tween
        UiTreeQueryCore.traceNativeEvent(e.index, "viewAnimation", "{\"running\":$tween}")
      }
      sample(e, view, d)
    }
  }

  private fun tweenRunning(view: View): Boolean {
    var v: View? = view
    while (v != null) {
      val a = v.animation
      if (a != null && a.hasStarted() && !a.hasEnded()) return true
      v = v.parent as? View
    }
    return false
  }

  private fun resolve() {
    framesSinceResolve = 0
    val patterns = JSONArray(UiTreeQueryCore.tracePatternsJson())
    patternCount = patterns.length()
    val found = ArrayList<Entry>()
    if (patternCount > 0) {
      val activity = FpsMeter.activityProvider() ?: return
      val dm = activity.resources.displayMetrics
      UiTreeQueryCore.traceSetScreen(dm.widthPixels / dm.density.toDouble(), dm.heightPixels / dm.density.toDouble())
      UiTreeQueryCore.traceSetPixel(1.0 / dm.density.coerceAtLeast(1f))
      // Every window: a watched view inside an RN Modal (its own dialog window) resolves too.
      for (root in NativeTree.rootViews(activity)) walk(root, found)
    }
    // Same view as before keeps its state; a new or recycled view for an index is reported as mounted;
    // indexes no longer found are unmounted.
    val previous = HashMap<Int, Entry>()
    for (e in entries) if (!previous.containsKey(e.index)) previous[e.index] = e
    for (e in found) {
      val old = previous[e.index]
      if (old != null && old.identity == e.identity && !old.gone) e.skip = old.skip
      else UiTreeQueryCore.traceMounted(e.index)
    }
    val now = found.map { it.index }.toSet()
    for ((index, old) in previous) if (index !in now && !old.gone) UiTreeQueryCore.traceUnmounted(index)
    entries = found
  }

  private fun walk(v: View, out: MutableList<Entry>) {
    (v.getTag(com.facebook.react.R.id.react_test_id) as? String)?.takeIf { it.isNotEmpty() }?.let { id ->
      val r = UiTreeQueryCore.traceResolve(id)
      if (r >= 0) out.add(Entry((r and 0xffffffffL).toInt(), v, (r ushr 32).toInt()))
    }
    // Real children only: a Modal host view reports its dialog's views as its own.
    if (v is ViewGroup) for (i in 0 until v.childCount) v.getChildAt(i)?.takeIf { it.parent === v }?.let { walk(it, out) }
  }

  private fun sample(e: Entry, v: View, d: Float) {
    values.fill(Double.NaN)
    if (e.props and P_FRAME != 0) {
      // The view's transformed bounds in its parent, offset by the parent's position on screen.
      rect.set(0f, 0f, v.width.toFloat(), v.height.toFloat())
      NativeTree.drawMatrix(v).mapRect(rect)
      val parent = v.parent as? View
      if (parent != null) parent.getLocationOnScreen(loc) else { loc[0] = 0; loc[1] = 0 }
      val ox = loc[0] + v.left - (parent?.scrollX ?: 0)
      val oy = loc[1] + v.top - (parent?.scrollY ?: 0)
      values[X] = (rect.left + ox) / d.toDouble()
      values[Y] = (rect.top + oy) / d.toDouble()
      values[W] = rect.width() / d.toDouble()
      values[H] = rect.height() / d.toDouble()
    }
    if (e.props and P_OPACITY != 0) values[OPACITY] = v.alpha.toDouble()
    if (e.props and P_TRANSFORM != 0) {
      values[TX] = v.translationX / d.toDouble()
      values[TY] = v.translationY / d.toDouble()
      values[SX] = v.scaleX.toDouble()
      values[SY] = v.scaleY.toDouble()
      values[ROT] = v.rotation.toDouble()
      values[OX] = v.pivotX / d.toDouble()
      values[OY] = v.pivotY / d.toDouble()
    }
    if (e.props and P_BACKGROUND != 0) {
      BackgroundStyleApplicator.getBackgroundColor(v)?.let { c ->
        values[BG_R] = ((c shr 16) and 0xff).toDouble()
        values[BG_G] = ((c shr 8) and 0xff).toDouble()
        values[BG_B] = (c and 0xff).toDouble()
        values[BG_A] = ((c ushr 24) and 0xff) / 255.0
      }
    }
    if (e.props and P_RADIUS != 0) {
      val reference = minOf(v.width, v.height) / d
      BackgroundStyleApplicator.getBorderRadius(v, BorderRadiusProp.BORDER_RADIUS)?.resolve(reference)?.let {
        values[RADIUS] = minOf(it, reference / 2f).toDouble()
      }
    }
    if (e.props and P_SHADOW != 0) values[ELEVATION] = v.elevation / d.toDouble()
    values[HIDDEN] = if (v.visibility != View.VISIBLE || !v.isAttachedToWindow) 1.0 else 0.0
    UiTreeQueryCore.traceSample(e.index, values)
  }
}
