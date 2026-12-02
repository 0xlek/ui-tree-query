import UIKit

enum NativeTree {
  private static let attributedTextSelector = NSSelectorFromString("attributedText")
  private static let drawingFrameKey = "drawingFrame"
  private static let unbounded = CGFloat.greatestFiniteMagnitude
  /// Native nesting beyond this is cut off. Each level adds two JSON levels, and JSONSerialization
  /// refuses documents nested deeper than 512, which would otherwise drop the whole snapshot.
  static let maxDepth = 240

  /// The scenes the user is looking at: foreground-active ones, else foreground-inactive ones, else
  /// any. A rotated or relaunched app can keep a background scene whose stale windows draw black.
  static func visibleScenes() -> [UIWindowScene] {
    let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
    for state in [UIScene.ActivationState.foregroundActive, .foregroundInactive] {
      let match = scenes.filter { $0.activationState == state }
      if !match.isEmpty { return match }
    }
    return scenes
  }

  /// Windows of the visible scenes with their origin on screen, and the screen. Leaves out the FPS
  /// overlay and UIKit's keyboard host windows (UITextEffectsWindow, UIRemoteKeyboardWindow): they
  /// hold the system keyboard's views, not the app's, and the keyboard is reported as a rect instead.
  /// UIKit's own identifiers are not test ids: ids in Apple's "com.apple." namespace (the text
  /// selection grabbers), and ids on private classes of Apple frameworks (`_UI…`, from a com.apple
  /// bundle). Public UIKit classes keep their ids, since apps and libraries set ids on plain UIViews.
  /// The keyboard's controls (dictation, emoji) live in its host windows, which are left out entirely.
  private static var privateSystemClass: [ObjectIdentifier: Bool] = [:]
  /// A native view that lets touches through to what is under it (a container whose hitTest returns
  /// nil where none of its subviews is, like the floating tab-bar container react-native-screens puts
  /// over each screen). Asked of UIKit itself: hitTest at nine points of the view never returns the
  /// view and returns nil at least once. Only views without a React tag that override hitTest or
  /// pointInside are asked (React views' pointerEvents come from their props).
  /// At most this many views are asked per snapshot (each costs nine hitTest calls).
  static var passThroughBudget = 0
  static func passesTouchesThrough(_ v: UIView) -> Bool {
    guard v.tag <= 0, v.isUserInteractionEnabled, !v.isHidden, overridesHitTesting(type(of: v)) else { return false }
    guard passThroughBudget > 0 else { return false }
    passThroughBudget -= 1
    let b = v.bounds
    guard b.width > 0, b.height > 0, b.width.isFinite, b.height.isFinite else { return false }
    var sawNil = false
    for gy in 0..<3 {
      for gx in 0..<3 {
        let p = CGPoint(x: b.minX + b.width * (CGFloat(gx) + 0.5) / 3, y: b.minY + b.height * (CGFloat(gy) + 0.5) / 3)
        let hit = v.hitTest(p, with: nil)
        if hit === v { return false }
        if hit == nil { sawNil = true }
      }
    }
    return sawNil
  }

  private static var overrideCache: [ObjectIdentifier: Bool] = [:]
  private static func overridesHitTesting(_ cls: AnyClass) -> Bool {
    if let known = overrideCache[ObjectIdentifier(cls)] { return known }
    let hit = #selector(UIView.hitTest(_:with:)), inside = #selector(UIView.point(inside:with:))
    let r = class_getMethodImplementation(cls, hit) != class_getMethodImplementation(UIView.self, hit) ||
      class_getMethodImplementation(cls, inside) != class_getMethodImplementation(UIView.self, inside)
    overrideCache[ObjectIdentifier(cls)] = r
    return r
  }

  static func isSystemIdentifier(_ v: UIView, _ id: String) -> Bool {
    if id.hasPrefix("com.apple.") { return true }
    let cls: AnyClass = type(of: v)
    let key = ObjectIdentifier(cls)
    if let known = privateSystemClass[key] { return known }
    let system = NSStringFromClass(cls).hasPrefix("_") && Bundle(for: cls).bundleIdentifier?.hasPrefix("com.apple.") == true
    privateSystemClass[key] = system
    return system
  }

