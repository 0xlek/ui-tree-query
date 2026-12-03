import UIKit

/// Captures what is on screen, compositing every visible window at its screen position.
/// Runs on the main thread right after the native snapshot, so pixels and geometry match.
enum Screenshot {
  struct Options {
    var scale: CGFloat = 1
    var quality: CGFloat = 0.7
    var png = false
    /// A region of the screen (pt): the capture is cropped to it, as the user sees it.
    var rect: CGRect?
    /// One native view, drawn alone: its own pixels, transparent around (always PNG).
    var tag: Int?

    init(_ raw: Any?) {
      guard let raw = raw as? [String: Any] else { return }
      if let r = raw["rect"] as? [String: Any], let x = r["x"] as? Double, let y = r["y"] as? Double,
         let w = r["w"] as? Double, let h = r["h"] as? Double, [x, y, w, h].allSatisfy({ $0.isFinite }), w > 0, h > 0 {
        rect = CGRect(x: x, y: y, width: w, height: h)
      }
      if let t = raw["tag"] as? Int, t > 0 { tag = t }
      // A node's picture defaults to the screen's own resolution: every drawn pixel.
      let deviceScale = UIScreen.main.scale
      if let s = raw["scale"] as? Double, s.isFinite { scale = CGFloat(min(max(s, 0.1), 4)) } else if rect != nil || tag != nil { scale = deviceScale }
      if let q = raw["quality"] as? Double, q.isFinite { quality = CGFloat(min(max(q, 0.1), 1)) }
      png = raw["format"] as? String == "png" || tag != nil
    }
  }

  static func capture(_ options: Options) -> [String: Any] {
    let (windows, screen) = NativeTree.visibleWindows()
    guard let screen else { return ["error": "no screen"] }
    if let tag = options.tag { return alone(tag: tag, windows: windows, options: options) }
    return capture(windows: windows, screenSize: screen.bounds.size, options: options)
  }

  /// The view with this React tag drawn by itself, at its own size (its transform and what is over it
  /// left out), with transparency where it draws nothing.
  static func alone(tag: Int, windows: [(UIWindow, CGPoint)], options: Options) -> [String: Any] {
    // React's own component view with this tag (they answer isJSResponder): other views can use small tags.
    let reactView = NSSelectorFromString("isJSResponder")
    func find(_ v: UIView) -> UIView? {
      if v.tag == tag && v.responds(to: reactView) { return v }
      for s in v.subviews { if let f = find(s) { return f } }
      return nil
    }
    guard let view = windows.lazy.compactMap({ find($0.0) }).first else {
      return ["error": "no native view with tag \(tag) on screen"]
    }
    // Whole pixels: a width of 58.667 pt at 3x is 176 px, not 177 (the renderer rounds a fraction up).
    let s = options.scale
    let px = { (v: CGFloat) -> CGFloat in max(1, (NativeTree.finite(v) * s - 0.05).rounded(.up)) / s }
    let size = CGSize(width: px(view.bounds.width), height: px(view.bounds.height))
    guard view.bounds.width > 0, view.bounds.height > 0, size.width * options.scale <= 8192, size.height * options.scale <= 8192 else {
      return ["error": "view size \(size.width)x\(size.height) at scale \(options.scale) cannot be drawn"]
    }
    let format = UIGraphicsImageRendererFormat()
    format.scale = options.scale
    format.opaque = false
    format.preferredRange = .standard
    // The renderer rounds size × scale up: 86/3 pt at 3x is 86.00000001 px and became 87. Whole pixels
    // (up, past 0.05 px of rounding) and a size a hair under them keep it exact, at the screen's scale.
    let whole = { (v: CGFloat) -> CGFloat in max(1, (v * options.scale - 0.05).rounded(.up)) }
    let canvas = CGSize(width: (whole(size.width) - 0.001) / options.scale, height: (whole(size.height) - 0.001) / options.scale)
    let image = UIGraphicsImageRenderer(size: canvas, format: format).image { ctx in
      // drawHierarchy draws what the render server shows for the view (images, text, effects);
      // when it cannot (a view not in a window yet), the layer tree is rendered instead.
      if !view.drawHierarchy(in: CGRect(origin: .zero, size: view.bounds.size), afterScreenUpdates: false) {
        // The layer draws in its bounds' coordinates: a scrolled scroll view's content at its offset.
        ctx.cgContext.translateBy(x: -view.bounds.minX, y: -view.bounds.minY)
        view.layer.render(in: ctx.cgContext)
      }
    }
    return encode(image, options: options, size: size, extra: ["alone": true, "tag": tag])
  }

