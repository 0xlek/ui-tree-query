package expo.modules.uitreequery

import expo.modules.kotlin.modules.Module
import expo.modules.kotlin.modules.ModuleDefinition

class UiTreeQueryModule : Module() {
  override fun definition() = ModuleDefinition {
    Name("UiTreeQuery")

    OnCreate {
      UiTreeQueryClient.attach(appContext)
      TraceSampler.install()
      UiTreeQueryClient.resumePerf()
      UiTreeQueryCore.startupMark("moduleCreate", -1.0)
      UiTreeQueryClient.attachStartup()
    }

    // Installs `global.__uitqTrace` (the C++ trace recorder) into this JS runtime. Synchronous
    // functions run on the JS thread, which is where JSI objects must be created.
    Function("installTrace") {
      val react = appContext.reactContext as? com.facebook.react.bridge.ReactContext
      val runtime = react?.javaScriptContextHolder?.get() ?: 0L
      if (runtime == 0L) return@Function false
      UiTreeQueryCore.traceInstall(runtime)
      true
    }

    OnDestroy {
      UiTreeQueryClient.detach(appContext)
    }
  }
}
