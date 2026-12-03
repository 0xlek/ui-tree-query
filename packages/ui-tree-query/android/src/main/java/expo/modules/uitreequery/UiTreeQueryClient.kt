package expo.modules.uitreequery

import android.app.Activity
import android.app.Application
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import expo.modules.kotlin.AppContext
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import org.json.JSONObject
import java.lang.ref.WeakReference
import java.util.UUID
import java.util.concurrent.TimeUnit

object UiTreeQueryClient {
  private const val META_URL = "expo.modules.uitreequery.URL"
  private const val META_LABEL = "expo.modules.uitreequery.LABEL"
  private const val DEFAULT_URL = "ws://10.0.2.2:8347"
  private const val JS_TIMEOUT_MS = 3000L

  private val main = Handler(Looper.getMainLooper())
  // The C++ join (pure: two JSON strings in, one out) runs here, off the main thread.
  private val joinExecutor = java.util.concurrent.Executors.newSingleThreadExecutor()
  private val http by lazy { OkHttpClient.Builder().readTimeout(0, TimeUnit.MILLISECONDS).build() }
  private var app: Application? = null
  private var ws: WebSocket? = null
  private var activity = WeakReference<Activity>(null)
  private var appContext = WeakReference<AppContext>(null)
  private val sessionId = UUID.randomUUID().toString()

  fun attach(ctx: AppContext) { appContext = WeakReference(ctx) }

  fun detach(ctx: AppContext) { if (appContext.get() === ctx) appContext = WeakReference(null) }

  fun start(application: Application) {
    if (app != null) return
    app = application
    application.registerActivityLifecycleCallbacks(object : Application.ActivityLifecycleCallbacks {
      override fun onActivityResumed(a: Activity) {
        activity = WeakReference(a)
        FrameTimes.onActivityResumed()
      }
      override fun onActivityCreated(a: Activity, b: Bundle?) {}
      // In the background = no activity of the app started (multi-window keeps several started).
      override fun onActivityStarted(a: Activity) {
        if (startedActivities++ == 0) foregroundAt = System.currentTimeMillis().toDouble()
      }
      override fun onActivityPaused(a: Activity) {}
      override fun onActivityStopped(a: Activity) {
        startedActivities = maxOf(0, startedActivities - 1)
        if (startedActivities == 0) backgroundAt = System.currentTimeMillis().toDouble()
      }
      override fun onActivitySaveInstanceState(a: Activity, b: Bundle) {}
      override fun onActivityDestroyed(a: Activity) {}
    })
    FpsMeter.activityProvider = { currentActivity() }
    FrameTimes.activityProvider = { currentActivity() }
    startPerf(application)
    connect()
  }

  // ---- uitq perf: the C++ core writes chunks to app storage; this thread sends them, one at a time.
  @Volatile private var liveSocket: WebSocket? = null
  private val ackExecutor = java.util.concurrent.Executors.newSingleThreadExecutor()

  private fun startPerf(application: Application) {
    try {
      val dir = java.io.File(application.noBackupFilesDir, "uitq/perf")
      dir.mkdirs()
      UiTreeQueryCore.perfConfigure(dir.absolutePath)
    } catch (_: Throwable) {
      return
    }
    Thread({
      while (true) {
        if (liveSocket == null) {
          try { Thread.sleep(250) } catch (_: InterruptedException) {}
          continue
        }
        val body = try { UiTreeQueryCore.perfNextChunk(500) } catch (_: Throwable) { null } ?: continue
        val socket = liveSocket
        if (socket == null || !socket.send("{\"type\":\"perfChunk\",\"chunk\":$body}")) UiTreeQueryCore.perfResend()
      }
    }, "uitq-perf-send").apply { isDaemon = true; start() }
    startJsProbe()
  }

