import ExpoModulesCore

public class UiTreeQueryAppDelegate: ExpoAppDelegateSubscriber {
  public func subscriberDidRegister() {
    #if DEBUG
    UiTreeQueryClient.shared.start()
    #endif
  }
}
