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
    var windows: [(UIWindow, CGPoint)] = []
    var screen: UIScreen?
    for scene in UIApplication.shared.connectedScenes {
      guard let ws = scene as? UIWindowScene, ws.activationState == .foregroundActive || screen == nil else { continue }
      screen = ws.screen
      for w in ws.windows where w.accessibilityIdentifier != FpsMeter.overlayIdentifier { windows.append((w, w.convert(CGPoint.zero, to: ws.screen.coordinateSpace))) }
    }
    guard let screen else { return ["error": "no screen"] }
    return capture(windows: windows, screenSize: screen.bounds.size, options: options)
  }

  static func capture(windows: [(UIWindow, CGPoint)], screenSize: CGSize, options: Options) -> [String: Any] {
    let size = CGSize(width: NativeTree.finite(screenSize.width), height: NativeTree.finite(screenSize.height))
    guard size.width >= 1, size.height >= 1, size.width * options.scale <= 8192, size.height * options.scale <= 8192 else {
      return ["error": "screen size \(size.width)x\(size.height) at scale \(options.scale) cannot be captured"]
    }
    let format = UIGraphicsImageRendererFormat()
    format.scale = options.scale
    format.opaque = true
    let image = UIGraphicsImageRenderer(size: size, format: format).image { ctx in
      UIColor.black.setFill()
      ctx.fill(CGRect(origin: .zero, size: size))
      for (window, origin) in windows.sorted(by: { $0.0.windowLevel < $1.0.windowLevel })
        where !window.isHidden && window.alpha > 0.01 {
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
