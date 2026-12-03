package expo.modules.uitreequery

import android.app.Activity
import android.os.Build
import android.graphics.RectF
import android.graphics.drawable.ColorDrawable
import android.text.Layout
import android.text.Spanned
import android.text.StaticLayout
import android.view.View
import android.view.ViewGroup
import android.widget.HorizontalScrollView
import android.widget.ScrollView
import android.widget.TextView
import com.facebook.react.uimanager.ReactOverflowView
import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.ceil
import kotlin.math.max

object NativeTree {
  /**
   * Fabric's view for a React tag, when the client has a React context: a view whose id is in the
   * React tag range but is not Fabric's view for that tag (an app's own native view with a
   * generateViewId() id) is not given a tag. Without Fabric (tests, old architecture) ids are trusted.
   */
  @Volatile var fabricView: ((Int) -> View?)? = null

  /** The scroll views found by the last full scrollState, by tag: a poll for those reads only them. */
  private val scrollCache = HashMap<Int, java.lang.ref.WeakReference<View>>()

  private fun scrollEntry(v: View, d: Float): JSONObject {
    val loc = IntArray(2).also { v.getLocationOnScreen(it) }
    val e = JSONObject()
      .put("offset", JSONObject().put("x", v.scrollX / d.toDouble()).put("y", v.scrollY / d.toDouble()))
      .put("rect", JSONObject().put("x", loc[0] / d.toDouble()).put("y", loc[1] / d.toDouble()).put("w", v.width / d.toDouble()).put("h", v.height / d.toDouble()))
    if (v.id in 1..0xFFFFFF) e.put("tag", v.id)
    (v.getTag(com.facebook.react.R.id.react_test_id) as? String)?.let { e.put("testID", it) }
    return e
  }

  /**
   * Scroll views on screen with their offsets (dp). With `tags`, only those (from the last full
   * read): cheap enough to poll every frame while content flings without taking the UI thread.
   */
  fun scrollState(activity: Activity?, tags: List<Int>? = null): org.json.JSONArray {
    val out = org.json.JSONArray()
    activity ?: return out
    val d = activity.resources.displayMetrics.density.takeIf { it > 0f } ?: 1f
    if (!tags.isNullOrEmpty()) {
      val views = tags.map { scrollCache[it]?.get()?.takeIf { v -> v.isShown && v.isAttachedToWindow } }
      if (views.all { it != null }) {
        for (v in views) out.put(scrollEntry(v!!, d))
        return out
      }
    }
    scrollCache.clear()
    fun find(v: View) {
      val scroller = v is android.widget.ScrollView || v is android.widget.HorizontalScrollView || v is androidx.core.widget.NestedScrollView ||
        v.javaClass.name.contains("RecyclerView")
      if (scroller && v.isShown) {
        val e = scrollEntry(v, d)
        if (e.has("tag")) scrollCache[e.getInt("tag")] = java.lang.ref.WeakReference(v)
        out.put(e)
      }
      if (v is ViewGroup) for (i in 0 until v.childCount) find(v.getChildAt(i))
    }
    for (root in rootViews(activity)) find(root)
    return out
  }

  /**
   * Whether what a view draws (beyond its background colour) hides what is under it: "opaque" (the
   * view says so, or an opaque image that fills it), "unknown" (a leaf view that draws itself:
   * Skia, video, maps, web content, gradients, images with alpha), or null (nothing special drawn).
   */
  fun contentOpacity(v: View): String? {
    if (v.visibility != View.VISIBLE) return null
    if (v is android.widget.ImageView) {
      val dr = v.drawable ?: return null
      val fills = v.scaleType == android.widget.ImageView.ScaleType.CENTER_CROP || v.scaleType == android.widget.ImageView.ScaleType.FIT_XY
      @Suppress("DEPRECATION")
      return if (fills && dr.opacity == android.graphics.PixelFormat.OPAQUE) "opaque" else "unknown"
    }
    if (v.isOpaque && v !is ViewGroup) return "opaque"
    if (v is android.view.TextureView || v is android.view.SurfaceView || v is android.webkit.WebView) return "unknown"
    // A leaf view whose class draws itself (overrides onDraw) and is not text, an image or React's own.
    // A shadow view (a bottom sheet's card shadow host spans the screen) draws only a soft shadow at
    // its content's edges: nothing that hides what is under it.
    if (v !is ViewGroup && v !is android.widget.TextView && !v.javaClass.name.startsWith("com.facebook.react.") &&
        !v.javaClass.simpleName.contains("Shadow") && drawsItself(v.javaClass)) return "unknown"
    return null
  }

