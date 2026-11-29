'use strict';

const http = require('http');
const fs = require('fs');
const path = require('path');
const { EventEmitter } = require('events');
const { WebSocketServer } = require('ws');
const { Registry, httpError } = require('./registry');

const COMMANDS = new Set(['ping', 'tree', 'measure', 'fits', 'squeezed', 'testids', 'styles', 'screenshot', 'fps', 'trace', 'covered', 'layers', 'touchmap', 'pressstate', 'align', 'perf', 'perfnodes', 'scrollstate', 'route', 'screens', 'open', 'back', 'touch', 'gesture', 'tap', 'scroll', 'focus', 'type', 'blur']);
const WEB_ROOT = path.join(__dirname, '..', 'web');
const STATIC = { '/': 'index.html', '/app.js': 'app.js', '/geometry.js': 'geometry.js', '/style.css': 'style.css' };
const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8' };
const MAX_BODY = 1 << 20;
const MAX_DRAIN = 16 << 20;
const MAX_MESSAGE = 64 << 20;

/** Parses an app message; returns null for anything that is not a JSON object. */
function parseMessage(data) {
  let msg;
  try {
    msg = JSON.parse(typeof data === 'string' ? data : data.toString('utf8'));
  } catch {
    return null;
  }
  return msg && typeof msg === 'object' && !Array.isArray(msg) ? msg : null;
}

/** Screenshot options: scale 0.1-4 (1 = one pixel per pt/dp), quality 0.1-1 (JPEG), format jpeg|png. */
function validateScreenshot(o, where) {
  if (o === true) return {};
  if (!o || typeof o !== 'object' || Array.isArray(o)) throw httpError(400, `${where} must be true or an object`);
  const out = {};
  for (const [k, v] of Object.entries(o)) {
    if (k === 'scale' || k === 'quality') {
      const [min, max] = k === 'scale' ? [0.1, 4] : [0.1, 1];
      if (typeof v !== 'number' || !Number.isFinite(v) || v < min || v > max) throw httpError(400, `${where}.${k} must be a number from ${min} to ${max}`);
      out[k] = v;
    } else if (k === 'format') {
      if (v !== 'jpeg' && v !== 'png') throw httpError(400, `${where}.format must be "jpeg" or "png"`);
      out.format = v;
    } else {
      throw httpError(400, `Unknown ${where} field "${k}"`);
    }
  }
  return out;
}

const FPS_ACTIONS = ['show', 'hide', 'start', 'stop', 'read', 'list', 'status'];

/** fps: {action, id? (recording id), interval? (sample interval in ms, 50-10000)}. */
function validateFps(params) {
  const out = {};
  for (const [k, v] of Object.entries(params)) {
    if (k === 'action') {
      if (!FPS_ACTIONS.includes(v)) throw httpError(400, `action must be one of ${FPS_ACTIONS.join(', ')}`);
      out.action = v;
    } else if (k === 'id') {
      if (typeof v !== 'string' || !/^[A-Za-z0-9-]{1,64}$/.test(v)) throw httpError(400, 'id must be a recording id such as fps-1');
      out.id = v;
    } else if (k === 'interval') {
      if (typeof v !== 'number' || !Number.isFinite(v) || v < 50 || v > 10000) throw httpError(400, 'interval must be a number of milliseconds from 50 to 10000');
      out.interval = v;
    } else {
      throw httpError(400, `Unknown fps field "${k}"`);
    }
  }
  return out;
}

