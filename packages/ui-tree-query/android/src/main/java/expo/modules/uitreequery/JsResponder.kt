package expo.modules.uitreequery

import com.facebook.react.bridge.ReactContext
import com.facebook.react.uimanager.UIManagerHelper
import com.facebook.react.uimanager.common.UIManagerType

/**
 * The React tag of the view React Native made the JS responder (the one holding the current touch).
 * Fabric hands it to JSResponderHandler when the responder changes; it is kept there privately, so
 * it is read by reflection (FabricUIManager -> MountingManager -> JSResponderHandler). Debug builds
 * only; 0 when nothing holds a touch, null when the fields are not found (another React Native version).
 */
object JsResponder {
  fun tag(context: ReactContext?): Int? {
    context ?: return null
    return try {
      val fabric = UIManagerHelper.getUIManager(context, UIManagerType.FABRIC) ?: return null
      val mounting = fieldOfType(fabric, "MountingManager") ?: return null
      val handler = fieldOfType(mounting, "JSResponderHandler") ?: return null
      val f = generateSequence(handler.javaClass as Class<*>?) { it.superclass }
        .flatMap { it.declaredFields.asSequence() }
        .firstOrNull { it.name == "currentJSResponder" || it.name == "mCurrentJSResponder" } ?: return null
      f.isAccessible = true
      // 0: readable, and nothing holds a touch.
      (f.get(handler) as? Int)?.let { if (it > 0) it else 0 }
    } catch (_: Throwable) {
      null
    }
  }

  private fun fieldOfType(obj: Any, simpleName: String): Any? {
    var c: Class<*>? = obj.javaClass
    while (c != null) {
      for (f in c.declaredFields) {
        if (f.type.simpleName == simpleName) {
          f.isAccessible = true
          return f.get(obj)
        }
      }
      c = c.superclass
    }
    return null
  }
}