  private val drawsCache = HashMap<Class<*>, Boolean>()
  private fun drawsItself(cls: Class<*>): Boolean = drawsCache.getOrPut(cls) {
    try {
      cls.getDeclaredMethodOrNull("onDraw", android.graphics.Canvas::class.java) != null ||
        generateSequence(cls.superclass) { it.superclass }.takeWhile { it != View::class.java }
          .any { it.getDeclaredMethodOrNull("onDraw", android.graphics.Canvas::class.java) != null && !it.name.startsWith("android.") }
    } catch (_: Throwable) {
      false
    }
  }

  private fun Class<*>.getDeclaredMethodOrNull(name: String, vararg p: Class<*>) =
    try { getDeclaredMethod(name, *p) } catch (_: NoSuchMethodException) { null }

  internal fun isReactView(v: View): Boolean {
    val resolve = fabricView ?: return true
    return try {
      resolve(v.id) === v
    } catch (_: Throwable) {
      true
    }
  }

  /** Native nesting beyond this is cut off so the JSON stays inside the core's parse depth. */
  const val MAX_DEPTH = 240

  /** Text layout per text view is the costliest part of a snapshot: off for reads that never use it. */
  var withText = true
  /** Without text metrics (layers): still measured for the text under this point (dp, screen), so a
   *  finger on a run of nested Text finds the run. */
  var textAt: android.graphics.PointF? = null

  fun snapshot(activity: Activity?, visibleOnly: Boolean): JSONObject {
    activity ?: return JSONObject().put("windows", JSONArray())
    val dm = activity.resources.displayMetrics
    val roots = rootViews(activity).map { root ->
      val onScreen = IntArray(2).also { root.getLocationOnScreen(it) }
      val inWindow = IntArray(2).also { root.getLocationInWindow(it) }
      root to floatArrayOf((onScreen[0] - inWindow[0]).toFloat(), (onScreen[1] - inWindow[1]).toFloat())
    }
    return snapshot(roots, dm.density, dm.widthPixels, dm.heightPixels, visibleOnly, TextInputs.keyboardPx(activity))
  }

  /** Snapshot of the given root views, each with its window's offset on screen in pixels. */
  fun snapshot(roots: List<Pair<View, FloatArray>>, density: Float, screenWidthPx: Int, screenHeightPx: Int, visibleOnly: Boolean, keyboardPx: IntArray? = null): JSONObject {
    val d = if (density.isFinite() && density > 0f) density else 1f
    val windows = JSONArray()
    // Paint order across windows (later windows draw on top) and views (parent before children).
    val order = IntArray(1)
    for ((root, origin) in roots) {
      val inWindow = IntArray(2).also { root.getLocationInWindow(it) }
      val clip = RectF(inWindow[0].toFloat(), inWindow[1].toFloat(), (inWindow[0] + root.width).toFloat(), (inWindow[1] + root.height).toFloat())
      walk(root, clip, floatArrayOf(finite(origin.getOrElse(0) { 0f }), finite(origin.getOrElse(1) { 0f })), 0f, 0f, d, visibleOnly, 0, 1f, order)?.let { windows.put(it) }
    }
    val keyboard = keyboardPx?.takeIf { it.size == 4 }?.let {
      JSONObject().put("x", r1(it[0] / d)).put("y", r1(it[1] / d)).put("w", r1(it[2] / d)).put("h", r1(it[3] / d))
    }
    return JSONObject()
      .put("platform", "android")
      .put("windows", windows)
      .put("keyboard", keyboard ?: JSONObject.NULL)
      .put("screen", JSONObject().put("w", r1(screenWidthPx / d)).put("h", r1(screenHeightPx / d)).put("scale", r1(d)))
      // The system font size setting (large sizes scale text nonlinearly from Android 14).
      .put("fontScale", roots.firstOrNull()?.first?.resources?.configuration?.fontScale?.toDouble() ?: 1.0)
  }

