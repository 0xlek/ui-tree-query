import QuartzCore
import UIKit

/// Plays a gesture (fingers as timed strokes, see cpp/Gesture.hpp) as touchscreen input. On every
/// display frame the core says what the fingers did since the last frame; each change becomes one
/// UIEvent carrying every finger on the screen (began, moved, stationary, ended, cancelled) with a
/// multi-finger HID event behind it, the way the digitizer delivers multi-touch. Touch timestamps
/// come from the plan, so velocity, flings and double-tap timing are what was planned.
final class GesturePlayer: NSObject {
  private static var current: GesturePlayer?

  private let handle: UnsafeMutableRawPointer
  private let reply: ([String: Any]) -> Void
  private var link: CADisplayLink?
  private var timed: DispatchWorkItem?
  private var start: CFTimeInterval = -1
  private var touches: [Int: UITouch] = [:]
  private var lastPoint: [Int: CGPoint] = [:]
  private var window: UIWindow?
  private var frames = 0
  private var events = 0
  private var refreshHz = 60
  private var sampleHz = 120
  private var settleSpec: [String: Any]?
  // Who took the gesture: the recognizers on the views under the first finger (Gesture Handler's,
  // scroll views', the navigation back swipe) and every state each one went through.
  private var watched: [(r: UIGestureRecognizer, kind: String, view: String)] = []
  private var states: [ObjectIdentifier: [String]] = [:]

  private static func stateName(_ s: UIGestureRecognizer.State) -> String? {
    switch s {
    case .began, .changed: return "active"
    case .ended: return "ended"
    case .cancelled: return "cancelled"
    case .failed: return "failed"
    default: return nil
    }
  }

  private func watch(from hit: UIView) {
    var v: UIView? = hit
    var depth = 0
    while let view = v, depth < 60 {
      for r in view.gestureRecognizers ?? [] where r.isEnabled {
        let cls = NSStringFromClass(type(of: r))
        let kind: String
        if let d = r.delegate as? NSObject, let base = Rngh.base, d.isKind(of: base) { kind = "gesture handler \(Rngh.kind(d))" }
        else if r is UIScreenEdgePanGestureRecognizer || cls.contains("ParallaxTransitionPan") || cls.contains("EdgePan") { kind = "back swipe" }
        else if let sv = view as? UIScrollView, r === sv.panGestureRecognizer { kind = "scroll" }
        else if let sv = view as? UIScrollView, r === sv.pinchGestureRecognizer { kind = "zoom" }
        else { continue }  // UIKit's private helpers (delayed touches, hover) are not who takes a gesture
        let id = view.accessibilityIdentifier.flatMap { $0.isEmpty ? nil : $0 } ?? NSStringFromClass(type(of: view))
        watched.append((r, kind, id))
      }
      v = view.superview
      depth += 1
    }
  }

  private func sampleStates() {
    for w in watched {
      guard let name = Self.stateName(w.r.state) else { continue }
      let k = ObjectIdentifier(w.r)
      if states[k]?.last != name { states[k, default: []].append(name) }
    }
  }

  private func takers() -> [[String: Any]] {
    var out: [[String: Any]] = []
    var seen = Set<ObjectIdentifier>()
    for w in watched {
      let k = ObjectIdentifier(w.r)
      guard !seen.contains(k), let st = states[k], !st.isEmpty else { continue }
      seen.insert(k)
      out.append(["kind": w.kind, "view": w.view, "states": st, "took": st.contains("active") || st.contains("ended")])
    }
    return out
  }

