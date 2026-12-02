import ObjectiveC
import UIKit

/// Styles as rendered: read from the view's layer and from the attributed text UIKit draws, not from
/// what React declared. Same schema on both platforms (see android/.../Styles.kt):
///   backgroundColor, opacity, effectiveOpacity, borderWidths{top,right,bottom,left},
///   borderColors{...}, radii{topLeft,topRight,bottomRight,bottomLeft}, borderLayer, maskedShape,
///   shadow{color,opacity,radius,offsetX,offsetY}, gradient{colors,locations,start,end}, text{...}.
/// Colors are #RRGGBBAA in sRGB.
enum Styles {
  private static let attributedTextSelector = NSSelectorFromString("attributedText")

  /// Rounded to 0.01, like the Android reader: layer values are Float and would show 0.8999999761.
  static func r2(_ v: CGFloat) -> CGFloat { v.isFinite ? (v * 100).rounded() / 100 : 0 }

  static func rendered(_ v: UIView, effectiveOpacity: CGFloat, window: UIWindow? = nil, origin: CGPoint = .zero) -> [String: Any] {
    var out: [String: Any] = [:]
    let layer = v.layer
    if let bg = layer.backgroundColor ?? v.backgroundColor?.cgColor { out["backgroundColor"] = hex(bg) }
    // Only non-default values, to keep the snapshot small.
    if v.alpha < 1 { out["opacity"] = r2(v.alpha) }
    if effectiveOpacity < 1 { out["effectiveOpacity"] = r2(effectiveOpacity) }

    let bw = r2(layer.borderWidth)
    if bw > 0 {
      out["borderWidths"] = ["top": bw, "right": bw, "bottom": bw, "left": bw]
      if let c = layer.borderColor {
        let h = hex(c)
        out["borderColors"] = ["top": h, "right": h, "bottom": h, "left": h]
      }
    }
    let r = r2(layer.cornerRadius)
    if r > 0 {
      let m = layer.maskedCorners
      out["radii"] = ["topLeft": m.contains(.layerMinXMinYCorner) ? r : 0, "topRight": m.contains(.layerMaxXMinYCorner) ? r : 0,
                      "bottomRight": m.contains(.layerMaxXMaxYCorner) ? r : 0, "bottomLeft": m.contains(.layerMinXMaxYCorner) ? r : 0]
      if #available(iOS 13.0, *) { out["cornerCurve"] = layer.cornerCurve == .continuous ? "continuous" : "circular" }
    }
    // React Native draws borders into an image layer and the background into a shaped sublayer when
    // borders are visible and the view does not clip (or radii / borders are not uniform). Both are
    // read back: the background layer's radius or mask path, and the border image's edge pixels.
    if layer.mask != nil { out["maskedShape"] = true }
    let subs = layer.sublayers ?? []
    // Text views draw their glyphs into a same-size content sublayer; that is not a border image.
    let drawsText = v.responds(to: attributedTextSelector) || v is UILabel || v is UITextField || v is UITextView
    if bw == 0, !drawsText, let image = subs.first(where: { $0.contents != nil && $0.frame.size == layer.bounds.size && !($0 is CAGradientLayer) }) {
      out["borderLayer"] = true
      if let b = borderFromImageLayer(image) {
        out["borderWidths"] = b.widths
        out["borderColors"] = b.colors
      }
    }
    // React Native's own background layer: a plain, shown CALayer. Not a subview's layer (a library's
    // scrim view kept at alpha 0 while closed) nor one hidden or faded out.
    if r == 0, let bgLayer = subs.first(where: { $0.contents == nil && $0.backgroundColor != nil && !($0 is CAGradientLayer) && $0.frame.size == layer.bounds.size &&
                                                  !($0.delegate is UIView) && !$0.isHidden && $0.opacity >= 0.01 }) {
      if let c = bgLayer.backgroundColor { out["backgroundColor"] = hex(c) }
      if let radii = radii(of: bgLayer) { out["radii"] = radii }
    }
    if layer.shadowOpacity > 0, let sc = layer.shadowColor {
      out["shadow"] = ["color": hex(sc), "opacity": r2(CGFloat(layer.shadowOpacity)), "radius": r2(layer.shadowRadius),
                       "offsetX": r2(layer.shadowOffset.width), "offsetY": r2(layer.shadowOffset.height)]
    }
    if let g = (layer as? CAGradientLayer) ?? layer.sublayers?.compactMap({ $0 as? CAGradientLayer }).first, let colors = g.colors, !colors.isEmpty {
      out["gradient"] = [
        "colors": colors.prefix(16).map { hex($0 as! CGColor) },
        "locations": (g.locations ?? []).prefix(16).map { r2(CGFloat(truncating: $0)) },
        "start": ["x": r2(g.startPoint.x), "y": r2(g.startPoint.y)],
        "end": ["x": r2(g.endPoint.x), "y": r2(g.endPoint.y)],
      ]
    }
    if let fx = effect(v) { out["effect"] = fx }
    // React Native applies mixBlendMode as the layer's compositing filter.
    if let f = layer.compositingFilter as? String, !f.isEmpty { out["blendMode"] = cssBlendMode(f) }
    if let filters = layer.filters, !filters.isEmpty { out["filters"] = filters.prefix(8).map { String(String(describing: $0).prefix(120)) } }
    if let t = text(v) { out["text"] = t }
    if let s = svg(v, window: window, origin: origin) { out["svg"] = s }
    return out
  }