  /** While perf records: one tiny job at a time on the JS thread, every 16 ms; how late it runs is how
   *  long the JS thread was busy (a long task, with no commit to show for it). */
  private val probeInFlight = java.util.concurrent.atomic.AtomicBoolean(false)
  @Volatile private var probeSentAt = 0.0
  private fun startJsProbe() {
    Thread({
      while (true) {
        try { Thread.sleep(16) } catch (_: InterruptedException) {}
        val active = try { UiTreeQueryCore.perfActive() } catch (_: Throwable) { false }
        if (!active) {
          try { Thread.sleep(250) } catch (_: InterruptedException) {}
          continue
        }
        // A job that never ran (its runtime was replaced by a reload) does not hold the probe up.
        if (probeInFlight.get() && UiTreeQueryCore.perfNowMs() - probeSentAt > 10_000) probeInFlight.set(false)
        if (!probeInFlight.compareAndSet(false, true)) continue
        probeSentAt = UiTreeQueryCore.perfNowMs()
        val runtime = appContext.get()?.runtime
        if (runtime == null) {
          probeInFlight.set(false)
          continue
        }
        val sent = UiTreeQueryCore.perfNowMs()
        try {
          runtime.schedule {
            try { UiTreeQueryCore.perfJsProbe(sent) } catch (_: Throwable) {}
            probeInFlight.set(false)
          }
        } catch (_: Throwable) {
          probeInFlight.set(false)
        }
      }
    }, "uitq-js-probe").apply { isDaemon = true; start() }
  }

  /** start / stop / status / resume: on the JS thread (the render recorder lives in the JS runtime). */
  private fun runPerf(params: String, done: (String) -> Unit) {
    val app = appContext.get()
    val runtime = app?.runtime
    if (runtime == null) return done("{\"ok\":false,\"error\":\"JS runtime not available\"}")
    try {
      runtime.schedule {
        val body = try {
          val ptr = (app.reactContext as? com.facebook.react.bridge.ReactContext)?.javaScriptContextHolder?.get() ?: 0L
          if (ptr == 0L) "{\"ok\":false,\"error\":\"JS runtime not available\"}" else UiTreeQueryCore.perfCommand(ptr, params) ?: "{\"ok\":false}"
        } catch (t: Throwable) {
          "{\"ok\":false,\"error\":${JSONObject.quote(t.message ?: t.toString())}}"
        }
        main.post { done(body) }
      }
    } catch (t: Throwable) {
      done("{\"ok\":false,\"error\":${JSONObject.quote(t.message ?: t.toString())}}")
    }
  }

  /** `uitq startup`: records the UIManager's mounts from now on (on the JS thread). */
  fun attachStartup() {
    val app = appContext.get() ?: return
    try {
      app.runtime.schedule {
        val ptr = (app.reactContext as? com.facebook.react.bridge.ReactContext)?.javaScriptContextHolder?.get() ?: 0L
        if (ptr != 0L) UiTreeQueryCore.startupAttach(ptr)
      }
    } catch (_: Throwable) {
    }
  }

  /** A recording stored before a restart or a JS reload goes on (does nothing otherwise). */
  fun resumePerf() {
    main.post { runPerf("{\"action\":\"resume\"}") {} }
  }

  private fun metaData(key: String, a: Application? = app): String? {
    a ?: return null
    return try {
      val info = if (Build.VERSION.SDK_INT >= 33) {
        a.packageManager.getApplicationInfo(a.packageName, PackageManager.ApplicationInfoFlags.of(PackageManager.GET_META_DATA.toLong()))
      } else {
        @Suppress("DEPRECATION")
        a.packageManager.getApplicationInfo(a.packageName, PackageManager.GET_META_DATA)
      }
      info.metaData?.getString(key)
    } catch (_: Throwable) {
      null
    }
  }

  private fun url(): String = metaData(META_URL) ?: DEFAULT_URL

