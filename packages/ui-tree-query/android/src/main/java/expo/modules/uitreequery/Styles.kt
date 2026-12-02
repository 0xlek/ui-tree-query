package expo.modules.uitreequery

import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.LayerDrawable
import android.os.Build
import android.text.Spanned
import android.text.TextPaint
import android.text.style.CharacterStyle
import android.text.style.LineHeightSpan
import android.view.View
import android.widget.EditText
import android.widget.TextView
import com.facebook.react.uimanager.BackgroundStyleApplicator
import com.facebook.react.uimanager.style.BorderRadiusProp
import com.facebook.react.uimanager.style.LogicalEdge
import org.json.JSONArray
import org.json.JSONObject

/**
 * Styles as rendered, read from React Native's background drawables and from the paint Android draws
 * text with, not from what React declared. Same schema as ios/Styles.swift:
 *   backgroundColor, opacity, effectiveOpacity, borderWidths{top,right,bottom,left}, borderColors{...},
 *   radii{topLeft,topRight,bottomRight,bottomLeft}, borderStyle, elevation, shadowColor,
 *   boxShadows[{color,offsetX,offsetY,blurRadius,spread}], gradient, text{...}. Colors are #RRGGBBAA,
 *   lengths in dp.
 */
object Styles {
  private fun hex(argb: Int) = String.format("#%08X", (argb shl 8) or (argb ushr 24))

  private fun r1(v: Float): Double = if (v.isFinite()) Math.round(v.toDouble() * 100) / 100.0 else 0.0

  fun rendered(v: View, effectiveOpacity: Float, d: Float, origin: FloatArray? = null): JSONObject {
    val out = JSONObject()
    if (v.alpha < 1f) out.put("opacity", r1(v.alpha))
    if (effectiveOpacity < 1f) out.put("effectiveOpacity", r1(effectiveOpacity))
    try { reactBackground(v, d, out) } catch (_: Throwable) {}
    if (!out.has("backgroundColor")) plainBackground(v.background)?.let { out.put("backgroundColor", it) }
    if (v.elevation > 0f) out.put("elevation", r1(v.elevation / d))
    if (Build.VERSION.SDK_INT >= 28 && v.elevation > 0f) out.put("shadowColor", hex(v.outlineSpotShadowColor))
    try { text(v, d) } catch (_: Throwable) { null }?.let { out.put("text", it) }
    // React Native keeps the applied blend mode and filter in view tags.
    (v.getTag(com.facebook.react.R.id.mix_blend_mode))?.let { mode ->
      out.put("blendMode", mode.toString().lowercase().replace('_', '-'))
    }
    (v.getTag(com.facebook.react.R.id.filter))?.let { f ->
      val list = try { (f as? com.facebook.react.bridge.ReadableArray)?.toArrayList() } catch (_: Throwable) { null }
      out.put("filters", if (list != null) JSONArray(list.map { JSONObject.wrap(it) }) else JSONArray().put(f.toString().take(200)))
    }
    try { svg(v, d) } catch (_: Throwable) { null }?.let { out.put("svg", it) }
    if (Build.VERSION.SDK_INT >= 31 && v.javaClass.simpleName.contains("Blur", ignoreCase = true)) {
      out.put("effect", JSONObject().put("kind", "blur").put("view", v.javaClass.simpleName))
    }
    return out
  }

