import UIKit

/// Reads what is actually on screen for the views a trace recording watches, once per vsync, from
/// each view's presentation layer (so Core Animation, Reanimated, the Animated native driver and
/// LayoutAnimation are all seen the same way). The per-frame work is a handful of layer reads per
/// watched view, and the C++ side stores a sample only when a value changed.
///
/// Views are found by testID. React Native sets accessibilityIdentifier when a view gets its test id
/// (mount or recycle), so that setter (and didMoveToWindow) marks the tree dirty while recording: views
/// mounted after the recording started are picked up within a few frames, without polling the tree.
/// Each view's lifetime is reported: "mounted" (its first frame is skipped, a recycled view may still
/// show its old values) and "unmounted".
final class TraceSampler {
  static let shared = TraceSampler()

  private struct Entry {
    let index: Int32
    weak var view: UIView?
    let identity: ObjectIdentifier
    let props: UInt32
    var animationKeys: [String]
    var skip: Int
    var gone = false
    // The react-native-screens screen it is in. On a pop the screen's React views leave the window
    // at once and a snapshot inside the screen view slides out: the screen view is sampled in the
    // view's place (same series, at the view's offset within it) until it leaves too.
    weak var stand: UIView?
    var standOffset = CGPoint.zero
    var standSize = CGSize.zero
    var following = false
  }

  private static let screenClass: AnyClass? = NSClassFromString("RNSScreenView")

  private var entries: [Entry] = []
  private var version: UInt32 = 0
  private var patternCount = 0
  private var framesSinceResolve = 0
  var dirty = false
  private var values = [Double](repeating: .nan, count: 21)

  // Field indices: keep in sync with SampleField in cpp/Trace.hpp.
  private enum F: Int { case x = 0, y, w, h, opacity, tx, ty, sx, sy, rot, ox, oy, bgR, bgG, bgB, bgA, radius, hidden, shadowOpacity, shadowRadius, elevation }
  private enum P: UInt32 { case frame = 1, opacity = 2, transform = 4, background = 8, radius = 16, shadow = 32 }

  static func install() {
    DispatchQueue.main.async {
      UiTreeQueryTraceSetMainThread()
      swizzleOnce
    }
    UiTreeQueryTraceSetWake {
      DispatchQueue.main.async { FpsMeter.shared.ensureFrameSource() }
    }
  }

