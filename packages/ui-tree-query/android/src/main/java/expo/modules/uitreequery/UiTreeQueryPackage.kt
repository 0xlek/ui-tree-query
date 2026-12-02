package expo.modules.uitreequery

import android.app.Activity
import android.app.Application
import android.content.Context
import android.content.pm.ApplicationInfo
import android.os.Build
import android.os.Bundle
import android.os.Process
import android.os.SystemClock
import expo.modules.core.interfaces.ApplicationLifecycleListener
import expo.modules.core.interfaces.Package
import expo.modules.core.interfaces.ReactActivityLifecycleListener

class UiTreeQueryPackage : Package {
  override fun createApplicationLifecycleListeners(context: Context): List<ApplicationLifecycleListener> =
    listOf(object : ApplicationLifecycleListener {
      override fun onCreate(application: Application) {
        if (application.applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0) {
          markLaunch()
          UiTreeQueryClient.start(application)
        }
      }
    })

  override fun createReactActivityLifecycleListeners(activityContext: Context): List<ReactActivityLifecycleListener> =
    listOf(object : ReactActivityLifecycleListener {
      override fun onCreate(activity: Activity, savedInstanceState: Bundle?) {
        if (debuggable(activity)) UiTreeQueryCore.startupMark("activityCreate", -1.0)
      }

      override fun onResume(activity: Activity) {
        if (debuggable(activity)) UiTreeQueryCore.startupMark("activityResume", -1.0)
      }
    })

  private fun debuggable(a: Activity) = a.applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0

  /** `uitq startup`: the process's start (converted to the recorder's clock) and Application.onCreate. */
  private fun markLaunch() {
    try {
      val now = UiTreeQueryCore.perfNowMs()
      val up = SystemClock.uptimeMillis()
      if (Build.VERSION.SDK_INT >= 33) UiTreeQueryCore.startupMark("processRequested", now - (up - Process.getStartRequestedUptimeMillis()))
      UiTreeQueryCore.startupMark("processStart", now - (up - Process.getStartUptimeMillis()))
      UiTreeQueryCore.startupMark("applicationCreate", now)
    } catch (_: Throwable) {
    }
  }
}
