package expo.modules.uitreequery

import expo.modules.kotlin.modules.Module
import expo.modules.kotlin.modules.ModuleDefinition

class UiTreeQueryModule : Module() {
  override fun definition() = ModuleDefinition {
    Name("UiTreeQuery")

    OnCreate {
      UiTreeQueryClient.attach(appContext)
    }

    OnDestroy {
      UiTreeQueryClient.detach(appContext)
    }
  }
}
