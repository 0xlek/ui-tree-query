// Evaluated by the native module inside the app's JS runtime. It only reads React's fiber tree and
// Fabric's shadow-tree rects and returns them as JSON; all logic lives in the native C++ core.
// Everything here touches objects owned by the app, so every read is guarded and output is bounded:
// the walker must never throw, hang, or change what the app renders.
(function () {
  var MAX_NODES = 50000;  // past this the walk reports "truncated", which the CLI treats as no answer
  var MAX_KEYS = 100;
  var MAX_ITEMS = 100;
  var MAX_STRING = 2000;
  var MAX_DEPTH = 6;
  var g = globalThis;

  function read(o, k) {
    try {
      return o == null ? undefined : o[k];
    } catch (e) {
      return undefined;
    }
  }

  function text(v) {
    try {
      var s = typeof v === 'string' ? v : String(v);
      return s.length > MAX_STRING ? s.slice(0, MAX_STRING) : s;
    } catch (e) {
      return null;
    }
  }

  function name(t, depth) {
    if (t == null || depth > 3) return null;
    if (typeof t === 'string') return text(t);
    var n = read(t, 'displayName') || read(t, 'name');
    if (typeof n === 'string' && n) return text(n);
    var render = read(t, 'render');
    if (render) return name(render, depth + 1);
    var inner = read(t, 'type');
    return inner && inner !== t ? name(inner, depth + 1) : null;
  }

  // Names of the touch handlers a host element has (functions are never copied, only their names):
  // they decide which element a touch at a point reaches.
  var TOUCH = ['onPress', 'onPressIn', 'onPressOut', 'onLongPress', 'onClick', 'onTouchStart', 'onTouchEnd',
    'onStartShouldSetResponder', 'onStartShouldSetResponderCapture', 'onMoveShouldSetResponder',
    'onMoveShouldSetResponderCapture', 'onResponderGrant', 'onResponderRelease'];
  function handlers(props) {
    if (!props || typeof props !== 'object') return null;
    var out = [];
    for (var i = 0; i < TOUCH.length; i++) {
      if (typeof read(props, TOUCH[i]) === 'function') out.push(TOUCH[i]);
    }
    return out.length ? out : null;
  }

  // Pressable / Touchable* keep a Pressability instance in a hook (useRef or useMemo); its
  // `_touchState` says whether this component is the touch's responder right now (read only).
  function pressState(f) {
    var hook = read(f, 'memoizedState');
    for (var i = 0; hook && typeof hook === 'object' && i < 40; i++, hook = read(hook, 'next')) {
      var v = read(hook, 'memoizedState');
      var candidates = [v, read(v, 'current'), Array.isArray(v) ? v[0] : undefined];
      for (var c = 0; c < candidates.length; c++) {
        var st = read(candidates[c], '_touchState');
        if (typeof st === 'string') return st;
      }
    }
    return null;
  }

  // Copies a value into plain JSON data: no functions, symbols, BigInts or cycles, bounded in size.
  function json(v, depth, seen) {
    var type = typeof v;
    if (v === null || type === 'boolean') return v;
    if (type === 'number') return isFinite(v) ? v : null;
    if (type === 'string') return text(v);
    if (type === 'bigint') return text(v);
    if (type !== 'object') return undefined;
    if (depth > MAX_DEPTH || seen.indexOf(v) >= 0) return null;
    var getValue = read(v, '__getValue');
    if (typeof getValue === 'function') {
      try {
        return json(getValue.call(v), depth + 1, seen);
      } catch (e) {
        return null;
      }
    }
    seen.push(v);
    var out;
    try {
      if (Array.isArray(v)) {
        out = [];
        var len = Math.min(v.length, MAX_ITEMS);
        for (var i = 0; i < len; i++) {
          var item = json(read(v, i), depth + 1, seen);
          out.push(item === undefined ? null : item);
        }
      } else {
        out = {};
        var frozen = Object.isFrozen(v);
        var keys = Object.keys(v);
        var count = 0;
        for (var j = 0; j < keys.length && count < MAX_KEYS; j++) {
          var k = keys[j];
          if (k === 'children' || k.charAt(0) === '_') continue;
          // Accessors are app code (a Reanimated shared value's .value reads the UI runtime from
          // here): never call them, except on frozen objects. React Native's dev builds freeze
          // every prop object they render (deepFreezeAndThrowOnMutationInDev), turning each key of
          // an inline object (style={[s.a, {fontSize: 11}]}, accessibilityState={{disabled}}) into
          // an identity getter with a throwing setter; a frozen object cannot be a shared value.
          var desc = Object.getOwnPropertyDescriptor(v, k);
          if (desc && (desc.get || desc.set) && !(desc.get && desc.enumerable && frozen)) continue;
          var value = json(read(v, k), depth + 1, seen);
          if (value !== undefined) {
            out[k] = value;
            count++;
          }
        }
      }
    } catch (e) {
      out = null;
    }
    seen.pop();
    return out;
  }

  try {
    var hook = g.__REACT_DEVTOOLS_GLOBAL_HOOK__;
    if (!hook || typeof hook !== 'object') return JSON.stringify({ error: 'no-devtools-hook', nodes: [] });

    var seenRoots = g.__uiTreeQueryRoots;
    if (!seenRoots || typeof seenRoots.add !== 'function') {
      seenRoots = new Set();
      try {
        Object.defineProperty(g, '__uiTreeQueryRoots', { value: seenRoots, configurable: true });
      } catch (e) {}
    }
    if (!read(hook, '__uiTreeQueryPatched')) {
      var orig = read(hook, 'onCommitFiberRoot');
      try {
        hook.onCommitFiberRoot = function (id, root) {
          if (root && typeof root === 'object' && seenRoots.size < 50) seenRoots.add(root);
          return typeof orig === 'function' ? orig.apply(this, arguments) : undefined;
        };
        hook.__uiTreeQueryPatched = true;
      } catch (e) {}
    }

    var roots = [];
    var addRoot = function (r) {
      if (r && typeof r === 'object' && roots.indexOf(r) < 0 && roots.length < 50) roots.push(r);
    };
    try {
      var renderers = read(hook, 'renderers');
      var getRoots = read(hook, 'getFiberRoots');
      if (renderers && typeof renderers.forEach === 'function' && typeof getRoots === 'function') {
        renderers.forEach(function (_, id) {
          try {
            var set = getRoots.call(hook, id);
            if (set && typeof set.forEach === 'function') set.forEach(addRoot);
          } catch (e) {}
        });
      }
    } catch (e) {}
    seenRoots.forEach(addRoot);

    var fum = g.nativeFabricUIManager;
    var rect = function (sn, withTransform) {
      var node = read(sn, 'node');
      var fn = read(fum, 'getBoundingClientRect');
      if (!node || typeof fn !== 'function') return null;
      try {
        var r = fn.call(fum, node, withTransform);
        if (!r || r.length !== 4) return null;
        var out = [];
        for (var i = 0; i < 4; i++) {
          var n = Number(r[i]);
          out.push(isFinite(n) ? n : 0);
        }
        return out;
      } catch (e) {
        return null;
      }
    };
    var rootTag = function (f) {
      var ci = read(read(f, 'stateNode'), 'containerInfo');
      if (typeof ci === 'number') return isFinite(ci) ? ci : null;
      var tag = read(ci, 'containerTag');
      return typeof tag === 'number' && isFinite(tag) ? tag : null;
    };

    // Iterative depth-first walk; a visited set stops cycles and MAX_NODES bounds the output.
    var nodes = [];
    var visited = new Set();
    var stack = [];
    for (var r = roots.length - 1; r >= 0; r--) stack.push([read(roots[r], 'current'), -1]);
    var truncated = false;
    while (stack.length) {
      var entry = stack.pop();
      var f = entry[0];
      if (!f || typeof f !== 'object' || visited.has(f)) continue;
      if (nodes.length >= MAX_NODES) {
        truncated = true;
        break;
      }
      visited.add(f);
      var kind = read(f, 'tag');
      kind = typeof kind === 'number' && isFinite(kind) ? kind : -1;
      var sn = read(f, 'stateNode');
      var canonical = read(sn, 'canonical');
      var nativeTag = read(canonical, 'nativeTag');
      var props = read(f, 'memoizedProps');
      var index = nodes.length;
      nodes.push({
        parent: entry[1],
        kind: kind,
        type: name(read(f, 'type'), 0),
        tag: typeof nativeTag === 'number' && isFinite(nativeTag) ? nativeTag : null,
        // Only host views' props are used (layout, style, test ids, handlers). Composite components
        // can hold app data (lists, stores, navigation state): copying it costs JS-thread time.
        props: kind === 5 ? json(props, 0, []) : null,
        text: kind === 6 ? text(props) : null,
        rect: kind === 5 ? rect(sn, true) : null,
        box: kind === 5 ? rect(sn, false) : null,
        rootTag: kind === 3 ? rootTag(f) : null,
        handlers: kind === 5 ? handlers(props) : null,
        pressState: kind === 0 || kind === 11 || kind === 14 || kind === 15 ? pressState(f) : null
      });
      // Push siblings first so children are visited first, keeping pre-order for the C++ core.
      var sibling = read(f, 'sibling');
      if (sibling) stack.push([sibling, entry[1]]);
      var child = read(f, 'child');
      if (child) stack.push([child, index]);
    }

    return JSON.stringify({ error: roots.length ? (truncated ? 'truncated' : null) : 'no-fiber-roots', nodes: nodes });
  } catch (e) {
    try {
      return JSON.stringify({ error: 'walker-failed: ' + text(e && e.message), nodes: [] });
    } catch (e2) {
      return '{"error":"walker-failed","nodes":[]}';
    }
  }
})