/** Validates command params from the API; returns a plain object or throws a 400. */
/** tap: { testID, index? }; scroll: { testID, index?, x?, y?, to?: "start"|"end", animated? }. */
function validateAction(params, cmd) {
  const out = {};
  for (const k of Object.keys(params)) {
    if (!['testID', 'index', 'tag', ...(cmd === 'scroll' ? ['x', 'y', 'to', 'animated'] : [])].includes(k)) throw httpError(400, `Unknown ${cmd} field "${k}"`);
  }
  if (typeof params.testID !== 'string' || !params.testID || params.testID.length > 256) throw httpError(400, `${cmd} needs a testID (1-256 characters)`);
  out.testID = params.testID;
  if (params.tag !== undefined) {
    if (!Number.isInteger(params.tag) || params.tag < 0) throw httpError(400, 'tag must be a whole number');
    out.tag = params.tag;
  }
  if (params.index !== undefined) {
    if (!Number.isInteger(params.index) || params.index < 0 || params.index > 10000) throw httpError(400, 'index must be a whole number from 0 to 10000');
    out.index = params.index;
  }
  for (const k of ['x', 'y']) {
    if (params[k] === undefined) continue;
    if (typeof params[k] !== 'number' || !Number.isFinite(params[k]) || Math.abs(params[k]) > 1e7) throw httpError(400, `${k} must be a finite number`);
    out[k] = params[k];
  }
  if (params.to !== undefined) {
    if (params.to !== 'start' && params.to !== 'end') throw httpError(400, 'to must be "start" or "end"');
    out.to = params.to;
    if (params.to === 'start') { out.x = 0; out.y = 0; }
  }
  if (params.animated !== undefined) {
    if (typeof params.animated !== 'boolean') throw httpError(400, 'animated must be true or false');
    out.animated = params.animated;
  }
  return out;
}

/** focus: { testID, index? }; type: { testID, text, clear?, submit?, index? }; blur: { testID?, index? }. */
function validateTextInput(params, cmd) {
  const allowed = cmd === 'type' ? ['testID', 'index', 'text', 'clear', 'submit'] : ['testID', 'index'];
  for (const k of Object.keys(params)) if (!allowed.includes(k)) throw httpError(400, `Unknown ${cmd} field "${k}"`);
  const out = {};
  if (params.testID !== undefined || cmd !== 'blur') {
    if (typeof params.testID !== 'string' || !params.testID || params.testID.length > 256) throw httpError(400, `${cmd} needs a testID (1-256 characters)`);
    out.testID = params.testID;
  }
  if (params.index !== undefined) {
    if (!Number.isInteger(params.index) || params.index < 0 || params.index > 10000) throw httpError(400, 'index must be a whole number from 0 to 10000');
    out.index = params.index;
  }
  if (cmd === 'type') {
    if (typeof params.text !== 'string' || params.text.length > 10000) throw httpError(400, 'type needs text (a string of at most 10000 characters)');
    out.text = params.text;
    for (const k of ['clear', 'submit']) {
      if (params[k] === undefined) continue;
      if (typeof params[k] !== 'boolean') throw httpError(400, `${k} must be true or false`);
      out[k] = params[k];
    }
  }
  return out;
}

const TRACE_ACTIONS = ['start', 'stop', 'list', 'dump', 'clear', 'watch'];
const TRACE_PROPS = ['frame', 'opacity', 'transform', 'backgroundColor', 'radius', 'shadow', 'elevation', 'all'];

function traceIds(v, field) {
  if (!Array.isArray(v) || !v.length || v.length > 64 || !v.every((x) => typeof x === 'string' && x.length > 0 && x.length <= 200)) {
    throw httpError(400, `${field} must be a non-empty array of test ids (globs with *)`);
  }
  return v;
}

function traceProps(v, field) {
  if (!Array.isArray(v) || !v.every((x) => TRACE_PROPS.includes(x))) throw httpError(400, `${field} must be an array of ${TRACE_PROPS.join(', ')}`);
  return v;
}