  /// react-native-screens' screen views on screen, where Core Animation draws them now (presentation
  /// layers, so a push or pop in flight shows its current position) and whether one is animating.
  static func screens() -> [[String: Any]] {
    var out: [[String: Any]] = []
    let (windows, _) = visibleWindows()
    func walk(_ v: UIView, _ window: UIWindow, _ depth: Int) {
      guard depth < 80, !v.isHidden else { return }
      let cls = NSStringFromClass(type(of: v))
      if cls == "RNSScreenView" || cls == "RNSModalScreen" || cls.hasPrefix("RNSScreenView") {
        let p = v.layer.presentation()
        var animating = !(v.layer.animationKeys() ?? []).isEmpty
        var r = v.convert(v.bounds, to: window)
        if let pl = p {
          r = pl.convert(pl.bounds, to: window.layer.presentation() ?? window.layer)
          animating = animating || abs(pl.position.x - v.layer.position.x) > 0.5 || abs(pl.position.y - v.layer.position.y) > 0.5
        }
        var up = v.superview
        while let a = up, !animating {
          if !(a.layer.animationKeys() ?? []).isEmpty { animating = true }
          up = a.superview
        }
        var entry: [String: Any] = ["cls": cls, "tag": v.tag, "frame": rect(r), "alpha": finite(CGFloat(p?.opacity ?? v.layer.opacity)), "animating": animating]
        // Presented modally (a modal / formSheet route, a page sheet): closed by its own gesture, the
        // pull-down, when the style allows it, never by the navigation back swipe.
        var responder: UIResponder? = v.next
        while let r = responder, !(r is UIViewController) { responder = r.next }
        if let vc = responder as? UIViewController, vc.presentingViewController != nil {
          var top: UIViewController = vc
          while let parent = top.parent { top = parent }
          let style = top.modalPresentationStyle
          let names: [UIModalPresentationStyle: String] = [.automatic: "automatic", .pageSheet: "pageSheet", .formSheet: "formSheet", .fullScreen: "fullScreen",
                                                            .overFullScreen: "overFullScreen", .overCurrentContext: "overCurrentContext", .currentContext: "currentContext", .popover: "popover"]
          entry["presented"] = true
          entry["presentation"] = names[style] ?? "other"
          entry["dismissible"] = [.automatic, .pageSheet, .formSheet].contains(style) && !top.isModalInPresentation
        }
        out.append(entry)
      }
      for s in v.subviews { walk(s, window, depth + 1) }
    }
    for (w, _) in windows { walk(w, w, 0) }
    return out
  }

  static func visibleWindows() -> (windows: [(UIWindow, CGPoint)], screen: UIScreen?) {
    var windows: [(UIWindow, CGPoint)] = []
    let scenes = visibleScenes()
    for ws in scenes {
      for w in ws.windows where w.accessibilityIdentifier != FpsMeter.overlayIdentifier && !Screenshot.isKeyboardHost(w) {
        windows.append((w, w.convert(CGPoint.zero, to: ws.screen.coordinateSpace)))
      }
    }
    return (windows, scenes.first?.screen)
  }

  /// Text layout per text view is the costliest part of a snapshot: off for reads that never use it.
  static var withText = true

  static func snapshot(visibleOnly: Bool, hitAt: CGPoint? = nil) -> [String: Any] {
    let (windows, screen) = visibleWindows()
    // UIKit's own answer for where a finger at `hitAt` lands (the topmost window that takes it, then
    // its hitTest): marked on that view as "nativeHit", the ground truth for a touch prediction.
    hitView = hitAt.flatMap { p in TouchInjector.windowAt(p).flatMap { w in w.hitTest(w.convert(p, from: w.screen.coordinateSpace), with: nil) } }
    textAt = hitAt
    defer { hitView = nil; textAt = nil }
    return snapshot(windows: windows, screenSize: screen.map { ($0.bounds.size, $0.scale) }, visibleOnly: visibleOnly)
  }
  private static weak var hitView: UIView?
  /// Without text metrics (layers): still measured for the text under this point (screen coordinates),
  /// so a finger on a run of nested Text finds the run.
  static var textAt: CGPoint?

  /// Every scroll view on screen with its offset, without reading anything else: cheap enough to poll
  /// while content flings. Rect in screen points; tag and testID of the React view that owns it.
  private final class WeakScroll {
    weak var view: UIScrollView?
    init(_ v: UIScrollView) { view = v }
  }
  /// The scroll views found by the last full scrollState, by tag: a poll for those reads only them.
  private static var scrollCache: [Int: WeakScroll] = [:]

  private static func scrollEntry(_ s: UIScrollView, _ w: UIWindow) -> [String: Any] {
    let owner = s.tag > 0 ? s : (s.superview?.tag ?? 0) > 0 ? s.superview! : s
    let r = s.convert(s.bounds, to: nil)
    let sr = w.convert(r, to: w.screen.coordinateSpace)
    var e: [String: Any] = [
      // The same offset `measure` reports (bounds origin), so before and after compare.
      "offset": ["x": finite(s.bounds.origin.x), "y": finite(s.bounds.origin.y)],
      "rect": ["x": finite(sr.minX), "y": finite(sr.minY), "w": finite(sr.width), "h": finite(sr.height)],
      "tracking": s.isTracking, "decelerating": s.isDecelerating,
    ]
    if owner.tag > 0 { e["tag"] = owner.tag }
    if let id = owner.accessibilityIdentifier ?? s.accessibilityIdentifier, !id.isEmpty { e["testID"] = id }
    return e
  }