  /// Main thread. `reply` gets the result when the gesture ends.
  static func play(_ params: [String: Any], reply: @escaping ([String: Any]) -> Void) {
    if current != nil { return reply(["ok": false, "error": "a gesture is already playing"]) }
    var spec = params
    spec.removeValue(forKey: "cmd")
    UiTreeQueryPerfMark((params["label"] as? String) ?? "gesture")
    spec.removeValue(forKey: "label")
    // The display's refresh rate decides the touch sampling: a touchscreen samples at least as fast as
    // the screen draws (twice as fast on iPhones: 120 Hz at 60, 240 Hz on ProMotion).
    let screen = UIApplication.shared.connectedScenes.compactMap { ($0 as? UIWindowScene)?.screen }.first ?? UIScreen.main
    let refresh = max(30, screen.maximumFramesPerSecond)
    spec["sampleHz"] = min(240, max(120, 2 * refresh))
    guard let data = try? JSONSerialization.data(withJSONObject: spec), let json = String(data: data, encoding: .utf8) else {
      return reply(["ok": false, "error": "gesture is not valid JSON"])
    }
    var error: UnsafeMutablePointer<CChar>?
    guard let h = UiTreeQueryGestureCreate(json, &error) else {
      let message = error.map { String(cString: $0) } ?? "invalid gesture"
      if let e = error { UiTreeQueryFree(e) }
      return reply(["ok": false, "error": message])
    }
    let p = GesturePlayer(handle: h, reply: reply)
    p.settleSpec = params["settle"] as? [String: Any]
    current = p
    let link = CADisplayLink(target: p, selector: #selector(tick(_:)))
    // Every frame the display can draw (ProMotion idles at lower rates unless asked); on iPhone above
    // 60 Hz the app also needs CADisableMinimumFrameDurationOnPhone in its Info.plist.
    if #available(iOS 15.0, *) {
      let r = Float(refresh)
      link.preferredFrameRateRange = CAFrameRateRange(minimum: min(r, 60), maximum: r, preferred: r)
    }
    p.link = link
    p.refreshHz = refresh
    p.sampleHz = spec["sampleHz"] as? Int ?? 120
    link.add(to: .main, forMode: .common)
  }

  private init(handle: UnsafeMutableRawPointer, reply: @escaping ([String: Any]) -> Void) {
    self.handle = handle
    self.reply = reply
  }

  @objc private func tick(_ l: CADisplayLink) {
    frames += 1
    sampleStates()
    step(at: CACurrentMediaTime())
  }

