import Darwin
import UIKit

/// Real touches: a UITouch and UIEvent sent through UIApplication.sendEvent, the way the system
/// delivers a finger. Gesture recognizers (React Native's touch handler, Gesture Handler, scroll
/// views) and UIKit controls see it like any other touch. One call per phase (down, move, up,
/// cancel), so a caller can hold, drag and read the screen in between.
///
/// iOS has no public API to create touches, so this uses UIKit's private setters and an IOHIDEvent,
/// the technique KIF and EarlGrey use. The module is debug-only. Every private method is looked up
/// before it is called; when one is missing the command fails with a message instead of crashing.
enum TouchInjector {
  private static var touch: UITouch?
  private static var downAt = Date()

  // A press's lift, timed here (down + hold) so reads made while the finger is down cannot stretch
  // the hold into a long press.
  private static var generation = 0
  private static var liftPending = false
  private static var lastLift: [String: Any]?
  private static var waiters: [([String: Any]) -> Void] = []

  /// Replies with the scheduled lift's result once the finger is up (at once when it already is).
  static func awaitLift(_ reply: @escaping ([String: Any]) -> Void) {
    if !liftPending { return reply(lastLift ?? ["ok": true, "action": "touch", "phase": "await", "lifted": true]) }
    waiters.append(reply)
  }

  private static func finishLift(_ r: [String: Any]) {
    liftPending = false
    lastLift = r
    let ws = waiters
    waiters = []
    ws.forEach { $0(r) }
  }

  static func inject(_ params: [String: Any]) -> [String: Any] {
    let phase = params["phase"] as? String
    if phase == "down" {
      let x = (params["x"] as? NSNumber)?.doubleValue ?? 0, y = (params["y"] as? NSNumber)?.doubleValue ?? 0
      UiTreeQueryPerfMark((params["label"] as? String) ?? "touch at \(Int(x.rounded())),\(Int(y.rounded()))")
    }
    let r = injectNow(params)
    if phase == "down", (r["ok"] as? Bool) == true, let after = (params["liftAfterMs"] as? NSNumber)?.doubleValue, after.isFinite, after >= 0 {
      let gen = generation
      let lift: [String: Any] = ["phase": (params["liftPhase"] as? String) == "cancel" ? "cancel" : "up", "x": params["x"] ?? 0, "y": params["y"] ?? 0]
      liftPending = true
      lastLift = nil
      let due = downAt.addingTimeInterval(after / 1000).timeIntervalSinceNow
      DispatchQueue.main.asyncAfter(deadline: .now() + max(0, due)) {
        if gen == generation { finishLift(injectNow(lift, scheduled: true)) }
      }
    } else if phase == "up" || phase == "cancel" {
      if waiters.isEmpty { lastLift = r } else { finishLift(r) }
    }
    return r
  }

