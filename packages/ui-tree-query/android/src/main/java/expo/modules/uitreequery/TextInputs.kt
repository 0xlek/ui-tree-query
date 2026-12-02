package expo.modules.uitreequery

import android.app.Activity
import android.content.Context
import android.os.Build
import android.text.InputType
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import org.json.JSONObject

/**
 * Keyboard (IME) frame from window insets, text field state, and the text-input commands. focus,
 * type and blur go through the field's own InputConnection, the path a real keyboard uses, so React
 * Native sees the same events (onChangeText, onKeyPress, onSubmitEditing, onFocus, onBlur).
 */
object TextInputs {
  /** The on-screen keyboard in screen pixels as [left, top, width, height], or null when hidden. */
  fun keyboardPx(activity: Activity?): IntArray? {
    if (activity == null || Build.VERSION.SDK_INT < 30) return null
    val decor = activity.window?.decorView ?: return null
    val insets = decor.rootWindowInsets ?: return null
    if (!insets.isVisible(WindowInsets.Type.ime())) return null
    val bottom = insets.getInsets(WindowInsets.Type.ime()).bottom
    if (bottom <= 0) return null
    val loc = IntArray(2).also { decor.getLocationOnScreen(it) }
    return intArrayOf(loc[0], loc[1] + decor.height - bottom, decor.width, bottom)
  }

  private fun isSecure(type: Int): Boolean {
    val variation = type and InputType.TYPE_MASK_VARIATION
    return when (type and InputType.TYPE_MASK_CLASS) {
      InputType.TYPE_CLASS_TEXT -> variation == InputType.TYPE_TEXT_VARIATION_PASSWORD ||
        variation == InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD || variation == InputType.TYPE_TEXT_VARIATION_WEB_PASSWORD
      InputType.TYPE_CLASS_NUMBER -> variation == InputType.TYPE_NUMBER_VARIATION_PASSWORD
      else -> false
    }
  }

  /** State of an EditText for the snapshot. Secure fields report only their length. */
  fun info(v: View): JSONObject? {
    if (v !is EditText) return null
    val text = v.text?.toString() ?: ""
    val secure = isSecure(v.inputType)
    val out = JSONObject()
      .put("length", text.length)
      .put("secure", secure)
      .put("editable", v.isEnabled)
      .put("multiline", (v.inputType and InputType.TYPE_TEXT_FLAG_MULTI_LINE) != 0)
      .put("focused", v.isFocused)
      .put("selection", JSONObject().put("start", v.selectionStart).put("end", v.selectionEnd))
    if (!secure) out.put("text", text.take(2000))
    v.hint?.toString()?.takeIf { it.isNotEmpty() }?.let { out.put("placeholder", it.take(500)) }
    return out
  }