  /// react-native-svg element as drawn: brushes, stroke width, opacities and the drawn bounds on screen.
  /// Properties are read only after checking the object responds to them (KVC on a missing key raises
  /// an Objective-C exception Swift cannot catch).
  static func svg(_ v: UIView, window: UIWindow?, origin: CGPoint) -> [String: Any]? {
    let cls = String(describing: type(of: v))
    guard cls.hasPrefix("RNSVG") else { return nil }
    let o = v as NSObject
    let has = { (k: String) in o.responds(to: NSSelectorFromString(k)) }
    var out: [String: Any] = ["element": cls]
    if has("fill") { out["fill"] = brush(o.value(forKey: "fill")) ?? NSNull() }
    if has("stroke") { out["stroke"] = brush(o.value(forKey: "stroke")) ?? NSNull() }
    for k in ["fillOpacity", "strokeOpacity", "opacity"] where has(k) {
      if let n = o.value(forKey: k) as? NSNumber { out[k] = r2(CGFloat(truncating: n)) }
    }
    if has("strokeWidth"), let len = o.value(forKey: "strokeWidth") as? NSObject, len.responds(to: NSSelectorFromString("value")),
       let n = len.value(forKey: "value") as? NSNumber {
      out["strokeWidth"] = r2(CGFloat(truncating: n))
    }
    if has("strokeDasharray"), let dashes = o.value(forKey: "strokeDasharray") as? [NSObject], !dashes.isEmpty {
      let values = dashes.compactMap { d -> CGFloat? in
        guard d.responds(to: NSSelectorFromString("value")), let n = d.value(forKey: "value") as? NSNumber else { return nil }
        return r2(CGFloat(truncating: n))
      }
      if values.count == dashes.count { out["strokeDasharray"] = values }
    }
    if has("strokeDashoffset"), let n = o.value(forKey: "strokeDashoffset") as? NSNumber, (out["strokeDasharray"] as? [CGFloat])?.isEmpty == false {
      out["strokeDashoffset"] = r2(CGFloat(truncating: n))
    }
    // clientRect and fillBounds·ctm are in the coordinate space of the enclosing SvgView.
    if let window, let root = sequence(first: v, next: { $0.superview }).first(where: { String(describing: type(of: $0)).contains("SvgView") }) {
      let onScreen = { (r: CGRect) -> [String: Any]? in
        guard !r.isNull, r.minX.isFinite, r.minY.isFinite, r.width.isFinite, r.height.isFinite else { return nil }
        let f = root.convert(r, to: window).offsetBy(dx: origin.x, dy: origin.y)
        return ["x": r2(f.minX), "y": r2(f.minY), "w": r2(f.width), "h": r2(f.height)]
      }
      // Drawn: what react-native-svg uses as the view frame on iOS, the path bounds including the stroke.
      if has("clientRect"), let r = (o.value(forKey: "clientRect") as? NSValue)?.cgRectValue { out["drawnFrame"] = onScreen(r) }
      // Geometry: the fill path's bounding box without the stroke, like SVG getBBox() and browsers'
      // getBoundingClientRect. Same definition on Android, so this is what layout checks compare.
      if has("fillBounds"), has("ctm"), let fb = (o.value(forKey: "fillBounds") as? NSValue)?.cgRectValue,
         let ctm = (o.value(forKey: "ctm") as? NSValue)?.cgAffineTransformValue {
        out["geometry"] = onScreen(fb.applying(ctm))
      }
    }
    return out
  }

