package expo.modules.uitreequery

import android.app.Application
import android.content.Context
import android.content.pm.ApplicationInfo
import expo.modules.core.interfaces.ApplicationLifecycleListener
import expo.modules.core.interfaces.Package

class UiTreeQueryPackage : Package {
  override fun createApplicationLifecycleListeners(context: Context): List<ApplicationLifecycleListener> =
    listOf(object : ApplicationLifecycleListener {
      override fun onCreate(application: Application) {
        if (application.applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0) {
          UiTreeQueryClient.start(application)
        }
      }
    })
}