  // JSONObject.put throws on NaN and infinity; a broken transform must not lose the whole snapshot.
  private fun finite(v: Float) = if (v.isFinite()) v else 0f

  @Suppress("UNCHECKED_CAST")
  /**
   * react-native-screens' screen views on screen, where they are drawn now (translation included, so
   * a push or pop in flight shows its current position) and whether one is animating.
   */
  fun screens(activity: Activity): JSONArray {
    val out = JSONArray()
    val d = activity.resources.displayMetrics.density.takeIf { it > 0f } ?: 1f
    fun walk(v: View, depth: Int) {
      if (depth > 80 || !v.isShown) return
      if (v.javaClass.name == "com.swmansion.rnscreens.Screen") {
        val loc = IntArray(2).also { v.getLocationOnScreen(it) }
        val animating = v.animation?.hasEnded() == false || v.hasTransientState() ||
          generateSequence(v.parent as? View) { it.parent as? View }.any { it.animation?.hasEnded() == false }
        out.put(JSONObject()
          .put("cls", v.javaClass.simpleName).put("tag", v.id)
          .put("frame", JSONObject().put("x", rp(loc[0] / d)).put("y", rp(loc[1] / d)).put("w", rp(v.width / d)).put("h", rp(v.height / d)))
          .put("alpha", rp(v.alpha)).put("animating", animating))
      }
      if (v is ViewGroup) for (i in 0 until v.childCount) walk(v.getChildAt(i), depth + 1)
    }
    for (root in rootViews(activity)) walk(root, 0)
    return out
  }

  internal fun rootViews(activity: Activity): List<View> = try {
    val cls = Class.forName("android.view.WindowManagerGlobal")
    val inst = cls.getMethod("getInstance").invoke(null)
    val field = cls.getDeclaredField("mViews").apply { isAccessible = true }
    (field.get(inst) as List<View>).filter { it.isAttachedToWindow }.ifEmpty { listOf(activity.window.decorView) }
  } catch (_: Throwable) {
    listOf(activity.window.decorView)
  }

  private fun r1(v: Float): Double = if (v.isFinite()) Math.round(v.toDouble() * 10) / 10.0 else 0.0

  // Rects keep full precision (to 1/10000 dp): at a fractional density one device pixel is not a
  // multiple of 0.1 dp, and alignment is judged in device pixels.
  private fun rp(v: Float): Double = if (v.isFinite()) Math.round(v.toDouble() * 10000) / 10000.0 else 0.0

  private fun rect(r: RectF, d: Float, dx: Float = 0f, dy: Float = 0f) = JSONObject()
    .put("x", rp((r.left + dx) / d)).put("y", rp((r.top + dy) / d))
    .put("w", rp(r.width() / d)).put("h", rp(r.height() / d))

  private fun size(w: Float, h: Float, d: Float) = JSONObject()
    .put("w", r1(ceil(w / d * 10) / 10f)).put("h", r1(ceil(h / d * 10) / 10f))

  /**
   * The transform a view is drawn with. React Native applies a transform with skewX / skewY as a whole
   * through View.setAnimationMatrix (kept in a tag, as its own touch targeting reads it), which
   * View.getMatrix does not include.
   */
  fun drawMatrix(v: View): android.graphics.Matrix =
    (v.getTag(com.facebook.react.R.id.skew_animation_matrix) as? android.graphics.Matrix) ?: v.matrix

  private fun boundsInWindow(v: View): RectF {
    val r = RectF(0f, 0f, v.width.toFloat(), v.height.toFloat())
    var cur = v
    while (true) {
      val m = drawMatrix(cur)
      if (!m.isIdentity) m.mapRect(r)
      val parent = cur.parent as? View
      if (parent == null) {
        val loc = IntArray(2).also { cur.getLocationInWindow(it) }
        r.offset(loc[0].toFloat(), loc[1].toFloat())
        return r
      }
      r.offset((cur.left - parent.scrollX).toFloat(), (cur.top - parent.scrollY).toFloat())
      cur = parent
    }
  }

  private fun clipsChildren(v: View): Boolean {
    if (v !is ViewGroup) return false
    val overflow = (v as? ReactOverflowView)?.overflow
    return if (overflow != null) overflow != "visible" else v.clipChildren
  }

