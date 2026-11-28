// Evaluated by the native module for the `tap` and `scroll` commands, the only commands that change
// the app. Each one acts the way a user would and nothing more: `tap` calls the onPress handler of the
// element with the test id (or its nearest pressable ancestor); `scroll` sends a ScrollView its own
// scrollTo / scrollToEnd command. Every read of app-owned objects is guarded and the result is JSON.
(function (params) {
  var g = globalThis;
  var MAX_FIBERS = 50000;

  function read(o, k) {
    try {
      return o == null ? undefined : o[k];
    } catch (e) {
      return undefined;
    }
  }

  function out(o) {
    try {
      return JSON.stringify(o);
    } catch (e) {
      return '{"ok":false,"error":"result not serializable"}';
    }
  }

  function name(t, depth) {
    if (t == null || depth > 3) return null;
    if (typeof t === 'string') return t;
    var n = read(t, 'displayName') || read(t, 'name');
    if (typeof n === 'string' && n) return n;
    var render = read(t, 'render');
    if (render) return name(render, depth + 1);
    var inner = read(t, 'type');
    return inner && inner !== t ? name(inner, depth + 1) : null;
  }

  function fail(msg) {
    return out({ ok: false, error: msg });
  }

  try {
    var p = params && typeof params === 'object' ? params : {};
    var action = p.action;
    var id = p.testID;
    if (action !== 'tap' && action !== 'scroll') return fail('unknown action');
    if (typeof id !== 'string' || !id) return fail('testID is required');

    var hook = read(g, '__REACT_DEVTOOLS_GLOBAL_HOOK__');
    var roots = [];
    var addRoot = function (r) {
      if (r && typeof r === 'object' && roots.indexOf(r) < 0 && roots.length < 50) roots.push(r);
    };
    try {
      var renderers = read(hook, 'renderers');
      var getRoots = read(hook, 'getFiberRoots');
      if (renderers && typeof renderers.forEach === 'function' && typeof getRoots === 'function') {
        renderers.forEach(function (_, rid) {
          try {
            var set = getRoots.call(hook, rid);
            if (set && typeof set.forEach === 'function') set.forEach(addRoot);
          } catch (e) {}
        });
      }
      var seen = read(g, '__uiTreeQueryRoots');
      if (seen && typeof seen.forEach === 'function') seen.forEach(addRoot);
    } catch (e) {}
    if (!roots.length) return fail('no React roots found');

    // Mounted host elements (fiber tag 5) whose testID matches exactly.
    var found = [];
    var visited = new Set();
    var stack = [];
    for (var r = 0; r < roots.length; r++) stack.push(read(roots[r], 'current'));
    while (stack.length && visited.size < MAX_FIBERS) {
      var f = stack.pop();
      if (!f || typeof f !== 'object' || visited.has(f)) continue;
      visited.add(f);
      if (read(f, 'tag') === 5 && read(read(f, 'memoizedProps'), 'testID') === id) found.push(f);
      var sib = read(f, 'sibling');
      if (sib) stack.push(sib);
      var child = read(f, 'child');
      if (child) stack.push(child);
    }
    if (!found.length) return fail('No mounted element has testID "' + id + '"');
    var index = typeof p.index === 'number' ? p.index : null;
    if (found.length > 1 && index === null) {
      return fail(found.length + ' mounted elements have testID "' + id + '"; pick one with index 0-' + (found.length - 1));
    }
    var target = found[index || 0];
    if (!target) return fail('index ' + index + ' is out of range; ' + found.length + ' element(s) have testID "' + id + '"');

    if (action === 'tap') {
      for (var a = target, depth = 0; a && depth < 40; a = read(a, 'return'), depth++) {
        var props = read(a, 'memoizedProps');
        var onPress = read(props, 'onPress');
        if (typeof onPress !== 'function') continue;
        if (read(props, 'disabled') === true) return fail('"' + id + '" is disabled');
        var now = Date.now();
        var event = {
          type: 'press',
          nativeEvent: { timestamp: now, pageX: 0, pageY: 0, locationX: 0, locationY: 0, target: null, identifier: 0, changedTouches: [], touches: [] },
          currentTarget: null,
          target: null,
          timeStamp: now,
          persist: function () {},
          preventDefault: function () {},
          stopPropagation: function () {},
          isDefaultPrevented: function () { return false; },
          isPropagationStopped: function () { return false; }
        };
        onPress.call(null, event);
        return out({ ok: true, action: 'tap', testID: id, handler: name(read(a, 'type'), 0), depth: depth });
      }
      return fail('"' + id + '" and its ancestors have no onPress handler');
    }

    // scroll: the element must be the ScrollView itself (ScrollView passes testID to its host view).
    var type = name(read(target, 'type'), 0) || '';
    if (type.indexOf('ScrollView') < 0) return fail('"' + id + '" is a ' + type + ', not a ScrollView');
    var fum = read(g, 'nativeFabricUIManager');
    var dispatch = read(fum, 'dispatchCommand');
    var node = read(read(target, 'stateNode'), 'node');
    if (typeof dispatch !== 'function' || !node) return fail('scrolling needs the new architecture (Fabric)');
    var animated = p.animated === true;
    if (p.to === 'end') {
      dispatch.call(fum, node, 'scrollToEnd', [animated]);
    } else {
      var x = typeof p.x === 'number' && isFinite(p.x) ? p.x : 0;
      var y = typeof p.y === 'number' && isFinite(p.y) ? p.y : 0;
      dispatch.call(fum, node, 'scrollTo', [x, y, animated]);
    }
    return out({ ok: true, action: 'scroll', testID: id, type: type });
  } catch (e) {
    var m = null;
    try {
      m = String(e && e.message);
    } catch (e2) {}
    return fail('action failed: ' + m);
  }
})
