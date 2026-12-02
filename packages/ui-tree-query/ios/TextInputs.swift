import UIKit

/// Keyboard frame (screen coordinates) from UIKit's keyboard notifications, and the text-input
/// commands: focus, type and blur act through UIKit's own text input path, so React Native sees the
/// same events (onChangeText, onSubmitEditing, onFocus, onBlur) as for a real user.
enum TextInputs {
  private static var keyboardFrame: CGRect?
  private static var observers: [NSObjectProtocol] = []

  /// Starts tracking; call once on the main thread.
  static func startTracking() {
    guard observers.isEmpty else { return }
    let nc = NotificationCenter.default
    observers.append(nc.addObserver(forName: UIResponder.keyboardWillChangeFrameNotification, object: nil, queue: .main) { n in
      update((n.userInfo?[UIResponder.keyboardFrameEndUserInfoKey] as? NSValue)?.cgRectValue)
    })
    observers.append(nc.addObserver(forName: UIResponder.keyboardWillHideNotification, object: nil, queue: .main) { _ in
      keyboardFrame = nil
    })
  }

  /// `screen` defaults to the active window scene's screen; with no known screen nothing is reported.
  static func update(_ frame: CGRect?, screen: CGRect? = nil) {
    guard let f = frame, f.width > 0, f.height > 0, f.minX.isFinite, f.minY.isFinite else { keyboardFrame = nil; return }
    // A keyboard moved below the screen (hardware keyboard, dismissal) is not covering anything.
    guard let screen = screen ?? NativeTree.visibleScenes().first?.screen.bounds else { keyboardFrame = nil; return }
    let visible = f.intersection(screen)
    keyboardFrame = visible.isNull || visible.height < 1 ? nil : visible
  }

  /// The on-screen keyboard rect, or nil when no software keyboard is showing.
  static var keyboard: [String: Any]? {
    guard let f = keyboardFrame else { return nil }
    return ["x": f.minX, "y": f.minY, "w": f.width, "h": f.height]
  }

  /// State of an editable text view for the snapshot. Secure fields report only their length.
  static func info(_ v: UIView) -> [String: Any]? {
    var out: [String: Any] = [:]
    let text: String
    if let tf = v as? UITextField {
      text = tf.text ?? ""
      out["secure"] = tf.isSecureTextEntry
      out["editable"] = tf.isEnabled
      out["multiline"] = false
      if let p = tf.placeholder ?? tf.attributedPlaceholder?.string, !p.isEmpty { out["placeholder"] = String(p.prefix(500)) }
    } else if let tv = v as? UITextView, tv.isEditable || tv.isFirstResponder {
      text = tv.text ?? ""
      out["secure"] = tv.isSecureTextEntry
      out["editable"] = tv.isEditable
      out["multiline"] = true
      if tv.responds(to: NSSelectorFromString("placeholder")), let p = tv.value(forKey: "placeholder") as? String, !p.isEmpty {
        out["placeholder"] = String(p.prefix(500))
      }
    } else {
      return nil
    }
    out["length"] = text.utf16.count  // UTF-16 units, as Android and the selection offsets count
    if out["secure"] as? Bool != true { out["text"] = String(text.prefix(2000)) }
    out["focused"] = v.isFirstResponder
    if let input = v as? UITextInput, let range = input.selectedTextRange {
      out["selection"] = ["start": input.offset(from: input.beginningOfDocument, to: range.start),
                          "end": input.offset(from: input.beginningOfDocument, to: range.end)]
    }
    return out
  }