  /// Scroll views on screen with their offsets. With `tags`, only those (from the last full read):
  /// cheap enough to poll every frame while content flings without taking the UI thread.
  static func scrollState(tags: [Int]? = nil) -> [[String: Any]] {
    if let tags, !tags.isEmpty {
      var out: [[String: Any]] = []
      var all = true
      for t in tags {
        guard let s = scrollCache[t]?.view, let w = s.window else { all = false; break }
        out.append(scrollEntry(s, w))
      }
      if all { return out }
    }
    var out: [[String: Any]] = []
    scrollCache = [:]
    func find(_ v: UIView, _ w: UIWindow) {
      if let s = v as? UIScrollView, !s.isHidden {
        let e = scrollEntry(s, w)
        if let t = e["tag"] as? Int { scrollCache[t] = WeakScroll(s) }
        out.append(e)
      }
      for c in v.subviews { find(c, w) }
    }
    for (w, _) in visibleWindows().0 { find(w, w) }
    return out
  }

  /// The React tag of the view React Native made the JS responder (the one holding the current
  /// touch): Fabric sets isJSResponder on that component view when the responder changes. Found by
  /// walking the views without reading anything else, so it is cheap enough to ask while a finger is down.
  static func jsResponderTag() -> Int? {
    let sel = NSSelectorFromString("isJSResponder")
    func find(_ v: UIView) -> Int? {
      if v.tag > 0, v.responds(to: sel), let imp = class_getMethodImplementation(type(of: v), sel) {
        let f = unsafeBitCast(imp, to: (@convention(c) (AnyObject, Selector) -> Bool).self)
        if f(v, sel) { return v.tag }
      }
      for s in v.subviews { if let t = find(s) { return t } }
      return nil
    }
    for (w, _) in visibleWindows().0 { if let t = find(w) { return t } }
    return nil
  }

  /// Snapshot of the given windows, each with its origin in screen coordinates.
  static func snapshot(windows: [(UIWindow, CGPoint)], screenSize: (CGSize, CGFloat)?, visibleOnly: Bool) -> [String: Any] {
    passThroughBudget = 64
    var nodes: [[String: Any]] = []
    // Paint order: windows by level (stable), then each view before its subviews, subviews by
    // layer.zPosition (stable). `order` grows with what is drawn later, i.e. on top.
    var order = 0
    let stacked = windows.enumerated().sorted { a, b in
      a.element.0.windowLevel != b.element.0.windowLevel ? a.element.0.windowLevel < b.element.0.windowLevel : a.offset < b.offset
    }.map { $0.element }
    for (w, origin) in stacked where !(visibleOnly && (w.isHidden || w.alpha < 0.01)) {
      if var node = walk(w, clip: w.bounds, window: w, origin: finite(origin), scroll: .zero, visibleOnly: visibleOnly, order: &order) {
        node["windowLevel"] = finite(w.windowLevel.rawValue)
        node["isKey"] = w.isKeyWindow
        nodes.append(node)
      }
    }
    var result: [String: Any] = ["windows": nodes, "keyboard": TextInputs.keyboard ?? NSNull(), "platform": "ios"]
    if let (size, scale) = screenSize {
      result["screen"] = ["w": finite(size.width), "h": finite(size.height), "scale": finite(scale)]
      // The system text size (Dynamic Type), as React Native scales text by it: its own table
      // (RCTAccessibilityManager), not UIFontMetrics' curve.
      let scales: [UIContentSizeCategory: CGFloat] = [
        .extraSmall: 0.823, .small: 0.882, .medium: 0.941, .large: 1.0, .extraLarge: 1.118, .extraExtraLarge: 1.235,
        .extraExtraExtraLarge: 1.353, .accessibilityMedium: 1.786, .accessibilityLarge: 2.143, .accessibilityExtraLarge: 2.643,
        .accessibilityExtraExtraLarge: 3.143, .accessibilityExtraExtraExtraLarge: 3.571,
      ]
      result["fontScale"] = scales[UIApplication.shared.preferredContentSizeCategory] ?? 1.0
    }
    return result
  }

  // JSON cannot carry NaN or infinity; a broken transform must not lose the whole snapshot.
  static func finite(_ v: CGFloat) -> CGFloat { v.isFinite ? v : 0 }
  static func finite(_ p: CGPoint) -> CGPoint { CGPoint(x: finite(p.x), y: finite(p.y)) }

  private static func rect(_ r: CGRect) -> [String: Any] {
    if r.isNull || r.isInfinite { return ["x": 0, "y": 0, "w": 0, "h": 0] }
    return ["x": finite(r.origin.x), "y": finite(r.origin.y), "w": finite(r.size.width), "h": finite(r.size.height)]
  }

  private static func size(_ s: CGSize) -> [String: Any] {
    ["w": finite(ceil(s.width * 10) / 10), "h": finite(ceil(s.height * 10) / 10)]
  }