  private static func encode(_ image: UIImage, options: Options, size: CGSize, extra: [String: Any] = [:]) -> [String: Any] {
    let data = options.png ? image.pngData() : image.jpegData(compressionQuality: options.quality)
    var out: [String: Any] = [
      "format": options.png ? "png" : "jpeg",
      "image": data?.base64EncodedString() ?? "",
      "w": size.width,
      "h": size.height,
      "scale": options.scale,
      // The image's own pixels (the renderer rounds a fractional size up).
      "pixelWidth": image.cgImage?.width ?? NativeTree.count(size.width * options.scale, .toNearestOrAwayFromZero),
      "pixelHeight": image.cgImage?.height ?? NativeTree.count(size.height * options.scale, .toNearestOrAwayFromZero),
      "takenAt": ISO8601DateFormatter().string(from: Date()),
    ]
    for (k, v) in extra { out[k] = v }
    return out
  }

  static func isKeyboardHost(_ w: UIWindow) -> Bool {
    let name = String(describing: type(of: w))
    return name.hasPrefix("UITextEffects") || name.hasPrefix("UIRemoteKeyboard")
  }

  static func capture(windows: [(UIWindow, CGPoint)], screenSize: CGSize, options: Options) -> [String: Any] {
    let screenRect = CGRect(origin: .zero, size: CGSize(width: NativeTree.finite(screenSize.width), height: NativeTree.finite(screenSize.height)))
    // Cropped to the asked region, as far as it is on screen.
    var region = screenRect
    if let r = options.rect {
      region = r.intersection(screenRect)
      if region.isNull || region.width <= 0 || region.height <= 0 { return ["error": "the region is not on screen"] }
      // Whole pixels, at least one (a hairline is still pictured), so nothing is resampled.
      let s = options.scale
      // A frame on a pixel boundary (to the 0.01 pt the frames are given in) stays on it, rather than growing by a pixel.
      let x0 = (region.minX * s + 0.05).rounded(.down), y0 = (region.minY * s + 0.05).rounded(.down)
      let x1 = max(x0 + 1, (region.maxX * s - 0.05).rounded(.up)), y1 = max(y0 + 1, (region.maxY * s - 0.05).rounded(.up))
      region = CGRect(x: x0 / s, y: y0 / s, width: (x1 - x0) / s, height: (y1 - y0) / s).intersection(screenRect)
    }
    let size = region.size
    guard size.width * options.scale >= 0.99, size.height * options.scale >= 0.99, size.width * options.scale <= 8192, size.height * options.scale <= 8192 else {
      return ["error": "screen size \(size.width)x\(size.height) at scale \(options.scale) cannot be captured"]
    }
    let format = UIGraphicsImageRendererFormat()
    format.scale = options.scale
    format.opaque = true
    // sRGB, 8 bits per channel. The default follows the screen's wide-color range, which captures
    // Display P3 values: sRGB #D93A3A comes back as about #C74540 and every pixel check is off.
    format.preferredRange = .standard
    // The renderer rounds size × scale up: 86/3 pt at 3x is 86.00000001 px and became 87. Whole pixels
    // (up, past 0.05 px of rounding) and a size a hair under them keep it exact, at the screen's scale.
    let whole = { (v: CGFloat) -> CGFloat in max(1, (v * options.scale - 0.05).rounded(.up)) }
    let canvas = CGSize(width: (whole(size.width) - 0.001) / options.scale, height: (whole(size.height) - 0.001) / options.scale)
    let image = UIGraphicsImageRenderer(size: canvas, format: format).image { ctx in
      UIColor.black.setFill()
      ctx.fill(CGRect(origin: .zero, size: size))
      ctx.cgContext.translateBy(x: -region.minX, y: -region.minY)
      // UIKit's keyboard host windows (UITextEffectsWindow, UIRemoteKeyboardWindow) appear once a text
      // field has been used; drawHierarchy paints them opaque black over the app, and the keyboard
      // itself lives in another process and cannot be drawn from here anyway.
      for (window, origin) in windows.sorted(by: { $0.0.windowLevel < $1.0.windowLevel })
        where !window.isHidden && window.alpha > 0.01 && !isKeyboardHost(window) {
        window.drawHierarchy(in: CGRect(origin: NativeTree.finite(origin), size: window.bounds.size), afterScreenUpdates: false)
      }
    }
    var extra: [String: Any] = [:]
    if options.rect != nil {
      extra["rect"] = ["x": region.minX, "y": region.minY, "w": region.width, "h": region.height]
      extra["screen"] = ["w": screenRect.width, "h": screenRect.height]
    }
    return encode(image, options: options, size: size, extra: extra)
  }
}