  /** Background, per-side borders, per-corner radii and box shadows via React Native's own accessors. */
  private fun reactBackground(v: View, d: Float, out: JSONObject) {
    BackgroundStyleApplicator.getBackgroundColor(v)?.let { if (it ushr 24 != 0) out.put("backgroundColor", hex(it)) }
    val edges = listOf("top" to LogicalEdge.TOP, "right" to LogicalEdge.RIGHT, "bottom" to LogicalEdge.BOTTOM, "left" to LogicalEdge.LEFT)
    val widths = JSONObject()
    val colors = JSONObject()
    val resolved = resolvedBorderColors(v)
    for ((name, edge) in edges) {
      val w = BackgroundStyleApplicator.getBorderWidth(v, edge) ?: BackgroundStyleApplicator.getBorderWidth(v, LogicalEdge.ALL)
      if (w != null && w > 0f) widths.put(name, r1(w))
      // getBorderColor(edge) ignores the shorthand and returns black for an unset edge; use the
      // colors the border drawable actually resolves when they can be read.
      val c = resolved?.get(name) ?: BackgroundStyleApplicator.getBorderColor(v, edge)
      if (c != null) colors.put(name, hex(c))
    }
    if (widths.length() > 0) {
      out.put("borderWidths", widths)
      if (colors.length() > 0) out.put("borderColors", colors)
      BackgroundStyleApplicator.getBorderStyle(v)?.let { out.put("borderStyle", it.name.lowercase()) }
    }
    val wDp = v.width / d
    val hDp = v.height / d
    val reference = minOf(wDp, hDp)
    val corners = listOf(
      "topLeft" to BorderRadiusProp.BORDER_TOP_LEFT_RADIUS, "topRight" to BorderRadiusProp.BORDER_TOP_RIGHT_RADIUS,
      "bottomRight" to BorderRadiusProp.BORDER_BOTTOM_RIGHT_RADIUS, "bottomLeft" to BorderRadiusProp.BORDER_BOTTOM_LEFT_RADIUS,
    )
    val radii = JSONObject()
    for ((name, prop) in corners) {
      val r = (BackgroundStyleApplicator.getBorderRadius(v, prop) ?: BackgroundStyleApplicator.getBorderRadius(v, BorderRadiusProp.BORDER_RADIUS))?.resolve(reference)
      // Like CSS and RN's drawing, a radius cannot exceed half the shorter side.
      if (r != null && r > 0f) radii.put(name, r1(minOf(r, reference / 2f)))
    }
    if (radii.length() > 0) {
      for ((name, _) in corners) if (!radii.has(name)) radii.put(name, 0.0)
      out.put("radii", radii)
    }
    boxShadows(v.background, d)?.let { out.put("boxShadows", it) }
  }

  /**
   * Physical edge colors as React Native's BorderColors.resolve computes them for left-to-right
   * layouts (its classes are internal, so the edge array is read by field name).
   */
  private fun resolvedBorderColors(v: View): Map<String, Int>? {
    val border = field(v.background ?: return null, "border") ?: return null
    val holder = field(border, "borderColors") ?: return null
    val edges = (holder as? Array<*>) ?: (field(holder, "edgeColors") as? Array<*>) ?: return null
    fun c(vararg e: LogicalEdge): Int = e.firstNotNullOfOrNull { edges.getOrNull(it.ordinal) as? Int } ?: android.graphics.Color.BLACK
    return mapOf(
      "left" to c(LogicalEdge.START, LogicalEdge.LEFT, LogicalEdge.HORIZONTAL, LogicalEdge.ALL),
      "top" to c(LogicalEdge.BLOCK_START, LogicalEdge.TOP, LogicalEdge.BLOCK, LogicalEdge.VERTICAL, LogicalEdge.ALL),
      "right" to c(LogicalEdge.END, LogicalEdge.RIGHT, LogicalEdge.HORIZONTAL, LogicalEdge.ALL),
      "bottom" to c(LogicalEdge.BLOCK_END, LogicalEdge.BOTTOM, LogicalEdge.BLOCK, LogicalEdge.VERTICAL, LogicalEdge.ALL),
    )
  }

  /** RN's outset box shadows are internal drawables; their fields are read by name, best effort. */
  private fun boxShadows(bg: Drawable?, d: Float): JSONArray? {
    val layers = bg as? LayerDrawable ?: return null
    val list = JSONArray()
    for (i in 0 until layers.numberOfLayers) {
      val layer = layers.getDrawable(i) ?: continue
      if (!layer.javaClass.simpleName.contains("BoxShadow")) continue
      val read = { name: String -> try { layer.javaClass.getDeclaredField(name).apply { isAccessible = true }.get(layer) } catch (_: Throwable) { null } }
      val s = JSONObject().put("inset", layer.javaClass.simpleName.startsWith("Inset"))
      (read("shadowColor") as? Int)?.let { s.put("color", hex(it)) }
      for (k in listOf("offsetX", "offsetY", "blurRadius", "spread")) (read(k) as? Float)?.let { s.put(k, r1(it)) }
      list.put(s)
    }
    return if (list.length() > 0) list else null
  }