  private static func injectNow(_ params: [String: Any], scheduled: Bool = false) -> [String: Any] {
    // Any down, up or cancel sent by the caller replaces a scheduled lift.
    if !scheduled, let ph = params["phase"] as? String, ph != "move" {
      generation += 1
      // The scheduled lift will not come: whoever awaits it is answered now (a new down's own
      // liftAfterMs schedules a new one).
      if liftPending && ph == "down" { finishLift(["ok": false, "action": "touch", "phase": "await", "replaced": true, "error": "another touch replaced this press before it lifted"]) }
      liftPending = false
    }
    guard let phase = params["phase"] as? String,
          let x = (params["x"] as? NSNumber)?.doubleValue, let y = (params["y"] as? NSNumber)?.doubleValue, x.isFinite, y.isFinite
    else { return ["ok": false, "error": "touch needs phase, x and y"] }
    let screenPoint = CGPoint(x: x, y: y)
    let uiPhase: UITouch.Phase
    switch phase {
    case "down": uiPhase = .began
    case "move": uiPhase = .moved
    case "up": uiPhase = .ended
    case "cancel": uiPhase = .cancelled
    default: return ["ok": false, "error": "phase must be down, move, up or cancel"]
    }

    if uiPhase == .began, let old = touch, old.window != nil {
      // A touch left open (a caller that never sent up): end it first, or RN's touch handler keeps a
      // touch UIKit no longer tracks ("Inconsistency between local and UIKit touch registries").
      _ = injectNow(["phase": "cancel", "x": Double(old.location(in: nil).x), "y": Double(old.location(in: nil).y)], scheduled: true)
    }
    if uiPhase == .began {
      guard let window = windowAt(screenPoint) else { return ["ok": false, "error": "no window at \(x),\(y)"] }
      let p = window.convert(screenPoint, from: window.screen.coordinateSpace)
      let t = UITouch()
      guard set(t, "setWindow:", window), set(t, "setView:", window.hitTest(p, with: nil) ?? window) else {
        return unavailable("UITouch setWindow:/setView:")
      }
      touch = t
      downAt = Date()
      _ = callInt(t, "setTapCount:", 1)
      if !callBool(t, "_setIsFirstTouchForView:", true) { _ = callBool(t, "setIsTap:", true) }
    }
    guard let t = touch, let window = t.window else { return ["ok": false, "error": "no touch in progress; send down first"] }
    let p = window.convert(screenPoint, from: window.screen.coordinateSpace)
    guard callPointBool(t, "_setLocationInWindow:resetPrevious:", p, uiPhase == .began) else { return unavailable("UITouch _setLocationInWindow:resetPrevious:") }
    _ = callInt(t, "setPhase:", uiPhase.rawValue)
    _ = callDouble(t, "setTimestamp:", ProcessInfo.processInfo.systemUptime)

    let app = UIApplication.shared
    let touchesEvent = NSSelectorFromString("_touchesEvent")
    guard app.responds(to: touchesEvent), let event = app.perform(touchesEvent)?.takeUnretainedValue() as? UIEvent else {
      return unavailable("UIApplication _touchesEvent")
    }
    guard call(event, "_clearTouches"), callObjectBool(event, "_addTouch:forDelayedDelivery:", t, false) else {
      return unavailable("UIEvent _clearTouches/_addTouch:forDelayedDelivery:")
    }
    // Gesture recognizers ignore touches without a HID event behind them.
    if let hid = hidEvent(location: p, phase: uiPhase) {
      _ = callPointer(event, "_setHIDEvent:", hid)
      _ = callPointer(t, "_setHidEvent:", hid)
    }
    app.sendEvent(event)
    let held = Date().timeIntervalSince(downAt) * 1000
    if uiPhase == .ended || uiPhase == .cancelled { touch = nil }
    return [
      "ok": true, "action": "touch", "phase": phase, "x": x, "y": y,
      "view": String(describing: type(of: t.view ?? window)),
      "window": String(describing: type(of: window)),
      "heldMs": Int(held.rounded()),
    ]
  }

  static func unavailable(_ what: String) -> [String: Any] {
    touch = nil
    return ["ok": false, "error": "touch injection is unavailable on this iOS version (\(what) is missing)"]
  }

  /// The topmost visible window (keyboard windows included, as for a finger) that takes the point.
  static func windowAt(_ screenPoint: CGPoint) -> UIWindow? {
    let windows = NativeTree.visibleScenes().flatMap { $0.windows }
      .filter { !$0.isHidden && $0.alpha > 0.01 && $0.accessibilityIdentifier != FpsMeter.overlayIdentifier }
      .sorted { $0.windowLevel > $1.windowLevel }
    for w in windows {
      let p = w.convert(screenPoint, from: w.screen.coordinateSpace)
      if w.point(inside: p, with: nil), w.hitTest(p, with: nil) != nil { return w }
    }
    return windows.first
  }

  // MARK: private API calls, each checked first

  static func imp(_ obj: AnyObject, _ name: String) -> (Selector, IMP)? {
    let sel = NSSelectorFromString(name)
    guard obj.responds(to: sel), let m = class_getInstanceMethod(type(of: obj), sel) else { return nil }
    return (sel, method_getImplementation(m))
  }

  static func set(_ obj: AnyObject, _ name: String, _ arg: AnyObject) -> Bool {
    guard let (sel, f) = imp(obj, name) else { return false }
    unsafeBitCast(f, to: (@convention(c) (AnyObject, Selector, AnyObject) -> Void).self)(obj, sel, arg)
    return true
  }