/** trace: {action, tag?, max?, capacity?, keep?, interpolations?, watch?, ids?, props?, raw?, limit?}. */
function validateTrace(params) {
  const out = {};
  const num = (k, lo, hi) => {
    const v = params[k];
    if (typeof v !== 'number' || !Number.isFinite(v) || v < lo || v > hi) throw httpError(400, `${k} must be a number from ${lo} to ${hi}`);
    out[k] = v;
  };
  for (const [k, v] of Object.entries(params)) {
    if (k === 'action') {
      if (!TRACE_ACTIONS.includes(v)) throw httpError(400, `action must be one of ${TRACE_ACTIONS.join(', ')}`);
      out.action = v;
    } else if (k === 'tag') {
      if (typeof v !== 'string' || !v || v.length > 63) throw httpError(400, 'tag must be a string of 1 to 63 characters');
      out.tag = v;
    } else if (k === 'max') num(k, 50, 300000);
    else if (k === 'capacity') num(k, 256, 262144);
    else if (k === 'limit') num(k, 1, 1000000);
    else if (k === 'keep') {
      if (v !== 'first' && v !== 'last') throw httpError(400, 'keep must be "first" or "last"');
      out.keep = v;
    } else if (k === 'interpolations' || k === 'raw') {
      if (typeof v !== 'boolean') throw httpError(400, `${k} must be true or false`);
      out[k] = v;
    } else if (k === 'ids') out.ids = traceIds(v, 'ids');
    else if (k === 'props') out.props = traceProps(v, 'props');
    else if (k === 'watch') {
      if (!v || typeof v !== 'object' || Array.isArray(v)) throw httpError(400, 'watch must be {ids, props?}');
      out.watch = { ids: traceIds(v.ids, 'watch.ids') };
      if (v.props !== undefined) out.watch.props = traceProps(v.props, 'watch.props');
    } else throw httpError(400, `Unknown trace field "${k}"`);
  }
  if (!out.action) out.action = 'list';
  if ((out.action === 'start' || out.action === 'watch') && !out.tag) throw httpError(400, `trace ${out.action} needs a tag`);
  if (out.action === 'watch' && !out.ids) throw httpError(400, 'trace watch needs ids');
  return out;
}

/** touch: {phase: down|move|up|cancel, x, y} in screen pt/dp: one native touch event. */
function validateTouch(params) {
  const out = {};
  for (const [k, v] of Object.entries(params)) {
    if (k === 'phase') {
      if (!['down', 'move', 'up', 'cancel', 'await'].includes(v)) throw httpError(400, 'phase must be down, move, up, cancel or await');
      out.phase = v;
    } else if (k === 'label') {
      if (typeof v !== 'string' || v.length > 200) throw httpError(400, 'label must be a string of at most 200 characters');
      out.label = v;
    } else if (k === 'liftAfterMs') {
      if (typeof v !== 'number' || !(v >= 0 && v <= 30000)) throw httpError(400, 'liftAfterMs must be 0 to 30000');
      out.liftAfterMs = v;
    } else if (k === 'liftPhase') {
      if (v !== 'up' && v !== 'cancel') throw httpError(400, 'liftPhase must be up or cancel');
      out.liftPhase = v;
    } else if (k === 'x' || k === 'y') {
      if (typeof v !== 'number' || !Number.isFinite(v)) throw httpError(400, `${k} must be a number`);
      out[k] = v;
    } else throw httpError(400, `Unknown touch field "${k}"`);
  }
  if (out.phase === 'await') return { phase: 'await' };
  if (!out.phase || out.x === undefined || out.y === undefined) throw httpError(400, 'touch needs phase, x and y');
  if (out.liftAfterMs !== undefined && out.phase !== 'down') throw httpError(400, 'liftAfterMs goes with phase down');
  return out;
}

/**
 * {strokes: [{points: [{t, x, y, ease?}], cancel?}]}: shape and limits here, the rest (time order,
 * easing names) in the app's core, which answers with the exact problem.
 */
