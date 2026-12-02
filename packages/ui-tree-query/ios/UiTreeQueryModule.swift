import ExpoModulesCore

public class UiTreeQueryModule: Module {
  public func definition() -> ModuleDefinition {
    Name("UiTreeQuery")

    OnCreate {
      UiTreeQueryClient.shared.appContext = appContext
      TraceSampler.install()
      UiTreeQueryClient.shared.resumePerf()
      UiTreeQueryStartupMark("moduleCreate", -1)
      UiTreeQueryClient.shared.attachStartup()
    }

    // Installs `global.__uitqTrace` (the C++ trace recorder) into this JS runtime. Synchronous
    // functions run on the JS thread, which is where JSI objects must be created.
    Function("installTrace") { () -> Bool in
      guard let runtime = try? appContext?.runtime else { return false }
      runtime.withUnsafePointee { UiTreeQueryTraceInstall($0) }
      return true
    }

    OnDestroy {
      if UiTreeQueryClient.shared.appContext === appContext {
        UiTreeQueryClient.shared.appContext = nil
      }
    }
  }
}
