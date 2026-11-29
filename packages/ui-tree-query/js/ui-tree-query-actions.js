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
    if (action !== 'tap' && action !== 'scroll' && action !== 'route') return fail('unknown action');
    if (action !== 'route' && (typeof id !== 'string' || !id)) return fail('testID is required');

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

    // The navigation state (React Navigation, which expo-router uses): the outermost navigator view
    // gets it as its `state` prop, nested navigators' states inside its routes. Read only.
    if (action === 'route') {
      var isState = function (st) {
        var rs = read(st, 'routes');
        return rs && typeof rs.length === 'number' && rs.length > 0 && typeof read(st, 'index') === 'number' && typeof read(rs[0], 'name') === 'string';
      };
      var rootState = null;
      var rstack = [];
      var rvisited = 0;
      for (var rr = 0; rr < roots.length; rr++) rstack.push(read(roots[rr], 'current'));
      while (rstack.length && rvisited < MAX_FIBERS && !rootState) {
        var rf = rstack.pop();
        if (!rf || typeof rf !== 'object') continue;
        rvisited++;
        var st = read(read(rf, 'memoizedProps'), 'state');
        if (isState(st)) { rootState = st; break; }
        var rsib = read(rf, 'sibling');
        if (rsib) rstack.push(rsib);
        var rchild = read(rf, 'child');
        if (rchild) rstack.push(rchild);
      }
      if (!rootState) return out({ ok: true, action: 'route', found: false });
      var paramsOf = function (pv) {
        try {
          var j = JSON.stringify(pv);
          return j && j.length <= 500 ? JSON.parse(j) : undefined;
        } catch (e) {
          return undefined;
        }
      };
      var navigators = [];
      var focused = [];
      for (var level = 0, cur = rootState; cur && isState(cur) && level < 12; level++) {
        var routes = read(cur, 'routes');
        var index = read(cur, 'index');
        var list = [];
        for (var ri = 0; ri < routes.length && ri < 50; ri++) {
          list.push({ name: String(read(routes[ri], 'name')), key: String(read(routes[ri], 'key')), params: paramsOf(read(routes[ri], "params")) });
        }
        navigators.push({ type: String(read(cur, 'type') || 'unknown'), index: index, routes: list });
        var top = routes[index];
        if (!top) break;
        focused.push(String(read(top, 'name')));
        cur = read(top, 'state');
      }
      return out({ ok: true, action: 'route', found: true, focused: focused, navigators: navigators });
    }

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
    if (!found.length) return fail('No element has testID "' + id + '"');
    // A native tag picks one exact copy (the one the caller checked), whatever the walk order.
    if (typeof p.tag === 'number') {
      found = found.filter(function (f) { return read(read(read(f, 'stateNode'), 'canonical'), 'nativeTag') === p.tag; });
      if (!found.length) return fail('The element with testID "' + id + '" and tag ' + p.tag + ' is no longer mounted');
    }
    var index = typeof p.index === 'number' && typeof p.tag !== 'number' ? p.index : null;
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
