import UIKit

/// Captures what is on screen, compositing every visible window at its screen position.
/// Runs on the main thread right after the native snapshot, so pixels and geometry match.
enum Screenshot {
  struct Options {
    var scale: CGFloat = 1
    var quality: CGFloat = 0.7
    var png = false

    init(_ raw: Any?) {
      guard let raw = raw as? [String: Any] else { return }
      if let s = raw["scale"] as? Double, s.isFinite { scale = CGFloat(min(max(s, 0.1), 4)) }
      if let q = raw["quality"] as? Double, q.isFinite { quality = CGFloat(min(max(q, 0.1), 1)) }
      png = raw["format"] as? String == "png"
    }
  }

  static func capture(_ options: Options) -> [String: Any] {
    let (windows, screen) = NativeTree.visibleWindows()
    guard let screen else { return ["error": "no screen"] }
    return capture(windows: windows, screenSize: screen.bounds.size, options: options)
  }

  static func isKeyboardHost(_ w: UIWindow) -> Bool {
    let name = String(describing: type(of: w))
    return name.hasPrefix("UITextEffects") || name.hasPrefix("UIRemoteKeyboard")
  }

  static func capture(windows: [(UIWindow, CGPoint)], screenSize: CGSize, options: Options) -> [String: Any] {
    let size = CGSize(width: NativeTree.finite(screenSize.width), height: NativeTree.finite(screenSize.height))
    guard size.width >= 1, size.height >= 1, size.width * options.scale <= 8192, size.height * options.scale <= 8192 else {
      return ["error": "screen size \(size.width)x\(size.height) at scale \(options.scale) cannot be captured"]
    }
    let format = UIGraphicsImageRendererFormat()
    format.scale = options.scale
    format.opaque = true
    // sRGB, 8 bits per channel. The default follows the screen's wide-color range, which captures
    // Display P3 values: sRGB #D93A3A comes back as about #C74540 and every pixel check is off.
    format.preferredRange = .standard
    let image = UIGraphicsImageRenderer(size: size, format: format).image { ctx in
      UIColor.black.setFill()
      ctx.fill(CGRect(origin: .zero, size: size))
      // UIKit's keyboard host windows (UITextEffectsWindow, UIRemoteKeyboardWindow) appear once a text
      // field has been used; drawHierarchy paints them opaque black over the app, and the keyboard
      // itself lives in another process and cannot be drawn from here anyway.
      for (window, origin) in windows.sorted(by: { $0.0.windowLevel < $1.0.windowLevel })
        where !window.isHidden && window.alpha > 0.01 && !isKeyboardHost(window) {
        window.drawHierarchy(in: CGRect(origin: NativeTree.finite(origin), size: window.bounds.size), afterScreenUpdates: false)
      }
    }
    let data = options.png ? image.pngData() : image.jpegData(compressionQuality: options.quality)
    return [
      "format": options.png ? "png" : "jpeg",
      "image": data?.base64EncodedString() ?? "",
      "w": size.width,
      "h": size.height,
      "scale": options.scale,
      "pixelWidth": NativeTree.count(size.width * options.scale, .toNearestOrAwayFromZero),
      "pixelHeight": NativeTree.count(size.height * options.scale, .toNearestOrAwayFromZero),
      "takenAt": ISO8601DateFormatter().string(from: Date()),
    ]
  }
}