  /// A react-native-svg brush: solid colors as #RRGGBBAA, references as "url(#id)".
  static func brush(_ b: Any?) -> Any? {
    guard let b = b as? NSObject else { return nil }
    if class_getInstanceVariable(type(of: b), "_color") != nil, let c = b.value(forKey: "_color") as? UIColor { return hex(c.cgColor) }
    if b.responds(to: NSSelectorFromString("brushRef")), let ref = b.value(forKey: "brushRef") as? String, !ref.isEmpty { return "url(#\(ref))" }
    let name = String(describing: type(of: b))
    return name.contains("CurrentColor") ? "currentColor" : name
  }

  /// Per-corner radii of a layer: its cornerRadius, or measured from a CAShapeLayer mask path. A
  /// circular corner of radius r meets the corner's diagonal at r(1 - 1/sqrt(2)) from the corner.
  static func radii(of l: CALayer) -> [String: CGFloat]? {
    if l.mask == nil {
      let r = r2(l.cornerRadius)
      return r > 0 ? ["topLeft": r, "topRight": r, "bottomRight": r, "bottomLeft": r] : nil
    }
    guard let shape = l.mask as? CAShapeLayer, let path = shape.path else { return nil }
    let b = l.bounds
    let corners: [(String, CGPoint, CGPoint)] = [
      ("topLeft", CGPoint(x: b.minX, y: b.minY), CGPoint(x: 1, y: 1)), ("topRight", CGPoint(x: b.maxX, y: b.minY), CGPoint(x: -1, y: 1)),
      ("bottomRight", CGPoint(x: b.maxX, y: b.maxY), CGPoint(x: -1, y: -1)), ("bottomLeft", CGPoint(x: b.minX, y: b.maxY), CGPoint(x: 1, y: -1)),
    ]
    var out: [String: CGFloat] = [:]
    let limit = min(b.width, b.height) / 2
    for (name, origin, dir) in corners {
      var lo: CGFloat = 0, hi = limit
      for _ in 0..<24 {
        let mid = (lo + hi) / 2
        let p = CGPoint(x: origin.x + dir.x * (mid + 0.01), y: origin.y + dir.y * (mid + 0.01))
        if path.contains(p) { hi = mid } else { lo = mid }
      }
      out[name] = r2(hi / (1 - 1 / CGFloat(2).squareRoot()))
    }
    return out
  }

