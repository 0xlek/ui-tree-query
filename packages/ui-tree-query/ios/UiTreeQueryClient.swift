import ExpoModulesCore
import UIKit

final class UiTreeQueryClient: NSObject {
  static let shared = UiTreeQueryClient()

  weak var appContext: AppContext?
  private var task: URLSessionWebSocketTask?
  private var started = false
  // The delegate says when a socket opened (a connect to an unreachable server can hang until
  // URLSession's 60 s timeout; see connect()).
  private lazy var session = URLSession(configuration: .default, delegate: self, delegateQueue: nil)
  private var openedTask: URLSessionWebSocketTask?
  private let jsTimeout: TimeInterval = 3

  private let sessionId = UUID().uuidString

  private var url: URL {
    if let s = Bundle.main.object(forInfoDictionaryKey: "UiTreeQueryURL") as? String, let u = URL(string: s) {
      return u
    }
    return URL(string: "ws://localhost:8347")!
  }

  /// Everything the server needs to register this app install on this device uniquely and describe it.
  func helloMessage() -> [String: Any] {
    let info = Bundle.main.infoDictionary ?? [:]
    let env = ProcessInfo.processInfo.environment
    let device = UIDevice.current
    let simulatorId = env["SIMULATOR_UDID"]
    var hello: [String: Any] = [
      "type": "hello",
      "protocol": 2,
      "platform": "ios",
      "bundleId": Bundle.main.bundleIdentifier ?? "",
      "appName": (info["CFBundleDisplayName"] as? String) ?? (info["CFBundleName"] as? String) ?? "",
      "appVersion": (info["CFBundleShortVersionString"] as? String) ?? "",
      "buildNumber": (info["CFBundleVersion"] as? String) ?? "",
      "deviceId": simulatorId ?? device.identifierForVendor?.uuidString ?? "",
      "deviceName": env["SIMULATOR_DEVICE_NAME"] ?? device.name,
      "model": env["SIMULATOR_MODEL_IDENTIFIER"] ?? Self.modelIdentifier(),
      "os": "iOS \(device.systemVersion)",
      "emulator": simulatorId != nil,
      "sessionId": sessionId,
      "units": "pt",
    ]
    if let label = Bundle.main.object(forInfoDictionaryKey: "UiTreeQueryLabel") as? String, !label.isEmpty {
      hello["label"] = label
    }
    return hello
  }

  private static func modelIdentifier() -> String {
    var info = utsname()
    uname(&info)
    return withUnsafeBytes(of: &info.machine) { raw in
      String(decoding: raw.prefix(while: { $0 != 0 }), as: UTF8.self)
    }
  }

  func start() {
    DispatchQueue.main.async {
      guard !self.started else { return }
      self.started = true
      Self.observeLifecycle()
      TextInputs.startTracking()
      self.startPerf()
      self.connect()
    }
  }

  private func connect() {
    let t = session.webSocketTask(with: url)
    task = t
    t.resume()
    // Not open within 5 s (the server is restarting, or the network drops the attempt): start over
    // rather than wait for URLSession's 60 s timeout. Cancelling fails the receive below, which reconnects.
    DispatchQueue.main.asyncAfter(deadline: .now() + 5) { [weak self] in
      guard let self, self.task === t, self.openedTask !== t else { return }
      t.cancel()
    }
    send(t, object: helloMessage())
    UiTreeQueryPerfResend()
    senderLock.lock()
    senderTask = t
    senderLock.unlock()
    receive(t)
    resumePerf()
  }

  // ---- uitq perf: the C++ core writes chunks to app storage; this thread sends them, one at a time.
  private var senderTask: URLSessionWebSocketTask?
  private let senderLock = NSLock()