  private static func walk(_ v: UIView, clip: CGRect, window: UIWindow, origin: CGPoint, scroll: CGPoint, visibleOnly: Bool, depth: Int = 0, opacity: CGFloat = 1, order: inout Int) -> [String: Any]? {
    let effectiveOpacity = opacity * (v.alpha.isFinite ? v.alpha : 1)
    let hidden = v.isHidden || !(v.alpha >= 0.01)
    if visibleOnly && hidden { return nil }
    order += 1
    let myOrder = order

    let converted = v.convert(v.bounds, to: window)
    let frame = converted.origin.x.isFinite && converted.origin.y.isFinite && converted.width.isFinite && converted.height.isFinite ? converted : .zero
    let visible = hidden ? CGRect.null : frame.intersection(clip)
    let hasVisible = !visible.isNull && visible.width > 0 && visible.height > 0
    let childClip = hidden ? .null : (v.clipsToBounds ? (hasVisible ? visible : .null) : clip)

    let own = finite(v.bounds.origin)
    let childScroll = finite(CGPoint(x: scroll.x + own.x, y: scroll.y + own.y))
    var children: [[String: Any]] = []
    if !(visibleOnly && childClip.isNull) && depth < maxDepth {
      // Core Animation composites sibling layers by zPosition, then by array order.
      let subs = v.subviews.enumerated().sorted { a, b in
        a.element.layer.zPosition != b.element.layer.zPosition ? a.element.layer.zPosition < b.element.layer.zPosition : a.offset < b.offset
      }.map { $0.element }
      for sub in subs {
        if let c = walk(sub, clip: childClip, window: window, origin: origin, scroll: childScroll, visibleOnly: visibleOnly, depth: depth + 1, opacity: effectiveOpacity, order: &order) {
          children.append(c)
        }
      }
    }
    if visibleOnly && !hasVisible && children.isEmpty { return nil }

    var node: [String: Any] = [
      "order": myOrder,
      "effectiveAlpha": finite((effectiveOpacity * 1000).rounded() / 1000),
      "touch": v.isUserInteractionEnabled,
      "cls": String(describing: type(of: v)),
      "frame": rect(frame),
      "screenFrame": rect(frame.offsetBy(dx: origin.x, dy: origin.y)),
      "hidden": v.isHidden,
      "alpha": finite(v.alpha),
      "clips": v.clipsToBounds,
      "children": children,
    ]
    if v.tag > 0 { node["tag"] = v.tag }
    if passesTouchesThrough(v) { node["passThrough"] = true }
    if let g = Rngh.gestures(v) { node["gestures"] = g }
    if let h = hitView, h === v { node["nativeHit"] = true }
    if depth >= maxDepth && !v.subviews.isEmpty { node["childrenOmitted"] = v.subviews.count }
    if hasVisible {
      node["visibleRect"] = rect(visible)
      node["screenVisibleRect"] = rect(visible.offsetBy(dx: origin.x, dy: origin.y))
    }
    if let s = v as? UIScrollView {
      node["scroll"] = true
      node["contentSize"] = ["w": finite(s.contentSize.width), "h": finite(s.contentSize.height)]
      if s.maximumZoomScale > 1 || s.zoomScale != 1 { node["zoomScale"] = finite(s.zoomScale) }
    }
    if scroll != .zero { node["scrollOffset"] = ["x": scroll.x, "y": scroll.y] }
    if own != .zero { node["contentOffset"] = ["x": own.x, "y": own.y] }
    if let id = v.accessibilityIdentifier, !id.isEmpty, !isSystemIdentifier(v, id) { node["testID"] = id }
    if let label = v.accessibilityLabel, !label.isEmpty { node["label"] = label }
    if let bg = v.backgroundColor { node["backgroundColor"] = hex(bg) }
    if v.layer.cornerRadius > 0 { node["cornerRadius"] = finite(v.layer.cornerRadius) }
    if v.layer.borderWidth > 0 { node["borderWidth"] = finite(v.layer.borderWidth) }
    if !CATransform3DIsIdentity(v.layer.transform) { node["transformed"] = true }
    if v.layer.zPosition != 0 { node["z"] = finite(v.layer.zPosition) }
    // Drawn content of its own (text, images, custom drawing), beyond a background color.
    if v.layer.contents != nil || v is UIImageView && (v as? UIImageView)?.image != nil { node["contents"] = true }
    if let o = contentOpacity(v) {
      node["contents"] = true
      node["contentOpacity"] = o
    }
    if withText || textAt.map({ frame.offsetBy(dx: origin.x, dy: origin.y).contains($0) }) == true,
       let text = textMetrics(v, window: window) { node["textMetrics"] = text }
    if let input = TextInputs.info(v) { node["input"] = input }
    let style = Styles.rendered(v, effectiveOpacity: effectiveOpacity, window: window, origin: origin)
    if !style.isEmpty { node["style"] = style }
    return node
  }

  /// RN draws paragraph text into an RCTParagraphTextView subview whose `drawingFrame` is the
  /// content frame after padding and RN's own frame adjustments.
  private static func textContentFrame(_ v: UIView) -> CGRect {
    let selector = NSSelectorFromString(drawingFrameKey)
    for sub in v.subviews where sub.responds(to: selector) {
      if let value = sub.value(forKey: drawingFrameKey) as? NSValue {
        return sub.convert(value.cgRectValue, to: v)
      }
    }
    return v.bounds
  }