  /**
   * The order a ViewGroup draws its children in: by Z (elevation + translationZ) first, then by the
   * group's drawing order (React Native implements zIndex through it), as ViewGroup.dispatchDraw does.
   */
  private fun drawingOrder(v: ViewGroup): List<Pair<View, Int>> {
    val n = v.childCount
    val byPosition = (0 until n).map { pos ->
      val index = if (Build.VERSION.SDK_INT >= 29) (try { v.getChildDrawingOrder(pos) } catch (_: Throwable) { pos }).takeIf { it in 0 until n } ?: pos else pos
      v.getChildAt(index)
    // Only real children: React Native's ReactModalHostView reports its dialog's views as its own
    // (getChildAt), and those are walked where they are drawn, in the dialog's window.
    }.filter { it?.parent === v }.filterNotNull()
    // Drawn by Z (elevation, translationZ) then drawing order (zIndex); touched by drawing order only:
    // React Native's hit test walks children by zIndex, not elevation. The index is that touch order.
    return byPosition.withIndex().sortedWith(compareBy({ it.value.z }, { it.index })).map { it.value to it.index }
  }

  private fun reflect(o: Any, name: String): Any? {
    var c: Class<*>? = o.javaClass
    while (c != null && c != Any::class.java) {
      try {
        return c.getDeclaredField(name).apply { isAccessible = true }.get(o)
      } catch (_: NoSuchFieldException) {
      } catch (_: Throwable) {
        return null
      }
      c = c.superclass
    }
    return null
  }

  /**
   * A react-native-svg element's drawn bounds in the window: its client rect (its path, or a group's
   * or a text's children, mapped by every transform down to it) with its stroke's outline, placed in
   * its SvgView. The element's own view frame is not that: react-native-svg leaves a group's views
   * unplaced (a rotated <G>'s child, a <Text>) and sizes a shape without its stroke. iOS's frame is
   * the drawn bounds (the stroked path box).
   */
  private fun svgDrawn(v: View): RectF? {
    if (!v.javaClass.name.startsWith("com.horcrux.svg.") || v.javaClass.simpleName == "SvgView") return null
    var root: View? = v.parent as? View
    while (root != null && root.javaClass.simpleName != "SvgView") root = root.parent as? View
    if (root == null) return null
    // A shape's transform from its own box to the SvgView: the viewBox, then every element's own
    // matrix from the outermost down. react-native-svg's mCTM (and so its client rect) composes them
    // the other way round, which misplaces a shape inside a rotated group.
    val box = reflect(v, "mBox") as? RectF
    var ctm = reflect(v, "mCTM") as? android.graphics.Matrix
    val inv = reflect(root, "mInvViewBoxMatrix") as? android.graphics.Matrix
    if (box != null && inv != null) {
      val m = android.graphics.Matrix()
      if (inv.invert(m)) {
        val chain = generateSequence(v) { it.parent as? View }.takeWhile { it !== root }.toList().asReversed()
        for (n in chain) (reflect(n, "mMatrix") as? android.graphics.Matrix)?.let { m.preConcat(it) }
        ctm = m
      }
    }
    val drawn = if (box != null && ctm != null) RectF(box).also { ctm.mapRect(it) }
      else (reflect(v, "mClientRect") as? RectF)?.let { RectF(it) } ?: return null
    val stroke = reflect(v, "mStrokePath") as? android.graphics.Path
    if (stroke != null && ctm != null) {
      val b = RectF()
      stroke.computeBounds(b, true)
      ctm.mapRect(b)
      drawn.union(b)  // a line's empty box takes its stroke's
    }
    if (!(drawn.left.isFinite() && drawn.top.isFinite() && drawn.right.isFinite() && drawn.bottom.isFinite())) return null
    val at = boundsInWindow(root)
    drawn.offset(at.left, at.top)
    return drawn
  }