function validateGesture(params) {
  const strokes = params.strokes;
  if (!Array.isArray(strokes) || !strokes.length) throw httpError(400, 'gesture needs strokes: [{points: [{t, x, y}]}]');
  if (strokes.length > 10) throw httpError(400, 'at most 10 strokes');
  for (const k of Object.keys(params)) if (k !== 'strokes' && k !== 'settle' && k !== 'label') throw httpError(400, `Unknown gesture field "${k}"`);
  if (params.label !== undefined && (typeof params.label !== 'string' || params.label.length > 200)) throw httpError(400, 'label must be a string of at most 200 characters');
  // settle: after the fingers lift, the device waits until nothing on screen moves.
  let settle;
  if (params.settle !== undefined) {
    const st = params.settle;
    if (!st || typeof st !== 'object' || Array.isArray(st)) throw httpError(400, 'settle must be an object');
    settle = {};
    for (const [k, v] of Object.entries(st)) {
      if (k === 'maxMs' || k === 'quietMs') {
        const [lo, hi] = k === 'maxMs' ? [100, 10000] : [50, 1000];
        if (typeof v !== 'number' || !Number.isFinite(v) || v < lo || v > hi) throw httpError(400, `settle.${k} must be between ${lo} and ${hi}`);
        settle[k] = v;
      } else if (k === 'scroll') {
        if (!Array.isArray(v) || v.length > 50 || !v.every((t) => Number.isInteger(t) && t > 0)) throw httpError(400, 'settle.scroll must be up to 50 native tags');
        settle.scroll = v;
      } else throw httpError(400, `Unknown settle field "${k}"`);
    }
  }
  const out = [];
  for (const [i, s] of strokes.entries()) {
    if (!s || typeof s !== 'object' || !Array.isArray(s.points) || !s.points.length) throw httpError(400, `strokes[${i}] needs points`);
    if (s.points.length > 4000) throw httpError(400, `strokes[${i}] has more than 4000 points`);
    const points = s.points.map((p, k) => {
      const ok = p && ['t', 'x', 'y'].every((f) => typeof p[f] === 'number' && Number.isFinite(p[f]));
      if (!ok) throw httpError(400, `strokes[${i}].points[${k}] needs numbers t, x, y`);
      if (p.t < 0 || p.t > 120000) throw httpError(400, `strokes[${i}].points[${k}].t must be between 0 and 120000 ms`);
      return p.ease === undefined ? { t: p.t, x: p.x, y: p.y } : { t: p.t, x: p.x, y: p.y, ease: String(p.ease) };
    });
    out.push(s.cancel ? { points, cancel: true } : { points });
  }
  const res = settle ? { strokes: out, settle } : { strokes: out };
  if (params.label !== undefined) res.label = params.label;
  return res;
}

/** How long a gesture plays: the server waits that long plus the usual timeout for the answer. */
function gestureMs(params) {
  let end = 0;
  for (const s of (params && params.strokes) || []) for (const p of s.points || []) end = Math.max(end, p.t);
  return end + ((params && params.settle && params.settle.maxMs) || 0);
}