  /// One step of the core at `now`: sends what happened, then schedules the next finger down or
  /// lift at its exact time (a digitizer does not wait for frames; moves follow the display link).
  private func step(at now: CFTimeInterval) {
    guard link != nil else { return }
    if start < 0 { start = now }
    guard let raw = UiTreeQueryGestureStep(handle, (now - start) * 1000) else { return finish(error: "gesture step failed") }
    let text = String(cString: raw)
    UiTreeQueryFree(raw)
    guard let step = (try? JSONSerialization.jsonObject(with: Data(text.utf8))) as? [String: Any] else { return finish(error: "gesture step failed") }
    for a in step["actions"] as? [[String: Any]] ?? [] {
      if let problem = apply(a) { return finish(error: problem) }
      sampleStates()
    }
    if step["done"] as? Bool == true { return finish(error: nil) }
    timed?.cancel()
    if let next = (step["next"] as? NSNumber)?.doubleValue, next >= 0 {
      let item = DispatchWorkItem { [weak self] in self?.step(at: CACurrentMediaTime()) }
      timed = item
      let delay = max(0, start + next / 1000 - CACurrentMediaTime())
      DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: item)
    }
  }

  private func finish(error: String?) {
    timed?.cancel()
    timed = nil
    link?.invalidate()
    link = nil
    // Never leave fingers on the screen.
    if !touches.isEmpty, let w = window {
      for (_, t) in touches { _ = TouchInjector.callInt(t, "setPhase:", UITouch.Phase.cancelled.rawValue) }
      send(Array(touches.values), in: w, hid: nil)
      touches.removeAll()
    }
    UiTreeQueryGestureFree(handle)
    Self.current = nil
    if let error {
      reply(["ok": false, "error": error])
    } else {
      var result: [String: Any] = ["ok": true, "action": "gesture", "durationMs": Int(((CACurrentMediaTime() - start) * 1000).rounded()), "events": events, "frames": frames, "refreshHz": refreshHz, "sampleHz": sampleHz, "recognizers": takers(),
                                   "window": window.map { String(describing: type(of: $0)) } ?? NSNull()]
      if let spec = settleSpec {
        // The fingers are up: wait natively, frame by frame, until nothing on screen moves.
        let reply = self.reply
        Settle.run(spec) { r in
          result["settle"] = r
          reply(result)
        }
      } else {
        reply(result)
      }
    }
  }

  /// One finger change as one UIEvent. Returns an error message when touches cannot be created.
  private func apply(_ a: [String: Any]) -> String? {
    guard let type = a["type"] as? String, let fingers = a["fingers"] as? [[String: Any]] else { return nil }
    let pointer = (a["pointer"] as? NSNumber)?.intValue ?? 0
    let timestamp = start + ((a["t"] as? NSNumber)?.doubleValue ?? 0) / 1000
    if type == "down" && touches.isEmpty {
      guard let f = fingers.first(where: { ($0["id"] as? NSNumber)?.intValue == pointer }) ?? fingers.first,
            let x = (f["x"] as? NSNumber)?.doubleValue, let y = (f["y"] as? NSNumber)?.doubleValue,
            let w = TouchInjector.windowAt(CGPoint(x: x, y: y)) else { return "no window under the finger" }
      window = w
      let p0 = w.convert(CGPoint(x: x, y: y), from: w.screen.coordinateSpace)
      if watched.isEmpty, let hit = w.hitTest(p0, with: nil) { watch(from: hit) }
    }
    guard let w = window else { return nil }
    var hidFingers: [(id: Int, location: CGPoint, touching: Bool, moved: Bool, changed: Bool)] = []
    var involved: [UITouch] = []
    for f in fingers {
      guard let id = (f["id"] as? NSNumber)?.intValue, let x = (f["x"] as? NSNumber)?.doubleValue, let y = (f["y"] as? NSNumber)?.doubleValue else { continue }
      let p = w.convert(CGPoint(x: x, y: y), from: w.screen.coordinateSpace)
      var phase: UITouch.Phase
      let t: UITouch
      if id == pointer && type == "down" {
        t = UITouch()
        guard TouchInjector.set(t, "setWindow:", w), TouchInjector.set(t, "setView:", w.hitTest(p, with: nil) ?? w) else {
          return "touch injection is unavailable on this iOS version (UITouch setWindow:/setView:)"
        }
        _ = TouchInjector.callInt(t, "setTapCount:", (a["tapCount"] as? NSNumber)?.intValue ?? 1)
        if !TouchInjector.callBool(t, "_setIsFirstTouchForView:", true) { _ = TouchInjector.callBool(t, "setIsTap:", true) }
        guard TouchInjector.callPointBool(t, "_setLocationInWindow:resetPrevious:", p, true) else {
          return "touch injection is unavailable on this iOS version (UITouch _setLocationInWindow:resetPrevious:)"
        }
        touches[id] = t
        phase = .began
      } else {
        guard let existing = touches[id] else { continue }
        t = existing
        let moved = lastPoint[id].map { hypot($0.x - p.x, $0.y - p.y) > 0.001 } ?? true
        _ = TouchInjector.callPointBool(t, "_setLocationInWindow:resetPrevious:", p, false)
        // A finger held still keeps reporting (as the digitizer does), so velocity reaches zero.
        phase = moved || type == "move" ? .moved : .stationary
        if id == pointer && type == "up" { phase = .ended }
        if id == pointer && type == "cancel" { phase = .cancelled }
      }
      lastPoint[id] = p
      _ = TouchInjector.callInt(t, "setPhase:", phase.rawValue)
      _ = TouchInjector.callDouble(t, "setTimestamp:", timestamp)
      involved.append(t)
      let ending = phase == .ended || phase == .cancelled
      hidFingers.append((id: id, location: p, touching: !ending, moved: phase == .moved, changed: phase == .began || ending))
    }
    send(involved, in: w, hid: TouchInjector.hidHandEvent(hidFingers, at: timestamp))
    events += 1
    if type == "up" || type == "cancel" {
      touches.removeValue(forKey: pointer)
      lastPoint.removeValue(forKey: pointer)
    }
    return nil
  }

  private func send(_ list: [UITouch], in w: UIWindow, hid: UnsafeMutableRawPointer?) {
    let app = UIApplication.shared
    let sel = NSSelectorFromString("_touchesEvent")
    guard app.responds(to: sel), let event = app.perform(sel)?.takeUnretainedValue() as? UIEvent else { return }
    guard TouchInjector.call(event, "_clearTouches") else { return }
    for t in list { _ = TouchInjector.callObjectBool(event, "_addTouch:forDelayedDelivery:", t, false) }
    if let hid {
      _ = TouchInjector.callPointer(event, "_setHIDEvent:", hid)
      for t in list { _ = TouchInjector.callPointer(t, "_setHidEvent:", hid) }
    }
    app.sendEvent(event)
  }
}

