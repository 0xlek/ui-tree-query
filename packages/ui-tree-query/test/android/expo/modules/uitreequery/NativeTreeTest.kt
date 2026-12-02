package expo.modules.uitreequery

import android.app.Application
import android.content.Context
import android.text.InputType
import android.text.TextUtils
import android.widget.EditText
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ScrollView
import android.widget.TextView
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test
import org.junit.runner.RunWith
import kotlin.random.Random

@RunWith(AndroidJUnit4::class)
class NativeTreeTest {
  private val context: Context = InstrumentationRegistry.getInstrumentation().targetContext

  private fun onMain(block: () -> Unit) = InstrumentationRegistry.getInstrumentation().runOnMainSync(block)

  /** Measures and lays out a view at an absolute position, the way a parent's layout pass would. */
  private fun place(v: View, l: Int, t: Int, w: Int, h: Int) {
    v.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY))
    v.layout(l, t, l + w, t + h)
  }

  private fun root(w: Int = 400, h: Int = 800) = FrameLayout(context).also { place(it, 0, 0, w, h) }

  private fun <T : View> T.child(parent: ViewGroup, l: Int, t: Int, w: Int, h: Int, id: Int = 0): T {
    if (id != 0) this.id = id
    parent.addView(this, ViewGroup.LayoutParams(w, h))
    place(this, l, t, w, h)
    return this
  }

  private fun snap(root: View, density: Float = 1f, origin: FloatArray = floatArrayOf(0f, 0f), visibleOnly: Boolean = false) =
    NativeTree.snapshot(listOf(root to origin), density, root.width, root.height, visibleOnly)

  private fun find(node: Any?, tag: Int): JSONObject? {
    when (node) {
      is JSONObject -> {
        if (node.optInt("tag", -1) == tag) return node
        for (key in listOf("windows", "children")) node.optJSONArray(key)?.let { arr -> find(arr, tag)?.let { return it } }
      }
      is JSONArray -> for (i in 0 until node.length()) find(node.opt(i), tag)?.let { return it }
    }
    return null
  }

  private fun JSONObject?.rect(key: String): List<Double>? = this?.optJSONObject(key)?.let { listOf(it.getDouble("x"), it.getDouble("y"), it.getDouble("w"), it.getDouble("h")) }

  private fun throughCore(snapshot: JSONObject): JSONObject {
    val text = snapshot.toString()
    JSONObject(text)
    val out = UiTreeQueryCore.build("measure", "{\"visibleOnly\":false}", text, null, null) ?: error("core returned null")
    return JSONObject(out)
  }

  @Test
  fun paintOrderFollowsChildrenAndElevation() {
    onMain {
      val r = root()
      val a = View(context).child(r, 0, 0, 100, 100, id = 21)
      View(context).child(r, 50, 0, 100, 100, id = 23).apply { alpha = 0.5f }
      var s = snap(r)
      val order = { tag: Int -> find(s, tag)!!.getInt("order") }
      assertTrue(order(21) < order(23))
      assertEquals(0.5, find(s, 23)!!.getDouble("effectiveAlpha"), 0.001)
      a.elevation = 6f  // elevation draws a child above later siblings, as ViewGroup does
      s = snap(r)
      assertTrue(order(21) > order(23))
      assertEquals(6.0, find(s, 21)!!.getDouble("z"), 0.01)
    }
  }

  @Test fun textFieldStateAndKeyboard() = onMain {
    val r = root()
    EditText(context).child(r, 10, 10, 200, 40, id = 5).apply { setText("hello"); hint = "Name" }
    EditText(context).child(r, 10, 60, 200, 40, id = 6).apply {
      inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
      setText("hunter2")
    }
    EditText(context).child(r, 10, 110, 200, 80, id = 7).apply { inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE }
    val s = NativeTree.snapshot(listOf(r to floatArrayOf(0f, 0f)), 2f, r.width, r.height, false, intArrayOf(0, 500, 400, 300))
    val input = find(s, 5)?.optJSONObject("input")
    assertEquals("hello", input?.optString("text"))
    assertEquals(5, input?.optInt("length"))
    assertEquals("Name", input?.optString("placeholder"))
    assertNull("text fields get no text metrics", find(s, 5)?.optJSONObject("textMetrics"))
    val secure = find(s, 6)?.optJSONObject("input")
    assertTrue(secure!!.getBoolean("secure"))
    assertEquals(7, secure.getInt("length"))
    assertFalse("secure text is never reported", secure.has("text"))
    assertTrue(find(s, 7)!!.getJSONObject("input").getBoolean("multiline"))
    assertEquals(250.0, s.getJSONObject("keyboard").getDouble("y"), 0.01)
    assertEquals(JSONObject.NULL, snap(r).get("keyboard"))
    val out = throughCore(s)
    assertNotNull(out.optJSONObject("keyboard"))
  }

  @Test fun renderedStylesForPlainViewsAndText() = onMain {
    val r = root()
    val v = View(context).child(r, 0, 0, 100, 40, id = 9).apply {
      setBackgroundColor(android.graphics.Color.rgb(59, 91, 253))
      alpha = 0.5f
      elevation = 8f
    }
    val st = Styles.rendered(v, 0.25f, 2f)
    assertEquals("#3B5BFDFF", st.getString("backgroundColor"))
    assertEquals(0.5, st.getDouble("opacity"), 0.001)
    assertEquals(0.25, st.getDouble("effectiveOpacity"), 0.001)
    assertEquals(4.0, st.getDouble("elevation"), 0.001)

    val tv = TextView(context).child(r, 0, 50, 200, 40).apply {
      textSize = 17f
      setTextColor(android.graphics.Color.WHITE)
      letterSpacing = 0.1f
      text = android.text.SpannableString("Hi").apply {
        setSpan(android.text.style.ForegroundColorSpan(android.graphics.Color.RED), 0, 2, 0)
        setSpan(android.text.style.UnderlineSpan(), 0, 2, 0)
      }
    }
    val d = context.resources.displayMetrics.density
    val t = Styles.text(tv, d)!!
    assertEquals("#FF0000FF", t.getString("color"))
    assertEquals(17.0, t.getDouble("fontSize"), 0.05)
    assertEquals(1.7, t.getDouble("letterSpacing"), 0.05)
    assertTrue(t.getBoolean("underline"))
    val s = snap(r)
    assertNotNull(find(s, 9)?.optJSONObject("style"))
    assertEquals("own alpha times the (opaque) root", 0.5, find(s, 9)!!.getJSONObject("style").getDouble("effectiveOpacity"), 0.001)
  }

  @Test fun textInputCommandsValidate() = onMain {
    assertFalse(TextInputs.command("type", JSONObject(), null).getBoolean("ok"))
  }

  @Test fun framesAreInWindowAndScreenCoordinatesInDp() = onMain {
    val r = root(800, 1600)
    val a = FrameLayout(context).child(r, 20, 40, 200, 200, id = 2)
    View(context).child(a, 10, 10, 100, 100, id = 3)
    val s = snap(r, density = 2f, origin = floatArrayOf(0f, 80f))
    assertEquals(listOf(15.0, 25.0, 50.0, 50.0), find(s, 3).rect("frame"))
    assertEquals(listOf(15.0, 65.0, 50.0, 50.0), find(s, 3).rect("screenFrame"))
    assertEquals(2.0, s.getJSONObject("screen").getDouble("scale"), 0.0)
    assertEquals(400.0, s.getJSONObject("screen").getDouble("w"), 0.0)
  }

  @Test fun clippingHiddenAndAlpha() = onMain {
    val r = root()
    val clipper = FrameLayout(context).child(r, 20, 20, 100, 60, id = 2)
    View(context).child(clipper, 0, 0, 200, 40, id = 3)
    val open = FrameLayout(context).child(r, 20, 100, 100, 60, id = 4).also { it.clipChildren = false }
    View(context).child(open, 0, 0, 200, 40, id = 5)
    val hidden = FrameLayout(context).child(r, 0, 200, 50, 50, id = 6).also { it.visibility = View.INVISIBLE }
    View(context).child(hidden, 0, 0, 10, 10, id = 7)
    View(context).child(r, 0, 300, 50, 50, id = 8).also { it.alpha = 0f }
    View(context).child(r, -500, 0, 50, 50, id = 9)
    val s = snap(r)
    assertEquals(listOf(20.0, 20.0, 100.0, 40.0), find(s, 3).rect("visibleRect"))
    assertEquals(listOf(20.0, 100.0, 200.0, 40.0), find(s, 5).rect("visibleRect"))
    for (tag in listOf(7, 9)) assertNull("tag $tag", find(s, tag)?.optJSONObject("visibleRect"))
    // A transparent view still takes touches on Android: it keeps its visible rect.
    assertEquals(listOf(0.0, 300.0, 50.0, 50.0), find(s, 8).rect("visibleRect"))
    assertEquals(0.0, find(s, 8)!!.getDouble("effectiveAlpha"), 0.0)
    val visible = snap(r, visibleOnly = true)
    assertNotNull(find(visible, 3))
    assertNotNull(find(visible, 8))
    for (tag in listOf(6, 7, 9)) assertNull("tag $tag pruned", find(visible, tag))
  }

  @Test fun aModalHostsDialogViewsAreWalkedOnce() = onMain {
    // React Native's ReactModalHostView reports its dialog's views as its own children (getChildAt):
    // they are walked where they are drawn (the dialog's window), not under the host as well.
    val r = root()
    val dialog = FrameLayout(context).child(r, 0, 0, 400, 800, id = 30)
    View(context).child(dialog, 10, 10, 50, 50, id = 31)
    object : FrameLayout(context) {
      override fun getChildCount() = dialog.childCount
      override fun getChildAt(index: Int): View? = dialog.getChildAt(index)
    }.child(r, 0, 100, 400, 700, id = 32)
    val s = snap(r)
    val found = mutableListOf<org.json.JSONObject>()
    fun all(n: org.json.JSONObject) {
      if (n.optInt("tag", -1) == 31) found.add(n)
      val kids = n.optJSONArray("children") ?: return
      for (i in 0 until kids.length()) all(kids.getJSONObject(i))
    }
    val windows = s.getJSONArray("windows")
    for (i in 0 until windows.length()) all(windows.getJSONObject(i))
    assertEquals(1, found.size)
    assertTrue(find(s, 32)!!.getJSONArray("children").length() == 0)
  }

  @Test fun layersMeasuresOnlyTheTextUnderItsPoint() = onMain {
    // layers reads no text metrics (speed), except for the text under its point.
    val r = root()
    TextView(context).child(r, 0, 0, 300, 40, id = 2).apply { text = "Read the terms and the link" }
    TextView(context).child(r, 0, 100, 300, 40, id = 3).apply { text = "Another paragraph" }
    NativeTree.withText = false
    NativeTree.textAt = android.graphics.PointF(20f, 20f)
    try {
      val s = snap(r)
      assertNotNull(find(s, 2)?.optJSONObject("textMetrics"))
      assertNull(find(s, 3)?.optJSONObject("textMetrics"))
    } finally {
      NativeTree.withText = true
      NativeTree.textAt = null
    }
  }

  @Test fun aSkewedViewsFrameIsWhereItIsDrawn() = onMain {
    // React Native draws skewX through View.setAnimationMatrix (kept in a tag), not View.getMatrix:
    // fixture geo-skew, 80x40 skewed 30 deg, is drawn 103.1 wide.
    val r = root()
    val v = View(context).child(r, 40, 0, 80, 40, id = 2)
    val m = android.graphics.Matrix().apply { setSkew(Math.tan(Math.toRadians(30.0)).toFloat(), 0f, 40f, 20f) }
    v.setTag(com.facebook.react.R.id.skew_animation_matrix, m)
    v.setAnimationMatrix(m)
    val node = find(snap(r), 2)!!
    val f = node.getJSONObject("screenFrame")
    assertEquals(103.1, f.getDouble("w"), 0.2)
    assertTrue(node.optBoolean("transformed"))
  }

  @Test fun aTypedTextsColorIsItsSpansNotTheThemes() = onMain {
    // A dark theme makes the field's text color white; React Native colours the typed text with a span
    // (black by default): black is drawn, and reported.
    val r = root()
    val field = EditText(context).child(r, 0, 0, 300, 40, id = 2)
    field.setTextColor(android.graphics.Color.WHITE)
    val typed = android.text.SpannableStringBuilder("hello")
    typed.setSpan(android.text.style.ForegroundColorSpan(android.graphics.Color.BLACK), 0, typed.length, android.text.Spanned.SPAN_INCLUSIVE_INCLUSIVE)
    field.setText(typed, android.widget.TextView.BufferType.EDITABLE)
    val t = Styles.text(field, 1f)!!
    assertEquals("#000000FF", t.getString("color"))
    assertEquals("#000000FF", t.getString("textColor"))
  }

  @Test fun scrollOffsetsAndScrollFlag() = onMain {
    val r = root()
    val scroll = ScrollView(context).child(r, 0, 0, 400, 400, id = 2)
    val content = FrameLayout(context).also { it.id = 3 }
    scroll.addView(content, ViewGroup.LayoutParams(400, 2000))
    place(content, 0, 0, 400, 2000)
    View(context).child(content, 10, 100, 50, 50, id = 4)
    scroll.scrollTo(0, 30)
    val s = snap(r)
    assertTrue(find(s, 2)!!.optBoolean("scroll"))
    assertEquals(30.0, find(s, 2)!!.getJSONObject("contentOffset").getDouble("y"), 0.0)
    assertEquals(30.0, find(s, 4)!!.getJSONObject("scrollOffset").getDouble("y"), 0.0)
    assertEquals(70.0, find(s, 4).rect("frame")!![1], 0.0)
    assertEquals(2000.0, find(s, 2)!!.getJSONObject("contentSize").getDouble("h"), 0.0)
  }

  private fun fps(params: JSONObject): JSONObject {
    var reply = "{}"
    onMain { reply = FpsMeter.command(params) }
    return JSONObject(reply)
  }

  @Test fun fpsRecordsHardwareVsyncFrames() {
    UiTreeQueryCore.fpsReset()
    val started = fps(JSONObject().put("action", "start").put("interval", 250))
    val id = started.getJSONObject("recording").getString("id")
    assertEquals("fps-1", id)
    Thread.sleep(1500)
    val live = fps(JSONObject().put("action", "status"))
    assertTrue("choreographer delivered frames", live.getDouble("fps") > 10)
    assertTrue(live.getDouble("refreshRate") >= 30)
    val rec = fps(JSONObject().put("action", "stop").put("id", id)).getJSONObject("recording")
    assertEquals("stopped", rec.getString("status"))
    assertTrue(rec.getDouble("frames") > 15)
    assertTrue(rec.getDouble("avgFps") <= live.getDouble("refreshRate") + 1)
    assertTrue(rec.getJSONArray("samples").length() >= 4)
    assertTrue(fps(JSONObject().put("action", "read").put("id", id)).has("recording"))
    assertFalse(UiTreeQueryCore.fpsNeedsFrames())
  }

  @Test fun fpsOverlayToggleAndErrors() {
    UiTreeQueryCore.fpsReset()
    assertTrue(fps(JSONObject().put("action", "show")).getBoolean("overlay"))
    assertFalse(fps(JSONObject().put("action", "hide")).getBoolean("overlay"))
    assertEquals("no running recording", fps(JSONObject().put("action", "stop")).getString("error"))
    assertTrue(fps(JSONObject().put("action", "nope")).has("error"))
    assertTrue(fps(JSONObject()).has("refreshRate"))
  }

  @Test fun fpsOverlayIsNotPartOfTheTree() = onMain {
    val r = root()
    TextView(context).also { it.tag = FpsMeter.OVERLAY_TAG; it.id = 77 }.child(r, 0, 0, 40, 20)
    assertNull(find(snap(r), 77))
  }

  @Test fun responseFieldMergeKeepsJsonValid() {
    assertEquals("{\"a\":1,\"screenshot\":{\"w\":1}}", UiTreeQueryClient.withField("{\"a\":1}", "screenshot", "{\"w\":1}"))
    assertEquals("{\"screenshot\":2}", UiTreeQueryClient.withField(" {} ", "screenshot", "2"))
    assertEquals("not json", UiTreeQueryClient.withField("not json", "screenshot", "2"))
    JSONObject(UiTreeQueryClient.withField("{\"joined\":[]}", "k\"ey", "null"))
  }

  @Test fun screenshotOptionsAreClamped() {
    val defaults = Screenshot.Options(null)
    assertEquals(1f, defaults.scale)
    assertEquals(70, defaults.quality)
    assertFalse(defaults.png)
    val wild = Screenshot.Options(JSONObject().put("scale", 1e9).put("quality", -3).put("format", "png"))
    assertEquals(4f, wild.scale)
    assertEquals(10, wild.quality)
    assertTrue(wild.png)
    assertEquals(1f, Screenshot.Options(JSONObject().put("scale", "x")).scale)
  }

  @Test fun screenshotWithoutActivityReportsAnError() {
    val latch = java.util.concurrent.CountDownLatch(1)
    var result: JSONObject? = null
    Screenshot.capture(null, Screenshot.Options(null)) {
      result = it
      latch.countDown()
    }
    assertTrue(latch.await(5, java.util.concurrent.TimeUnit.SECONDS))
    assertEquals("no activity", result!!.getString("error"))
  }

  @Test fun transformedViewsReportTheirBoundingBox() = onMain {
    val r = root()
    View(context).child(r, 30, 30, 60, 60, id = 2).also { it.rotation = 45f }
    val node = find(snap(r), 2)
    assertEquals(84.9, node.rect("frame")!![2], 0.1)
    assertTrue(node!!.optBoolean("transformed"))
  }

  @Test fun identityFields() = onMain {
    val r = root()
    val v = View(context).child(r, 0, 0, 10, 10, id = 9)
    v.setTag(com.facebook.react.R.id.react_test_id, "save")
    v.contentDescription = "Save"
    v.setBackgroundColor(0xFFFF0000.toInt())
    val node = find(snap(r), 9)!!
    assertEquals("save", node.getString("testID"))
    assertEquals("Save", node.getString("label"))
    assertEquals("#FF0000FF", node.getString("backgroundColor"))
  }

  @Test fun textMetricsDetectEllipsisAndPadding() = onMain {
    val r = root()
    TextView(context).child(r, 0, 0, 300, 60, id = 2).also { it.text = "Short" }.also { place(it, 0, 0, 300, 60) }
    val cut = TextView(context).also {
      it.text = "A label that is much too long for its box"
      it.maxLines = 1
      it.ellipsize = TextUtils.TruncateAt.END
    }.child(r, 0, 100, 120, 60, id = 3)
    place(cut, 0, 100, 120, 60)
    val padded = TextView(context).also {
      it.text = "Padding shrinks the room for this text"
      it.setPadding(24, 24, 24, 24)
    }.child(r, 0, 200, 200, 200, id = 4)
    place(padded, 0, 200, 200, 200)
    val s = snap(r)
    val fits = find(s, 2)!!.getJSONObject("textMetrics")
    assertFalse(fits.getBoolean("truncated"))
    val tm = find(s, 3)!!.getJSONObject("textMetrics")
    assertTrue(tm.getBoolean("ellipsized"))
    assertTrue(tm.getBoolean("truncated"))
    assertTrue(tm.getInt("lines") > 1)
    assertEquals(1, tm.getInt("renderedLines"))
    assertTrue(tm.getJSONObject("natural").getDouble("w") > 120)
    assertEquals(listOf(24.0, 224.0, 152.0, 152.0), find(s, 4)!!.getJSONObject("textMetrics").rect("textFrame"))
  }

  @Test fun deepHierarchiesAreCappedAndStillParse() = onMain {
    val r = root()
    var parent: ViewGroup = r
    for (i in 0 until 1000) {
      val next = FrameLayout(context).child(parent, 0, 0, 10, 10, id = 10 + i)
      parent = next
    }
    val s = snap(r)
    assertNotNull(find(s, 10 + NativeTree.MAX_DEPTH - 1)?.opt("childrenOmitted"))
    assertTrue(throughCore(s).has("joined"))
  }

  @Test fun helloIdentifiesTheInstall() {
    val app = context.applicationContext as Application
    val hello = UiTreeQueryClient.helloMessage(app)
    assertEquals("hello", hello.getString("type"))
    assertEquals("android", hello.getString("platform"))
    assertEquals("dp", hello.getString("units"))
    for (key in listOf("bundleId", "appName", "deviceId", "sessionId", "os", "model", "deviceName")) {
      assertTrue(key, hello.optString(key).isNotEmpty())
    }
    assertEquals(hello.getString("sessionId"), UiTreeQueryClient.helloMessage(app).getString("sessionId"))
    assertEquals("android", UiTreeQueryClient.helloMessage(null).getString("platform"))
  }

  @Test fun coreRejectsNothingItCannotParse() {
    for (input in listOf("", "null", "{", "[1,2", "\u0000", "{\"windows\":[{\"frame\":1e999}]}")) {
      JSONObject(UiTreeQueryCore.build("tree", input, input, input, input)!!)
    }
    assertNotNull(UiTreeQueryCore.build("tree", "{}", "{\"windows\":[]}", "{\"nodes\":[{\"parent\":-1,\"kind\":3,\"text\":\"😀\"}]}", "é"))
  }

  /**
   * Fuzz: random view trees with hostile geometry must always snapshot to JSON that the core accepts.
   * Iterations: 150 by default, 3000 with the instrumentation argument fuzz=1. Seed: fuzzSeed.
   */
  @Test fun fuzzRandomHierarchies() {
    val args = InstrumentationRegistry.getArguments()
    val iterations = if (args.getString("fuzz") != null) 3000 else 150
    val seed = args.getString("fuzzSeed")?.toLongOrNull() ?: System.currentTimeMillis()
    val rng = Random(seed)
    val extremes = floatArrayOf(0f, 1f, -1f, 44f, 400f, -400f, 1e6f, -1e9f, 3e38f, Float.NaN, Float.POSITIVE_INFINITY, Float.NEGATIVE_INFINITY)
    fun pick() = if (rng.nextBoolean()) rng.nextInt(-500, 1500).toFloat() else extremes[rng.nextInt(extremes.size)]
    fun size() = if (rng.nextInt(5) == 0) intArrayOf(0, 1, 100_000, 1 shl 20)[rng.nextInt(4)] else rng.nextInt(0, 800)
    repeat(iterations) { i ->
      onMain {
        val r = root(rng.nextInt(1, 1500), rng.nextInt(1, 3000))
        val views = mutableListOf<ViewGroup>(r)
        repeat(rng.nextInt(1, 40)) { n ->
          val v: View = when (rng.nextInt(4)) {
            0 -> ScrollView(context)
            1 -> TextView(context).also {
              it.text = "word ".repeat(rng.nextInt(0, 40))
              it.maxLines = rng.nextInt(1, 4)
              if (rng.nextBoolean()) it.ellipsize = TextUtils.TruncateAt.END
              it.setPadding(rng.nextInt(-5, 50), rng.nextInt(0, 50), rng.nextInt(0, 50), rng.nextInt(0, 50))
            }
            2 -> FrameLayout(context).also { it.clipChildren = rng.nextBoolean() }
            else -> View(context)
          }
          v.id = n + 1
          val parent = views[rng.nextInt(views.size)]
          if (parent is ScrollView && parent.childCount > 0) return@repeat
          parent.addView(v, ViewGroup.LayoutParams(size(), size()))
          place(v, rng.nextInt(-2000, 2000), rng.nextInt(-2000, 2000), size(), size())
          v.visibility = intArrayOf(View.VISIBLE, View.VISIBLE, View.INVISIBLE, View.GONE)[rng.nextInt(4)]
          // Setters may reject hostile values; only the snapshot is required to never fail.
          runCatching { v.alpha = floatArrayOf(1f, 0.5f, 0f, Float.NaN, -1f)[rng.nextInt(5)] }
          if (rng.nextInt(4) == 0) {
            runCatching { v.rotation = pick() }
            runCatching { v.scaleX = pick() }
            runCatching { v.translationY = pick() }
          }
          if (v is ScrollView || rng.nextInt(6) == 0) runCatching { v.scrollTo(rng.nextInt(-100, 5000), rng.nextInt(-100, 5000)) }
          if (v is ViewGroup) views += v
        }
        try {
          val s = snap(r, density = floatArrayOf(1f, 2.625f, 3f, 0f, Float.NaN)[rng.nextInt(5)], origin = floatArrayOf(pick(), pick()), visibleOnly = rng.nextBoolean())
          throughCore(s)
        } catch (t: Throwable) {
          fail("iteration $i failed with $t; rerun with -Pandroid.testInstrumentationRunnerArguments.fuzzSeed=$seed")
        }
      }
    }
  }
}