function validateParams(params, cmd) {
  if (params == null) params = {};
  if (typeof params !== 'object' || Array.isArray(params)) throw httpError(400, 'params must be a JSON object');
  if (cmd === 'screenshot') return validateScreenshot(params, 'params');
  if (cmd === 'fps') return validateFps(params);
  if (cmd === 'trace') return validateTrace(params);
  if (cmd === 'tap' || cmd === 'scroll') return validateAction(params, cmd);
  if (cmd === 'touch') return validateTouch(params);
  if (cmd === 'scrollstate') {
    for (const k of Object.keys(params)) if (k !== 'tags') throw httpError(400, `Unknown scrollstate field "${k}"`);
    if (params.tags === undefined) return {};
    if (!Array.isArray(params.tags) || params.tags.length > 50 || !params.tags.every((t) => Number.isInteger(t) && t > 0)) throw httpError(400, 'tags must be a list of view tags');
    return { tags: params.tags };
  }
  if (cmd === 'route' || cmd === 'screens' || cmd === 'back') {
    for (const k of Object.keys(params)) throw httpError(400, `Unknown ${cmd} field "${k}"`);
    return {};
  }
  if (cmd === 'open') {
    for (const k of Object.keys(params)) if (k !== 'url') throw httpError(400, `Unknown open field "${k}"`);
    if (typeof params.url !== 'string' || !/^[a-z][a-z0-9+.-]*:/i.test(params.url) || params.url.length > 2048) throw httpError(400, 'open needs url: a deep link such as myapp://budgets');
    return { url: params.url };
  }
  if (cmd === 'gesture') return validateGesture(params);
  if (cmd === 'perf') {
    const out = {};
    for (const [k, v] of Object.entries(params)) {
      if (k === 'action') {
        if (!['start', 'stop', 'status', 'mark', 'dump'].includes(v)) throw httpError(400, 'perf action must be start, stop, status, mark or dump');
        out.action = v;
      } else if (k === 'tag' || k === 'label') {
        if (typeof v !== 'string' || !v || v.length > 200) throw httpError(400, `${k} must be a non-empty string of at most 200 characters`);
        out[k] = v;
      } else throw httpError(400, `Unknown perf field "${k}"`);
    }
    if (!out.action) throw httpError(400, 'perf needs action');
    return out;
  }
  if (cmd === 'focus' || cmd === 'type' || cmd === 'blur') return validateTextInput(params, cmd);
  const out = {};
  if (params.diffsOnly !== undefined) {
    if (typeof params.diffsOnly !== 'boolean') throw httpError(400, 'diffsOnly must be true or false');
    out.diffsOnly = params.diffsOnly;
  }
  if (params.wraps !== undefined) {
    if (typeof params.wraps !== 'boolean') throw httpError(400, 'wraps must be true or false');
    out.wraps = params.wraps;
  }
  if (params.screenshot !== undefined && params.screenshot !== false) out.screenshot = validateScreenshot(params.screenshot, 'screenshot');
  if (params.visibleOnly !== undefined) {
    if (typeof params.visibleOnly !== 'boolean') throw httpError(400, 'visibleOnly must be true or false');
    out.visibleOnly = params.visibleOnly;
  }
  if (params.at !== undefined) {
    const at = params.at;
    if (!at || typeof at !== 'object' || !Number.isFinite(at.x) || !Number.isFinite(at.y)) throw httpError(400, 'at must be {x, y} in pt/dp');
    out.at = { x: at.x, y: at.y };
  }
  if (cmd === 'layers' && !out.at) throw httpError(400, 'layers needs at: {x, y}');
  if (params.target !== undefined) {
    if (typeof params.target !== 'string' || !params.target) throw httpError(400, 'target must be a test id');
    out.target = params.target;
  }
  if (params.nodes !== undefined) {
    if (!Array.isArray(params.nodes) || params.nodes.length > 200 || !params.nodes.every((n) => typeof n === 'string' && n && n.length <= 200)) throw httpError(400, 'nodes must be a list of test ids or globs');
    out.nodes = params.nodes;
  }
  if (params.axis !== undefined) {
    if (!['x', 'y', 'both'].includes(params.axis)) throw httpError(400, 'axis must be x, y or both');
    out.axis = params.axis;
  }
  if (params.expect !== undefined) {
    if (!['left', 'center', 'right', 'top', 'bottom', 'start', 'end'].includes(params.expect)) throw httpError(400, 'expect must be left, center, right, top, bottom, start or end');
    out.expect = params.expect;
  }
  if (cmd === 'align' && !out.target) throw httpError(400, 'align needs target: the parent test id');
  if (params.targetTag !== undefined) {
    if (!Number.isInteger(params.targetTag) || params.targetTag < 0) throw httpError(400, 'targetTag must be a whole number');
    out.targetTag = params.targetTag;
  }
  if (params.targetIndex !== undefined) {
    if (!Number.isInteger(params.targetIndex) || params.targetIndex < 0) throw httpError(400, 'targetIndex must be a whole number');
    out.targetIndex = params.targetIndex;
  }
  if (params.min !== undefined) {
    if (typeof params.min !== 'number' || !(params.min >= 0 && params.min <= 1)) throw httpError(400, 'min must be a share from 0 to 1');
    out.min = params.min;
  }
  if (params.all !== undefined) {
    if (typeof params.all !== 'boolean') throw httpError(400, 'all must be true or false');
    out.all = params.all;
  }
  if (params.match !== undefined) {
    const m = params.match;
    if (!m || typeof m !== 'object' || Array.isArray(m)) throw httpError(400, 'match must be an object');
    out.match = {};
    for (const [k, v] of Object.entries(m)) {
      if (k === 'tag') {
        if (!Number.isInteger(v)) throw httpError(400, 'match.tag must be an integer');
        out.match.tag = v;
      } else if (['testID', 'type', 'owner', 'text'].includes(k)) {
        if (typeof v !== 'string') throw httpError(400, `match.${k} must be a string`);
        out.match[k] = v;
      } else {
        throw httpError(400, `Unknown match field "${k}"`);
      }
    }
  }
  return out;
}