  /// Whether what a view draws (beyond its background colour) hides what is under it: "opaque" (an
  /// image without alpha that fills the view, a gradient of opaque colours), "unknown" (Metal / Skia,
  /// video, web and map content, images or gradients with alpha), or nil (nothing special drawn).
  static func contentOpacity(_ v: UIView) -> String? {
    if let iv = v as? UIImageView, let img = iv.image, !iv.isHidden {
      let fills: Bool
      switch iv.contentMode {
      case .scaleToFill, .scaleAspectFill: fills = true
      default:
        let s = img.size
        fills = s.width > 0 && s.height > 0 && abs(s.width / s.height - iv.bounds.width / max(iv.bounds.height, 1)) < 0.01
      }
      let alpha = img.cgImage?.alphaInfo ?? .premultipliedLast
      let noAlpha = alpha == .none || alpha == .noneSkipFirst || alpha == .noneSkipLast
      return fills && noAlpha ? "opaque" : "unknown"
    }
    let gradient = (v.layer as? CAGradientLayer) ?? v.layer.sublayers?.compactMap { $0 as? CAGradientLayer }.first { $0.frame.contains(v.layer.bounds) }
    if let g = gradient, let colors = g.colors, !colors.isEmpty {
      let opaque = colors.allSatisfy { CGColor.alphaOf($0) >= 0.95 } && g.opacity >= 0.95
      return opaque ? "opaque" : "unknown"
    }
    if v.layer is CAMetalLayer || v.layer.sublayers?.contains(where: { $0 is CAMetalLayer }) == true { return "unknown" }
    let cls = NSStringFromClass(type(of: v))
    if cls.contains("WKWebView") || cls.contains("MKMapView") || cls.contains("AVPlayerView") || cls.contains("PlayerLayerView") ||
       v.layer.sublayers?.contains(where: { NSStringFromClass(type(of: $0)).contains("AVPlayerLayer") }) == true {
      return "unknown"
    }
    return nil
  }

  /// React Native's paragraph settings for a Fabric paragraph view: the line limit, ellipsize mode
  /// and font shrinking it draws with. They live in a C++ struct ivar (`_paragraphAttributes`) whose
  /// type encoding names every field, so the layout is checked before anything is read; nil when it
  /// does not match (another React Native version, a UILabel, a test fake without it).
  struct ParagraphAttrs {
    var maxLines = 0, mode = 2  // ellipsize mode: 0 clip, 1 head, 2 tail, 3 middle
    var adjusts = false
    var minFont = CGFloat.nan, maxFont = CGFloat.nan
  }
  static let paragraphFields = "\"maximumNumberOfLines\"i\"ellipsizeMode\"i\"textBreakStrategy\"i\"adjustsFontSizeToFit\"B\"includeFontPadding\"B\"android_hyphenationFrequency\"i\"minimumFontSize\"d\"maximumFontSize\"d"

  static func paragraphAttributes(_ v: UIView) -> ParagraphAttrs? {
    guard let ivar = class_getInstanceVariable(type(of: v), "_paragraphAttributes"), let c = ivar_getTypeEncoding(ivar) else { return nil }
    let enc = String(cString: c)
    guard enc.hasPrefix("{ParagraphAttributes="), enc.contains(paragraphFields) else { return nil }
    // Debug React Native builds give the struct a vtable pointer first (DebugStringConvertible).
    let base = enc.hasPrefix("{ParagraphAttributes=\"_vptr$") ? 8 : 0
    let p = UnsafeRawPointer(Unmanaged.passUnretained(v).toOpaque()).advanced(by: ivar_getOffset(ivar) + base)
    let a = ParagraphAttrs(maxLines: Int(p.load(as: Int32.self)), mode: Int(p.load(fromByteOffset: 4, as: Int32.self)),
                           adjusts: p.load(fromByteOffset: 12, as: Bool.self),
                           minFont: p.load(fromByteOffset: 24, as: CGFloat.self), maxFont: p.load(fromByteOffset: 32, as: CGFloat.self))
    return a.maxLines >= 0 && (0...3).contains(a.mode) ? a : nil
  }

