import UIKit
import XCTest
@testable import UiTreeQuery

/// Mimics RN's RCTParagraphComponentView: exposes `attributedText` and draws into a subview whose
/// `drawingFrame` is the content frame inside padding.
final class FakeParagraph: UIView {
  @objc var attributedText: NSAttributedString?
}

final class FakeParagraphTextView: UIView {
  @objc var drawingFrame: CGRect = .zero
}

/// Deterministic generator so fuzz failures reproduce from the printed seed.
struct SplitMix64: RandomNumberGenerator {
  var state: UInt64
  mutating func next() -> UInt64 {
    state &+= 0x9E37_79B9_7F4A_7C15
    var z = state
    z = (z ^ (z >> 30)) &* 0xBF58_476D_1CE4_E5B9
    z = (z ^ (z >> 27)) &* 0x94D0_49BB_1331_11EB
    return z ^ (z >> 31)
  }
}

final class NativeTreeTests: XCTestCase {
  private func window(_ w: CGFloat = 400, _ h: CGFloat = 800) -> UIWindow {
    let window = UIWindow(frame: CGRect(x: 0, y: 0, width: w, height: h))
    window.isHidden = false
    return window
  }

  private func snapshot(_ window: UIWindow, origin: CGPoint = .zero, visibleOnly: Bool = false) -> [String: Any] {
    NativeTree.snapshot(windows: [(window, origin)], screenSize: (window.bounds.size, 3), visibleOnly: visibleOnly)
  }

  private func find(_ node: Any?, tag: Int) -> [String: Any]? {
    if let dict = node as? [String: Any] {
      if dict["tag"] as? Int == tag { return dict }
      for child in (dict["children"] as? [Any] ?? []) + (dict["windows"] as? [Any] ?? []) {
        if let hit = find(child, tag: tag) { return hit }
      }
    }
    return nil
  }

  private func rect(_ node: [String: Any]?, _ key: String) -> CGRect? {
    guard let r = node?[key] as? [String: Any], let x = r["x"] as? CGFloat, let y = r["y"] as? CGFloat,
          let w = r["w"] as? CGFloat, let h = r["h"] as? CGFloat else { return nil }
    return CGRect(x: x, y: y, width: w, height: h)
  }

  private func add(_ parent: UIView, _ frame: CGRect, tag: Int, _ configure: (UIView) -> Void = { _ in }) -> UIView {
    let v = UIView(frame: frame)
    v.tag = tag
    configure(v)
    parent.addSubview(v)
    return v
  }

  private func throughCore(_ snapshot: [String: Any], file: StaticString = #filePath, line: UInt = #line) -> [String: Any]? {
    XCTAssertTrue(JSONSerialization.isValidJSONObject(snapshot), "snapshot must be valid JSON", file: file, line: line)
    guard let data = try? JSONSerialization.data(withJSONObject: snapshot), let native = String(data: data, encoding: .utf8) else {
      XCTFail("snapshot did not serialize", file: file, line: line)
      return nil
    }
    guard let out = UiTreeQueryBuild("measure", "{\"visibleOnly\":false}", native, "null", "") else {
      XCTFail("core returned null", file: file, line: line)
      return nil
    }
    defer { UiTreeQueryFree(out) }
    let json = try? JSONSerialization.jsonObject(with: Data(String(cString: out).utf8)) as? [String: Any]
    XCTAssertNotNil(json, "core output must be a JSON object", file: file, line: line)
    return json
  }