  private func startPerf() {
    let fm = FileManager.default
    guard let support = fm.urls(for: .applicationSupportDirectory, in: .userDomainMask).first else { return }
    var root = support.appendingPathComponent("uitq", isDirectory: true)
    let dir = root.appendingPathComponent("perf", isDirectory: true)
    try? fm.createDirectory(at: dir, withIntermediateDirectories: true, attributes: [.protectionKey: FileProtectionType.completeUntilFirstUserAuthentication])
    var values = URLResourceValues()
    values.isExcludedFromBackup = true
    try? root.setResourceValues(values)
    UiTreeQueryPerfConfigure(dir.path)
    let thread = Thread { [weak self] in
      while true {
        guard let self else { return }
        self.senderLock.lock()
        let live = self.senderTask
        self.senderLock.unlock()
        guard live != nil else {
          Thread.sleep(forTimeInterval: 0.25)
          continue
        }
        guard let out = UiTreeQueryPerfNextChunk(500) else { continue }
        let body = String(cString: out)
        UiTreeQueryFree(out)
        self.senderLock.lock()
        let t = self.senderTask
        self.senderLock.unlock()
        guard let t else {
          UiTreeQueryPerfResend()
          continue
        }
        t.send(.string("{\"type\":\"perfChunk\",\"chunk\":\(body)}")) { error in
          if error != nil { UiTreeQueryPerfResend() }
        }
      }
    }
    thread.name = "uitq-perf-send"
    thread.qualityOfService = .utility
    thread.start()
    startJsProbe()
  }

  /// While perf records: one tiny job at a time on the JS thread, every 16 ms; how late it runs is how
  /// long the JS thread was busy (a long task, with no commit to show for it).
  private let probeLock = NSLock()
  private var probeInFlight = false
  private var probeSentAt = 0.0
  private var probeTimer: DispatchSourceTimer?
  private func startJsProbe() {
    // A timer at user-interactive priority: a utility thread's sleeps stretch past a 100 ms
    // long task on a loaded device (or simulator host), and a stall nobody queued a probe in is missed.
    let timer = DispatchSource.makeTimerSource(flags: .strict, queue: DispatchQueue.global(qos: .userInteractive))
    timer.schedule(deadline: .now() + 0.016, repeating: 0.016, leeway: .milliseconds(2))
    timer.setEventHandler { [weak self] in
      guard let self, UiTreeQueryPerfActive() != 0 else { return }
      self.probeLock.lock()
      // A job that never ran (its runtime was replaced by a reload) does not hold the probe up.
      if self.probeInFlight && UiTreeQueryPerfNowMs() - self.probeSentAt > 10_000 { self.probeInFlight = false }
      let busy = self.probeInFlight
      if !busy {
        self.probeInFlight = true
        self.probeSentAt = UiTreeQueryPerfNowMs()
      }
      self.probeLock.unlock()
      if busy { return }
      guard let runtime = try? self.appContext?.runtime else {
        self.probeLock.lock(); self.probeInFlight = false; self.probeLock.unlock()
        return
      }
      let sent = UiTreeQueryPerfNowMs()
      runtime.schedule { [weak self] in
        UiTreeQueryPerfJsProbe(sent)
        guard let self else { return }
        self.probeLock.lock(); self.probeInFlight = false; self.probeLock.unlock()
      }
    }
    timer.resume()
    probeTimer = timer
  }

  /// start / stop / status / resume: on the JS thread (the render recorder lives in the JS runtime).
  private func runPerf(_ json: String, done: @escaping (String) -> Void) {
    guard let runtime = try? appContext?.runtime else { return done("{\"ok\":false,\"error\":\"JS runtime not available\"}") }
    runtime.schedule {
      let out: UnsafeMutablePointer<CChar>? = runtime.withUnsafePointee { UiTreeQueryPerfCommand($0, json) }
      let body = out.map { String(cString: $0) } ?? "{\"ok\":false}"
      if let out { UiTreeQueryFree(out) }
      DispatchQueue.main.async { done(body) }
    }
  }