function createServer({ port = 8347, host = '127.0.0.1', timeoutMs = 10000, log = () => {}, registry = new Registry() } = {}) {
  const events = new EventEmitter();
  const pending = new Map();
  let nextId = 1;
  registry.load();

  const changed = () => events.emit('devices', registry.list());

  function request(selector, cmd, params = {}) {
    let device;
    let clean;
    try {
      if (!COMMANDS.has(cmd)) throw httpError(400, `Unknown command "${cmd}"`);
      clean = validateParams(params, cmd);
      device = registry.resolve(selector);
    } catch (e) {
      return Promise.reject(e);
    }
    const socket = registry.socketOf(device.id);
    return new Promise((resolve, reject) => {
      const id = nextId++;
      const started = Date.now();
      const limit = timeoutMs + (cmd === 'gesture' ? gestureMs(clean) : 0);
      const timer = setTimeout(() => {
        pending.delete(id);
        reject(httpError(504, `${device.id} did not answer "${cmd}" within ${limit / 1000}s`));
      }, limit);
      pending.set(id, {
        socket,
        done: (msg) => {
          clearTimeout(timer);
          resolve({ ...msg, device: device.id, app: device.appName, ms: Date.now() - started });
        },
      });
      socket.send(JSON.stringify({ id, cmd, params: clean }));
    });
  }

  const wss = new WebSocketServer({ noServer: true, maxPayload: MAX_MESSAGE });
  wss.on('connection', (socket) => {
    socket.on('message', (data) => {
      const msg = parseMessage(data);
      if (!msg) return;
      if (msg.type === 'hello') {
        const result = registry.connect(msg, socket);
        if (!result) return;
        if (result.replaced) result.replaced.terminate();
        log(`connected    ${result.record.id}  ${result.record.appName || result.record.bundleId} ${result.record.appVersion || ''} · ${result.record.os || result.record.platform} · ${result.record.deviceName || ''}`);
        changed();
      } else if (msg.type === 'response') {
        const entry = pending.get(msg.id);
        if (!entry || entry.socket !== socket) return;
        pending.delete(msg.id);
        registry.touch(socket);
        entry.done(msg);
      }
    });
    socket.on('close', () => {
      const record = registry.disconnect(socket);
      if (!record) return;
      for (const [id, entry] of pending) {
        if (entry.socket === socket) {
          pending.delete(id);
          entry.done({ type: 'response', id, ok: false, error: `${record.id} disconnected before answering` });
        }
      }
      log(`disconnected ${record.id}`);
      changed();
    });
    socket.on('error', () => {});
  });

  // An oversized body is drained (up to a hard cap) before answering, so the client
  // receives the 413 instead of a reset connection.
  async function readBody(req) {
    let body = '';
    let received = 0;
    for await (const chunk of req) {
      received += chunk.length;
      if (received > MAX_DRAIN) {
        req.destroy();
        throw httpError(413, 'Request body is too large');
      }
      if (received <= MAX_BODY) body += chunk;
    }
    if (received > MAX_BODY) throw httpError(413, 'Request body is too large');
    if (!body) return {};
    try {
      return JSON.parse(body);
    } catch {
      throw httpError(400, 'Request body must be JSON');
    }
  }

  const server = http.createServer(async (req, res) => {
    const json = (status, body) => {
      if (res.headersSent) return;
      res.writeHead(status, { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' });
      res.end(JSON.stringify(body));
    };
    try {
      const url = new URL(req.url, 'http://localhost');
      if (req.method === 'GET' && STATIC[url.pathname]) {
        const file = path.join(WEB_ROOT, STATIC[url.pathname]);
        res.writeHead(200, { 'content-type': TYPES[path.extname(file)], 'cache-control': 'no-store' });
        return fs.createReadStream(file).pipe(res);
      }
      if (url.pathname === '/api/devices') {
        if (req.method === 'GET') return json(200, registry.list());
        if (req.method === 'DELETE') {
          const removed = registry.prune();
          changed();
          return json(200, { removed });
        }
        throw httpError(405, 'Use GET or DELETE');
      }
      const forget = url.pathname.match(/^\/api\/devices\/([A-Za-z0-9-]+)$/);
      if (forget && req.method === 'DELETE') {
        registry.forget(forget[1]);
        changed();
        return json(200, { removed: 1 });
      }
      if (url.pathname === '/api/events') {
        res.writeHead(200, { 'content-type': 'text/event-stream', 'cache-control': 'no-store', connection: 'keep-alive' });
        const send = (list) => res.write(`event: devices\ndata: ${JSON.stringify(list)}\n\n`);
        send(registry.list());
        events.on('devices', send);
        const ping = setInterval(() => res.write(': keep-alive\n\n'), 25000);
        req.on('close', () => {
          clearInterval(ping);
          events.off('devices', send);
        });
        return;
      }
      const m = url.pathname.match(/^\/api\/([a-z]+)$/);
      if (m) {
        if (req.method !== 'GET' && req.method !== 'POST') throw httpError(405, 'Use GET or POST');
        let params = {};
        if (req.method === 'POST') params = await readBody(req);
        else if (url.searchParams.has('params')) {
          try {
            params = JSON.parse(url.searchParams.get('params'));
          } catch {
            throw httpError(400, 'params must be JSON');
          }
        }
        return json(200, await request(url.searchParams.get('device') || undefined, m[1], params));
      }
      throw httpError(404, 'Not found');
    } catch (e) {
      json(e.status || 500, { error: e.message });
    }
  });

  server.on('upgrade', (req, socket, head) => {
    wss.handleUpgrade(req, socket, head, (ws) => wss.emit('connection', ws, req));
  });

  return {
    events,
    registry,
    devices: () => registry.list(),
    request,
    address: () => server.address(),
    listen: () =>
      new Promise((resolve, reject) => {
        server.once('error', reject);
        server.listen(port, host, () => resolve(server.address()));
      }),
    close: () =>
      new Promise((resolve) => {
        for (const client of wss.clients) client.terminate();
        server.closeAllConnections?.();
        server.close(() => resolve());
      }),
    waitForDevice: (selector, ms) =>
      new Promise((resolve, reject) => {
        const attempt = () => {
          try {
            return registry.resolve(selector).id;
          } catch {
            return null;
          }
        };
        const ready = attempt();
        if (ready) return resolve(ready);
        const timer = setTimeout(() => {
          events.off('devices', check);
          reject(new Error(`No matching app connected within ${ms / 1000}s. Is a debug build with ui-tree-query running and pointed at port ${port}?`));
        }, ms);
        function check() {
          const id = attempt();
          if (!id) return;
          clearTimeout(timer);
          events.off('devices', check);
          resolve(id);
        }
        events.on('devices', check);
      }),
  };
}

module.exports = { createServer, COMMANDS, parseMessage, validateParams };
