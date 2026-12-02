package expo.modules.uitreequery

import android.view.View
import org.json.JSONArray
import org.json.JSONObject

/**
 * What react-native-gesture-handler (and native controls) attach to a view: React Native's touch
 * model does not see them. RNGH keeps its handlers in registries keyed by view id (read by reflection;
 * absent when RNGH is not installed). Entries as on iOS: kind, tag, enabled, continuous.
 */
object Rngh {
  private val registries: (() -> Map<*, *>)? = try {
    val c = Class.forName("com.swmansion.gesturehandler.react.RNGestureHandlerModule")
    val companion = c.getField("Companion").get(null)
    val m = companion.javaClass.getMethod("getRegistries")
    ({ m.invoke(companion) as Map<*, *> })
  } catch (_: Throwable) {
    null
  }
  private val forTag by lazy {
    try {
      Class.forName("com.swmansion.gesturehandler.react.RNGestureHandlerRegistry").getMethod("getHandlersForViewWithTag", Int::class.javaPrimitiveType)
    } catch (_: Throwable) {
      null
    }
  }
  private val methods = HashMap<Pair<Class<*>, String>, java.lang.reflect.Method?>()
  private fun call(o: Any, name: String): Any? {
    val m = methods.getOrPut(o.javaClass to name) { try { o.javaClass.getMethod(name) } catch (_: Throwable) { null } } ?: return null
    return try { m.invoke(o) } catch (_: Throwable) { null }
  }

  /**
   * A pan's activation: it starts only past activeOffset and fails past failOffset (dp from the
   * touch-down point). Unset ones hold Float.MAX_VALUE / Float.MIN_VALUE and are left out.
   */
  private fun panOffsets(h: Any): JSONObject? {
    val d = android.content.res.Resources.getSystem().displayMetrics.density.takeIf { it > 0f } ?: 1f
    val out = JSONObject()
    for (k in listOf("activeOffsetXStart", "activeOffsetXEnd", "activeOffsetYStart", "activeOffsetYEnd",
                     "failOffsetXStart", "failOffsetXEnd", "failOffsetYStart", "failOffsetYEnd")) {
      val f = try { h.javaClass.getDeclaredField(k).apply { isAccessible = true } } catch (_: Throwable) { null } ?: continue
      val v = (try { f.get(h) } catch (_: Throwable) { null } as? Float) ?: continue
      if (v == Float.MAX_VALUE || v == Float.MIN_VALUE || !v.isFinite()) continue
      out.put(k, Math.round(v / d * 100) / 100.0)
    }
    return if (out.length() > 0) out else null
  }

  private val hitSlopField by lazy {
    try {
      Class.forName("com.swmansion.gesturehandler.core.GestureHandler").getDeclaredField("hitSlop").apply { isAccessible = true }
    } catch (_: Throwable) {
      null
    }
  }

  /**
   * Where a handler takes touches, relative to its view (dp): left, top, right, bottom widen it
   * (negative shrinks it), width / height fix its size. Unset edges (NaN) are left out.
   */
  private fun hitSlop(h: Any): JSONObject? {
    val a = (try { hitSlopField?.get(h) } catch (_: Throwable) { null } as? FloatArray) ?: return null
    if (a.size < 6) return null
    val d = android.content.res.Resources.getSystem().displayMetrics.density.takeIf { it > 0f } ?: 1f
    val out = JSONObject()
    for ((i, k) in listOf("left", "top", "right", "bottom", "width", "height").withIndex()) {
      if (a[i].isFinite()) out.put(k, Math.round(a[i] / d * 100) / 100.0)
    }
    return if (out.length() > 0) out else null
  }

  /** Gesture Handler handlers attached to a view, each with its kind (for watching their state). */
  fun handlers(v: View): List<Pair<Any, String>> {
    val regs = registries?.invoke() ?: return emptyList()
    val get = forTag ?: return emptyList()
    if (v.id <= 0) return emptyList()
    val out = ArrayList<Pair<Any, String>>()
    for (reg in regs.values) {
      val list = (reg?.let { try { get.invoke(it, v.id) } catch (_: Throwable) { null } } as? List<*>) ?: continue
      for (h in synchronized(list) { ArrayList(list) }) {
        h ?: continue
        if ((call(h, "getTag") as? Int ?: 0) <= 0) continue
        out.add(h to h.javaClass.simpleName.removeSuffix("GestureHandler").replaceFirstChar { it.lowercase() })
      }
    }
    return out
  }