  static func call(_ obj: AnyObject, _ name: String) -> Bool {
    guard let (sel, f) = imp(obj, name) else { return false }
    unsafeBitCast(f, to: (@convention(c) (AnyObject, Selector) -> Void).self)(obj, sel)
    return true
  }

  static func callInt(_ obj: AnyObject, _ name: String, _ v: Int) -> Bool {
    guard let (sel, f) = imp(obj, name) else { return false }
    unsafeBitCast(f, to: (@convention(c) (AnyObject, Selector, Int) -> Void).self)(obj, sel, v)
    return true
  }

  static func callBool(_ obj: AnyObject, _ name: String, _ v: Bool) -> Bool {
    guard let (sel, f) = imp(obj, name) else { return false }
    unsafeBitCast(f, to: (@convention(c) (AnyObject, Selector, Bool) -> Void).self)(obj, sel, v)
    return true
  }

  static func callDouble(_ obj: AnyObject, _ name: String, _ v: Double) -> Bool {
    guard let (sel, f) = imp(obj, name) else { return false }
    unsafeBitCast(f, to: (@convention(c) (AnyObject, Selector, Double) -> Void).self)(obj, sel, v)
    return true
  }

  static func callPointBool(_ obj: AnyObject, _ name: String, _ p: CGPoint, _ b: Bool) -> Bool {
    guard let (sel, f) = imp(obj, name) else { return false }
    unsafeBitCast(f, to: (@convention(c) (AnyObject, Selector, CGPoint, Bool) -> Void).self)(obj, sel, p, b)
    return true
  }

  static func callObjectBool(_ obj: AnyObject, _ name: String, _ o: AnyObject, _ b: Bool) -> Bool {
    guard let (sel, f) = imp(obj, name) else { return false }
    unsafeBitCast(f, to: (@convention(c) (AnyObject, Selector, AnyObject, Bool) -> Void).self)(obj, sel, o, b)
    return true
  }

  static func callPointer(_ obj: AnyObject, _ name: String, _ p: UnsafeMutableRawPointer) -> Bool {
    guard let (sel, f) = imp(obj, name) else { return false }
    unsafeBitCast(f, to: (@convention(c) (AnyObject, Selector, UnsafeMutableRawPointer) -> Void).self)(obj, sel, p)
    return true
  }

  // MARK: IOHIDEvent (IOKit, looked up at run time)

  private typealias CreateHand = @convention(c) (CFAllocator?, UInt64, UInt32, UInt32, UInt32, UInt32, UInt32,
                                                  Double, Double, Double, Double, Double, UInt8, UInt8, UInt32) -> UnsafeMutableRawPointer?
  private typealias CreateFinger = @convention(c) (CFAllocator?, UInt64, UInt32, UInt32, UInt32,
                                                    Double, Double, Double, Double, Double, UInt8, UInt8, UInt32) -> UnsafeMutableRawPointer?
  private typealias Append = @convention(c) (UnsafeMutableRawPointer, UnsafeMutableRawPointer, UInt32) -> Void
  private typealias SetInteger = @convention(c) (UnsafeMutableRawPointer, UInt32, Int) -> Void