  private fun field(o: Any, name: String): Any? {
    var c: Class<*>? = o.javaClass
    while (c != null && c != Any::class.java) {
      try { return c.getDeclaredField(name).apply { isAccessible = true }.get(o) } catch (_: NoSuchFieldException) {}
      c = c.superclass
    }
    return null
  }

  /** react-native-svg brush array: [0, argb] solid, [1, "id"] reference, [2] currentColor. */
  private fun brush(b: Any?): Any? {
    val list = try { (b as? com.facebook.react.bridge.ReadableArray)?.toArrayList() } catch (_: Throwable) { null } ?: return null
    return when ((list.getOrNull(0) as? Number)?.toInt()) {
      0 -> (list.getOrNull(1) as? Number)?.let { hex(it.toLong().toInt()) }
      1 -> "url(#${list.getOrNull(1)})"
      2 -> "currentColor"
      else -> list.toString().take(120)
    }
  }

  /** react-native-svg element as drawn: brushes, stroke width, opacities and the drawn bounds on screen. */
  private fun svg(v: View, d: Float): JSONObject? {
    if (!v.javaClass.name.startsWith("com.horcrux.svg.")) return null
    val out = JSONObject().put("element", v.javaClass.simpleName)
    if (v.javaClass.simpleName == "SvgView") return out
    for (k in listOf("fill", "stroke")) if (field(v, k) != null || hasField(v, k)) out.put(k, brush(field(v, k)) ?: JSONObject.NULL)
    for (k in listOf("fillOpacity", "strokeOpacity")) (field(v, k) as? Float)?.let { out.put(k, r1(it)) }
    (field(v, "mOpacity") as? Float)?.let { out.put("opacity", r1(it)) }
    field(v, "strokeWidth")?.let { len -> (field(len, "value") as? Double)?.let { out.put("strokeWidth", r1(it.toFloat())) } }
    (field(v, "strokeDasharray") as? Array<*>)?.takeIf { it.isNotEmpty() }?.let { dashes ->
      val values = dashes.mapNotNull { len -> (len?.let { field(it, "value") } as? Double)?.let { r1(it.toFloat()) } }
      if (values.size == dashes.size) {
        out.put("strokeDasharray", org.json.JSONArray(values))
        // Stored pre-multiplied by the SVG's scale (the density).
        (field(v, "strokeDashoffset") as? Float)?.let { off ->
          val scale = (field(v, "mScale") as? Float)?.takeIf { it > 0f } ?: d
          out.put("strokeDashoffset", r1(off / scale))
        }
      }
    }
    var root: View? = v
    while (root != null && root.javaClass.simpleName != "SvgView") root = root.parent as? View
    if (root != null) {
      val loc = IntArray(2).also { root.getLocationOnScreen(it) }
      fun onScreen(r: android.graphics.RectF) = JSONObject().put("x", r1((loc[0] + r.left) / d)).put("y", r1((loc[1] + r.top) / d))
        .put("w", r1(r.width() / d)).put("h", r1(r.height() / d))
      // Drawn: react-native-svg's client rect, which on Android is the path box mapped by the CTM.
      (field(v, "mClientRect") as? android.graphics.RectF)?.let { out.put("drawnFrame", onScreen(it)) }
      // Geometry: the path's bounding box without the stroke (SVG getBBox()), mapped by the CTM, in the
      // SvgView's space. Same definition as iOS (fillBounds · ctm), so layout checks agree.
      val box = field(v, "mBox") as? android.graphics.RectF
      val ctm = field(v, "mCTM") as? android.graphics.Matrix
      if (box != null && ctm != null) out.put("geometry", onScreen(android.graphics.RectF(box).also { ctm.mapRect(it) }))
    }
    return out
  }