/// After a gesture: waits until the screen holds still, by a cheap per-frame fingerprint of every
/// layer's presented geometry (position, bounds, transform, opacity), scroll offsets and view counts
/// in the app's windows, so a fling, a pager snapping, a screen transition or a re-render are
/// waited for. Quiet for `quietMs`, or `maxMs` at most. Also reads the scroll views asked for
/// (`scroll`: tags) when the fingers lifted and when it settled.
final class Settle {
  private static var live: [Settle] = []
  private var link: CADisplayLink?
  private let quiet: CFTimeInterval
  private let maxWait: CFTimeInterval
  private let tags: [Int]
  private var startT: CFTimeInterval = 0
  private var quietSince: CFTimeInterval = 0
  private var last: Int = 0
  private var atRelease: [[String: Any]] = []
  private let done: ([String: Any]) -> Void

  private init(_ spec: [String: Any], _ done: @escaping ([String: Any]) -> Void) {
    quiet = min(1, max(0.05, ((spec["quietMs"] as? NSNumber)?.doubleValue ?? 130) / 1000))
    maxWait = min(10, max(0.1, ((spec["maxMs"] as? NSNumber)?.doubleValue ?? 3000) / 1000))
    tags = (spec["scroll"] as? [Any])?.compactMap { ($0 as? NSNumber)?.intValue }.filter { $0 > 0 } ?? []
    self.done = done
  }

  static func run(_ spec: [String: Any], done: @escaping ([String: Any]) -> Void) {
    let s = Settle(spec, done)
    live.append(s)
    s.startT = CACurrentMediaTime()
    s.quietSince = s.startT
    s.atRelease = s.offsets()
    s.last = s.fingerprint()
    let link = CADisplayLink(target: s, selector: #selector(tick))
    s.link = link
    link.add(to: .main, forMode: .common)
  }

  private func offsets() -> [[String: Any]] { tags.isEmpty ? [] : NativeTree.scrollState(tags: tags) }

  private func fingerprint() -> Int {
    var h = Hasher()
    func f(_ v: CGFloat) { h.combine(v.isFinite ? Int((v * 2).rounded()) : 0) }  // half-point steps
    // Views, not layers: a text field's caret blinks by its own layer animation forever, so the
    // insides of text inputs are left out (their own frame still counts).
    func walk(_ v: UIView, _ depth: Int) {
      guard depth < 120 else { return }
      let p = v.layer.presentation() ?? v.layer
      f(p.position.x); f(p.position.y); f(p.bounds.origin.x); f(p.bounds.origin.y); f(p.bounds.width); f(p.bounds.height)
      f(CGFloat(p.opacity) * 100)
      let t = p.transform
      f(t.m11 * 100); f(t.m12 * 100); f(t.m21 * 100); f(t.m22 * 100); f(t.m41); f(t.m42)
      h.combine(v.isHidden)
      h.combine(v.subviews.count)
      if v is UITextField || v is UITextView { return }
      for s in v.subviews { walk(s, depth + 1) }
    }
    for (w, _) in NativeTree.visibleWindows().windows { walk(w, 0) }
    return h.finalize()
  }

  @objc private func tick() {
    let now = CACurrentMediaTime()
    let fp = fingerprint()
    if fp != last {
      last = fp
      quietSince = now
    }
    let still = now - quietSince >= quiet
    guard still || now - startT >= maxWait else { return }
    link?.invalidate()
    link = nil
    Settle.live.removeAll { $0 === self }
    done(["still": still, "ms": Int(((now - startT) * 1000).rounded()), "scrollAtRelease": atRelease, "scrollAfter": offsets()])
  }
}