  private static let iokit: UnsafeMutableRawPointer? = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW)
  static func symbol<T>(_ name: String, _: T.Type) -> T? {
    guard let h = iokit, let s = dlsym(h, name) else { return nil }
    return unsafeBitCast(s, to: T.self)
  }

  /// A hand event with several fingers (window points), as the digitizer sends for multi-touch.
  /// `touching` is false for a finger lifting in this event; `moved` marks fingers whose position changed.
  /// `at` is when the digitizer sampled it (CACurrentMediaTime seconds): UIKit takes the event's
  /// time from the HID event, and velocity (a scroll view's fling) from those times. Samples
  /// delivered together in one frame must keep their own times, or a fling gets the wrong speed.
  static func hidHandEvent(_ fingers: [(id: Int, location: CGPoint, touching: Bool, moved: Bool, changed: Bool)], at: CFTimeInterval? = nil) -> UnsafeMutableRawPointer? {
    guard let hand = symbol("IOHIDEventCreateDigitizerEvent", CreateHand.self),
          let finger = symbol("IOHIDEventCreateDigitizerFingerEvent", CreateFinger.self),
          let append = symbol("IOHIDEventAppendEvent", Append.self),
          let setInt = symbol("IOHIDEventSetIntegerValue", SetInteger.self) else { return nil }
    let time = at.map(machTime) ?? mach_absolute_time()
    let displayIntegrated: UInt32 = 0xB0019
    let touchMask: UInt32 = 0x2, rangeMask: UInt32 = 0x1, positionMask: UInt32 = 0x4
    let anyTouching: UInt8 = fingers.contains { $0.touching } ? 1 : 0
    guard let handEvent = hand(kCFAllocatorDefault, time, 3, 0, 0, touchMask, 0, 0, 0, 0, 0, 0, anyTouching, anyTouching, 0) else { return nil }
    setInt(handEvent, displayIntegrated, 1)
    for f in fingers {
      let touching: UInt8 = f.touching ? 1 : 0
      let mask = f.changed ? (rangeMask | touchMask) : (f.moved ? positionMask : 0)
      if let e = finger(kCFAllocatorDefault, time, UInt32(f.id), UInt32(f.id + 1), mask, Double(f.location.x), Double(f.location.y), 0, 0, 0, touching, touching, 0) {
        setInt(e, displayIntegrated, 1)
        append(handEvent, e, 0)
        Unmanaged<AnyObject>.fromOpaque(e).release()
      }
    }
    lastHID.map { Unmanaged<AnyObject>.fromOpaque($0).release() }
    lastHID = handEvent
    return handEvent
  }

  /// A hand event with one finger at `location` (window points), as the digitizer would send.
  private static func hidEvent(location: CGPoint, phase: UITouch.Phase) -> UnsafeMutableRawPointer? {
    guard let hand = symbol("IOHIDEventCreateDigitizerEvent", CreateHand.self),
          let finger = symbol("IOHIDEventCreateDigitizerFingerEvent", CreateFinger.self),
          let append = symbol("IOHIDEventAppendEvent", Append.self),
          let setInt = symbol("IOHIDEventSetIntegerValue", SetInteger.self) else { return nil }
    let time = mach_absolute_time()
    let displayIntegrated: UInt32 = 0xB0019  // kIOHIDEventFieldDigitizerIsDisplayIntegrated
    let touchMask: UInt32 = 0x2, rangeMask: UInt32 = 0x1, positionMask: UInt32 = 0x4
    let touching: UInt8 = phase == .ended || phase == .cancelled ? 0 : 1
    let mask = phase == .moved ? positionMask : (rangeMask | touchMask)
    guard let handEvent = hand(kCFAllocatorDefault, time, 3 /* hand */, 0, 0, touchMask, 0, 0, 0, 0, 0, 0, 0, 1, 0) else { return nil }
    setInt(handEvent, displayIntegrated, 1)
    if let f = finger(kCFAllocatorDefault, time, 1, 2, mask, Double(location.x), Double(location.y), 0, 0, 0, touching, touching, 0) {
      setInt(f, displayIntegrated, 1)
      append(handEvent, f, 0)
      Unmanaged<AnyObject>.fromOpaque(f).release()
    }
    // Owned by the UIEvent / UITouch from here; kept alive until the next event replaces it.
    lastHID.map { Unmanaged<AnyObject>.fromOpaque($0).release() }
    lastHID = handEvent
    return handEvent
  }
  private static var lastHID: UnsafeMutableRawPointer?

  /// CACurrentMediaTime seconds as mach_absolute_time ticks (the same clock).
  static func machTime(_ seconds: CFTimeInterval) -> UInt64 {
    var tb = mach_timebase_info_data_t()
    mach_timebase_info(&tb)
    guard tb.numer > 0, seconds.isFinite, seconds > 0 else { return mach_absolute_time() }
    return UInt64(seconds * 1e9 * Double(tb.denom) / Double(tb.numer))
  }
}
