package expo.modules.uitreequery

import android.app.Activity
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Rect
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.Base64
import android.view.PixelCopy
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone
import kotlin.math.roundToInt

/**
 * Captures the activity window as shown on screen. PixelCopy reads the composited surface, so
 * hardware-rendered content (images, video, maps) is included; older devices fall back to View.draw.
 * Started right after the native snapshot on the main thread, so pixels and geometry match.
 */
object Screenshot {
  class Options(raw: JSONObject?) {
    val scale: Float = raw?.optDouble("scale", 1.0)?.takeIf { it.isFinite() }?.coerceIn(0.1, 4.0)?.toFloat() ?: 1f
    val quality: Int = ((raw?.optDouble("quality", 0.7)?.takeIf { it.isFinite() } ?: 0.7).coerceIn(0.1, 1.0) * 100).toInt()
    val png: Boolean = raw?.optString("format") == "png"
  }

  fun capture(activity: Activity?, options: Options, done: (JSONObject) -> Unit) {
    val main = Handler(Looper.getMainLooper())
    val finish: (JSONObject) -> Unit = { r -> main.post { done(r) } }
    if (activity == null) return finish(JSONObject().put("error", "no activity"))
    try {
      val dm = activity.resources.displayMetrics
      val density = if (dm.density.isFinite() && dm.density > 0f) dm.density else 1f
      val decor = activity.window.decorView
      if (decor.width <= 0 || decor.height <= 0) return finish(JSONObject().put("error", "window is not laid out"))
      val ratio = options.scale / density
      val w = (dm.widthPixels * ratio).roundToInt().coerceIn(1, 8192)
      val h = (dm.heightPixels * ratio).roundToInt().coerceIn(1, 8192)
      val screen = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
      Canvas(screen).drawColor(Color.BLACK)
      // Every window of the app in stacking order (the activity's, then dialogs such as a React Native
      // Modal), each copied from its own surface and drawn where it is on screen, as the user sees it.
      val roots = NativeTree.rootViews(activity).filter { it.isShown && it.width > 0 && it.height > 0 }
        .ifEmpty { listOf(decor) }
      fun copy(i: Int) {
        if (i >= roots.size) return finish(encode(screen, options, dm.widthPixels / density, dm.heightPixels / density))
        val root = roots[i]
        val loc = IntArray(2).also { root.getLocationOnScreen(it) }
        val target = Rect((loc[0] * ratio).roundToInt(), (loc[1] * ratio).roundToInt(), ((loc[0] + root.width) * ratio).roundToInt(), ((loc[1] + root.height) * ratio).roundToInt())
        val bitmap = Bitmap.createBitmap(target.width().coerceAtLeast(1), target.height().coerceAtLeast(1), Bitmap.Config.ARGB_8888)
        val compose: () -> Unit = {
          Canvas(screen).drawBitmap(bitmap, null, target, null)
          bitmap.recycle()
          copy(i + 1)
        }
        val window = if (root === decor) activity.window else windowOf(root)
        if (Build.VERSION.SDK_INT >= 26 && window != null) {
          PixelCopy.request(window, bitmap, { result ->
            if (result == PixelCopy.SUCCESS) compose() else drawFallback(root, bitmap, ratio, compose)
          }, main)
        } else {
          drawFallback(root, bitmap, ratio, compose)
        }
      }
      copy(0)
    } catch (t: Throwable) {
      finish(JSONObject().put("error", "screenshot failed: ${t.message ?: t.javaClass.simpleName}"))
    }
  }

  /** The Window a dialog's root view (its DecorView) belongs to. */
  private fun windowOf(root: android.view.View): android.view.Window? = try {
    var cls: Class<*>? = root.javaClass
    var found: android.view.Window? = null
    while (cls != null && found == null) {
      found = try {
        cls.getDeclaredField("mWindow").apply { isAccessible = true }.get(root) as? android.view.Window
      } catch (_: NoSuchFieldException) {
        null
      }
      cls = cls.superclass
    }
    found
  } catch (_: Throwable) {
    null
  }

  private fun drawFallback(decor: android.view.View, into: Bitmap, ratio: Float, then: () -> Unit) {
    try {
      val canvas = Canvas(into)
      canvas.scale(ratio, ratio)
      decor.draw(canvas)
    } catch (_: Throwable) {
      // Hardware bitmaps cannot be drawn in software; keep whatever was drawn.
    }
    then()
  }

  private fun encode(bitmap: Bitmap, options: Options, widthDp: Float, heightDp: Float): JSONObject {
    val out = ByteArrayOutputStream()
    bitmap.compress(if (options.png) Bitmap.CompressFormat.PNG else Bitmap.CompressFormat.JPEG, options.quality, out)
    val iso = SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", Locale.US).apply { timeZone = TimeZone.getTimeZone("UTC") }
    val result = JSONObject()
      .put("format", if (options.png) "png" else "jpeg")
      .put("image", Base64.encodeToString(out.toByteArray(), Base64.NO_WRAP))
      .put("w", Math.round(widthDp * 10) / 10.0)
      .put("h", Math.round(heightDp * 10) / 10.0)
      .put("scale", options.scale.toDouble())
      .put("pixelWidth", bitmap.width)
      .put("pixelHeight", bitmap.height)
      .put("takenAt", iso.format(Date()))
    bitmap.recycle()
    return result
  }
}
