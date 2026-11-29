import ObjectiveC
import UIKit

/// What react-native-gesture-handler (and native controls) attach to a view: React Native's touch
/// model does not see them. RNGH handlers are the delegates of their recognizers (RNGestureHandler)
/// or, for buttons, targets of the button control. Each entry: kind (tap, pan, longPress, fling,
/// pinch, rotation, manual, native, button, control), tag, enabled, continuous, taps, pointers.
enum Rngh {
  static let base: AnyClass? = NSClassFromString("RNGestureHandler")
  static let button: AnyClass? = NSClassFromString("RNGestureHandlerButton")

  static func kind(_ o: NSObject) -> String {
    let c = NSStringFromClass(type(of: o))
    for (k, v) in [("Tap", "tap"), ("Pan", "pan"), ("LongPress", "longPress"), ("Fling", "fling"), ("Pinch", "pinch"),
                   ("Rotation", "rotation"), ("Manual", "manual"), ("NativeView", "native"), ("Hover", "hover")] where c.contains(k) {
      return v
    }
    return "other"
  }

  private static func value(_ o: NSObject, _ key: String) -> Any? {
    o.responds(to: NSSelectorFromString(key)) ? o.value(forKey: key) : nil
  }

  /// Where a handler takes touches, relative to its view (pt): left, top, right, bottom widen it
  /// (negative shrinks it), width / height fix its size. RNGestureHandler keeps it in a C struct
  /// ivar `_hitSlop` of CGFloats (NaN when unset), read only when its type encoding is that struct.
  static func hitSlop(_ h: NSObject) -> [String: Any]? {
    guard let ivar = class_getInstanceVariable(type(of: h), "_hitSlop"), let enc = ivar_getTypeEncoding(ivar),
          let names = hitSlopFields(String(cString: enc)) else { return nil }
    let v = Unmanaged.passUnretained(h).toOpaque().advanced(by: ivar_getOffset(ivar)).assumingMemoryBound(to: Double.self)
    var out: [String: Any] = [:]
    for (i, k) in names.enumerated() where v[i].isFinite { out[k] = v[i] }
    return out.isEmpty ? nil : out
  }

  /// The struct's field names in memory order, from an ivar encoding such as
  /// {RNGHHitSlop="top"d"left"d"bottom"d"right"d"width"d"height"d} (the runtime keeps the names, unlike
  /// @encode). nil unless it is RNGHHitSlop with exactly the six expected doubles.
  static func hitSlopFields(_ enc: String) -> [String]? {
    guard enc.hasPrefix("{RNGHHitSlop="), enc.hasSuffix("}") else { return nil }
    let body = enc.dropFirst("{RNGHHitSlop=".count).dropLast()
    var names: [String] = []
    var rest = Substring(body)
    while !rest.isEmpty {
      var name = "\(names.count)"
      if rest.first == "\"" {
        rest = rest.dropFirst()
        guard let q = rest.firstIndex(of: "\"") else { return nil }
        name = String(rest[..<q])
        rest = rest[rest.index(after: q)...]
      }
      guard rest.first == "d" else { return nil }
      rest = rest.dropFirst()
      names.append(name)
    }
    let expected: Set<String> = ["top", "left", "bottom", "right", "width", "height"]
    if names.count != 6 { return nil }
    // Unnamed (plain @encode): RNGestureHandler.mm's order.
    if names.allSatisfy({ Int($0) != nil }) { return ["top", "left", "bottom", "right", "width", "height"] }
    return Set(names) == expected ? names : nil
  }

  static func entry(_ h: NSObject, _ r: UIGestureRecognizer?) -> [String: Any] {
    var e: [String: Any] = [
      "kind": kind(h),
      "tag": (value(h, "tag") as? NSNumber)?.intValue ?? 0,
      "enabled": (value(h, "enabled") as? Bool) ?? true,
      "continuous": (value(h, "isContinuous") as? Bool) ?? false,
    ]
    // A pan's activation: it starts only past activeOffset and fails past failOffset (pt from the
    // touch-down point; unset ones are NaN). What decides whether it or a scroll view / the back
    // swipe gets a drag.
    if let r, e["kind"] as? String == "pan" {
      var offsets: [String: Any] = [:]
      for k in ["activeOffsetXStart", "activeOffsetXEnd", "activeOffsetYStart", "activeOffsetYEnd",
                "failOffsetXStart", "failOffsetXEnd", "failOffsetYStart", "failOffsetYEnd"] where r.responds(to: NSSelectorFromString(k)) {
        if let n = r.value(forKey: k) as? NSNumber, n.doubleValue.isFinite { offsets[k] = n.doubleValue }
      }
      if !offsets.isEmpty { e["offsets"] = offsets }
    }
    if let hs = hitSlop(h) { e["hitSlop"] = hs }
    if let r, r.responds(to: NSSelectorFromString("numberOfTaps")) {
      e["taps"] = (r.value(forKey: "numberOfTaps") as? NSNumber)?.intValue ?? 1
      if r.responds(to: NSSelectorFromString("minPointers")) { e["pointers"] = (r.value(forKey: "minPointers") as? NSNumber)?.intValue ?? 1 }
    }
    return e
  }

  static func gestures(_ v: UIView) -> [[String: Any]]? {
    var out: [[String: Any]] = []
    if let base {
      for r in v.gestureRecognizers ?? [] where r.isEnabled {
        guard let h = r.delegate as? NSObject, h.isKind(of: base) else { continue }
        let e = entry(h, r)
        if e["kind"] as? String == "hover" { continue }
        out.append(e)
      }
      if let b = button, v.isKind(of: b), let c = v as? UIControl,
         let h = c.allTargets.first(where: { ($0 as NSObject).isKind(of: base) }) as? NSObject {
        var e = entry(h, nil)
        e["kind"] = "button"
        e["continuous"] = false
        let userEnabled = v.responds(to: NSSelectorFromString("userEnabled")) ? (v.value(forKey: "userEnabled") as? Bool ?? true) : true
        e["enabled"] = userEnabled && c.isEnabled && ((e["enabled"] as? Bool) ?? true)
        out.append(e)
      }
    }
    // A native control React Native does not model itself (not RN's own views, not RNGH's button).
    if out.isEmpty, let c = v as? UIControl, c.isEnabled, !(c is UITextField) {
      let cls = NSStringFromClass(type(of: v))
      if !cls.hasPrefix("RCT") && !cls.hasPrefix("RNGestureHandler") && !cls.hasPrefix("_") {
        out.append(["kind": "control", "tag": 0, "enabled": true, "continuous": c is UISlider, "class": cls])
      }
    }
    return out.isEmpty ? nil : out
  }
}