  /// The layout React Native draws (RCTTextLayoutManager): a container of the content size, no line
  /// padding, its line limit and truncation mode, no font leading, its baseline offset for line
  /// heights, and, with adjustsFontSizeToFit, its own font shrinking.
  static func rnLayout(_ text: NSAttributedString, _ size: CGSize, _ a: ParagraphAttrs) -> (NSTextStorage, NSLayoutManager, NSTextContainer) {
    let container = NSTextContainer(size: size)
    container.lineFragmentPadding = 0
    container.lineBreakMode = a.maxLines > 0 ? [NSLineBreakMode.byClipping, .byTruncatingHead, .byTruncatingTail, .byTruncatingMiddle][a.mode] : .byClipping
    container.maximumNumberOfLines = a.maxLines
    let manager = NSLayoutManager()
    manager.usesFontLeading = false
    manager.addTextContainer(container)
    let storage = NSTextStorage(attributedString: text)
    applyBaselineOffset(storage)
    storage.addLayoutManager(manager)
    if a.adjusts {
      let sel = NSSelectorFromString("scaleFontSizeToFitSize:minimumFontSize:maximumFontSize:")
      if let m = class_getInstanceMethod(NSTextStorage.self, sel) {
        typealias F = @convention(c) (AnyObject, Selector, CGSize, CGFloat, CGFloat) -> Void
        unsafeBitCast(method_getImplementation(m), to: F.self)(storage, sel, size, a.minFont.isNaN ? 4 : a.minFont, a.maxFont.isNaN ? 96 : a.maxFont)
      }
    }
    manager.ensureLayout(for: container)
    return (storage, manager, container)
  }

  /// The font scale React Native draws a Text at: below 1 when adjustsFontSizeToFit shrinks it, else nil.
  static func drawnFontScale(_ v: UIView) -> CGFloat? {
    guard let a = paragraphAttributes(v), a.adjusts, v.responds(to: attributedTextSelector),
          let original = v.perform(attributedTextSelector)?.takeUnretainedValue() as? NSAttributedString, original.length > 0,
          let before = original.attribute(.font, at: 0, effectiveRange: nil) as? UIFont, before.pointSize > 0 else { return nil }
    let content = textContentFrame(v)
    guard content.width > 0, content.height > 0, content.width.isFinite, content.height.isFinite else { return nil }
    let (storage, _, _) = rnLayout(original, content.size, a)
    guard let after = storage.attribute(.font, at: 0, effectiveRange: nil) as? UIFont else { return nil }
    let scale = after.pointSize / before.pointSize
    return scale < 0.999 ? scale : nil
  }

  /// RCTApplyBaselineOffset: with a line height, React Native centres the glyphs in the line.
  private static func applyBaselineOffset(_ s: NSMutableAttributedString) {
    let all = NSRange(location: 0, length: s.length)
    var maxLine: CGFloat = 0, maxFontLine: CGFloat = 0
    s.enumerateAttribute(.paragraphStyle, in: all) { v, _, _ in if let p = v as? NSParagraphStyle { maxLine = max(maxLine, p.maximumLineHeight) } }
    guard maxLine > 0 else { return }
    s.enumerateAttribute(.font, in: all) { v, _, _ in if let f = v as? UIFont { maxFontLine = max(maxFontLine, f.lineHeight) } }
    guard maxLine >= maxFontLine else { return }
    s.addAttribute(.baselineOffset, value: maxLine / 2 - maxFontLine / 2, range: all)
  }