  /// `uitq startup`: records the UIManager's mounts from now on (on the JS thread).
  func attachStartup() {
    DispatchQueue.main.async {
      guard let runtime = try? self.appContext?.runtime else { return }
      runtime.schedule { runtime.withUnsafePointee { UiTreeQueryStartupAttach($0) } }
    }
  }

  /// A recording stored before a restart or a JS reload goes on (does nothing otherwise).
  func resumePerf() {
    DispatchQueue.main.async { self.runPerf("{\"action\":\"resume\"}") { _ in } }
  }

  private func receive(_ t: URLSessionWebSocketTask) {
    t.receive { [weak self] result in
      DispatchQueue.main.async {
        guard let self, t === self.task else { return }
        switch result {
        case .success(.string(let s)):
          self.handle(s)
          self.receive(t)
        case .success(.data(let d)):
          if let s = String(data: d, encoding: .utf8) { self.handle(s) }
          self.receive(t)
        case .success:
          self.receive(t)
        case .failure:
          self.task = nil
          self.senderLock.lock()
          if self.senderTask === t { self.senderTask = nil }
          self.senderLock.unlock()
          t.cancel()
          DispatchQueue.main.asyncAfter(deadline: .now() + 2) { self.connect() }
        }
      }
    }
  }

  /// The smallest (arrival - sentAt) seen on this connection: the clock difference plus the shortest
  /// delivery time. Learned from the server's `clock` message right after hello.
  private static var minDeliveryMs: Double?
  /// The app's last stay in the background (local epoch ms); `foregroundAt` older than
  /// `backgroundAt` means it has not been seen coming back yet.
  private static var backgroundAt: Double?
  private static var foregroundAt: Double?
  private static var observingLifecycle = false

  static func observeLifecycle() {
    guard !observingLifecycle else { return }
    observingLifecycle = true
    let nc = NotificationCenter.default
    nc.addObserver(forName: UIApplication.didEnterBackgroundNotification, object: nil, queue: .main) { _ in
      backgroundAt = Date().timeIntervalSince1970 * 1000
    }
    nc.addObserver(forName: UIApplication.willEnterForegroundNotification, object: nil, queue: .main) { _ in
      foregroundAt = Date().timeIntervalSince1970 * 1000
    }
  }

  /// A command that arrived later than the server waits for its answer is not run when the app was in
  /// the background at the time it should have arrived: the CLI already reported it as not answered.
  /// Late without a stay in the background means a clock moved: the delivery time is learned again.
  private static func isStale(_ req: [String: Any]) -> Bool {
    guard let sentAt = req["sentAt"] as? Double else { return false }
    let now = Date().timeIntervalSince1970 * 1000
    let delta = now - sentAt
    if req["type"] as? String == "clock" {
      minDeliveryMs = delta
      return false
    }
    guard let limit = req["limitMs"] as? Double else { return false }
    let fastest = min(minDeliveryMs ?? delta, delta)
    minDeliveryMs = fastest
    guard delta - fastest > limit else { return false }
    // Queued while in the background: it was due after the app left, and it arrives before the app is
    // seen back or in the burst right after (a clock that moved meanwhile is relearned after it).
    let due = sentAt + fastest  // when it would have arrived, on this device's clock
    let fg = foregroundAt ?? 0
    if let bg = backgroundAt, due >= bg - 1000, fg <= bg || now - fg <= 5000 {
      return true
    }
    minDeliveryMs = delta
    return false
  }

  private func handle(_ text: String) {
    guard let t = task,
          let data = text.data(using: .utf8),
          let req = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return }
    if req["type"] as? String == "perfAck" {
      // The server stored a chunk: deleted here. A recording the server ended meanwhile is stopped.
      DispatchQueue.global(qos: .utility).async {
        if UiTreeQueryPerfAck(text) == 1 {
          DispatchQueue.main.async { self.runPerf("{\"action\":\"stop\"}") { _ in } }
        }
      }
      return
    }
    if req["type"] as? String == "clock" {
      _ = Self.isStale(req)
      return
    }
    let id = Self.json(req["id"] ?? NSNull()) ?? "null"
    let cmd = req["cmd"] as? String ?? ""
    if Self.isStale(req) {
      NSLog("[uitq] dropped \(cmd) \(id): it arrived after the server stopped waiting for it")
      return
    }
    var params = req["params"] as? [String: Any] ?? [:]
    params["cmd"] = cmd