  /// Border widths and colors from React Native's border image: for each edge, the run of opaque
  /// pixels of one color from the edge inward, along the image's stretchable middle row / column.
  static func borderFromImageLayer(_ l: CALayer) -> (widths: [String: CGFloat], colors: [String: String])? {
    guard let contents = l.contents, CFGetTypeID(contents as CFTypeRef) == CGImage.typeID else { return nil }
    let cg = contents as! CGImage
    let w = cg.width, h = cg.height
    guard w > 0, h > 0, w * h <= 4_000_000 else { return nil }
    var px = [UInt8](repeating: 0, count: w * h * 4)
    let drawn = px.withUnsafeMutableBytes { buf -> Bool in
      guard let ctx = CGContext(data: buf.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return false }
      ctx.draw(cg, in: CGRect(x: 0, y: 0, width: w, height: h))
      return true
    }
    guard drawn else { return nil }
    let scale = max(l.contentsScale, 1)
    let center = l.contentsCenter
    let cx = center.width >= 1 ? w / 2 : min(w - 1, max(0, Int(center.minX * CGFloat(w))))
    let cy = center.height >= 1 ? h / 2 : min(h - 1, max(0, Int(center.minY * CGFloat(h))))
    // CGContext rows run bottom-up relative to UIKit; row 0 in memory is the image's top.
    func pixel(_ x: Int, _ y: Int) -> (Int, Int, Int, Int) {
      let i = (y * w + x) * 4
      let a = Int(px[i + 3])
      guard a > 0 else { return (0, 0, 0, 0) }
      return (min(255, Int(px[i]) * 255 / a), min(255, Int(px[i + 1]) * 255 / a), min(255, Int(px[i + 2]) * 255 / a), a)
    }
    // Width of the opaque run from the edge inward, and its most opaque pixel as the color: dash ends
    // and curved corners are anti-aliased, the dash body is not.
    func run(_ x0: Int, _ y0: Int, _ dx: Int, _ dy: Int, _ steps: Int) -> (width: CGFloat, color: String, alpha: Int)? {
      let first = pixel(x0, y0)
      guard first.3 > 8 else { return nil }
      var n = 0
      var x = x0, y = y0
      var best = first
      while n < steps {
        let p = pixel(x, y)
        if p.3 < first.3 / 2 || abs(p.0 - first.0) > 12 || abs(p.1 - first.1) > 12 || abs(p.2 - first.2) > 12 { break }
        if p.3 > best.3 { best = p }
        n += 1
        x += dx
        y += dy
      }
      return (r2(CGFloat(n) / scale), String(format: "#%02X%02X%02X%02X", best.0, best.1, best.2, best.3), best.3)
    }
    var widths: [String: CGFloat] = [:]
    var colors: [String: String] = [:]
    // Resizable images (solid borders) have one stretch row / column; full-size images (dashed and
    // dotted borders) are sampled at several points along each edge so a gap between dashes does
    // not read as "no border". The widest run wins.
    let resizable = center.width < 1 || center.height < 1
    let xs = resizable ? [cx] : stride(from: 0.2, through: 0.8, by: 0.075).map { Int(CGFloat(w) * $0) }
    let ys = resizable ? [cy] : stride(from: 0.2, through: 0.8, by: 0.075).map { Int(CGFloat(h) * $0) }
    let edges: [(String, [(Int, Int, Int, Int, Int)])] = [
      ("top", xs.map { ($0, 0, 0, 1, h / 2) }), ("bottom", xs.map { ($0, h - 1, 0, -1, h / 2) }),
      ("left", ys.map { (0, $0, 1, 0, w / 2) }), ("right", ys.map { (w - 1, $0, -1, 0, w / 2) }),
    ]
    for (name, samples) in edges {
      let best = samples.compactMap { run($0.0, $0.1, $0.2, $0.3, $0.4) }.max(by: { ($0.width, $0.alpha) < ($1.width, $1.alpha) })
      widths[name] = best?.width ?? 0
      if let c = best?.color { colors[name] = c }
    }
    return widths.values.contains(where: { $0 > 0 }) ? (widths, colors) : nil
  }

