import ExpoModulesCore

public class UiTreeQueryAppDelegate: ExpoAppDelegateSubscriber {
  public func subscriberDidRegister() {
    #if DEBUG
    Self.markLaunch()
    UiTreeQueryClient.shared.start()
    #endif
  }

  /// `uitq startup`: the process's start (converted to the recorder's clock), the app delegate, and
  /// the end of didFinishLaunching and the first didBecomeActive (their notifications).
  private static func markLaunch() {
    var info = kinfo_proc()
    var size = MemoryLayout<kinfo_proc>.stride
    var mib: [Int32] = [CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()]
    let now = UiTreeQueryPerfNowMs()
    if sysctl(&mib, 4, &info, &size, nil, 0) == 0 {
      let start = info.kp_proc.p_starttime
      let startWall = Double(start.tv_sec) * 1000 + Double(start.tv_usec) / 1000
      UiTreeQueryStartupMark("processStart", now - (Date().timeIntervalSince1970 * 1000 - startWall))
    }
    UiTreeQueryStartupMark("appDelegate", now)
    let center = NotificationCenter.default
    var tokens: [NSObjectProtocol] = []
    for (name, mark) in [(UIApplication.didFinishLaunchingNotification, "didFinishLaunching"), (UIApplication.didBecomeActiveNotification, "didBecomeActive")] {
      tokens.append(center.addObserver(forName: name, object: nil, queue: nil) { _ in UiTreeQueryStartupMark(mark, -1) })
    }
    // Only the first of each counts: the observers are removed after a minute.
    DispatchQueue.main.asyncAfter(deadline: .now() + 60) { tokens.forEach(center.removeObserver) }
  }
}