  /** Handles focus / type / blur on the main thread; returns the JSON result. */
  fun command(cmd: String, params: JSONObject, activity: Activity?): JSONObject {
    activity ?: return error("No activity")
    val testID = params.optString("testID", "").ifEmpty { null }
    val imm = activity.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
    // Every window of the app: a React Native Modal can be a dialog window of its own.
    val roots = NativeTree.rootViews(activity).filter { it.isShown }.ifEmpty { listOf(activity.window.decorView) }
    if (cmd == "blur" && testID == null) {
      val focused = roots.asReversed().firstNotNullOfOrNull { it.findFocus() } ?: activity.currentFocus
      focused?.clearFocus()
      hideKeyboard(focused ?: activity.window.decorView, imm)
      return JSONObject().put("ok", true).put("action", "blur")
    }
    testID ?: return error("testID is required")
    val matches = mutableListOf<View>()
    for (root in roots) collect(root, testID, matches)
    // A view reached from two roots (the window list can hold a view and a window around it) is one.
    val unique = java.util.Collections.newSetFromMap(java.util.IdentityHashMap<View, Boolean>())
    matches.retainAll { unique.add(it) }
    if (matches.isEmpty()) return error("No mounted view has testID \"$testID\"")
    val index = if (params.has("index")) params.optInt("index", -1) else null
    if (matches.size > 1 && index == null) return error("${matches.size} mounted views have testID \"$testID\"; pick one with index 0-${matches.size - 1}")
    val host = matches.getOrNull(index ?: 0) ?: return error("index $index is out of range")
    val field = editable(host) ?: return error("\"$testID\" contains no text field")

    when (cmd) {
      "focus" -> {
        field.requestFocus()
        showKeyboard(field, imm)
      }
      "blur" -> {
        field.clearFocus()
        hideKeyboard(field, imm)
      }
      "type" -> {
        if (!field.isEnabled) return error("\"$testID\" is not editable")
        field.requestFocus()
        showKeyboard(field, imm)
        val ic = field.onCreateInputConnection(EditorInfo()) ?: return error("\"$testID\" does not accept text input")
        ic.beginBatchEdit()
        if (params.optBoolean("clear", false)) {
          ic.setSelection(0, field.text?.length ?: 0)
          ic.commitText("", 1)
        }
        val text = params.optString("text", "")
        if (text.isNotEmpty()) ic.commitText(text, 1)
        ic.endBatchEdit()
        if (params.optBoolean("submit", false)) {
          if (field.inputType and android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE != 0) {
            // A multiline field's Return is the Enter key (a new line, or a submit when the field
            // says so), as a keyboard sends it: no editor action.
            ic.sendKeyEvent(android.view.KeyEvent(android.view.KeyEvent.ACTION_DOWN, android.view.KeyEvent.KEYCODE_ENTER))
            ic.sendKeyEvent(android.view.KeyEvent(android.view.KeyEvent.ACTION_UP, android.view.KeyEvent.KEYCODE_ENTER))
          } else {
            val action = field.imeOptions and EditorInfo.IME_MASK_ACTION
            ic.performEditorAction(if (action == EditorInfo.IME_ACTION_UNSPECIFIED || action == EditorInfo.IME_ACTION_NONE) EditorInfo.IME_ACTION_DONE else action)
          }
        }
      }
      else -> return error("unknown command")
    }
    val out = JSONObject().put("ok", true).put("action", cmd).put("testID", testID)
    info(field)?.let { out.put("input", it) }
    return out
  }

  private fun error(msg: String) = JSONObject().put("ok", false).put("error", msg)

  /** Shows the keyboard for a focused field. On API 30+ the insets controller is reliable right after
   *  requestFocus; showSoftInput is retried on the next frame for older versions. */
  private fun showKeyboard(field: EditText, imm: InputMethodManager?) {
    if (Build.VERSION.SDK_INT >= 30) field.windowInsetsController?.show(WindowInsets.Type.ime())
    else field.post { imm?.showSoftInput(field, InputMethodManager.SHOW_IMPLICIT) }
  }

  private fun hideKeyboard(view: View, imm: InputMethodManager?) {
    if (Build.VERSION.SDK_INT >= 30) view.windowInsetsController?.hide(WindowInsets.Type.ime())
    imm?.hideSoftInputFromWindow(view.windowToken, 0)
  }

  private fun collect(v: View, testID: String, into: MutableList<View>, depth: Int = 0) {
    if (depth > NativeTree.MAX_DEPTH) return
    if (v.getTag(com.facebook.react.R.id.react_test_id) == testID) into.add(v)
    if (v is ViewGroup) for (i in 0 until v.childCount) v.getChildAt(i)?.let { collect(it, testID, into, depth + 1) }
  }

  /** The view itself if it is an EditText, else its first EditText descendant (breadth first). */
  private fun editable(v: View): EditText? {
    val queue = ArrayDeque<View>().apply { add(v) }
    var seen = 0
    while (queue.isNotEmpty() && seen++ < 5000) {
      val cur = queue.removeFirst()
      if (cur is EditText) return cur
      if (cur is ViewGroup) for (i in 0 until cur.childCount) cur.getChildAt(i)?.let { queue.add(it) }
    }
    return null
  }
}
