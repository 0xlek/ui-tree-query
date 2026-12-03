import UIKit

/// Feeds hardware vsync timestamps (CADisplayLink) to the shared C++ FPS recorder and draws the
/// optional on-screen counter. The display link runs only while the counter is shown or a
/// recording is active, so the meter costs nothing when unused.
final class FpsMeter: NSObject {
  static let shared = FpsMeter()
  static let overlayIdentifier = "__uitq_fps"

  private var link: CADisplayLink?
  private var overlayWindow: UIWindow?
  private var label: UILabel?
  private var lastLabelUpdate: CFTimeInterval = 0
  private var purgeTimer: Timer?
  private(set) var overlayShown = false
  /// Set when the app goes to the background. The first callback once it is no longer in the background
  /// ends the gap: that frame is marked as a pause, not a hitch. (willEnterForeground arrives after
  /// that first callback, so it cannot mark it; callbacks just before the app is suspended are still
  /// in the background state and leave the flag set.)
  private var wentToBackground = false
  private var observingForeground = false

  /// Handles the `fps` command on the main thread and returns the JSON reply.
  func command(_ params: [String: Any]) -> String {
    let action = params["action"] as? String ?? "status"
    if action == "show" { setOverlay(true) }
    if action == "hide" { setOverlay(false) }
    var payload = params
    payload.removeValue(forKey: "cmd")
    let json = (try? JSONSerialization.data(withJSONObject: payload)).flatMap { String(data: $0, encoding: .utf8) } ?? "{}"
    let out = UiTreeQueryFpsCommand(json, Date().timeIntervalSince1970 * 1000)
    defer { UiTreeQueryFree(out) }
    let reply = out.map { String(cString: $0) } ?? "{}"
    updateFrameSource()
    return UiTreeQueryClient.withField(reply, "overlay", overlayShown ? "true" : "false")
  }

  /// Handles the `frames` command (per-frame timing, raw rows for the host's analyzer) on the main thread.
  func framesCommand(_ params: [String: Any]) -> String {
    if !observingForeground {
      observingForeground = true
      NotificationCenter.default.addObserver(forName: UIApplication.didEnterBackgroundNotification, object: nil, queue: .main) { [weak self] _ in
        self?.wentToBackground = true
      }
      // Asked while in the background: the return is still to come.
      if UIApplication.shared.applicationState == .background { wentToBackground = true }
    }
    var payload = params
    payload.removeValue(forKey: "cmd")
    let json = (try? JSONSerialization.data(withJSONObject: payload)).flatMap { String(data: $0, encoding: .utf8) } ?? "{}"
    UiTreeQueryFramesSetRefreshRate(Double(activeScreen()?.maximumFramesPerSecond ?? 60))
    let out = UiTreeQueryFramesCommand(json, Date().timeIntervalSince1970 * 1000, CACurrentMediaTime())
    defer { UiTreeQueryFree(out) }
    updateFrameSource()
    return out.map { String(cString: $0) } ?? "{}"
  }

  private func setOverlay(_ shown: Bool) {
    overlayShown = shown
    if shown { attachOverlay() } else { detachOverlay() }
  }

  /// Starts or stops the display link to match what the overlay and recordings need.
  func ensureFrameSource() { updateFrameSource() }

  private func updateFrameSource() {
    let needed = overlayShown || UiTreeQueryFpsNeedsFrames() != 0
    if needed && link == nil {
      let maxFps = activeScreen()?.maximumFramesPerSecond ?? 60
      UiTreeQueryFpsSetRefreshRate(Double(maxFps))
      let l = CADisplayLink(target: self, selector: #selector(tick(_:)))
      if #available(iOS 15.0, *) {
        // Ask for the display's full rate so ProMotion screens are measured at 120 Hz.
        l.preferredFrameRateRange = CAFrameRateRange(minimum: Float(min(maxFps, 30)), maximum: Float(maxFps), preferred: Float(maxFps))
      }
      l.add(to: .main, forMode: .common)
      link = l
    } else if !needed, let l = link {
      l.invalidate()
      link = nil
      UiTreeQueryFpsPause()
    }
    if purgeTimer == nil {
      purgeTimer = Timer.scheduledTimer(withTimeInterval: 60, repeats: true) { [weak self] timer in
        let now = Date().timeIntervalSince1970 * 1000
        let remaining = UiTreeQueryFpsPurge(now) + UiTreeQueryFramesPurge(now)
        self?.updateFrameSource()
        if remaining == 0 {
          timer.invalidate()
          self?.purgeTimer = nil
        }
      }
    }
  }

  @objc private func tick(_ link: CADisplayLink) {
    UiTreeQueryFpsFrame(link.timestamp, Date().timeIntervalSince1970 * 1000)
    if UiTreeQueryFramesRunning() != 0 {
      // Every interval that ends in the background (a wake for a push or a fetch) or at the first
      // callback back is part of the pause.
      let resumed = wentToBackground
      if resumed && UIApplication.shared.applicationState != .background { wentToBackground = false }
      var row = [link.timestamp, link.targetTimestamp, resumed ? 1 : 0]
      UiTreeQueryFramesAdd(1, &row, 3, 0)
    }
    if UiTreeQueryTraceRunning() != 0 { TraceSampler.shared.tick() }
    if overlayShown, link.timestamp - lastLabelUpdate >= 0.25 {
      lastLabelUpdate = link.timestamp
      label?.text = String(Int(UiTreeQueryFpsCurrent().rounded()))
    }
    if !overlayShown && UiTreeQueryFpsNeedsFrames() == 0 { updateFrameSource() }
  }

  private func activeScreen() -> UIScreen? {
    let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
    return (scenes.first { $0.activationState == .foregroundActive } ?? scenes.first)?.screen
  }

  private func attachOverlay() {
    guard overlayWindow == nil else { return }
    let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
    guard let scene = scenes.first(where: { $0.activationState == .foregroundActive }) ?? scenes.first else { return }
    let top = scene.windows.first?.safeAreaInsets.top ?? 0
    let frame = CGRect(x: scene.screen.bounds.width - 52, y: max(top, 4), width: 44, height: 18)
    let window = UIWindow(windowScene: scene)
    window.frame = frame
    window.windowLevel = .statusBar + 1
    window.isUserInteractionEnabled = false
    window.accessibilityIdentifier = Self.overlayIdentifier
    window.backgroundColor = .clear
    let l = UILabel(frame: window.bounds)
    l.font = .monospacedDigitSystemFont(ofSize: 12, weight: .semibold)
    l.textColor = .white
    l.backgroundColor = UIColor.black.withAlphaComponent(0.6)
    l.textAlignment = .center
    l.layer.cornerRadius = 4
    l.layer.masksToBounds = true
    l.isAccessibilityElement = false
    l.text = "--"
    window.addSubview(l)
    window.isHidden = false
    overlayWindow = window
    label = l
  }

  private func detachOverlay() {
    overlayWindow?.isHidden = true
    overlayWindow = nil
    label = nil
  }
}
