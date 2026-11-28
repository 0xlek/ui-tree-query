package expo.modules.uitreequery

import expo.modules.kotlin.modules.Module
import expo.modules.kotlin.modules.ModuleDefinition

/**
 * Release builds: autolinking still registers this class, so it exists, but it starts nothing,
 * loads no native library and answers no queries. The real module is in src/main (debug builds).
 */
class UiTreeQueryModule : Module() {
  override fun definition() = ModuleDefinition {
    Name("UiTreeQuery")
  }
}