  /// Visual effects: Liquid Glass (iOS 26+), blur and vibrancy.
  static func effect(_ v: UIView) -> [String: Any]? {
    guard let ev = v as? UIVisualEffectView, let e = ev.effect else { return nil }
    // Object addresses (0x…) change on every read; keep the description stable.
    let text = String(describing: e).replacingOccurrences(of: ": 0x[0-9a-fA-F]+", with: "", options: .regularExpression)
    var fx: [String: Any] = ["description": String(text.prefix(300))]
    if #available(iOS 26.0, *), let g = e as? UIGlassEffect {
      fx["kind"] = "glass"
      fx["interactive"] = g.isInteractive
      if let t = g.tintColor { fx["tint"] = hex(t.cgColor) }
      fx["style"] = String(describing: e).lowercased().contains("clear") ? "clear" : "regular"
    } else if #available(iOS 26.0, *), let c = e as? UIGlassContainerEffect {
      fx["kind"] = "glassContainer"
      fx["spacing"] = r2(c.spacing)
    } else if e is UIBlurEffect {
      fx["kind"] = "blur"
      if let style = blurStyle(String(describing: e)) { fx["style"] = style }
    } else if e is UIVibrancyEffect {
      fx["kind"] = "vibrancy"
    } else {
      fx["kind"] = String(describing: type(of: e))
    }
    let corner = r2(ev.layer.cornerRadius)
    if corner > 0 { fx["cornerRadius"] = corner }
    return fx
  }

  /// UIBlurEffect does not expose its style; its description names it (e.g. "style=systemMaterial").
  static func blurStyle(_ description: String) -> String? {
    let lower = description.lowercased()
    for name in ["systemultrathinmaterial", "systemthinmaterial", "systemthickmaterial", "systemchromematerial", "systemmaterial",
                 "extralight", "prominent", "regular", "light", "dark"] where lower.contains(name) {
      return name
    }
    return nil
  }

  /// "multiplyBlendMode" -> "multiply", "colorDodgeBlendMode" -> "color-dodge" (CSS / React names).
  static func cssBlendMode(_ filter: String) -> String {
    let base = filter.hasSuffix("BlendMode") ? String(filter.dropLast("BlendMode".count)) : filter
    var out = ""
    for ch in base {
      if ch.isUppercase { out += "-" + ch.lowercased() } else { out.append(ch) }
    }
    return out
  }

  /// Font, color and paragraph attributes of the first character UIKit draws for this view.
  static func text(_ v: UIView) -> [String: Any]? {
    var attrs: [NSAttributedString.Key: Any]
    // Text inputs: `color` is what is drawn, the placeholder's color while the field is empty and
    // shows one; `textColor` and `placeholderColor` are reported separately.
    var inputColors: [String: Any] = [:]
    if let tf = v as? UITextField {
      attrs = tf.defaultTextAttributes
      if let f = tf.font { attrs[.font] = f }
      if let c = tf.textColor { attrs[.foregroundColor] = c }
      let placeholder = tf.attributedPlaceholder
      let placeholderColor = placeholder.flatMap { $0.length > 0 ? $0.attribute(.foregroundColor, at: 0, effectiveRange: nil) as? UIColor : nil }
        ?? (tf.placeholder?.isEmpty == false ? UIColor.placeholderText : nil)
      inputColors = inputColorInfo(text: tf.text ?? "", hasPlaceholder: (placeholder?.length ?? tf.placeholder?.count ?? 0) > 0, textColor: attrs[.foregroundColor] as? UIColor, placeholderColor: placeholderColor)
    } else if let tv = v as? UITextView, tv.isEditable {
      attrs = tv.typingAttributes
      if let f = tv.font { attrs[.font] = f }
      if let c = tv.textColor { attrs[.foregroundColor] = c }
      // RCTUITextView draws its own placeholder from `placeholder` / `placeholderColor`.
      let o = tv as NSObject
      let placeholder = o.responds(to: NSSelectorFromString("placeholder")) ? o.value(forKey: "placeholder") as? String : nil
      let placeholderColor = o.responds(to: NSSelectorFromString("placeholderColor")) ? o.value(forKey: "placeholderColor") as? UIColor : nil
      inputColors = inputColorInfo(text: tv.text ?? "", hasPlaceholder: !(placeholder ?? "").isEmpty, textColor: attrs[.foregroundColor] as? UIColor,
                                   placeholderColor: placeholderColor ?? (placeholder?.isEmpty == false ? UIColor.placeholderText : nil))
    } else if v.responds(to: attributedTextSelector),
              let s = v.perform(attributedTextSelector)?.takeUnretainedValue() as? NSAttributedString, s.length > 0 {
      attrs = s.attributes(at: 0, effectiveRange: nil)
    } else if let l = v as? UILabel, let s = l.attributedText, s.length > 0 {
      attrs = s.attributes(at: 0, effectiveRange: nil)
    } else {
      return nil
    }
    var out: [String: Any] = [:]
    if let f = attrs[.font] as? UIFont {
      out["fontFamily"] = f.familyName
      out["fontName"] = f.fontName
      // adjustsFontSizeToFit: the size React Native draws, after shrinking.
      out["fontSize"] = r2(f.pointSize * (NativeTree.drawnFontScale(v) ?? 1))
      out["fontWeight"] = cssWeight(f)
      out["italic"] = f.fontDescriptor.symbolicTraits.contains(.traitItalic)
    }
    if let c = attrs[.foregroundColor] as? UIColor { out["color"] = hex(c.cgColor) }
    if let k = attrs[.kern] as? NSNumber { out["letterSpacing"] = r2(CGFloat(truncating: k)) }
    if let p = attrs[.paragraphStyle] as? NSParagraphStyle {
      if p.maximumLineHeight > 0 { out["lineHeight"] = r2(p.maximumLineHeight) }
      out["align"] = ["left", "center", "right", "justify", "natural"][min(max(p.alignment.rawValue, 0), 4)]
    }
    if let u = attrs[.underlineStyle] as? NSNumber, u.intValue != 0 { out["underline"] = true }
    if let s = attrs[.strikethroughStyle] as? NSNumber, s.intValue != 0 { out["strikethrough"] = true }
    out.merge(inputColors) { _, new in new }
    return out
  }

  private static func inputColorInfo(text: String, hasPlaceholder: Bool, textColor: UIColor?, placeholderColor: UIColor?) -> [String: Any] {
    var out: [String: Any] = [:]
    if let c = textColor { out["textColor"] = hex(c.cgColor) }
    if let c = placeholderColor { out["placeholderColor"] = hex(c.cgColor) }
    let showing = text.isEmpty && hasPlaceholder
    out["showingPlaceholder"] = showing
    if showing, let c = placeholderColor { out["color"] = hex(c.cgColor) }
    return out
  }

  /// UIFont.Weight to the CSS / React Native 100-900 scale (nearest step).
  static func cssWeight(_ f: UIFont) -> Int {
    let traits = f.fontDescriptor.object(forKey: .traits) as? [UIFontDescriptor.TraitKey: Any]
    let w = (traits?[.weight] as? NSNumber).map { CGFloat(truncating: $0) } ?? 0
    let steps: [(CGFloat, Int)] = [(-0.8, 100), (-0.6, 200), (-0.4, 300), (0, 400), (0.23, 500), (0.3, 600), (0.4, 700), (0.56, 800), (0.62, 900)]
    return steps.min(by: { abs($0.0 - w) < abs($1.0 - w) })!.1
  }

  /// #RRGGBBAA in sRGB; wide-gamut colors are converted, not just clamped.
  static func hex(_ c: CGColor) -> String {
    let srgb = CGColorSpace(name: CGColorSpace.sRGB).flatMap { c.converted(to: $0, intent: .defaultIntent, options: nil) } ?? c
    let comps = srgb.components ?? []
    let byte = { (v: CGFloat) in v.isFinite ? Int((min(max(v, 0), 1) * 255).rounded()) : 0 }
    let (r, g, b, a): (CGFloat, CGFloat, CGFloat, CGFloat)
    switch comps.count {
    case 2: (r, g, b, a) = (comps[0], comps[0], comps[0], comps[1])
    case 4: (r, g, b, a) = (comps[0], comps[1], comps[2], comps[3])
    default: (r, g, b, a) = (0, 0, 0, srgb.alpha)
    }
    return String(format: "#%02X%02X%02X%02X", byte(r), byte(g), byte(b), byte(a))
  }
}