  /** react-native-svg's strokeWidth (an SVGLength, dp), or null. */
  private fun svgStrokeWidth(v: View): Double? {
    var c: Class<*>? = v.javaClass
    while (c != null && c != Any::class.java) {
      try {
        val len = c.getDeclaredField("strokeWidth").apply { isAccessible = true }.get(v) ?: return null
        var lc: Class<*>? = len.javaClass
        while (lc != null && lc != Any::class.java) {
          try { return (lc.getDeclaredField("value").apply { isAccessible = true }.get(len) as? Double)?.takeIf { it.isFinite() && it >= 0 } } catch (_: NoSuchFieldException) {}
          lc = lc.superclass
        }
        return null
      } catch (_: NoSuchFieldException) {
      } catch (_: Throwable) {
        return null
      }
      c = c.superclass
    }
    return null
  }

  private fun walk(v: View, clip: RectF?, origin: FloatArray, sx: Float, sy: Float, d: Float, visibleOnly: Boolean, depth: Int, opacity: Float, order: IntArray): JSONObject? {
    val effectiveOpacity = opacity * (if (v.alpha.isFinite()) v.alpha else 1f)
    if (v.tag == FpsMeter.OVERLAY_TAG) return null
    // Opacity is no reason to leave a view out: Android still delivers touches to a transparent view
    // (iOS hit testing skips one), so it keeps its visible rect and the core tells drawn from touchable.
    val hidden = v.visibility != View.VISIBLE
    if (visibleOnly && hidden) return null
    order[0]++
    val myOrder = order[0]

    val measured = boundsInWindow(v)
    val frame = (try { svgDrawn(v) } catch (_: Throwable) { null })
      ?: if (measured.left.isFinite() && measured.top.isFinite() && measured.right.isFinite() && measured.bottom.isFinite()) measured else RectF()
    // An SVG line along one axis has a zero-size view, but its stroke is drawn: give it the pixel
    // row (or column) it paints, as iOS's stroked frame does, so it is not reported off screen.
    if (v.javaClass.name.startsWith("com.horcrux.svg.") && (frame.width() > 0) != (frame.height() > 0)) {
      // Half the stroke on each side (strokeWidth is in dp), at least half a pixel.
      val half = maxOf(0.5f, ((svgStrokeWidth(v) ?: 0.0) * d / 2).toFloat())
      if (frame.height() <= 0f) frame.inset(0f, -half) else frame.inset(-half, 0f)
    }
    val vis = RectF(frame)
    val hasVisible = !hidden && clip != null && vis.intersect(clip) && vis.width() > 0 && vis.height() > 0
    val childClip = if (hidden) null else if (clipsChildren(v)) (if (hasVisible) vis else null) else clip

    val children = JSONArray()
    if (v is ViewGroup && !(visibleOnly && childClip == null) && depth < MAX_DEPTH) {
      for ((child, touchIndex) in drawingOrder(v)) {
        walk(child, childClip, origin, sx + v.scrollX, sy + v.scrollY, d, visibleOnly, depth + 1, effectiveOpacity, order)?.let { children.put(it.put("ti", touchIndex)) }
      }
    }
    if (visibleOnly && !hasVisible && children.length() == 0) return null

    val node = JSONObject()
      .put("cls", v.javaClass.simpleName)
      .put("frame", rect(frame, d))
      .put("screenFrame", rect(frame, d, origin[0], origin[1]))
      .put("hidden", v.visibility != View.VISIBLE)
      .put("alpha", r1(v.alpha))
      .put("clips", clipsChildren(v))
      .put("children", children)
    if (v.id in 1..0xFFFFFF && isReactView(v)) node.put("tag", v.id)
    if (depth >= MAX_DEPTH && v is ViewGroup && v.childCount > 0) node.put("childrenOmitted", v.childCount)
    if (hasVisible) {
      node.put("visibleRect", rect(vis, d))
      node.put("screenVisibleRect", rect(vis, d, origin[0], origin[1]))
    }
    if (v is ScrollView || v is HorizontalScrollView) {
      val content = (v as ViewGroup).getChildAt(0)
      node.put("scroll", true)
      node.put("contentSize", JSONObject().put("w", r1((content?.width ?: v.width) / d)).put("h", r1((content?.height ?: v.height) / d)))
    }
    if (sx != 0f || sy != 0f) node.put("scrollOffset", JSONObject().put("x", r1(sx / d)).put("y", r1(sy / d)))
    if (v.scrollX != 0 || v.scrollY != 0) node.put("contentOffset", JSONObject().put("x", r1(v.scrollX / d)).put("y", r1(v.scrollY / d)))
    (v.getTag(com.facebook.react.R.id.react_test_id) as? String)?.let { node.put("testID", it) }
    v.contentDescription?.takeIf { it.isNotEmpty() }?.let { node.put("label", it.toString()) }
    // #RRGGBBAA, the same order iOS reports (Android ints are AARRGGBB).
    (v.background as? ColorDrawable)?.let { node.put("backgroundColor", String.format("#%08X", (it.color shl 8) or (it.color ushr 24))) }
    if (!drawMatrix(v).isIdentity) node.put("transformed", true)
    node.put("order", myOrder)
    node.put("effectiveAlpha", Math.round(effectiveOpacity * 1000) / 1000.0)
    if (v.z != 0f) node.put("z", r1(v.z / d))
    // Drawn content of its own beyond a background color: text, images, vector drawables.
    if ((v is TextView && !v.text.isNullOrEmpty()) || (v is android.widget.ImageView && v.drawable != null) ||
      v.javaClass.name.startsWith("com.horcrux.svg.") || textLayout(v) != null) node.put("contents", true)
    Rngh.gestures(v)?.let { node.put("gestures", it) }
    contentOpacity(v)?.let {
      node.put("contents", true)
      node.put("contentOpacity", it)
    }
    TextInputs.info(v)?.let { node.put("input", it) }
    (try { Styles.rendered(v, effectiveOpacity, d) } catch (_: Throwable) { null })?.takeIf { it.length() > 0 }?.let { node.put("style", it) }
    // Text fields scroll their text instead of wrapping or truncating it: no text metrics for them.
    val textHere = textAt?.let { p -> RectF(frame).apply { offset(origin[0], origin[1]) }.contains(p.x * d, p.y * d) } == true
    (if (v is android.widget.EditText || !(withText || textHere)) null else try { textMetrics(v, d) } catch (_: Throwable) { null })?.let {
      val content = RectF(frame.left + v.paddingLeft, frame.top + v.paddingTop, frame.right - v.paddingRight, frame.bottom - v.paddingBottom)
      node.put("textMetrics", it.put("textFrame", rect(content, d)))
    }
    return node
  }