  /** Everything the server needs to register this app install on this device uniquely and describe it. */
  fun helloMessage(a: Application? = app): JSONObject {
    val hello = JSONObject()
      .put("type", "hello")
      .put("protocol", 2)
      .put("platform", "android")
      .put("os", "Android ${Build.VERSION.RELEASE}")
      .put("model", "${Build.MANUFACTURER} ${Build.MODEL}")
      .put("emulator", isEmulator())
      .put("sessionId", sessionId)
      .put("units", "dp")
    if (a == null) return hello
    val pm = a.packageManager
    val pkg = try {
      if (Build.VERSION.SDK_INT >= 33) pm.getPackageInfo(a.packageName, PackageManager.PackageInfoFlags.of(0))
      else @Suppress("DEPRECATION") pm.getPackageInfo(a.packageName, 0)
    } catch (_: Throwable) {
      null
    }
    val versionCode = when {
      pkg == null -> ""
      Build.VERSION.SDK_INT >= 28 -> pkg.longVersionCode.toString()
      else -> @Suppress("DEPRECATION") pkg.versionCode.toString()
    }
    hello
      .put("bundleId", a.packageName)
      .put("appName", a.applicationInfo.loadLabel(pm).toString())
      .put("appVersion", pkg?.versionName ?: "")
      .put("buildNumber", versionCode)
      .put("deviceId", Settings.Secure.getString(a.contentResolver, Settings.Secure.ANDROID_ID) ?: "")
      .put("deviceName", Settings.Global.getString(a.contentResolver, Settings.Global.DEVICE_NAME) ?: "${Build.MANUFACTURER} ${Build.MODEL}")
    metaData(META_LABEL, a)?.takeIf { it.isNotEmpty() }?.let { hello.put("label", it) }
    return hello
  }

  private fun isEmulator(): Boolean =
    Build.FINGERPRINT.startsWith("generic") || Build.FINGERPRINT.contains("emulator") ||
      Build.HARDWARE == "ranchu" || Build.HARDWARE == "goldfish" || Build.PRODUCT.contains("sdk")