  /// Handles focus / type / blur. Runs on the main thread; returns the JSON-ready result.
  static func command(_ cmd: String, _ params: [String: Any]) -> [String: Any] {
    let testID = params["testID"] as? String
    if cmd == "blur" && testID == nil {
      UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
      return ["ok": true, "action": "blur"]
    }
    guard let id = testID, !id.isEmpty else { return ["ok": false, "error": "testID is required"] }
    let matches = views(withTestID: id)
    if matches.isEmpty { return ["ok": false, "error": "No mounted view has testID \"\(id)\""] }
    let index = params["index"] as? Int
    if matches.count > 1 && index == nil {
      return ["ok": false, "error": "\(matches.count) mounted views have testID \"\(id)\"; pick one with index 0-\(matches.count - 1)"]
    }
    guard let host = matches[safe: index ?? 0] else { return ["ok": false, "error": "index \(index ?? 0) is out of range"] }
    guard let field = editable(in: host) else { return ["ok": false, "error": "\"\(id)\" contains no text field"] }

    if params["softwareKeyboard"] as? Bool == true, cmd != "blur" {
      forceSoftwareKeyboard()
      if field.isFirstResponder { field.reloadInputViews() }
    }

    switch cmd {
    case "focus":
      _ = field.becomeFirstResponder()
    case "blur":
      _ = field.resignFirstResponder()
    case "type":
      if let tf = field as? UITextField, !tf.isEnabled { return ["ok": false, "error": "\"\(id)\" is not editable"] }
      if let tv = field as? UITextView, !tv.isEditable { return ["ok": false, "error": "\"\(id)\" is not editable"] }
      _ = field.becomeFirstResponder()
      guard let input = field as? (UIView & UITextInput) else { return ["ok": false, "error": "\"\(id)\" does not accept text input"] }
      if params["clear"] as? Bool == true, let all = input.textRange(from: input.beginningOfDocument, to: input.endOfDocument), !all.isEmpty {
        input.selectedTextRange = all
        input.deleteBackward()
      }
      // As a keyboard does: the field's delegate is asked first. React Native answers there for
      // maxLength (it puts in the part that fits itself and declines the rest) and onKeyPress.
      func insert(_ s: String) {
        if let tf = field as? UITextField, let sel = tf.selectedTextRange {
          let range = NSRange(location: tf.offset(from: tf.beginningOfDocument, to: sel.start), length: tf.offset(from: sel.start, to: sel.end))
          if tf.delegate?.textField?(tf, shouldChangeCharactersIn: range, replacementString: s) == false { return }
        } else if let tv = field as? UITextView {
          if tv.delegate?.textView?(tv, shouldChangeTextIn: tv.selectedRange, replacementText: s) == false { return }
        }
        input.insertText(s)
      }
      let text = params["text"] as? String ?? ""
      if !text.isEmpty { insert(text) }
      if params["submit"] as? Bool == true {
        if let tf = field as? UITextField {
          _ = tf.delegate?.textFieldShouldReturn?(tf)
        } else {
          insert("\n")
        }
      }
    default:
      return ["ok": false, "error": "unknown command"]
    }
    var out: [String: Any] = ["ok": true, "action": cmd, "testID": id]
    if let i = info(field) { out["input"] = i }
    if let k = keyboard { out["keyboard"] = k }
    return out
  }

  /// The simulator hides the software keyboard while a hardware keyboard is connected ("automatic
  /// minimization"). Turned off here, as KIF and EarlGrey do, the keyboard shows and covers what it
  /// would on a phone. It stays off until the app restarts.
  static func forceSoftwareKeyboard() {
    #if targetEnvironment(simulator)
    guard let cls = NSClassFromString("UIKeyboardImpl") as? NSObject.Type else { return }
    let shared = NSSelectorFromString("sharedInstance")
    guard cls.responds(to: shared), let impl = cls.perform(shared)?.takeUnretainedValue() as? NSObject else { return }
    let set = NSSelectorFromString("setAutomaticMinimizationEnabled:")
    guard impl.responds(to: set) else { return }
    typealias Setter = @convention(c) (AnyObject, Selector, Bool) -> Void
    unsafeBitCast(impl.method(for: set), to: Setter.self)(impl, set, false)
    #endif
  }

  private static func views(withTestID id: String) -> [UIView] {
    var found: [UIView] = []
    var stack: [UIView] = NativeTree.visibleScenes().flatMap { $0.windows }
    var seen = 0
    while let v = stack.popLast(), seen < 200_000 {
      seen += 1
      if v.accessibilityIdentifier == id { found.append(v) }
      stack.append(contentsOf: v.subviews.reversed())
    }
    return found
  }

  /// The view itself if it is a text field, else its first text field descendant (breadth first).
  private static func editable(in v: UIView) -> UIView? {
    var queue: [UIView] = [v]
    var i = 0
    while i < queue.count, i < 5000 {
      let cur = queue[i]
      i += 1
      if cur is UITextField { return cur }
      if let tv = cur as? UITextView, tv.isEditable { return tv }
      queue.append(contentsOf: cur.subviews)
    }
    return nil
  }
}

private extension Array {
  subscript(safe i: Int) -> Element? { i >= 0 && i < count ? self[i] : nil }
}
