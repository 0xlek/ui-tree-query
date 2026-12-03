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
  class Options(raw: JSONObject?, density: Float = 1f) {
    /** A region of the screen (dp): the capture is cropped to it, as the user sees it. */
    val rect: android.graphics.RectF? = raw?.optJSONObject("rect")?.let { r ->
      val v = listOf("x", "y", "w", "h").map { r.optDouble(it, Double.NaN) }
      if (v.all { it.isFinite() } && v[2] > 0 && v[3] > 0) android.graphics.RectF(v[0].toFloat(), v[1].toFloat(), (v[0] + v[2]).toFloat(), (v[1] + v[3]).toFloat()) else null
    }
    /** One native view, drawn alone: its own pixels, transparent around (always PNG). */
    val tag: Int? = raw?.optInt("tag", 0)?.takeIf { it > 0 }
    // A node's picture defaults to the screen's own resolution: every drawn pixel.
    val scale: Float = raw?.optDouble("scale", Double.NaN)?.takeIf { it.isFinite() }?.coerceIn(0.1, 4.0)?.toFloat()
      ?: if (rect != null || tag != null) density.coerceIn(0.1f, 4f) else 1f
    val quality: Int = ((raw?.optDouble("quality", 0.7)?.takeIf { it.isFinite() } ?: 0.7).coerceIn(0.1, 1.0) * 100).toInt()
    val png: Boolean = raw?.optString("format") == "png" || tag != null
  }

  fun density(activity: Activity?): Float =
    activity?.resources?.displayMetrics?.density?.takeIf { it.isFinite() && it > 0f } ?: 1f

  fun capture(activity: Activity?, options: Options, done: (JSONObject) -> Unit) {
    val main = Handler(Looper.getMainLooper())
    val finish: (JSONObject) -> Unit = { r -> main.post { done(r) } }
    if (activity == null) return finish(JSONObject().put("error", "no activity"))
    options.tag?.let { tag ->
      val out = try {
        alone(activity, tag, options)
      } catch (t: Throwable) {
        JSONObject().put("error", "drawing view $tag failed: ${t.message ?: t.javaClass.simpleName}")
      }
      return finish(out)
    }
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
        if (i >= roots.size) {
          val r = options.rect ?: return finish(encode(screen, options, dm.widthPixels / density, dm.heightPixels / density))
          // Cropped to the asked region, as far as it is on screen.
          val sw = dm.widthPixels / density
          val sh = dm.heightPixels / density
          val region = android.graphics.RectF(r)
          if (!region.intersect(0f, 0f, sw, sh) || region.width() <= 0f || region.height() <= 0f) {
            screen.recycle()
            return finish(JSONObject().put("error", "the region is not on screen"))
          }
          // Whole pixels, at least one, inside the bitmap (a hairline is still pictured).
          val sx = screen.width / sw
          val sy = screen.height / sh
          // A frame on a pixel boundary (to rounding) stays on it, rather than growing by a pixel.
          val left = Math.floor(region.left * sx + 0.01).toInt().coerceIn(0, screen.width - 1)
          val top = Math.floor(region.top * sy + 0.01).toInt().coerceIn(0, screen.height - 1)
          val right = Math.ceil(region.right * sx - 0.01).toInt().coerceIn(left + 1, screen.width)
          val bottom = Math.ceil(region.bottom * sy - 0.01).toInt().coerceIn(top + 1, screen.height)
          return try {
            val crop = Bitmap.createBitmap(screen, left, top, right - left, bottom - top)
            if (crop !== screen) screen.recycle()
            val out = encode(crop, options, (right - left) / sx, (bottom - top) / sy)
            out.put("rect", JSONObject().put("x", r1(left / sx)).put("y", r1(top / sy)).put("w", r1((right - left) / sx)).put("h", r1((bottom - top) / sy)))
            out.put("screen", JSONObject().put("w", r1(sw)).put("h", r1(sh)))
            finish(out)
          } catch (t: Throwable) {
            if (!screen.isRecycled) screen.recycle()
            finish(JSONObject().put("error", "cropping failed: ${t.message ?: t.javaClass.simpleName}"))
          }
        }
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

  private fun r1(v: Float): Double = Math.round(v * 10) / 10.0

  /**
   * The view with this React tag (its id) drawn by itself at its own size: its transform and what is
   * over it are left out, transparent where it draws nothing. Recorded into a Picture and rendered by
   * the hardware renderer (Android 9+), so hardware bitmaps (images) are drawn too.
   */
  private fun alone(activity: Activity, tag: Int, options: Options): JSONObject {
    // React's own view with this id: other views can use small ids too (View.generateViewId).
    fun find(v: android.view.View): android.view.View? {
      if (v.id == tag && NativeTree.isReactView(v)) return v
      if (v is android.view.ViewGroup) for (i in 0 until v.childCount) find(v.getChildAt(i))?.let { return it }
      return null
    }
    val view = NativeTree.rootViews(activity).firstNotNullOfOrNull { find(it) }
      ?: return JSONObject().put("error", "no native view with tag $tag on screen")
    val density = density(activity)
    val ratio = options.scale / density
    val w = (view.width * ratio).roundToInt()
    val h = (view.height * ratio).roundToInt()
    if (w < 1 || h < 1 || w > 8192 || h > 8192) return JSONObject().put("error", "view size ${view.width}x${view.height}px at scale ${options.scale} cannot be drawn")
    // View.draw expects the canvas at the view's scroll offset (a scrolled scroll view draws its content there).
    val prepare: (Canvas) -> Unit = { c ->
      c.scale(ratio, ratio)
      c.translate(-view.scrollX.toFloat(), -view.scrollY.toFloat())
      view.draw(c)
    }
    val bitmap = try {
      if (Build.VERSION.SDK_INT < 28) throw UnsupportedOperationException()
      val picture = android.graphics.Picture()
      prepare(picture.beginRecording(w, h))
      picture.endRecording()
      val hw = Bitmap.createBitmap(picture, w, h, Bitmap.Config.ARGB_8888)
      if (hw.config == Bitmap.Config.HARDWARE) hw.copy(Bitmap.Config.ARGB_8888, false).also { hw.recycle() } else hw
    } catch (_: Throwable) {
      // Software drawing: fails on hardware bitmaps (images) on some Android versions.
      try {
        Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888).also { prepare(Canvas(it)) }
      } catch (t: Throwable) {
        return JSONObject().put("error", "drawing view $tag by itself failed (${t.message ?: t.javaClass.simpleName}): the seen picture (without --alone) shows it")
      }
    }
    return try {
      encode(bitmap, options, view.width / density, view.height / density).put("alone", true).put("tag", tag)
    } catch (t: Throwable) {
      JSONObject().put("error", "encoding failed: ${t.message ?: t.javaClass.simpleName}")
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
