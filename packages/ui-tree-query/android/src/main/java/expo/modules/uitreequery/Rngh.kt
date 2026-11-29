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
          out.put(JSONObject().put("kind", kind).put("tag", tag).put("enabled", call(h, "isEnabled") != false)
            .put("continuous", kind != "button" && call(h, "isContinuous") == true))
        }
      }
    }
    // A native control React Native does not model itself.
    if (out.length() == 0 && v.isEnabled) {
      val cls = v.javaClass.name
      val ours = cls.startsWith("com.facebook.react.") || cls.startsWith("com.swmansion.") || cls.startsWith("expo.modules.")
      val control = v is android.widget.CompoundButton || v is android.widget.SeekBar || v is android.webkit.WebView ||
        (v.hasOnClickListeners() && v !is android.view.ViewGroup)
      if (control && !ours && v !is android.widget.EditText) {
        out.put(JSONObject().put("kind", "control").put("tag", 0).put("enabled", true).put("continuous", v is android.widget.SeekBar).put("class", cls))
      }
    }
    return if (out.length() > 0) out else null
  }
}