  /**
   * A handler's state by name: began (touched, not yet recognised), active, ended, failed or
   * cancelled (null while undetermined).
   */
  fun stateName(h: Any): String? = when (call(h, "getState") as? Int) {
    2 -> "began"
    4 -> "active"
    5 -> "ended"
    1 -> "failed"
    3 -> "cancelled"
    else -> null
  }

  fun gestures(v: View): JSONArray? {
    val out = JSONArray()
    val regs = registries?.invoke()
    val get = forTag
    if (regs != null && get != null && v.id > 0) {
      for (reg in regs.values) {
        val list = (reg?.let { try { get.invoke(it, v.id) } catch (_: Throwable) { null } } as? List<*>) ?: continue
        val copy = synchronized(list) { ArrayList(list) }
        for (h in copy) {
          h ?: continue
          val tag = call(h, "getTag") as? Int ?: continue
          if (tag <= 0) continue  // RNGH's own root handler
          val n = h.javaClass.simpleName
          val kind = when {
            v.javaClass.simpleName == "ButtonViewGroup" && n.startsWith("NativeView") -> "button"
            n.startsWith("Tap") -> "tap"
            n.startsWith("Pan") -> "pan"
            n.startsWith("LongPress") -> "longPress"
            n.startsWith("Fling") -> "fling"
            n.startsWith("Pinch") -> "pinch"
            n.startsWith("Rotation") -> "rotation"
            n.startsWith("Hover") -> continue
            n.startsWith("NativeView") -> "native"
            else -> "manual"
          }
          val entry = JSONObject().put("kind", kind).put("tag", tag).put("enabled", call(h, "isEnabled") != false)
            .put("continuous", kind != "button" && call(h, "isContinuous") == true)
          if (kind == "pan") panOffsets(h)?.let { entry.put("offsets", it) }
          hitSlop(h)?.let { entry.put("hitSlop", it) }
          out.put(entry)
        }
      }
    }
    // A native control React Native does not model itself.
    if (out.length() == 0 && v.isEnabled) {
      val cls = v.javaClass.name
      val ours = cls.startsWith("com.facebook.react.") || cls.startsWith("com.swmansion.gesturehandler.") || cls.startsWith("com.swmansion.reanimated.") ||
        cls.startsWith("com.swmansion.rnscreens.") || cls.startsWith("expo.modules.")
      val control = v is android.widget.CompoundButton || v is android.widget.SeekBar || v is android.webkit.WebView ||
        (v.hasOnClickListeners() && v !is android.view.ViewGroup)
      if (control && !ours && v !is android.widget.EditText) {
        out.put(JSONObject().put("kind", "control").put("tag", 0).put("enabled", true).put("continuous", v is android.widget.SeekBar).put("class", cls))
      } else if (!ours && v is android.view.ViewGroup && !cls.startsWith("android.") && !cls.startsWith("androidx.") && interceptsTouches(v.javaClass)) {
        // A library container that takes touches itself (a bottom sheet's host: its scrim taps and
        // drags), before its children: what is under it gets none of them.
        out.put(JSONObject().put("kind", "intercept").put("tag", 0).put("enabled", true).put("continuous", true).put("class", cls))
      }
    }
    return if (out.length() > 0) out else null
  }

  private val interceptCache = HashMap<Class<*>, Boolean>()
  private fun interceptsTouches(cls: Class<*>): Boolean = interceptCache.getOrPut(cls) {
    generateSequence(cls) { it.superclass }.takeWhile { it != android.view.ViewGroup::class.java && !it.name.startsWith("android.") }
      .any { c -> try { c.getDeclaredMethod("onInterceptTouchEvent", android.view.MotionEvent::class.java); true } catch (_: Throwable) { false } }
  }
}