  static let swizzleOnce: Void = {
    swizzle(UIView.self, #selector(setter: UIView.accessibilityIdentifier), #selector(UIView.uitq_setAccessibilityIdentifier(_:)))
    swizzle(UIView.self, #selector(UIView.didMoveToWindow), #selector(UIView.uitq_didMoveToWindow))
  }()

  /// Replaces `original` on `cls` only. When `cls` inherits the method (setAccessibilityIdentifier:
  /// comes from NSObject), exchanging the inherited implementation would change it for every
  /// object, and a UIImage given an identifier would call a method it does not have. So the method
  /// is first added to `cls` with the replacement, and the replacement given the inherited one.
  static func swizzle(_ cls: AnyClass, _ original: Selector, _ replacement: Selector) {
    guard let o = class_getInstanceMethod(cls, original), let r = class_getInstanceMethod(cls, replacement) else { return }
    if class_addMethod(cls, original, method_getImplementation(r), method_getTypeEncoding(r)) {
      class_replaceMethod(cls, replacement, method_getImplementation(o), method_getTypeEncoding(o))
    } else {
      method_exchangeImplementations(o, r)
    }
  }

  /// Main thread, from the display link tick, only while a recording runs.
  func tick() {
    let start = DispatchTime.now().uptimeNanoseconds
    defer { UiTreeQueryTraceSamplerCost(Double(DispatchTime.now().uptimeNanoseconds - start)) }
    let v = UiTreeQueryTraceWatchVersion()
    framesSinceResolve += 1
    // Re-resolve when the watch set changed, a few frames after the tree changed (Fabric may set the
    // id before the view is in its window), or as a fallback while some pattern has no view yet.
    // One frame after a change: a pushed screen's views are in the window by then, and waiting longer
    // loses the start of their transition.
    // A watched view that just left the window is handed to its sliding screen first: resolve()
    // below drops views it no longer finds, and keeps only entries already following their screen.
    if v == version { handOver() }
    if v != version || (dirty && framesSinceResolve >= 1) || (entries.count < patternCount && framesSinceResolve >= 10) {
      // A new watch set (a recording started): views of earlier recordings did not unmount.
      if v != version { entries = [] }
      version = v
      dirty = false
      resolve()
    }
    guard !entries.isEmpty else { return }
    for i in entries.indices {
      guard let view = entries[i].view, view.window != nil else {
        leave(i)
        if entries[i].following {
          if let st = entries[i].stand, st.window != nil { sampleStand(entries[i], st) } else { entries[i].following = false }
        }
        continue
      }
      // A new view is skipped only until Core Animation has a presentation layer for it.
      if entries[i].skip > 0, view.layer.presentation() == nil {
        entries[i].skip -= 1
        continue
      }
      entries[i].skip = 0
      sample(&entries[i], view)
    }
  }

  /// Reports a watched view that left the window once, and starts following its screen view when
  /// that is still drawn (a pop slides the screen with a snapshot inside it).
  private func leave(_ i: Int) {
    guard !entries[i].gone else { return }
    entries[i].gone = true
    UiTreeQueryTraceUnmounted(entries[i].index)
    dirty = true
    if let st = entries[i].stand, st.window != nil, entries[i].props & P.frame.rawValue != 0 {
      entries[i].following = true
      UiTreeQueryTraceNativeEvent(entries[i].index, "drawn-by-screen", "{\"container\":\"\(NSStringFromClass(type(of: st)))\"}")
    }
  }

  private func handOver() {
    for i in entries.indices where !entries[i].gone {
      if entries[i].view?.window == nil { leave(i) }
    }
  }

  private func resolve() {
    framesSinceResolve = 0
    guard let raw = UiTreeQueryTracePatterns() else { return }
    let json = String(cString: raw)
    UiTreeQueryFree(raw)
    let patterns = (try? JSONSerialization.jsonObject(with: Data(json.utf8))) as? [[String: Any]] ?? []
    patternCount = patterns.count
    var found: [Entry] = []
    if !patterns.isEmpty {
      let (windows, screen) = NativeTree.visibleWindows()
      if let s = screen {
        UiTreeQueryTraceSetScreen(Double(s.bounds.width), Double(s.bounds.height))
        UiTreeQueryTraceSetPixel(1 / Double(max(s.scale, 1)))
      }
      for (window, _) in windows where !Screenshot.isKeyboardHost(window) { walk(window, &found) }
    }
    // Same view as before: keep its state. A new view for an index (mounted, or a recycled view now
    // carrying the id): report it and skip its first frame. Indexes no longer found: unmounted.
    var previous: [Int32: Entry] = [:]
    for e in entries where previous[e.index] == nil { previous[e.index] = e }
    entries = found.map { e in
      var e = e
      if let old = previous[e.index], old.identity == e.identity, !old.gone {
        e.animationKeys = old.animationKeys
        e.skip = old.skip
      } else {
        UiTreeQueryTraceMounted(e.index)
      }
      return e
    }
    let now = Set(entries.map { $0.index })
    for (index, old) in previous where !now.contains(index) && !old.gone { UiTreeQueryTraceUnmounted(index) }
    // Still drawn by its sliding screen: kept until the screen leaves the window.
    for (index, old) in previous where !now.contains(index) && old.following && old.stand?.window != nil { entries.append(old) }
  }

  private func walk(_ v: UIView, _ out: inout [Entry]) {
    if let id = v.accessibilityIdentifier, !id.isEmpty {
      var props: UInt32 = 0
      let index = UiTreeQueryTraceResolve(id, &props)
      if index >= 0 {
        var e = Entry(index: index, view: v, identity: ObjectIdentifier(v), props: props, animationKeys: [], skip: 1)
        if let sc = Self.screenClass, !v.isKind(of: sc) {
          var a = v.superview
          while let x = a, !x.isKind(of: sc) { a = x.superview }
          e.stand = a
        }
        out.append(e)
      }
    }
    for s in v.subviews { walk(s, &out) }
  }

  private func sample(_ e: inout Entry, _ view: UIView) {
    let layer = view.layer.presentation() ?? view.layer
    for i in 0..<values.count { values[i] = .nan }
    if e.props & P.frame.rawValue != 0 {
      // Through the presentation tree up to the window: while an ancestor is animated by Core
      // Animation (a navigation push, a modal slide, the keyboard), the view is drawn where its
      // ancestors' presentation layers put it, not where their final (model) geometry says.
      let f: CGRect
      if let window = view.window {
        let top = window.layer.presentation() ?? window.layer
        f = layer.convert(layer.bounds, to: top)
      } else {
        f = view.superview?.convert(layer.frame, to: nil) ?? layer.frame
      }
      values[F.x.rawValue] = Double(f.minX)
      values[F.y.rawValue] = Double(f.minY)
      values[F.w.rawValue] = Double(f.width)
      values[F.h.rawValue] = Double(f.height)
      if let st = e.stand, let window = view.window {
        let sf = Self.drawnFrame(st, in: window)
        e.standOffset = CGPoint(x: f.minX - sf.minX, y: f.minY - sf.minY)
        e.standSize = f.size
      }
    }
    if e.props & P.opacity.rawValue != 0 { values[F.opacity.rawValue] = Double(layer.opacity) }
    if e.props & P.transform.rawValue != 0 {
      let t = layer.transform
      let a = Double(t.m11), b = Double(t.m12), c = Double(t.m21), d = Double(t.m22)
      let sx = (a * a + b * b).squareRoot()
      values[F.tx.rawValue] = Double(t.m41)
      values[F.ty.rawValue] = Double(t.m42)
      values[F.sx.rawValue] = sx
      values[F.sy.rawValue] = sx > 1e-9 ? (a * d - b * c) / sx : 0
      values[F.rot.rawValue] = atan2(b, a) * 180 / .pi
      values[F.ox.rawValue] = Double(layer.anchorPoint.x * layer.bounds.width)
      values[F.oy.rawValue] = Double(layer.anchorPoint.y * layer.bounds.height)
    }
    if e.props & P.background.rawValue != 0, let cg = layer.backgroundColor,
       let srgb = cg.converted(to: CGColorSpace(name: CGColorSpace.sRGB)!, intent: .defaultIntent, options: nil),
       let comps = srgb.components, comps.count >= 4 {
      values[F.bgR.rawValue] = Double(comps[0] * 255).rounded()
      values[F.bgG.rawValue] = Double(comps[1] * 255).rounded()
      values[F.bgB.rawValue] = Double(comps[2] * 255).rounded()
      values[F.bgA.rawValue] = Double(comps[3])
    }
    if e.props & P.radius.rawValue != 0 { values[F.radius.rawValue] = Double(layer.cornerRadius) }
    if e.props & P.shadow.rawValue != 0 {
      values[F.shadowOpacity.rawValue] = Double(layer.shadowOpacity)
      values[F.shadowRadius.rawValue] = Double(layer.shadowRadius)
    }
    values[F.hidden.rawValue] = view.isHidden || view.window == nil ? 1 : 0
    values.withUnsafeBufferPointer { UiTreeQueryTraceSample(e.index, $0.baseAddress) }
    reportAnimations(&e, view.layer)
  }

  private static func drawnFrame(_ v: UIView, in window: UIWindow) -> CGRect {
    let layer = v.layer.presentation() ?? v.layer
    return layer.convert(layer.bounds, to: window.layer.presentation() ?? window.layer)
  }

  /// The view's frame (and opacity) as its screen draws it after the view left the window.
  private func sampleStand(_ e: Entry, _ st: UIView) {
    guard let window = st.window else { return }
    for i in 0..<values.count { values[i] = .nan }
    let sf = Self.drawnFrame(st, in: window)
    values[F.x.rawValue] = Double(sf.minX + e.standOffset.x)
    values[F.y.rawValue] = Double(sf.minY + e.standOffset.y)
    values[F.w.rawValue] = Double(e.standSize.width)
    values[F.h.rawValue] = Double(e.standSize.height)
    if e.props & P.opacity.rawValue != 0 { values[F.opacity.rawValue] = Double((st.layer.presentation() ?? st.layer).opacity) }
    values[F.hidden.rawValue] = st.isHidden ? 1 : 0
    values.withUnsafeBufferPointer { UiTreeQueryTraceSample(e.index, $0.baseAddress) }
  }

  /// Reports Core Animation animations added to a watched layer (UIKit transitions, LayoutAnimation,
  /// implicit animations): key path, timing and spring parameters, once per animation.
  private func reportAnimations(_ e: inout Entry, _ layer: CALayer) {
    // Common case first: no animations, or the same ones as last frame.
    guard let keys = layer.animationKeys(), !keys.isEmpty else {
      if !e.animationKeys.isEmpty { e.animationKeys = [] }
      return
    }
    if keys == e.animationKeys { return }
    for key in keys where !e.animationKeys.contains(key) {
      guard let anim = layer.animation(forKey: key) else { continue }
      var info: [String: Any] = ["key": key, "class": String(describing: type(of: anim)), "duration": anim.duration]
      if let p = anim as? CAPropertyAnimation, let path = p.keyPath { info["keyPath"] = path }
      if let tf = anim.timingFunction {
        var c1: [Float] = [0, 0], c2: [Float] = [0, 0]
        tf.getControlPoint(at: 1, values: &c1)
        tf.getControlPoint(at: 2, values: &c2)
        info["timing"] = "cubic-bezier(\(c1[0]), \(c1[1]), \(c2[0]), \(c2[1]))"
      }
      if let s = anim as? CASpringAnimation {
        info["damping"] = s.damping
        info["stiffness"] = s.stiffness
        info["mass"] = s.mass
        info["initialVelocity"] = s.initialVelocity
        info["settlingDuration"] = s.settlingDuration
      }
      if let b = anim as? CABasicAnimation {
        if let f = b.fromValue { info["from"] = String(describing: f) }
        if let t = b.toValue { info["to"] = String(describing: t) }
      }
      if let data = try? JSONSerialization.data(withJSONObject: info), let json = String(data: data, encoding: .utf8) {
        UiTreeQueryTraceNativeEvent(e.index, "ca-animation", json)
      }
    }
    e.animationKeys = keys
  }
}

extension UIView {
  // Swapped with UIKit's own implementations (see TraceSampler.swizzleOnce): calling the uitq_ name
  // here runs the original. The added work is one integer read while no recording runs.
  @objc fileprivate func uitq_setAccessibilityIdentifier(_ id: String?) {
    uitq_setAccessibilityIdentifier(id)
    if id != nil, UiTreeQueryTraceRunning() != 0 { TraceSampler.shared.dirty = true }
  }

  @objc fileprivate func uitq_didMoveToWindow() {
    uitq_didMoveToWindow()
    if UiTreeQueryTraceRunning() != 0, accessibilityIdentifier != nil { TraceSampler.shared.dirty = true }
  }
}