  /// The trace sampler's hooks must change UIView only: React Native gives UIImages (border
  /// drawing) and other non-view objects accessibility identifiers too.
  func testMountHooksLeaveNonViewsAlone() {
    _ = TraceSampler.swizzleOnce
    _ = TraceSampler.swizzleOnce  // idempotent
    let image = UIGraphicsImageRenderer(size: CGSize(width: 2, height: 2)).image { _ in }
    image.accessibilityIdentifier = "border"
    XCTAssertEqual(image.accessibilityIdentifier, "border")
    // The setter RN reaches on any NSObject (NSObject(UIAccessibility) implements it).
    let obj = NSObject()
    let setter = NSSelectorFromString("setAccessibilityIdentifier:")
    XCTAssertTrue(obj.responds(to: setter))
    obj.perform(setter, with: "plain")
    XCTAssertEqual(obj.value(forKey: "accessibilityIdentifier") as? String, "plain")
    let element = UIAccessibilityElement(accessibilityContainer: NSObject())
    element.accessibilityIdentifier = "element"
    XCTAssertEqual(element.accessibilityIdentifier, "element")
    // Views still store the id, and a running recording marks the tree dirty.
    UiTreeQueryTraceReset()
    if let r = UiTreeQueryTraceCommand(#"{"action":"start","tag":"hooks"}"#, Date().timeIntervalSince1970 * 1000) { UiTreeQueryFree(r) }
    XCTAssertEqual(UiTreeQueryTraceRunning(), 1)
    TraceSampler.shared.dirty = false
    let view = UIView()
    view.accessibilityIdentifier = "row"
    XCTAssertEqual(view.accessibilityIdentifier, "row")
    XCTAssertTrue(TraceSampler.shared.dirty)
    let label = UILabel()
    label.accessibilityIdentifier = "label"
    XCTAssertEqual(label.accessibilityIdentifier, "label")
    UiTreeQueryTraceReset()
  }

  /// A container that passes touches through (hitTest returns nil where no subview is), like the
  /// floating tab-bar container react-native-screens adds over each screen.
  final class PassThroughContainer: UIView {
    override func hitTest(_ point: CGPoint, with event: UIEvent?) -> UIView? {
      let hit = super.hitTest(point, with: event)
      return hit === self ? nil : hit
    }
  }

  func testPassThroughContainersAreReported() {
    let w = window()
    let container = PassThroughContainer(frame: w.bounds)
    let bar = UIView(frame: CGRect(x: 0, y: 700, width: 400, height: 100))
    container.addSubview(bar)
    w.addSubview(container)
    let plain = UIView(frame: CGRect(x: 0, y: 0, width: 50, height: 50))
    w.addSubview(plain)
    NativeTree.passThroughBudget = 64
    XCTAssertTrue(NativeTree.passesTouchesThrough(container))
    XCTAssertFalse(NativeTree.passesTouchesThrough(plain))       // does not override hit testing
    XCTAssertFalse(NativeTree.passesTouchesThrough(bar))
    container.tag = 12
    XCTAssertFalse(NativeTree.passesTouchesThrough(container))   // React views: pointerEvents from props
    container.tag = 0
    let snap = snapshot(w)
    XCTAssertTrue(String(data: try! JSONSerialization.data(withJSONObject: snap), encoding: .utf8)!.contains("\"passThrough\":true"))
  }

  func testFramesAreInWindowAndScreenCoordinates() {
    let w = window()
    let a = add(w, CGRect(x: 10, y: 20, width: 100, height: 100), tag: 2)
    _ = add(a, CGRect(x: 5, y: 5, width: 50, height: 50), tag: 3)
    let snap = snapshot(w, origin: CGPoint(x: 0, y: 40))
    XCTAssertEqual(rect(find(snap, tag: 3), "frame"), CGRect(x: 15, y: 25, width: 50, height: 50))
    XCTAssertEqual(rect(find(snap, tag: 3), "screenFrame"), CGRect(x: 15, y: 65, width: 50, height: 50))
    XCTAssertEqual(rect(find(snap, tag: 3), "screenVisibleRect"), CGRect(x: 15, y: 65, width: 50, height: 50))
    XCTAssertEqual((snap["screen"] as? [String: Any])?["scale"] as? CGFloat, 3)
  }

  func testClippingHiddenAndAlpha() {
    let w = window()
    let clipper = add(w, CGRect(x: 20, y: 20, width: 100, height: 60), tag: 2) { $0.clipsToBounds = true }
    _ = add(clipper, CGRect(x: 0, y: 0, width: 200, height: 40), tag: 3)
    let hidden = add(w, CGRect(x: 0, y: 100, width: 50, height: 50), tag: 4) { $0.isHidden = true }
    _ = add(hidden, CGRect(x: 0, y: 0, width: 10, height: 10), tag: 5)
    _ = add(w, CGRect(x: 0, y: 200, width: 50, height: 50), tag: 6) { $0.alpha = 0 }
    _ = add(w, CGRect(x: -500, y: 0, width: 50, height: 50), tag: 7)
    let snap = snapshot(w)
    XCTAssertEqual(rect(find(snap, tag: 3), "visibleRect"), CGRect(x: 20, y: 20, width: 100, height: 40))
    XCTAssertEqual(find(snap, tag: 2)?["clips"] as? Bool, true)
    XCTAssertNil(find(snap, tag: 5)?["visibleRect"], "children of hidden views are not visible")
    XCTAssertNil(find(snap, tag: 6)?["visibleRect"])
    XCTAssertNil(find(snap, tag: 7)?["visibleRect"])
    let visible = snapshot(w, visibleOnly: true)
    XCTAssertNotNil(find(visible, tag: 3))
    for tag in [4, 5, 6, 7] { XCTAssertNil(find(visible, tag: tag), "tag \(tag) pruned") }
  }

  func testScrollOffsetsAndScrollFlag() {
    let w = window()
    let scroll = UIScrollView(frame: CGRect(x: 0, y: 0, width: 400, height: 400))
    scroll.tag = 2
    scroll.contentSize = CGSize(width: 400, height: 2000)
    w.addSubview(scroll)
    let content = add(scroll, CGRect(x: 0, y: 0, width: 400, height: 2000), tag: 3)
    _ = add(content, CGRect(x: 10, y: 100, width: 50, height: 50), tag: 4)
    scroll.contentOffset = CGPoint(x: 0, y: 30)
    let snap = snapshot(w)
    XCTAssertEqual(find(snap, tag: 2)?["scroll"] as? Bool, true)
    XCTAssertEqual((find(snap, tag: 2)?["contentOffset"] as? [String: Any])?["y"] as? CGFloat, 30)
    XCTAssertEqual((find(snap, tag: 4)?["scrollOffset"] as? [String: Any])?["y"] as? CGFloat, 30)
    XCTAssertEqual(rect(find(snap, tag: 4), "frame")?.minY, 70)
    XCTAssertEqual((find(snap, tag: 2)?["contentSize"] as? [String: Any])?["h"] as? CGFloat, 2000)
  }

  func testScreenshotMatchesTheScreenSize() {
    let w = window(200, 300)
    _ = add(w, CGRect(x: 0, y: 0, width: 100, height: 100), tag: 2) { $0.backgroundColor = .red }
    let jpeg = Screenshot.capture(windows: [(w, .zero)], screenSize: w.bounds.size, options: Screenshot.Options(["scale": 2.0]))
    XCTAssertEqual(jpeg["format"] as? String, "jpeg")
    XCTAssertEqual(jpeg["pixelWidth"] as? Int, 400)
    XCTAssertEqual(jpeg["pixelHeight"] as? Int, 600)
    XCTAssertEqual(jpeg["w"] as? CGFloat, 200)
    let data = Data(base64Encoded: jpeg["image"] as? String ?? "")
    let image = data.flatMap(UIImage.init(data:))
    XCTAssertEqual(image.map { $0.size.width * $0.scale }, 400)
    let png = Screenshot.capture(windows: [(w, .zero)], screenSize: w.bounds.size, options: Screenshot.Options(["format": "png", "scale": 1.0]))
    XCTAssertEqual(png["format"] as? String, "png")
    XCTAssertTrue(JSONSerialization.isValidJSONObject(png))
  }

  func testScreenshotOptionsAndLimits() {
    let o = Screenshot.Options(["scale": 1e9, "quality": -3.0, "format": "png"])
    XCTAssertEqual(o.scale, 4)
    XCTAssertEqual(o.quality, 0.1)
    XCTAssertTrue(o.png)
    XCTAssertEqual(Screenshot.Options("nonsense").scale, 1)
    let w = window(10, 10)
    XCTAssertNotNil(Screenshot.capture(windows: [(w, .zero)], screenSize: CGSize(width: 0, height: 10), options: .init(nil))["error"])
    XCTAssertNotNil(Screenshot.capture(windows: [(w, .zero)], screenSize: CGSize(width: 5000, height: 10), options: .init(["scale": 4.0]))["error"])
    XCTAssertNotNil(Screenshot.capture(windows: [(w, .zero)], screenSize: CGSize(width: CGFloat.nan, height: 10), options: .init(nil))["error"])
  }

  private func fps(_ params: [String: Any]) -> [String: Any] {
    let reply = FpsMeter.shared.command(params)
    let json = try? JSONSerialization.jsonObject(with: Data(reply.utf8)) as? [String: Any]
    XCTAssertNotNil(json, reply)
    return json ?? [:]
  }

  func testFpsRecordsHardwareVsyncFrames() {
    UiTreeQueryFpsReset()
    let started = fps(["action": "start", "interval": 250])
    let id = (started["recording"] as? [String: Any])?["id"] as? String
    XCTAssertEqual(id, "fps-1")
    RunLoop.main.run(until: Date().addingTimeInterval(1.5))
    let live = fps(["action": "status"])
    XCTAssertGreaterThan(live["fps"] as? Double ?? 0, 10, "display link delivered frames")
    let maxFps = Double(UIScreen.main.maximumFramesPerSecond)
    XCTAssertEqual(live["refreshRate"] as? Double, maxFps)
    let stopped = fps(["action": "stop", "id": id ?? ""])
    let rec = stopped["recording"] as? [String: Any] ?? [:]
    XCTAssertEqual(rec["status"] as? String, "stopped")
    XCTAssertGreaterThan(rec["frames"] as? Double ?? 0, 15)
    XCTAssertLessThanOrEqual(rec["avgFps"] as? Double ?? 999, maxFps + 1)
    XCTAssertGreaterThanOrEqual((rec["samples"] as? [Any])?.count ?? 0, 4)
    XCTAssertNotNil(fps(["action": "read", "id": id ?? ""])["recording"])
    XCTAssertEqual(UiTreeQueryFpsNeedsFrames(), 0)
  }

  func testFpsOverlayToggleAndErrors() {
    UiTreeQueryFpsReset()
    XCTAssertEqual(fps(["action": "show"])["overlay"] as? Bool, true)
    XCTAssertEqual(fps(["action": "hide"])["overlay"] as? Bool, false)
    XCTAssertEqual(fps(["action": "stop"])["error"] as? String, "no running recording")
    XCTAssertNotNil(fps(["action": "nope", "weird": [1, 2]])["error"])
    XCTAssertNotNil(fps([:])["refreshRate"])
  }

  func testResponseFieldMergeKeepsJsonValid() {
    XCTAssertEqual(UiTreeQueryClient.withField("{\"a\":1}", "screenshot", "{\"w\":1}"), "{\"a\":1,\"screenshot\":{\"w\":1}}")
    XCTAssertEqual(UiTreeQueryClient.withField(" {} ", "screenshot", "2"), "{\"screenshot\":2}")
    XCTAssertEqual(UiTreeQueryClient.withField("not json", "screenshot", "2"), "not json")
  }

  func testTransformedViewsReportTheirBoundingBox() {
    let w = window()
    let v = add(w, CGRect(x: 30, y: 30, width: 60, height: 60), tag: 2)
    v.transform = CGAffineTransform(rotationAngle: .pi / 4)
    let snap = snapshot(w)
    XCTAssertEqual(rect(find(snap, tag: 2), "frame")?.width ?? 0, 84.85, accuracy: 0.05)
    XCTAssertEqual(find(snap, tag: 2)?["transformed"] as? Bool, true)
  }

  func testPaintOrderFollowsSubviewsAndZPosition() {
    let w = window()
    let a = add(w, CGRect(x: 0, y: 0, width: 100, height: 100), tag: 21) { $0.backgroundColor = .red }
    _ = add(a, CGRect(x: 10, y: 10, width: 20, height: 20), tag: 22)
    let b = add(w, CGRect(x: 50, y: 0, width: 100, height: 100), tag: 23) { $0.alpha = 0.5 }
    let snap = snapshot(w)
    let order = { (t: Int) in self.find(snap, tag: t)?["order"] as? Int ?? -1 }
    XCTAssertLessThan(order(21), order(22))  // a view draws before its subviews
    XCTAssertLessThan(order(22), order(23))  // later siblings draw on top
    XCTAssertEqual(find(snap, tag: 23)?["effectiveAlpha"] as? CGFloat, 0.5)
    a.layer.zPosition = 1  // zPosition lifts a sibling above later ones
    let lifted = snapshot(w)
    XCTAssertGreaterThan(find(lifted, tag: 21)?["order"] as? Int ?? -1, find(lifted, tag: 23)?["order"] as? Int ?? -1)
    XCTAssertEqual(find(lifted, tag: 21)?["z"] as? CGFloat, 1)
    _ = b
  }

  func testUIKitOwnIdentifiersAreNotTestIDs() {
    let w = window()
    _ = add(w, CGRect(x: 0, y: 0, width: 10, height: 10), tag: 11) { $0.accessibilityIdentifier = "com.apple.text.grabber.leading" }
    _ = add(w, CGRect(x: 0, y: 20, width: 10, height: 10), tag: 12) { $0.accessibilityIdentifier = "plain-view-id" }
    let snap = snapshot(w)
    XCTAssertNil(find(snap, tag: 11)?["testID"])
    XCTAssertEqual(find(snap, tag: 12)?["testID"] as? String, "plain-view-id")
  }

  func testIdentityFields() {
    let w = window()
    _ = add(w, CGRect(x: 0, y: 0, width: 10, height: 10), tag: 9) {
      $0.accessibilityIdentifier = "save"
      $0.accessibilityLabel = "Save"
      $0.backgroundColor = UIColor(red: 1, green: 0, blue: 0, alpha: 1)
      $0.layer.cornerRadius = 4
    }
    let node = find(snapshot(w), tag: 9)
    XCTAssertEqual(node?["testID"] as? String, "save")
    XCTAssertEqual(node?["label"] as? String, "Save")
    XCTAssertEqual(node?["backgroundColor"] as? String, "#FF0000FF")
    XCTAssertEqual(node?["cls"] as? String, "UIView")
  }

  func testTextMetricsMeasureInsideRNPadding() {
    let w = window()
    let p = FakeParagraph(frame: CGRect(x: 20, y: 20, width: 200, height: 86))
    p.tag = 2
    p.attributedText = NSAttributedString(string: "Padding shrinks the room so this longer sentence no longer fits in two lines",
                                          attributes: [.font: UIFont.systemFont(ofSize: 16)])
    let inner = FakeParagraphTextView(frame: p.bounds)
    inner.drawingFrame = p.bounds.insetBy(dx: 24, dy: 24)
    p.addSubview(inner)
    w.addSubview(p)
    let tm = find(snapshot(w), tag: 2)?["textMetrics"] as? [String: Any]
    XCTAssertEqual(rect(tm, "textFrame"), CGRect(x: 44, y: 44, width: 152, height: 38))
    XCTAssertEqual(tm?["truncated"] as? Bool, true)
    XCTAssertGreaterThan(tm?["lines"] as? Int ?? 0, 2)
    XCTAssertEqual(tm?["renderedLines"] as? Int, 2)
    XCTAssertGreaterThan((tm?["natural"] as? [String: Any])?["w"] as? CGFloat ?? 0, 200)
  }

  /// A fake paragraph carrying React Native's `_paragraphAttributes` ivar (same type encoding), so
  /// the reader and the layout are tested as on a real Fabric paragraph.
  static var textKey = 0
  static let rnParagraphClass: AnyClass = {
    let cls: AnyClass = objc_allocateClassPair(UIView.self, "FakeRNParagraphView", 0)!
    let enc = "{ParagraphAttributes=" + NativeTree.paragraphFields + "\"minimumFontScale\"d}"
    let added = enc.withCString { class_addIvar(cls, "_paragraphAttributes", 48, 3, $0) }
    precondition(added, "class_addIvar failed")
    // attributedText, as RCTParagraphComponentView exposes it.
    let getter: @convention(block) (AnyObject) -> AnyObject? = { obj in objc_getAssociatedObject(obj, &NativeTreeTests.textKey) as AnyObject? }
    class_addMethod(cls, NSSelectorFromString("attributedText"), imp_implementationWithBlock(getter), "@@:")
    objc_registerClassPair(cls)
    return cls
  }()

  private func rnParagraph(_ text: String, frame: CGRect, maxLines: Int32, mode: Int32 = 2, adjusts: Bool = false, fontSize: CGFloat = 16) -> UIView {
    let p = (Self.rnParagraphClass as! UIView.Type).init(frame: frame)
    objc_setAssociatedObject(p, &Self.textKey, NSAttributedString(string: text, attributes: [.font: UIFont.systemFont(ofSize: fontSize)]), .OBJC_ASSOCIATION_RETAIN)
    let ivar = class_getInstanceVariable(type(of: p), "_paragraphAttributes")!
    let ptr = UnsafeMutableRawPointer(Unmanaged.passUnretained(p).toOpaque()).advanced(by: ivar_getOffset(ivar))
    ptr.storeBytes(of: maxLines, as: Int32.self)
    ptr.storeBytes(of: mode, toByteOffset: 4, as: Int32.self)
    ptr.storeBytes(of: adjusts, toByteOffset: 12, as: Bool.self)
    ptr.storeBytes(of: CGFloat.nan, toByteOffset: 24, as: CGFloat.self)
    ptr.storeBytes(of: CGFloat.nan, toByteOffset: 32, as: CGFloat.self)
    let inner = FakeParagraphTextView(frame: p.bounds)
    inner.drawingFrame = p.bounds
    p.addSubview(inner)
    return p
  }

  func testTruncationComesFromReactNativesLayout() {
    let w = window()
    let long = "A long title that needs two lines here"
    // numberOfLines 1 stretched to 48 pt by its row: one line with an ellipsis, not "wraps".
    let one = rnParagraph(long, frame: CGRect(x: 0, y: 0, width: 200, height: 48), maxLines: 1)
    one.tag = 2
    // No line limit, same box: two lines fit.
    let free = rnParagraph(long, frame: CGRect(x: 0, y: 60, width: 200, height: 48), maxLines: 0)
    free.tag = 3
    // No line limit, a 20 pt box, three lines of text: clipped, no ellipsis.
    let clipped = rnParagraph(long + " and then some more words to fill a third line", frame: CGRect(x: 0, y: 120, width: 200, height: 20), maxLines: 0)
    clipped.tag = 4
    // ellipsizeMode clip with one line: cut, no ellipsis.
    let clipMode = rnParagraph(long, frame: CGRect(x: 0, y: 160, width: 120, height: 22), maxLines: 1, mode: 0)
    clipMode.tag = 5
    // One short line in a box shorter than the line (a pinned height with padding): drawn, cut at the bottom.
    let low = rnParagraph("Title", frame: CGRect(x: 0, y: 200, width: 200, height: 12), maxLines: 0)
    low.tag = 6
    // ellipsizeMode head and middle with one line: an ellipsis too (TextKit reports only tail ones).
    let head = rnParagraph(long, frame: CGRect(x: 0, y: 240, width: 120, height: 22), maxLines: 1, mode: 1)
    head.tag = 7
    let middle = rnParagraph(long, frame: CGRect(x: 0, y: 270, width: 120, height: 22), maxLines: 1, mode: 3)
    middle.tag = 8
    for v in [one, free, clipped, clipMode, low, head, middle] { w.addSubview(v) }
    let snap = snapshot(w)
    let tm = { (tag: Int) in self.find(snap, tag: tag)?["textMetrics"] as? [String: Any] }
    XCTAssertEqual(NativeTree.paragraphAttributes(one)?.maxLines, 1)
    XCTAssertEqual(tm(2)?["truncated"] as? Bool, true)
    XCTAssertEqual(tm(2)?["ellipsized"] as? Bool, true)
    XCTAssertEqual(tm(2)?["renderedLines"] as? Int, 1)
    XCTAssertEqual(tm(3)?["truncated"] as? Bool, false)
    XCTAssertEqual(tm(3)?["renderedLines"] as? Int, 2)
    XCTAssertEqual(tm(4)?["truncated"] as? Bool, true, "\(String(describing: tm(4)))")
    XCTAssertEqual(tm(4)?["ellipsized"] as? Bool, false)
    XCTAssertEqual(tm(5)?["truncated"] as? Bool, true, "\(String(describing: tm(5)))")
    XCTAssertEqual(tm(5)?["ellipsized"] as? Bool, false)
    XCTAssertEqual(tm(6)?["truncated"] as? Bool, true, "\(String(describing: tm(6)))")
    XCTAssertEqual(tm(6)?["ellipsized"] as? Bool, false)
    XCTAssertEqual(tm(7)?["ellipsized"] as? Bool, true, "\(String(describing: tm(7)))")
    XCTAssertEqual(tm(8)?["ellipsized"] as? Bool, true, "\(String(describing: tm(8)))")
    XCTAssertEqual(tm(7)?["truncated"] as? Bool, true)
    XCTAssertNil(NativeTree.paragraphAttributes(UIView()))
  }

  func testAdjustsFontSizeToFitIsMeasuredAtTheShrunkSize() {
    // finance-sample's tx-fit: numberOfLines 1, adjustsFontSizeToFit, fontSize 30 in a 120 pt box.
    // React Native draws it on one line at about 13 pt: it fits, it does not wrap.
    let w = window()
    let fit = rnParagraph("Shrinks to fit the box", frame: CGRect(x: 0, y: 0, width: 120, height: 15), maxLines: 1, adjusts: true, fontSize: 30)
    fit.tag = 2
    w.addSubview(fit)
    let tm = find(snapshot(w), tag: 2)?["textMetrics"] as? [String: Any]
    let scale = tm?["fontScale"] as? Double ?? 1
    XCTAssertLessThan(scale, 0.6, "\(String(describing: tm))")
    XCTAssertEqual(tm?["lines"] as? Int, 1)
    XCTAssertLessThanOrEqual((tm?["natural"] as? [String: Any])?["w"] as? CGFloat ?? 999, 121)
    let size = Styles.text(fit)?["fontSize"] as? CGFloat ?? 30
    XCTAssertEqual(size, CGFloat(30 * scale), accuracy: 0.05)
  }

  func testLayersMeasuresOnlyTheTextUnderItsPoint() {
    // layers reads no text metrics (speed), except for the text under its point: a finger on a run of
    // nested Text needs the paragraph's runs to find the run.
    let w = window()
    let here = rnParagraph("Read the terms and the link", frame: CGRect(x: 0, y: 0, width: 300, height: 40), maxLines: 0)
    here.tag = 2
    let there = rnParagraph("Another paragraph", frame: CGRect(x: 0, y: 100, width: 300, height: 40), maxLines: 0)
    there.tag = 3
    w.addSubview(here)
    w.addSubview(there)
    NativeTree.withText = false
    NativeTree.textAt = CGPoint(x: 20, y: 20)
    defer { NativeTree.withText = true; NativeTree.textAt = nil }
    let snap = snapshot(w)
    XCTAssertNotNil(find(snap, tag: 2)?["textMetrics"])
    XCTAssertNil(find(snap, tag: 3)?["textMetrics"])
  }

  func testABackgroundIsNotTakenFromAHiddenSubviewLayer() {
    // A bottom sheet's host keeps its scrim view (the scrim color) at alpha 0 while closed: the host's
    // background is still clear. React Native's own background sublayer (a plain CALayer) is read.
    let host = UIView(frame: CGRect(x: 0, y: 0, width: 390, height: 844))
    host.backgroundColor = .clear
    let scrim = UIView(frame: host.bounds)
    scrim.backgroundColor = UIColor(red: 17 / 255, green: 17 / 255, blue: 19 / 255, alpha: 0.35)
    scrim.alpha = 0
    host.addSubview(scrim)
    XCTAssertEqual(Styles.rendered(host, effectiveOpacity: 1)["backgroundColor"] as? String, "#00000000")
    let rn = UIView(frame: CGRect(x: 0, y: 0, width: 100, height: 40))
    let bg = CALayer()
    bg.frame = rn.bounds
    bg.backgroundColor = UIColor.red.cgColor
    rn.layer.addSublayer(bg)
    XCTAssertEqual(Styles.rendered(rn, effectiveOpacity: 1)["backgroundColor"] as? String, "#FF0000FF")
  }

  func testTextMetricsForPlainLabels() {
    let w = window()
    let fits = UILabel(frame: CGRect(x: 0, y: 0, width: 300, height: 30))
    fits.tag = 2
    fits.text = "Short"
    let cut = UILabel(frame: CGRect(x: 0, y: 40, width: 60, height: 20))
    cut.tag = 3
    cut.text = "A label that is much too long for its box"
    w.addSubview(fits)
    w.addSubview(cut)
    let snap = snapshot(w)
    XCTAssertEqual((find(snap, tag: 2)?["textMetrics"] as? [String: Any])?["truncated"] as? Bool, false)
    XCTAssertEqual((find(snap, tag: 3)?["textMetrics"] as? [String: Any])?["truncated"] as? Bool, true)
    XCTAssertNil(find(snap, tag: 2)?["childrenOmitted"])
  }

  func testDeepHierarchiesAreCappedAndStillParse() {
    let w = window()
    var parent: UIView = w
    for i in 0..<1000 {
      parent = add(parent, CGRect(x: 0, y: 0, width: 10, height: 10), tag: 10 + i)
    }
    let snap = snapshot(w)
    let core = throughCore(snap)
    XCTAssertNotNil(core?["joined"])
    XCTAssertNotNil(find(snap, tag: 10 + NativeTree.maxDepth - 1)?["childrenOmitted"])
  }

  func testHelloIdentifiesTheInstall() {
    let hello = UiTreeQueryClient.shared.helloMessage()
    XCTAssertEqual(hello["type"] as? String, "hello")
    XCTAssertEqual(hello["platform"] as? String, "ios")
    XCTAssertEqual(hello["units"] as? String, "pt")
    for key in ["bundleId", "deviceId", "sessionId", "os", "model", "deviceName"] {
      XCTAssertFalse((hello[key] as? String ?? "").isEmpty, key)
    }
    XCTAssertTrue(JSONSerialization.isValidJSONObject(hello))
    XCTAssertEqual(hello["sessionId"] as? String, UiTreeQueryClient.shared.helloMessage()["sessionId"] as? String)
  }

  func testNonFiniteGeometryNeverBreaksTheSnapshot() {
    let w = window()
    let v = add(w, CGRect(x: 0, y: 0, width: 10, height: 10), tag: 2)
    v.layer.transform = CATransform3DMakeScale(.nan, .infinity, 1)
    _ = add(v, CGRect(x: 1, y: 1, width: 5, height: 5), tag: 3)
    _ = add(w, CGRect(x: CGFloat.greatestFiniteMagnitude, y: -1e300, width: 1e300, height: 1e300), tag: 4)
    XCTAssertNotNil(throughCore(snapshot(w)))
  }

  /// Fuzz: random UIKit hierarchies with hostile geometry must always snapshot to valid JSON that
  /// the C++ core accepts. Iterations scale with the FUZZ environment variable.
  func testTextFieldStateAndKeyboard() {
    let w = window()
    let field = UITextField(frame: CGRect(x: 10, y: 10, width: 200, height: 40))
    field.tag = 5
    field.text = "hello"
    field.placeholder = "Name"
    let secret = UITextField(frame: CGRect(x: 10, y: 60, width: 200, height: 40))
    secret.tag = 6
    secret.isSecureTextEntry = true
    secret.text = "hunter2"
    let area = UITextView(frame: CGRect(x: 10, y: 110, width: 200, height: 80))
    area.tag = 7
    area.text = "line one\nline two"
    let label = UITextView(frame: CGRect(x: 10, y: 200, width: 200, height: 40))
    label.tag = 8
    label.isEditable = false
    [field, secret, area, label].forEach { w.addSubview($0) }

    let s = snapshot(w)
    let input = find(s, tag: 5)?["input"] as? [String: Any]
    XCTAssertEqual(input?["text"] as? String, "hello")
    XCTAssertEqual(input?["length"] as? Int, 5)
    XCTAssertEqual(input?["placeholder"] as? String, "Name")
    XCTAssertEqual(input?["multiline"] as? Bool, false)
    let secure = find(s, tag: 6)?["input"] as? [String: Any]
    XCTAssertEqual(secure?["secure"] as? Bool, true)
    XCTAssertEqual(secure?["length"] as? Int, 7)
    XCTAssertNil(secure?["text"], "secure text is never reported")
    XCTAssertEqual((find(s, tag: 7)?["input"] as? [String: Any])?["multiline"] as? Bool, true)
    XCTAssertNil(find(s, tag: 8)?["input"], "read-only text views are not inputs")
    XCTAssertNotNil(try? JSONSerialization.data(withJSONObject: s))

    let screen = CGRect(x: 0, y: 0, width: 400, height: 800)
    TextInputs.update(CGRect(x: 0, y: 500, width: 400, height: 300), screen: screen)
    XCTAssertEqual(TextInputs.keyboard?["y"] as? CGFloat, 500)
    TextInputs.update(CGRect(x: 0, y: 700, width: 400, height: 300), screen: screen)
    XCTAssertEqual(TextInputs.keyboard?["h"] as? CGFloat, 100, "only the on-screen part counts")
    TextInputs.update(CGRect(x: 0, y: 5000, width: 400, height: 300), screen: screen)
    XCTAssertNil(TextInputs.keyboard, "a keyboard moved off screen covers nothing")
    TextInputs.update(CGRect(x: CGFloat.nan, y: 0, width: 1, height: 1), screen: screen)
    XCTAssertNil(TextInputs.keyboard)
    XCTAssertTrue(snapshot(w)["keyboard"] is NSNull)
  }

  func testTextInputCommandsValidate() {
    XCTAssertEqual(TextInputs.command("type", [:])["ok"] as? Bool, false)
    XCTAssertEqual(TextInputs.command("focus", ["testID": "no-such-view-\(UUID().uuidString)"])["ok"] as? Bool, false)
    XCTAssertEqual(TextInputs.command("blur", [:])["ok"] as? Bool, true)
  }

  func testRenderedStylesFromLayersAndText() {
    let v = UIView(frame: CGRect(x: 0, y: 0, width: 100, height: 40))
    v.backgroundColor = UIColor(red: 59 / 255, green: 91 / 255, blue: 253 / 255, alpha: 1)
    v.layer.borderWidth = 2
    v.layer.borderColor = UIColor.black.cgColor
    v.layer.cornerRadius = 12
    v.layer.maskedCorners = [.layerMinXMinYCorner, .layerMaxXMinYCorner]
    v.layer.shadowOpacity = 0.25
    v.layer.shadowRadius = 6
    v.layer.shadowOffset = CGSize(width: 0, height: 3)
    v.alpha = 0.9
    v.layer.compositingFilter = "colorDodgeBlendMode"
    let s = Styles.rendered(v, effectiveOpacity: 0.45)
    XCTAssertEqual(s["backgroundColor"] as? String, "#3B5BFDFF")
    XCTAssertEqual(s["opacity"] as? CGFloat, 0.9)
    XCTAssertEqual(s["effectiveOpacity"] as? CGFloat, 0.45)
    XCTAssertEqual((s["borderWidths"] as? [String: CGFloat])?["left"], 2)
    XCTAssertEqual((s["borderColors"] as? [String: String])?["top"], "#000000FF")
    XCTAssertEqual((s["radii"] as? [String: CGFloat])?["topLeft"], 12)
    XCTAssertEqual((s["radii"] as? [String: CGFloat])?["bottomLeft"], 0, "only masked corners are rounded")
    XCTAssertEqual((s["shadow"] as? [String: Any])?["radius"] as? CGFloat, 6)
    XCTAssertEqual(s["blendMode"] as? String, "color-dodge")

    let label = UILabel()
    label.attributedText = NSAttributedString(string: "Hi", attributes: [
      .font: UIFont.systemFont(ofSize: 17, weight: .semibold), .foregroundColor: UIColor.white, .kern: 0.5,
      .paragraphStyle: { let p = NSMutableParagraphStyle(); p.minimumLineHeight = 22; p.maximumLineHeight = 22; p.alignment = .center; return p }(),
    ])
    let t = Styles.text(label)
    XCTAssertEqual(t?["fontSize"] as? CGFloat, 17)
    XCTAssertEqual(t?["fontWeight"] as? Int, 600)
    XCTAssertEqual(t?["color"] as? String, "#FFFFFFFF")
    XCTAssertEqual(t?["letterSpacing"] as? CGFloat, 0.5)
    XCTAssertEqual(t?["lineHeight"] as? CGFloat, 22)
    XCTAssertEqual(t?["align"] as? String, "center")
    XCTAssertEqual(Styles.cssBlendMode("multiplyBlendMode"), "multiply")
    XCTAssertEqual(Styles.blurStyle("<UIBlurEffect: style=UIBlurEffectStyleSystemMaterialDark>"), "systemmaterial")
  }

  func testBorderImageAndMaskedRadiiAreReadBack() {
    // A 40x40 @2x border image like React Native's: 3 pt red top edge, 1 pt blue elsewhere, clear middle.
    let size = CGSize(width: 40, height: 40)
    let format = UIGraphicsImageRendererFormat()
    format.scale = 2
    let image = UIGraphicsImageRenderer(size: size, format: format).image { ctx in
      UIColor.blue.setFill()
      ctx.fill(CGRect(origin: .zero, size: size))
      UIColor.clear.setFill()
      ctx.cgContext.clear(CGRect(x: 1, y: 3, width: 38, height: 36))
      UIColor.red.setFill()
      ctx.fill(CGRect(x: 0, y: 0, width: 40, height: 3))
    }
    let layer = CALayer()
    layer.frame = CGRect(origin: .zero, size: size)
    layer.contents = image.cgImage
    layer.contentsScale = 2
    let b = Styles.borderFromImageLayer(layer)
    XCTAssertEqual(b?.widths["top"], 3)
    XCTAssertEqual(b?.widths["left"], 1)
    XCTAssertEqual(b?.colors["top"], "#FF0000FF")
    XCTAssertEqual(b?.colors["bottom"], "#0000FFFF")

    let shaped = CALayer()
    shaped.frame = CGRect(x: 0, y: 0, width: 200, height: 100)
    let mask = CAShapeLayer()
    mask.path = UIBezierPath(roundedRect: shaped.bounds, byRoundingCorners: [.topLeft, .bottomRight], cornerRadii: CGSize(width: 20, height: 20)).cgPath
    shaped.mask = mask
    let r = Styles.radii(of: shaped)
    XCTAssertEqual(r?["topLeft"] ?? 0, 20, accuracy: 0.6)
    XCTAssertEqual(r?["bottomRight"] ?? 0, 20, accuracy: 0.6)
    XCTAssertEqual(r?["topRight"] ?? 99, 0, accuracy: 0.6)
  }

  func testGestureHandlerHitSlopEncodingIsParsedByName() {
    XCTAssertEqual(Rngh.hitSlopFields("{RNGHHitSlop=\"top\"d\"left\"d\"bottom\"d\"right\"d\"width\"d\"height\"d}"), ["top", "left", "bottom", "right", "width", "height"])
    XCTAssertEqual(Rngh.hitSlopFields("{RNGHHitSlop=\"left\"d\"top\"d\"right\"d\"bottom\"d\"width\"d\"height\"d}"), ["left", "top", "right", "bottom", "width", "height"])
    XCTAssertEqual(Rngh.hitSlopFields("{RNGHHitSlop=dddddd}"), ["top", "left", "bottom", "right", "width", "height"])
    XCTAssertNil(Rngh.hitSlopFields("{RNGHHitSlop=ffffff}"))
    XCTAssertNil(Rngh.hitSlopFields("{Other=dddddd}"))
    XCTAssertNil(Rngh.hitSlopFields("{RNGHHitSlop=\"top\"d}"))
  }

  func testFuzzRandomHierarchies() {
    let iterations = (ProcessInfo.processInfo.environment["FUZZ"] ?? "").isEmpty ? 150 : 3000
    let seed = UInt64(ProcessInfo.processInfo.environment["FUZZ_SEED"] ?? "") ?? UInt64(Date().timeIntervalSince1970)
    var rng = SplitMix64(state: seed)
    // UIKit itself rejects non-finite frames and offsets (CALayerInvalidGeometry), so those get finite
    // extremes; transforms, which UIKit accepts as-is, also get NaN and infinity.
    let finiteValues: [CGFloat] = [0, 1, -1, 0.5, 44, 400, -400, 1e6, -1e9, 1e300, -1e300, .greatestFiniteMagnitude]
    let anyValues = finiteValues + [.nan, .infinity, -.infinity]
    func pick(_ rng: inout SplitMix64) -> CGFloat {
      Bool.random(using: &rng) ? CGFloat.random(in: -500...1500, using: &rng) : finiteValues.randomElement(using: &rng)!
    }
    func pickAny(_ rng: inout SplitMix64) -> CGFloat {
      Bool.random(using: &rng) ? CGFloat.random(in: -2...2, using: &rng) : anyValues.randomElement(using: &rng)!
    }
    for i in 0..<iterations {
      let w = window(CGFloat.random(in: 1...1200, using: &rng), CGFloat.random(in: 1...2400, using: &rng))
      var views: [UIView] = [w]
      for tag in 1...Int.random(in: 1...40, using: &rng) {
        let kind = Int.random(in: 0..<5, using: &rng)
        let v: UIView
        switch kind {
        case 0:
          let s = UIScrollView()
          s.contentSize = CGSize(width: abs(pick(&rng)), height: 3000)
          v = s
        case 1:
          let l = UILabel()
          l.text = String(repeating: "word ", count: Int.random(in: 0...40, using: &rng))
          l.numberOfLines = Int.random(in: 0...3, using: &rng)
          v = l
        case 2:
          let p = FakeParagraph()
          p.attributedText = NSAttributedString(string: String(repeating: "x", count: Int.random(in: 0...200, using: &rng)))
          let inner = FakeParagraphTextView()
          inner.drawingFrame = CGRect(x: pickAny(&rng), y: pickAny(&rng), width: pickAny(&rng), height: pickAny(&rng))
          p.addSubview(inner)
          v = p
        default:
          v = UIView()
        }
        v.frame = CGRect(x: pick(&rng), y: pick(&rng), width: pick(&rng), height: pick(&rng))
        v.tag = tag
        v.isHidden = Int.random(in: 0..<6, using: &rng) == 0
        v.alpha = [1, 1, 0.5, 0, -1, 2].randomElement(using: &rng)!
        v.clipsToBounds = Bool.random(using: &rng)
        if Int.random(in: 0..<5, using: &rng) == 0 {
          v.layer.transform = CATransform3DMakeAffineTransform(
            CGAffineTransform(a: pickAny(&rng), b: pickAny(&rng), c: pickAny(&rng), d: pickAny(&rng), tx: pickAny(&rng), ty: pickAny(&rng)))
        }
        if let s = v as? UIScrollView { s.contentOffset = CGPoint(x: pick(&rng), y: pick(&rng)) }
        views.randomElement(using: &rng)!.addSubview(v)
        views.append(v)
      }
      let snap = snapshot(w, origin: CGPoint(x: pick(&rng), y: pick(&rng)), visibleOnly: Bool.random(using: &rng))
      if throughCore(snap) == nil {
        XCTFail("iteration \(i) failed; rerun with FUZZ_SEED=\(seed)")
        return
      }
    }
  }
}