  private fun hasField(o: Any, name: String): Boolean {
    var c: Class<*>? = o.javaClass
    while (c != null && c != Any::class.java) {
      if (c.declaredFields.any { it.name == name }) return true
      c = c.superclass
    }
    return false
  }

  private fun plainBackground(bg: Drawable?): String? = when (bg) {
    is ColorDrawable -> if (bg.color ushr 24 != 0) hex(bg.color) else null
    is GradientDrawable -> if (Build.VERSION.SDK_INT >= 24) bg.color?.defaultColor?.let { hex(it) } else null
    else -> null
  }

  /** The paint the first character is drawn with: the view's paint with every span at index 0 applied. */
  fun text(v: View, d: Float): JSONObject? {
    val layout = NativeTree.textLayout(v)
    val text: CharSequence = (v as? TextView)?.text?.takeIf { it.isNotEmpty() } ?: layout?.text ?: return null
    if (text.isEmpty() && v !is EditText) return null
    val base = (v as? TextView)?.paint ?: layout?.paint ?: return null
    val paint = TextPaint(base)
    var lineHeight: Int? = null
    var family: String? = null
    if (text is Spanned && text.isNotEmpty()) {
      for (span in text.getSpans(0, 1, Any::class.java)) {
        if (span is CharacterStyle) span.updateDrawState(paint)
        if (span is LineHeightSpan) {
          (try { span.javaClass.getMethod("getLineHeight").invoke(span) as? Int } catch (_: Throwable) { null })?.let { lineHeight = it }
        }
        if (family == null) family = try { span.javaClass.getMethod("getFontFamily").invoke(span) as? String } catch (_: Throwable) { null }
      }
    }
    val tf: Typeface? = paint.typeface
    val out = JSONObject()
      .put("fontSize", r1(paint.textSize / d))
      .put("color", hex(if (v is TextView && text !is Spanned) v.currentTextColor else paint.color))
      .put("italic", tf?.isItalic == true || paint.textSkewX != 0f)
      // letterSpacing is in ems on Android; report points like the other platform and React.
      .put("letterSpacing", r1(paint.letterSpacing * paint.textSize / d))
    out.put("fontWeight", if (Build.VERSION.SDK_INT >= 28 && tf != null) tf.weight else if (tf?.isBold == true || paint.isFakeBoldText) 700 else 400)
    family?.let { out.put("fontFamily", it) }
    lineHeight?.let { out.put("lineHeight", r1(it / d)) }
    if (paint.isUnderlineText) out.put("underline", true)
    if (paint.isStrikeThruText) out.put("strikethrough", true)
    // Text inputs: `color` is what is drawn, the hint's color while the field is empty and shows one;
    // `textColor` and `placeholderColor` are reported separately (same schema as iOS).
    if (v is EditText) {
      val showing = v.text.isNullOrEmpty() && !v.hint.isNullOrEmpty()
      // React Native colours typed text with a span (its default black when no color is set), which wins
      // over the view's theme text color (white in a dark theme): the span's color is the one drawn.
      val spanned = (v.text as? Spanned)?.takeIf { it.isNotEmpty() }?.getSpans(0, 1, android.text.style.ForegroundColorSpan::class.java)?.isNotEmpty() == true
      val typed = if (spanned) paint.color else v.currentTextColor
      out.put("textColor", hex(typed))
      if (!v.hint.isNullOrEmpty()) out.put("placeholderColor", hex(v.currentHintTextColor))
      out.put("showingPlaceholder", showing)
      out.put("color", hex(if (showing) v.currentHintTextColor else typed))
    }
    if (v is TextView) {
      val g = v.gravity and android.view.Gravity.HORIZONTAL_GRAVITY_MASK
      out.put("align", when (g) { android.view.Gravity.CENTER_HORIZONTAL -> "center"; android.view.Gravity.RIGHT, android.view.Gravity.END -> "right"; else -> "left" })
    }
    return out
  }
}