    // Actions that are interactions in a running `uitq perf` recording (touches and gestures mark
    // themselves natively; the direct tap marks itself in the core).
    // A scroll sent again by the same command (on to the end of a list that grew) is not a new one.
    if ["open", "back", "scroll", "focus", "type", "blur"].contains(cmd) && (params["again"] as? Bool) != true {
      let what = (params["testID"] as? String) ?? (params["url"] as? String) ?? ""
      let label = what.isEmpty ? cmd : "\(cmd == "open" ? "nav" : cmd) \(what)"
      let mark = UiTreeQueryPerfMark(label)
      if mark != 0 {
        // Taken back if the action fails (see send).
        marksLock.lock()
        if pendingMarks.count > 200 { pendingMarks.removeAll() }
        pendingMarks[id] = mark
        marksLock.unlock()
      }
    }
    switch cmd {
    case "ping":
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"pong\":true}")
    case "fps":
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(FpsMeter.shared.command(params))}")
    case "frames":
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(FpsMeter.shared.framesCommand(params))}")
    case "trace":
      params.removeValue(forKey: "cmd")
      let json = Self.json(params) ?? "{}"
      let run = {
        let out = UiTreeQueryTraceCommand(json, Date().timeIntervalSince1970 * 1000)
        let reply = out.map { String(cString: $0) } ?? "{}"
        UiTreeQueryFree(out)
        self.send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(reply)}")
      }
      // A dump reads and analyses up to the whole buffer: off the main thread, which keeps drawing
      // (and sampling). Start, stop and watch change what the main thread's sampler reads: on main.
      if (params["action"] as? String) == "dump" {
        DispatchQueue.global(qos: .userInitiated).async(execute: run)
      } else {
        run()
        FpsMeter.shared.ensureFrameSource()  // a recording started or stopped: frame sampling follows
      }
    case "screenshot":
      let shot = Self.json(Screenshot.capture(Screenshot.Options(params))) ?? "null"
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":{\"screenshot\":\(shot)}}")
    case "tree", "measure", "fits", "squeezed", "testids", "styles", "covered", "layers", "touchmap", "pressstate", "align", "perfnodes":
      // The React walk first (JS thread), then the native snapshot in the same main-thread turn as
      // the walk's answer arrives: the two describe the screen within a frame of each other, rather
      // than up to the walk's duration apart. The C++ join then runs off the main thread.
      var hitAt: CGPoint?
      if cmd == "layers", let at = params["at"] as? [String: Any], let x = (at["x"] as? NSNumber)?.doubleValue, let y = (at["y"] as? NSNumber)?.doubleValue {
        hitAt = CGPoint(x: x, y: y)
      } else if cmd == "covered" {
        // What takes a finger in the middle of the screen, by UIKit's own hit test: an overlay that
        // takes the touches natively (a library's sheet host) is found even when React's model is not.
        let b = UIScreen.main.bounds
        hitAt = CGPoint(x: b.midX, y: b.midY)
      }
      let tracing = UiTreeQueryTraceRunning() != 0
      let shotOptions = params["screenshot"]
      params.removeValue(forKey: "screenshot")
      let paramsJson = Self.json(params) ?? "{}"
      reactWalk(cmd) { [weak self] walk, error in
        // The walk's own time on the JS thread (not the wait for the thread, which is the app's).
        let jsMs = walk.map { UiTreeQueryReactWalkMs($0) } ?? 0
        let uiStart = CACurrentMediaTime()
        // The screenshot goes first: after the snapshot has read every view, drawHierarchy without a
        // screen update draws black.
        let shot = shotOptions != nil ? Self.json(Screenshot.capture(Screenshot.Options(shotOptions))) : nil
        NativeTree.withText = !["layers", "touchmap", "covered"].contains(cmd)
        let native: Any = cmd == "pressstate"
          ? ["jsResponderTag": NativeTree.jsResponderTag() ?? 0] as [String: Any]
          : NativeTree.snapshot(visibleOnly: params["visibleOnly"] as? Bool ?? true, hitAt: hitAt)
        NativeTree.withText = true
        let nativeJson = Self.json(native) ?? "null"
        // While a trace records, stamp this read into it: drops it causes are the tool's, not the app's.
        if tracing { UiTreeQueryTraceToolRead(cmd, (CACurrentMediaTime() - uiStart) * 1000, jsMs) }
        DispatchQueue.global(qos: .userInitiated).async {
          guard let out = UiTreeQueryBuildWalk(cmd, paramsJson, nativeJson, walk, error ?? "") else { return }
          let body = String(cString: out)
          UiTreeQueryFree(out)
          let result = shot.map { Self.withField(body, "screenshot", $0) } ?? body
          self?.send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(result)}")
        }
      }
    case "focus", "type", "blur":
      params.removeValue(forKey: "cmd")
      let dict = TextInputs.command(cmd, params)
      // Failure decided from the result itself (its JSON key order is not fixed).
      if (dict["ok"] as? Bool) == false { takeBackMark(id) }
      let result = Self.json(dict) ?? "{\"ok\":false,\"error\":\"result not serializable\"}"
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(result)}")
    case "scrollstate":
      let start = CACurrentMediaTime()
      let tags = (params["tags"] as? [Any])?.compactMap { ($0 as? NSNumber)?.intValue }
      let result = Self.json(["scrollers": NativeTree.scrollState(tags: tags)]) ?? "{}"
      // A read on the UI thread while a trace records: stamped, so its cost is the tool's.
      if UiTreeQueryTraceRunning() != 0 { UiTreeQueryTraceToolRead("scrollstate", (CACurrentMediaTime() - start) * 1000, 0) }
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(result)}")
    case "gesture":
      GesturePlayer.play(params) { [weak self] r in
        let result = Self.json(r) ?? "{\"ok\":false,\"error\":\"result not serializable\"}"
        self?.send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(result)}")
      }
    case "touch":
      params.removeValue(forKey: "cmd")
      if (params["phase"] as? String) == "await" {
        TouchInjector.awaitLift { [weak self] r in
          let result = Self.json(r) ?? "{\"ok\":false,\"error\":\"result not serializable\"}"
          self?.send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(result)}")
        }
        return
      }
      let result = Self.json(TouchInjector.inject(params)) ?? "{\"ok\":false,\"error\":\"result not serializable\"}"
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(result)}")
    case "open":
      // A deep link into the app, the way the system delivers one (expo-router / Linking route it).
      guard let raw = params["url"] as? String, let url = URL(string: raw) else {
        send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":{\"ok\":false,\"error\":\"url is not a valid URL\"}}")
        return
      }
      // Only this app's own URL schemes, as on Android (an intent limited to the app's package): any
      // other URL would leave the app (Safari, the phone app, another app).
      let own = Self.urlSchemes()
      guard let scheme = url.scheme?.lowercased(), own.contains(scheme) else {
        let list = own.sorted().joined(separator: ", ")
        let error = "\(url.scheme ?? "this URL") is not one of this app's URL schemes (\(list.isEmpty ? "it declares none" : list)): opening it would leave the app"
        let body = Self.json(["ok": false, "error": error]) ?? "{\"ok\":false}"
        send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(body)}")
        return
      }
      UIApplication.shared.open(url, options: [:]) { [weak self] opened in
        self?.send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":{\"ok\":\(opened),\"action\":\"open\"\(opened ? "" : ",\"error\":\"no app handles this URL\"")}}")
      }
    case "screens":
      let result = Self.json(["ok": true, "screens": NativeTree.screens()]) ?? "{\"ok\":false}"
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(result)}")
    case "startup":
      let out = UiTreeQueryStartupDump()
      let body = out.map { String(cString: $0) } ?? "{\"ok\":false}"
      if let out { UiTreeQueryFree(out) }
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(body)}")
    case "perfflush":
      // Writes what is recorded so far as a chunk (the drain thread's work): never on main or JS.
      DispatchQueue.global(qos: .userInitiated).async {
        let out = UiTreeQueryPerfFlush(2000)
        let body = out.map { String(cString: $0) } ?? "{\"ok\":false}"
        if let out { UiTreeQueryFree(out) }
        self.send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(body)}")
      }
    case "perf":
      params.removeValue(forKey: "cmd")
      let reply: (String) -> Void = { [weak self] body in
        self?.send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(body)}")
      }
      if params["action"] as? String == "mark" {
        UiTreeQueryPerfMark((params["label"] as? String) ?? "mark")
        reply("{\"ok\":true,\"action\":\"mark\"}")
      } else {
        runPerf(Self.json(params) ?? "{}", done: reply)
      }
    case "tap", "scroll", "route":
      params["action"] = cmd
      params.removeValue(forKey: "cmd")
      reactAction(Self.json(params) ?? "{}") { [weak self] result, error in
        let body = result ?? "{\"ok\":false,\"error\":\(Self.json(error ?? "no result") ?? "null")}"
        self?.send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":true,\"platform\":\"ios\",\"result\":\(body)}")
      }
    default:
      send(t, raw: "{\"type\":\"response\",\"id\":\(id),\"ok\":false,\"error\":\"unknown cmd\"}")
    }
  }

  /// The React side of a read: a native fiber walk on the JS thread (C++ through JSI, no script),
  /// with the committed Fabric roots. `done` runs on main with the walk handle, which it must pass
  /// to UiTreeQueryBuildWalk (a walk that arrives after the timeout is freed here).
  private func reactWalk(_ cmd: String, done: @escaping (UnsafeMutableRawPointer?, String?) -> Void) {
    guard let runtime = try? appContext?.runtime else { return done(nil, "JS runtime not available") }
    var finished = false
    let finish: (UnsafeMutableRawPointer?, String?) -> Void = { walk, e in
      DispatchQueue.main.async {
        if finished {
          if let walk { UiTreeQueryReactWalkFree(walk) }
          return
        }
        finished = true
        done(walk, e)
      }
    }
    DispatchQueue.main.asyncAfter(deadline: .now() + jsTimeout) {
      finish(nil, "JS thread did not respond in \(Int(self.jsTimeout))s")
    }
    runtime.schedule {
      let walk: UnsafeMutableRawPointer? = runtime.withUnsafePointee { UiTreeQueryReactWalk($0, cmd) }
      finish(walk, walk == nil ? "walker-failed" : nil)
    }
  }

  /// tap (its direct onPress call), scroll and route, natively on the JS thread (C++ through JSI).
  private func reactAction(_ params: String, done: @escaping (String?, String?) -> Void) {
    guard let runtime = try? appContext?.runtime else { return done(nil, "JS runtime not available") }
    var finished = false
    let finish: (String?, String?) -> Void = { text, e in
      DispatchQueue.main.async {
        guard !finished else { return }
        finished = true
        done(text, e)
      }
    }
    // Not run once the reply said it was not: a retry after the timeout must not press twice. Once it
    // runs, its own result is the reply.
    let state = ActionState()
    DispatchQueue.main.asyncAfter(deadline: .now() + jsTimeout) {
      if state.claim(.timedOut) { finish(nil, "JS thread did not respond in \(Int(self.jsTimeout))s; the action was not performed") }
    }
    runtime.schedule {
      guard state.claim(.running) else { return }
      let out: UnsafeMutablePointer<CChar>? = runtime.withUnsafePointee { UiTreeQueryReactAction($0, params) }
      let text = out.map { String(cString: $0) }
      if let out { UiTreeQueryFree(out) }
      finish(text, text == nil ? "action failed" : nil)
    }
  }

  /// The URL schemes the app declares (Info.plist CFBundleURLTypes), lowercased.
  static func urlSchemes() -> Set<String> {
    let types = Bundle.main.infoDictionary?["CFBundleURLTypes"] as? [[String: Any]] ?? []
    return Set(types.flatMap { ($0["CFBundleURLSchemes"] as? [String]) ?? [] }.map { $0.lowercased() })
  }

  private func send(_ t: URLSessionWebSocketTask, object: [String: Any]) {
    if let s = Self.json(object) { send(t, raw: s) }
  }

  // Perf marks of actions still waiting for their reply, by request id. send() runs on main and on
  // background queues: guarded.
  private var pendingMarks: [String: UInt64] = [:]
  private let marksLock = NSLock()

  /// The perf interaction this request opened, taken back (its action failed).
  private func takeBackMark(_ id: String) {
    marksLock.lock()
    let mark = pendingMarks.removeValue(forKey: id) ?? 0
    marksLock.unlock()
    if mark != 0 { UiTreeQueryPerfUnmark(mark) }
  }

  private func send(_ t: URLSessionWebSocketTask, raw: String) {
    // An action that opened a perf interaction and then failed: the interaction is taken back.
    marksLock.lock()
    var failedMark: UInt64 = 0
    if !pendingMarks.isEmpty {
      for (rid, mark) in pendingMarks {
        let head = "{\"type\":\"response\",\"id\":\(rid),"
        guard raw.hasPrefix(head) else { continue }
        pendingMarks.removeValue(forKey: rid)
        let rest = raw.dropFirst(head.count)
        if rest.hasPrefix("\"ok\":false") || raw.contains("\"result\":{\"ok\":false") { failedMark = mark }
        break
      }
    }
    marksLock.unlock()
    if failedMark != 0 { UiTreeQueryPerfUnmark(failedMark) }
    t.send(.string(raw)) { _ in }
  }

  /// Adds `"key":value` to a serialized JSON object without re-parsing it.
  static func withField(_ objectJson: String, _ key: String, _ valueJson: String) -> String {
    let trimmed = objectJson.trimmingCharacters(in: .whitespacesAndNewlines)
    guard trimmed.hasPrefix("{"), trimmed.hasSuffix("}"), let quoted = json(key) else { return objectJson }
    let inner = trimmed.dropFirst().dropLast().trimmingCharacters(in: .whitespacesAndNewlines)
    return "{" + inner + (inner.isEmpty ? "" : ",") + quoted + ":" + valueJson + "}"
  }

  private static func json(_ v: Any) -> String? {
    guard let d = try? JSONSerialization.data(withJSONObject: v, options: .fragmentsAllowed) else { return nil }
    return String(data: d, encoding: .utf8)
  }
}

/// Who got to a pending JS action first: the JS thread running it, or the timeout replying without it.
final class ActionState {
  enum Outcome { case running, timedOut }
  private let lock = NSLock()
  private var outcome: Outcome?
  /// True for the first claim only.
  func claim(_ o: Outcome) -> Bool {
    lock.lock()
    defer { lock.unlock() }
    if outcome != nil { return false }
    outcome = o
    return true
  }
}

extension UiTreeQueryClient: URLSessionWebSocketDelegate {
  func urlSession(_ session: URLSession, webSocketTask: URLSessionWebSocketTask, didOpenWithProtocol protocol: String?) {
    DispatchQueue.main.async { self.openedTask = webSocketTask }
  }
}