  internal fun textLayout(v: View): Layout? {
    if (v is TextView) return v.layout
    return try {
      val prepared = v.javaClass.getDeclaredField("preparedLayout").apply { isAccessible = true }.get(v) ?: return null
      prepared.javaClass.getDeclaredField("layout").apply { isAccessible = true }.get(prepared) as? Layout
    } catch (_: Throwable) {
      null
    }
  }

  private fun build(layout: Layout, text: CharSequence, width: Int): StaticLayout =
    StaticLayout.Builder.obtain(text, 0, text.length, layout.paint, max(width, 1))
      .setAlignment(layout.alignment)
      .setLineSpacing(layout.spacingAdd, layout.spacingMultiplier)
      .setIncludePad(false)
      .build()

  private fun textMetrics(v: View, d: Float): JSONObject? {
    val layout = textLayout(v) ?: return null
    val text = (v as? TextView)?.text ?: layout.text ?: return null
    if (text.isEmpty()) return null
    val padH = v.paddingLeft + v.paddingRight
    val padV = v.paddingTop + v.paddingBottom

    val naturalWidth = Layout.getDesiredWidth(text, layout.paint)
    val natural = build(layout, text, ceil(naturalWidth).toInt() + 1)
    val full = build(layout, text, v.width - padH)
    val wrappedWidth = (0 until full.lineCount).maxOfOrNull { full.getLineWidth(it) } ?: 0f
    val ellipsized = (0 until layout.lineCount).any { layout.getEllipsisCount(it) > 0 }

    val out = JSONObject()
      .put("text", text.toString())
      .put("natural", size(naturalWidth + padH, (natural.height + padV).toFloat(), d))
      .put("wrapped", size(wrappedWidth + padH, (full.height + padV).toFloat(), d))
      .put("lines", full.lineCount)
      .put("renderedLines", layout.lineCount)
      .put("ellipsized", ellipsized)
      .put("truncated", ellipsized || full.lineCount > layout.lineCount || full.height + padV > v.height + 1)
    textRuns(layout, text, v.paddingLeft, v.paddingTop, d)?.let { out.put("runs", it) }
    // Typography for alignment: each drawn line (edges with the text alignment applied, top,
    // baseline, bottom) in the view's coordinates, and the first run's font metrics. Android has no
    // cap-height or x-height API: they are the measured bounds of "H" and "x".
    val lineBoxes = JSONArray()
    for (line in 0 until layout.lineCount) {
      lineBoxes.put(JSONObject()
        .put("left", rp((layout.getLineLeft(line) + v.paddingLeft) / d))
        .put("right", rp((layout.getLineRight(line) + v.paddingLeft) / d))
        .put("top", rp((layout.getLineTop(line) + v.paddingTop) / d))
        .put("baseline", rp((layout.getLineBaseline(line) + v.paddingTop).toFloat() / d))
        .put("bottom", rp((layout.getLineBottom(line) + v.paddingTop) / d)))
    }
    out.put("lineBoxes", lineBoxes)
    // includeFontPadding: extra space above the first line and below the last (Layout reports it negative).
    if (layout.topPadding != 0 || layout.bottomPadding != 0) {
      out.put("fontPadding", JSONObject().put("top", rp(-layout.topPadding.toFloat() / d)).put("bottom", rp(layout.bottomPadding.toFloat() / d)))
    }
    val paint = android.text.TextPaint(layout.paint)
    if (text is Spanned && text.isNotEmpty()) {
      for (span in text.getSpans(0, 1, android.text.style.MetricAffectingSpan::class.java)) span.updateMeasureState(paint)
    }
    val fm = paint.fontMetrics
    val hb = android.graphics.Rect().also { paint.getTextBounds("H", 0, 1, it) }
    val xb = android.graphics.Rect().also { paint.getTextBounds("x", 0, 1, it) }
    out.put("font", JSONObject()
      .put("size", rp(paint.textSize / d))
      .put("ascender", rp(-fm.ascent / d))
      .put("descender", rp(fm.descent / d))
      .put("capHeight", rp(hb.height().toFloat() / d))
      .put("xHeight", rp(xb.height().toFloat() / d)))
    return out
  }