  private static func textMetrics(_ v: UIView, window: UIWindow) -> [String: Any]? {
    guard v.responds(to: attributedTextSelector),
          let original = v.perform(attributedTextSelector)?.takeUnretainedValue() as? NSAttributedString,
          original.length > 0 else { return nil }
    let text = wrapping(original)
    let measured = textContentFrame(v)
    let content = measured.width.isFinite && measured.height.isFinite && measured.width >= 0 && measured.height >= 0 ? measured : v.bounds
    let padW = max(0, v.bounds.width - content.width)
    let padH = max(0, v.bounds.height - content.height)
    let options: NSStringDrawingOptions = [.usesLineFragmentOrigin, .usesFontLeading]
    let natural = text.boundingRect(with: CGSize(width: unbounded, height: unbounded), options: options, context: nil).size
    let wrapped = text.boundingRect(with: CGSize(width: content.width, height: unbounded), options: options, context: nil).size
    let lineHeight = text.boundingRect(with: CGSize(width: unbounded, height: unbounded), options: [], context: nil).height
    let lines = lineHeight > 0 ? max(count(wrapped.height / lineHeight, .toNearestOrAwayFromZero), 1) : 1
    let fitting = lineHeight > 0 ? max(count((content.height + 1) / lineHeight, .down), 1) : lines
    var out: [String: Any] = [
      "text": text.string,
      "natural": size(CGSize(width: natural.width + padW, height: natural.height + padH)),
      "wrapped": size(CGSize(width: wrapped.width + padW, height: wrapped.height + padH)),
      "textFrame": rect(v.convert(content, to: window)),
      "lines": lines,
      "renderedLines": min(lines, fitting),
      "truncated": wrapped.height > content.height + 1,
    ]
    // With React Native's own settings, ask the layout it draws instead of estimating from heights:
    // a one-line Text in a taller box is truncated (with an ellipsis), not just wrapping.
    if let a = paragraphAttributes(v), content.width > 0, content.height > 0 {
      let (storage, lm, tc) = rnLayout(original, content.size, a)
      let shown = lm.glyphRange(for: tc)
      // What is drawn is what the line fragments hold: TextKit can count glyphs that did not fit as
      // "in" the container, and a clip-mode line keeps every glyph but is cut at the container's edge.
      var drawn = 0
      var last = NSRange(location: NSNotFound, length: 0)
      var drawnEnd = 0
      var clipped = false
      var cutBelow = false
      lm.enumerateLineFragments(forGlyphRange: shown) { frag, _, _, r, _ in
        drawn += 1
        // A line taller than what is left of the box is drawn anyway and cut at its bottom edge.
        if frag.maxY > content.height + 1 { cutBelow = true }
        last = r
        drawnEnd = max(drawnEnd, NSMaxRange(r))
        // TextKit clamps a clip-mode line's rects to the container (and puts all the remaining text in
        // the last line that fits), so measure the line's own text: wider than the box means cut.
        let chars = lm.characterRange(forGlyphRange: r, actualGlyphRange: nil)
        var line = storage.attributedSubstring(from: chars)
        while let lastChar = line.string.unicodeScalars.last, CharacterSet.whitespacesAndNewlines.contains(lastChar) {
          line = line.attributedSubstring(from: NSRange(location: 0, length: line.length - 1))
        }
        if line.length > 0, line.boundingRect(with: CGSize(width: unbounded, height: unbounded), options: [.usesLineFragmentOrigin], context: nil).width > content.width + 1 {
          clipped = true
        }
      }
      var ellipsized = last.location != NSNotFound && lm.truncatedGlyphRange(inLineFragmentForGlyphAt: last.location).location != NSNotFound
      let drawnChars = lm.characterRange(forGlyphRange: NSRange(location: 0, length: drawnEnd), actualGlyphRange: nil)
      // TextKit reports only a tail truncation there: a head or middle one (ellipsizeMode head / middle
      // with a line limit) is drawn whenever the text does not fit.
      if !ellipsized && a.maxLines > 0 && (a.mode == 1 || a.mode == 3) && (clipped || NSMaxRange(drawnChars) < storage.length) { ellipsized = true }
      out["truncated"] = NSMaxRange(drawnChars) < storage.length || ellipsized || (clipped && !ellipsized) || cutBelow
      out["ellipsized"] = ellipsized
      out["renderedLines"] = drawn
      out["layoutSource"] = "react-native-layout"
      if a.adjusts, let before = original.attribute(.font, at: 0, effectiveRange: nil) as? UIFont,
         let after = storage.attribute(.font, at: 0, effectiveRange: nil) as? UIFont, before.pointSize > 0 {
        let scale = after.pointSize / before.pointSize
        out["fontScale"] = Double(scale)
        // adjustsFontSizeToFit: React Native draws the shrunk font, so measure that, not the declared size.
        if scale < 0.999 {
          let shrunk = wrapping(storage)
          let n = shrunk.boundingRect(with: CGSize(width: unbounded, height: unbounded), options: options, context: nil).size
          let w = shrunk.boundingRect(with: CGSize(width: content.width, height: unbounded), options: options, context: nil).size
          let lh = shrunk.boundingRect(with: CGSize(width: unbounded, height: unbounded), options: [], context: nil).height
          out["natural"] = size(CGSize(width: n.width + padW, height: n.height + padH))
          out["wrapped"] = size(CGSize(width: w.width + padW, height: w.height + padH))
          out["lines"] = lh > 0 ? max(count(w.height / lh, .toNearestOrAwayFromZero), 1) : 1
        }
      }
    }
    // Typography for alignment, from the layout React Native draws (its settings when readable):
    // each drawn line (glyph extent with the text alignment applied, top, baseline, bottom) in the
    // view's coordinates, and the first run's font metrics (after any font shrinking).
    if content.width > 0, content.height > 0 {
      let attrs = paragraphAttributes(v) ?? ParagraphAttrs(maxLines: 0, mode: 0)
      let (storage, lm, tc) = rnLayout(original, content.size, attrs)
      var lineBoxes: [[String: Any]] = []
      lm.enumerateLineFragments(forGlyphRange: lm.glyphRange(for: tc)) { lineRect, _, _, glyphs, _ in
        // Trailing spaces and the line break are laid out but not drawn: leave them out of the extent.
        var drawn = glyphs
        while drawn.length > 0 {
          let ci = lm.characterIndexForGlyph(at: NSMaxRange(drawn) - 1)
          guard ci < storage.length, let u = Unicode.Scalar((storage.string as NSString).character(at: ci)),
                CharacterSet.whitespacesAndNewlines.contains(u) else { break }
          drawn.length -= 1
        }
        guard drawn.length > 0 else { return }
        let ink = lm.boundingRect(forGlyphRange: drawn, in: tc)
        let baseline = lineRect.minY + lm.location(forGlyphAt: drawn.location).y
        lineBoxes.append([
          // An ellipsized line's hidden glyphs still have bounds: the drawn extent stays in the box.
          "left": finite(content.minX + max(0, ink.minX)), "right": finite(content.minX + min(content.width, ink.maxX)),
          "top": finite(content.minY + lineRect.minY), "baseline": finite(content.minY + baseline), "bottom": finite(content.minY + lineRect.maxY),
        ])
      }
      out["lineBoxes"] = lineBoxes
      if let f = storage.attribute(.font, at: 0, effectiveRange: nil) as? UIFont {
        out["font"] = ["size": finite(f.pointSize), "ascender": finite(f.ascender), "descender": finite(-f.descender),
                       "capHeight": finite(f.capHeight), "xHeight": finite(f.xHeight)]
      }
    }
    if let runs = textRuns(original, content: content, attrs: paragraphAttributes(v)) { out["runs"] = runs }
    return out
  }

