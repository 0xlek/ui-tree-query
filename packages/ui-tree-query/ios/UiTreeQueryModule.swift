import ExpoModulesCore

public class UiTreeQueryModule: Module {
  public func definition() -> ModuleDefinition {
    Name("UiTreeQuery")

    OnCreate {
      UiTreeQueryClient.shared.appContext = appContext
    }

    OnDestroy {
      if UiTreeQueryClient.shared.appContext === appContext {
        UiTreeQueryClient.shared.appContext = nil
      }
    }
  }
}