  private fun connect() {
    val req = Request.Builder().url(url()).build()
    ws = http.newWebSocket(req, object : WebSocketListener() {
      override fun onOpen(webSocket: WebSocket, response: Response) {
        webSocket.send(helloMessage().toString())
        try { UiTreeQueryCore.perfResend() } catch (_: Throwable) {}
        liveSocket = webSocket
        resumePerf()
      }

      override fun onMessage(webSocket: WebSocket, text: String) {
        main.post { handle(webSocket, text) }
      }

      override fun onClosed(webSocket: WebSocket, code: Int, reason: String) = retry(webSocket)

      override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) = retry(webSocket)
    })
  }

  private fun retry(socket: WebSocket) {
    if (liveSocket === socket) liveSocket = null
    main.post {
      if (ws !== socket) return@post
      ws = null
      main.postDelayed({ connect() }, 2000)
    }
  }

  private val pendingMarks = java.util.concurrent.ConcurrentHashMap<String, Long>()

  /** Sends replies; an action that opened a perf interaction and then failed takes it back. */
  private class Replies(private val ws: WebSocket) {
    fun send(raw: String): Boolean {
      if (pendingMarks.isNotEmpty()) {
        for ((rid, mark) in pendingMarks) {
          val head = "{\"type\":\"response\",\"id\":$rid,"
          if (!raw.startsWith(head)) continue
          pendingMarks.remove(rid)
          if (raw.startsWith("\"ok\":false", head.length) || raw.contains("\"result\":{\"ok\":false")) UiTreeQueryCore.perfUnmark(mark)
          break
        }
      }
      return ws.send(raw)
    }
  }

  /**
   * The smallest (arrival - sentAt) seen on this connection: the clock difference plus the shortest
   * delivery time. Learned from the server's `clock` message right after hello.
   */
  private var minDeliveryMs: Double? = null
  /** The app's last stay in the background (local epoch ms), from the activity lifecycle. */
  @Volatile internal var backgroundAt: Double? = null
  @Volatile internal var foregroundAt: Double? = null
  private var startedActivities = 0

  /**
   * A command that arrived later than the server waits for its answer is not run when the app was in
   * the background at the time it should have arrived: the CLI already reported it as not answered.
   * Late without a stay in the background means a clock moved: the delivery time is learned again.
   */
  private fun isStale(req: JSONObject): Boolean {
    if (!req.has("sentAt")) return false
    val now = System.currentTimeMillis().toDouble()
    val sentAt = req.optDouble("sentAt")
    val delta = now - sentAt
    if (req.optString("type") == "clock") {
      minDeliveryMs = delta
      return false
    }
    if (!req.has("limitMs")) return false
    val fastest = minOf(minDeliveryMs ?: delta, delta)
    minDeliveryMs = fastest
    if (delta - fastest <= req.optDouble("limitMs")) return false
    // Queued while in the background: it was due after the app left, and it arrives before the app is
    // seen back or in the burst right after (a clock that moved meanwhile is relearned after it).
    val due = sentAt + fastest
    val bg = backgroundAt
    val fg = foregroundAt ?: 0.0
    if (bg != null && due >= bg - 1000 && (fg <= bg || now - fg <= 5000)) return true
    minDeliveryMs = delta
    return false
  }

  private fun handle(webSocket: WebSocket, text: String) {
    val socket = Replies(webSocket)
    val req = try { JSONObject(text) } catch (_: Throwable) { return }
    if (req.optString("type") == "perfAck") {
      // The server stored a chunk: deleted here. A recording the server ended meanwhile is stopped.
      ackExecutor.execute {
        val stop = try { UiTreeQueryCore.perfAck(text) } catch (_: Throwable) { 0 }
        if (stop == 1) main.post { runPerf("{\"action\":\"stop\"}") {} }
      }
      return
    }
    if (req.optString("type") == "clock") {
      isStale(req)
      return
    }
    val id = JSONObject.wrap(req.opt("id"))?.let { if (it is String) JSONObject.quote(it) else it.toString() } ?: "null"
    val cmd = req.optString("cmd")
    if (isStale(req)) {
      android.util.Log.w("uitq", "dropped $cmd $id: it arrived after the server stopped waiting for it")
      return
    }
    val params = req.optJSONObject("params") ?: JSONObject()
    params.put("cmd", cmd)

    // Actions that are interactions in a running `uitq perf` recording (touches and gestures mark
    // themselves natively; the direct tap marks itself in the core).
    // A scroll sent again by the same command (on to the end of a list that grew) is not a new one.
    if (cmd in setOf("open", "back", "scroll", "focus", "type", "blur") && !params.optBoolean("again")) {
      val what = params.optString("testID").ifEmpty { params.optString("url") }
      val label = if (what.isEmpty()) cmd else "${if (cmd == "open") "nav" else cmd} $what"
      val mark = UiTreeQueryCore.perfMark(label)
      if (mark != 0L) {
        // Taken back if the action fails (see Replies).
        if (pendingMarks.size > 200) pendingMarks.clear()
        pendingMarks[id] = mark
      }
    }
    when (cmd) {
      "ping" -> socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"pong\":true}")
      "fps" -> socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":${FpsMeter.command(params)}}")
      "frames" -> FrameTimes.command(params) { reply -> socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$reply}") }
      "trace" -> {
        val payload = JSONObject(params.toString()).apply { remove("cmd") }
        val run = {
          val reply = UiTreeQueryCore.traceCommand(payload.toString(), System.currentTimeMillis().toDouble())
          socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$reply}")
        }
        // A dump reads and analyses up to the whole buffer: off the main thread, which keeps drawing
        // (and sampling). Start, stop and watch change what the main thread's sampler reads: on main.
        if (payload.optString("action") == "dump") {
          Thread({ run() }, "uitq-trace-dump").start()
        } else {
          run()
          FpsMeter.ensureFrameSource()  // a recording started or stopped: frame sampling follows
        }
      }
      "screenshot" -> Screenshot.capture(currentActivity(), Screenshot.Options(params, Screenshot.density(currentActivity()))) { shot ->
        socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":{\"screenshot\":$shot}}")
      }
      "tree", "measure", "fits", "squeezed", "testids", "styles", "covered", "layers", "touchmap", "pressstate", "align", "perfnodes" -> {
        // The React walk first (JS thread), then the native snapshot (and screenshot) on the main
        // thread when the walk's answer arrives: the two describe the screen within a frame of each
        // other. The C++ join then runs off the main thread.
        val tracing = UiTreeQueryCore.traceRunning()
        val shotOptions = params.optJSONObject("screenshot") ?: if (params.optBoolean("screenshot", false)) JSONObject() else null
        params.remove("screenshot")
        val paramsJson = params.toString()
        reactWalk(cmd) { walk, error ->
          // The walk's own time on the JS thread (not the wait for the thread, which is the app's).
          val jsMs = if (walk != 0L) UiTreeQueryCore.reactWalkMs(walk) else 0.0
          val a = currentActivity()
          val uiStart = android.os.SystemClock.elapsedRealtimeNanos()
          val ctx = appContext.get()?.reactContext as? com.facebook.react.bridge.ReactContext
          // pressstate reads React state only: no native snapshot, so (almost) no UI-thread time.
          val nativeJson = if (cmd == "pressstate") {
            val tag = JsResponder.tag(ctx)
            if (tag != null) "{\"jsResponderTag\":$tag}" else "{}"
          } else {
            val fabric = ctx?.let { com.facebook.react.uimanager.UIManagerHelper.getUIManager(it, com.facebook.react.uimanager.common.UIManagerType.FABRIC) }
            NativeTree.fabricView = fabric?.let { f -> { tag: Int -> f.resolveView(tag) } }
            NativeTree.withText = cmd !in setOf("layers", "touchmap", "covered")
            NativeTree.textAt = params.optJSONObject("at")?.takeIf { cmd == "layers" }?.let { at ->
              android.graphics.PointF(at.optDouble("x", Double.NaN).toFloat(), at.optDouble("y", Double.NaN).toFloat()).takeIf { it.x.isFinite() && it.y.isFinite() }
            }
            try {
              NativeTree.snapshot(a, params.optBoolean("visibleOnly", true)).toString()
            } catch (t: Throwable) {
              // The walk (and the shadow trees it holds) is freed, not leaked.
              if (walk != 0L) UiTreeQueryCore.reactWalkFree(walk)
              socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":{\"error\":${JSONObject.quote(t.message ?: t.toString())}}}")
              return@reactWalk
            } finally {
              NativeTree.fabricView = null
              NativeTree.withText = true
              NativeTree.textAt = null
            }
          }
          // While a trace records, stamp this read into it: drops it causes are the tool's, not the app's.
          if (tracing) UiTreeQueryCore.traceToolRead(cmd, (android.os.SystemClock.elapsedRealtimeNanos() - uiStart) / 1e6, jsMs)
          var body: String? = null
          var shot: JSONObject? = null
          var shotPending = shotOptions != null
          val reply = {
            val b = body
            if (b != null && !shotPending) {
              val result = shot?.let { withField(b, "screenshot", it.toString()) } ?: b
              socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$result}")
            }
          }
          if (shotOptions != null) {
            Screenshot.capture(a, Screenshot.Options(shotOptions)) { s ->
              shot = s
              shotPending = false
              reply()
            }
          }
          joinExecutor.execute {
            val built = (UiTreeQueryCore.buildWalk(cmd, paramsJson, nativeJson, walk, error) ?: "{}").trimEnd()
            main.post {
              body = built
              reply()
            }
          }
        }
      }
      "focus", "type", "blur" -> {
        params.remove("cmd")
        val result = try { TextInputs.command(cmd, params, currentActivity()) } catch (t: Throwable) {
          JSONObject().put("ok", false).put("error", t.message ?: t.toString())
        }
        socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$result}")
      }
      "scrollstate" -> {
        val start = android.os.SystemClock.elapsedRealtimeNanos()
        val tags = params.optJSONArray("tags")?.let { a -> (0 until a.length()).mapNotNull { a.optInt(it, -1).takeIf { t -> t > 0 } } }
        val result = JSONObject().put("scrollers", NativeTree.scrollState(currentActivity(), tags)).toString()
        // A read on the UI thread while a trace records: stamped, so its cost is the tool's.
        if (UiTreeQueryCore.traceRunning()) UiTreeQueryCore.traceToolRead("scrollstate", (android.os.SystemClock.elapsedRealtimeNanos() - start) / 1e6, 0.0)
        socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$result}")
      }
      "gesture" -> {
        params.remove("cmd")
        GesturePlayer.play(currentActivity(), params.toString()) { result ->
          socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$result}")
        }
      }
      "touch" -> {
        params.remove("cmd")
        if (params.optString("phase") == "await") {
          TouchInjector.awaitLift { result -> socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$result}") }
          return
        }
        val result = TouchInjector.inject(currentActivity(), params)
        socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$result}")
      }
      "open" -> {
        // A deep link into the app, the way the system delivers one (expo-router / Linking route it).
        val a = currentActivity()
        val url = params.optString("url")
        val result = try {
          if (a == null) throw IllegalStateException("no activity")
          val intent = android.content.Intent(android.content.Intent.ACTION_VIEW, android.net.Uri.parse(url)).setPackage(a.packageName)
          a.startActivity(intent)
          JSONObject().put("ok", true).put("action", "open")
        } catch (e: Throwable) {
          JSONObject().put("ok", false).put("error", e.message ?: "could not open $url")
        }
        socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$result}")
      }
      "back" -> {
        // The system back key, sent to the window on top (a Modal is its own dialog window): the
        // dialog or the activity handles it as it would a real back press.
        val a = currentActivity()
        val top = a?.let { NativeTree.rootViews(it).lastOrNull { v -> v.isShown } }
        val result = if (top == null) JSONObject().put("ok", false).put("error", "no window") else {
          val now = android.os.SystemClock.uptimeMillis()
          val down = android.view.KeyEvent(now, now, android.view.KeyEvent.ACTION_DOWN, android.view.KeyEvent.KEYCODE_BACK, 0)
          val up = android.view.KeyEvent(now, now + 50, android.view.KeyEvent.ACTION_UP, android.view.KeyEvent.KEYCODE_BACK, 0)
          top.dispatchKeyEvent(down)
          top.dispatchKeyEvent(up)
          JSONObject().put("ok", true).put("action", "back").put("window", top.javaClass.simpleName)
        }
        socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$result}")
      }
      "screens" -> {
        val a = currentActivity()
        val list = if (a == null) org.json.JSONArray() else NativeTree.screens(a)
        socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":${JSONObject().put("ok", true).put("screens", list)}}")
      }
      "startup" -> {
        val body = try { UiTreeQueryCore.startupDump() } catch (_: Throwable) { null } ?: "{\"ok\":false}"
        socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$body}")
      }
      "perfflush" -> joinExecutor.execute {
        // Writes what is recorded so far as a chunk (the drain thread's work): never on main or JS.
        val body = try { UiTreeQueryCore.perfFlush(2000) } catch (_: Throwable) { null } ?: "{\"ok\":false}"
        main.post { socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$body}") }
      }
      "perf" -> {
        params.remove("cmd")
        val reply = { body: String -> socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$body}") }
        if (params.optString("action") == "mark") {
          UiTreeQueryCore.perfMark(params.optString("label", "mark"))
          reply("{\"ok\":true,\"action\":\"mark\"}")
        } else {
          runPerf(params.toString()) { reply(it) }
        }
      }
      "tap", "scroll", "route" -> {
        params.put("action", cmd)
        params.remove("cmd")
        reactAction(params.toString()) { result, error ->
          val body = result ?: "{\"ok\":false,\"error\":${JSONObject.quote(error ?: "no result")}}"
          socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":true,\"platform\":\"android\",\"result\":$body}")
        }
      }
      else -> socket.send("{\"type\":\"response\",\"id\":$id,\"ok\":false,\"error\":\"unknown cmd\"}")
    }
  }

  private fun currentActivity(): Activity? = activity.get() ?: appContext.get()?.currentActivity

  /** Adds `"key":value` to a serialized JSON object without re-parsing it. */
  internal fun withField(objectJson: String, key: String, valueJson: String): String {
    val trimmed = objectJson.trim()
    if (!trimmed.startsWith("{") || !trimmed.endsWith("}")) return objectJson
    val inner = trimmed.substring(1, trimmed.length - 1).trim()
    return "{" + inner + (if (inner.isEmpty()) "" else ",") + JSONObject.quote(key) + ":" + valueJson + "}"
  }

  /**
   * The React side of a read: a native fiber walk on the JS thread (C++ through JSI, no script), with
   * the committed Fabric roots. `done` runs on main with the walk handle (0 on failure), which must go
   * to UiTreeQueryCore.buildWalk; a walk that arrives after the timeout is freed here.
   */
  private fun reactWalk(cmd: String, done: (Long, String?) -> Unit) {
    val app = appContext.get()
    val runtime = app?.runtime ?: return done(0L, "JS runtime not available")
    var finished = false
    val finish = { w: Long, e: String? ->
      main.post {
        if (finished) {
          if (w != 0L) UiTreeQueryCore.reactWalkFree(w)
        } else {
          finished = true
          done(w, e)
        }
      }
    }
    main.postDelayed({ finish(0L, "JS thread did not respond in ${JS_TIMEOUT_MS / 1000}s") }, JS_TIMEOUT_MS)
    try {
      runtime.schedule {
        // Nothing may escape onto the JS thread.
        try {
          val react = app.reactContext as? com.facebook.react.bridge.ReactContext
          val ptr = react?.javaScriptContextHolder?.get() ?: 0L
          if (ptr == 0L) finish(0L, "JS runtime not available")
          else {
            val w = UiTreeQueryCore.reactWalk(ptr, cmd)
            finish(w, if (w == 0L) "walker-failed" else null)
          }
        } catch (t: Throwable) {
          finish(0L, t.message ?: t.toString())
        }
      }
    } catch (t: Throwable) {
      finish(0L, t.message ?: t.toString())
    }
  }

  /** tap (its direct onPress call), scroll and route, natively on the JS thread (C++ through JSI). */
  private fun reactAction(params: String, done: (String?, String?) -> Unit) {
    val app = appContext.get()
    val runtime = app?.runtime ?: return done(null, "JS runtime not available")
    var finished = false
    val finish = { r: String?, e: String? ->
      main.post {
        if (!finished) {
          finished = true
          done(r, e)
        }
      }
    }
    // Not run once the reply said it was not (0 waiting, 1 running, 2 timed out): a retry after the
    // timeout must not press twice. Once it runs, its own result is the reply.
    val state = java.util.concurrent.atomic.AtomicInteger(0)
    main.postDelayed({
      if (state.compareAndSet(0, 2)) finish(null, "JS thread did not respond in ${JS_TIMEOUT_MS / 1000}s; the action was not performed")
    }, JS_TIMEOUT_MS)
    try {
      runtime.schedule {
        if (!state.compareAndSet(0, 1)) return@schedule
        try {
          val react = app.reactContext as? com.facebook.react.bridge.ReactContext
          val ptr = react?.javaScriptContextHolder?.get() ?: 0L
          if (ptr == 0L) finish(null, "JS runtime not available")
          else finish(UiTreeQueryCore.reactAction(ptr, params), null)
        } catch (t: Throwable) {
          finish(null, t.message ?: t.toString())
        }
      }
    } catch (t: Throwable) {
      finish(null, t.message ?: t.toString())
    }
  }
}