  /**
   * Boxes of the span runs of a paragraph that has more than one: every nested Text is its own run
   * (Fabric marks each fragment with its own spans). Each box spans the glyphs horizontally and the
   * font's ascent to descent around the baseline, like a browser's inline box. Ranges are UTF-16
   * offsets; rects are in the view's own coordinates, from the layout the view actually draws.
   */
  private fun textRuns(layout: Layout, text: CharSequence, padLeft: Int, padTop: Int, d: Float): JSONArray? {
    if (text !is Spanned) return null
    val bounds = ArrayList<Int>()
    var i = 0
    while (i < text.length && bounds.size <= 64) {
      bounds.add(i)
      i = text.nextSpanTransition(i, text.length, Any::class.java)
    }
    if (bounds.size < 2 || bounds.size > 64) return null
    bounds.add(text.length)
    val runs = JSONArray()
    for (k in 0 until bounds.size - 1) {
      val start = bounds[k]
      val end = bounds[k + 1]
      if (end <= start || end > layout.text.length) continue
      val paint = android.text.TextPaint(layout.paint)
      for (span in text.getSpans(start, start + 1, android.text.style.MetricAffectingSpan::class.java)) span.updateMeasureState(paint)
      val fm = paint.fontMetrics
      val rects = JSONArray()
      for (line in layout.getLineForOffset(start)..layout.getLineForOffset(end - 1)) {
        val ls = maxOf(start, layout.getLineStart(line))
        val lineEnd = layout.getLineEnd(line)
        val le = minOf(end, lineEnd)
        if (le <= ls) continue
        val x1 = layout.getPrimaryHorizontal(ls)
        val x2 = if (le == lineEnd && line < layout.lineCount - 1) layout.getLineRight(line) else layout.getPrimaryHorizontal(le)
        val baseline = layout.getLineBaseline(line).toFloat()
        rects.put(rect(RectF(padLeft + minOf(x1, x2), padTop + baseline + fm.ascent, padLeft + maxOf(x1, x2), padTop + baseline + fm.descent), d))
      }
      if (rects.length() > 0) runs.put(JSONObject().put("start", start).put("end", end).put("rects", rects))
    }
    return if (runs.length() > 1) runs else null
  }
}