  /// Boxes of the attribute runs of a paragraph that has more than one: every nested Text is its own
  /// run (Fabric gives each fragment its own event emitter and attributes). Each box spans the glyphs
  /// horizontally and the font's ascent to descent around the baseline, like a browser's inline box.
  /// Ranges are UTF-16 offsets; rects are in the paragraph view's own coordinates. Laid out with
  /// TextKit 1 at the paragraph's content width, as React Native's own text layout manager does.
  private static func textRuns(_ text: NSAttributedString, content: CGRect, attrs: ParagraphAttrs? = nil) -> [[String: Any]]? {
    var ranges: [NSRange] = []
    text.enumerateAttributes(in: NSRange(location: 0, length: text.length)) { _, range, _ in ranges.append(range) }
    guard ranges.count > 1, ranges.count <= 64, content.width > 0 else { return nil }
    // React Native's own layout (no font leading, its baseline offset for line heights), as drawn.
    // The layout manager holds its storage weakly: keep it alive until the runs are read.
    let (storage, manager, container) = rnLayout(text, CGSize(width: content.width, height: unbounded), attrs.map { a in
      var a = a
      a.maxLines = 0  // runs of every line, also the ones a line limit hides
      return a
    } ?? ParagraphAttrs(maxLines: 0, mode: 0))
    var runs: [[String: Any]] = []
    for range in ranges {
      let font = text.attribute(.font, at: range.location, effectiveRange: nil) as? UIFont
      let glyphs = manager.glyphRange(forCharacterRange: range, actualCharacterRange: nil)
      var rects: [[String: Any]] = []
      // One box per line the run occupies.
      manager.enumerateLineFragments(forGlyphRange: glyphs) { lineRect, _, _, lineGlyphs, _ in
        let part = NSIntersectionRange(lineGlyphs, glyphs)
        guard part.length > 0 else { return }
        let ink = manager.boundingRect(forGlyphRange: part, in: container)
        let baseline = lineRect.minY + manager.location(forGlyphAt: part.location).y
        let ascent = font?.ascender ?? ink.height
        let descent = font.map { -$0.descender } ?? 0
        let r = CGRect(x: content.minX + ink.minX, y: content.minY + baseline - ascent, width: ink.width, height: ascent + descent)
        rects.append(rect(r))
      }
      if !rects.isEmpty { runs.append(["start": range.location, "end": NSMaxRange(range), "rects": rects]) }
    }
    withExtendedLifetime(storage) {}
    return runs.isEmpty ? nil : runs
  }

  /// Truncating line-break modes make boundingRect report a single line; measure the full text instead.
  private static func wrapping(_ text: NSAttributedString) -> NSAttributedString {
    let copy = NSMutableAttributedString(attributedString: text)
    copy.enumerateAttribute(.paragraphStyle, in: NSRange(location: 0, length: copy.length)) { value, range, _ in
      guard let style = value as? NSParagraphStyle, style.lineBreakMode != .byWordWrapping && style.lineBreakMode != .byCharWrapping else { return }
      let mutable = (style.mutableCopy() as? NSMutableParagraphStyle) ?? NSMutableParagraphStyle()
      mutable.lineBreakMode = .byWordWrapping
      copy.addAttribute(.paragraphStyle, value: mutable, range: range)
    }
    return copy
  }

  /// Int(_:) traps on NaN, infinity and out-of-range values; layout math can produce all three.
  static func count(_ v: CGFloat, _ rule: FloatingPointRoundingRule) -> Int {
    guard v.isFinite else { return 0 }
    return Int(min(max(v.rounded(rule), 0), 1_000_000))
  }

  private static func hex(_ c: UIColor) -> String {
    var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
    c.getRed(&r, green: &g, blue: &b, alpha: &a)
    // Extended-range colors can fall outside 0...1; clamp before converting to bytes.
    let byte = { (v: CGFloat) in v.isFinite ? Int(min(max(v, 0), 1) * 255) : 0 }
    return String(format: "#%02X%02X%02X%02X", byte(r), byte(g), byte(b), byte(a))
  }
}

extension CGColor {
  /// Alpha of a colour stored as `Any` (CAGradientLayer.colors holds CGColors).
  static func alphaOf(_ any: Any) -> CGFloat {
    let c = any as! CGColor
    return c.alpha
  }
}
