'use strict';

const crypto = require('crypto');
const fs = require('fs');
const os = require('os');
const path = require('path');

const STRING_FIELDS = ['platform', 'bundleId', 'appName', 'appVersion', 'buildNumber', 'deviceId', 'deviceName', 'model', 'os', 'sessionId', 'units', 'label'];
const MAX_FIELD = 200;
const PUBLIC_FIELDS = ['id', 'label', 'appName', 'bundleId', 'appVersion', 'buildNumber', 'platform', 'os', 'deviceName', 'model', 'emulator', 'units', 'state', 'sessionId', 'firstSeenAt', 'connectedAt', 'lastSeenAt'];

function defaultStorePath() {
  return path.join(process.env.UITQ_HOME || path.join(os.homedir(), '.uitq'), 'devices.json');
}

/** Keeps only well-formed fields from an app's hello message; returns null when it cannot identify an app. */
function sanitizeHello(msg) {
  if (!msg || typeof msg !== 'object' || Array.isArray(msg)) return null;
  const out = {};
  for (const k of STRING_FIELDS) {
    const v = msg[k];
    if (typeof v === 'string' && v.length) out[k] = v.slice(0, MAX_FIELD);
  }
  if (typeof msg.emulator === 'boolean') out.emulator = msg.emulator;
  if (Number.isInteger(msg.protocol)) out.protocol = msg.protocol;
  if (!out.platform || !out.bundleId) return null;
  out.platform = out.platform.toLowerCase().replace(/[^a-z0-9]/g, '') || 'app';
  return out;
}

/** Stable id for one app install on one device: the same across restarts and reconnects. */
function deviceIdOf(hello) {
  const basis = `${hello.platform}\n${hello.deviceId || ''}\n${hello.bundleId}`;
  return `${hello.platform}-${crypto.createHash('sha256').update(basis).digest('hex').slice(0, 6)}`;
}

class Registry {
  constructor({ storePath = defaultStorePath(), persist = true, now = () => new Date().toISOString() } = {}) {
    this.storePath = storePath;
    this.persist = persist;
    this.now = now;
    this.records = new Map();
    this.sockets = new Map();
    this.saveTimer = null;
  }

  load() {
    if (!this.persist) return;
    let data;
    try {
      data = JSON.parse(fs.readFileSync(this.storePath, 'utf8'));
    } catch {
      return;
    }
    if (!Array.isArray(data)) return;
    for (const raw of data) {
      const hello = sanitizeHello(raw);
      if (!hello || typeof raw.id !== 'string' || raw.id !== deviceIdOf(hello)) continue;
      const times = {};
      for (const k of ['firstSeenAt', 'connectedAt', 'lastSeenAt']) if (typeof raw[k] === 'string') times[k] = raw[k];
      this.records.set(raw.id, { ...hello, ...times, id: raw.id, state: 'disconnected' });
    }
  }

  save() {
    if (!this.persist) return;
    clearTimeout(this.saveTimer);
    this.saveTimer = setTimeout(() => {
      try {
        fs.mkdirSync(path.dirname(this.storePath), { recursive: true });
        const tmp = `${this.storePath}.${process.pid}.tmp`;
        fs.writeFileSync(tmp, JSON.stringify([...this.records.values()], null, 2));
        fs.renameSync(tmp, this.storePath);
      } catch {
        // The registry still works in memory when the store cannot be written.
      }
    }, 50);
    this.saveTimer.unref?.();
  }

  /** Registers a hello from `socket`; returns the record, or null for a malformed hello. */
  connect(msg, socket) {
    const hello = sanitizeHello(msg);
    if (!hello) return null;
    const id = deviceIdOf(hello);
    const now = this.now();
    const previous = this.records.get(id);
    const record = { ...hello, id, state: 'connected', firstSeenAt: previous?.firstSeenAt || now, connectedAt: now, lastSeenAt: now };
    const oldSocket = this.sockets.get(id);
    this.records.set(id, record);
    this.sockets.set(id, socket);
    this.save();
    return { record, replaced: oldSocket && oldSocket !== socket ? oldSocket : null };
  }

  /** Marks the device behind `socket` disconnected; returns its record when it was the live socket. */
  disconnect(socket) {
    for (const [id, s] of this.sockets) {
      if (s !== socket) continue;
      this.sockets.delete(id);
      const record = this.records.get(id);
      if (record) {
        record.state = 'disconnected';
        record.lastSeenAt = this.now();
        this.save();
      }
      return record || null;
    }
    return null;
  }

  touch(socket) {
    for (const [id, s] of this.sockets) {
      if (s === socket && this.records.has(id)) this.records.get(id).lastSeenAt = this.now();
    }
  }

  socketOf(id) {
    return this.sockets.get(id) || null;
  }

  idOfSocket(socket) {
    for (const [id, s] of this.sockets) if (s === socket) return id;
    return null;
  }

  list() {
    return [...this.records.values()]
      .map((r) => Object.fromEntries(PUBLIC_FIELDS.filter((k) => r[k] !== undefined).map((k) => [k, r[k]])))
      .sort((a, b) => (a.state === b.state ? String(b.lastSeenAt).localeCompare(String(a.lastSeenAt)) : a.state === 'connected' ? -1 : 1));
  }

  /**
   * Finds one device by id, id prefix, bundle id, app name, label, platform, "platform:bundleId",
   * device name ("iPhone 17e") or model.
   * Several comma-separated terms must all match ("finance-sample,ios").
   * Without a selector, picks the only connected device. Throws with a useful message otherwise.
   */
  resolve(selector) {
    const all = [...this.records.values()];
    const connected = all.filter((r) => r.state === 'connected');
    if (!selector) {
      if (connected.length === 1) return connected[0];
      if (!connected.length) throw httpError(404, 'No app is connected. Launch a debug build with ui-tree-query installed.');
      throw httpError(409, `${connected.length} apps are connected; pick one with --device: ${connected.map((r) => r.id).join(', ')}`);
    }
    const s = String(selector);
    const terms = s.split(',').map((t) => t.trim()).filter(Boolean);
    if (!terms.length) throw httpError(400, 'Empty device selector');
    const lower = (v) => (typeof v === 'string' ? v.toLowerCase() : '');
    const hit = (r, t) => r.id.startsWith(t) || r.bundleId === t || r.appName === t || r.label === t || r.platform === t ||
      `${r.platform}:${r.bundleId}` === t || lower(r.deviceName) === lower(t) || lower(r.model) === lower(t);
    const exact = terms.length === 1 ? this.records.get(terms[0]) : undefined;
    const matches = exact ? [exact] : all.filter((r) => terms.every((t) => hit(r, t)));
    const live = matches.filter((r) => r.state === 'connected');
    if (live.length === 1) return live[0];
    if (live.length > 1) throw httpError(409, `"${s}" matches ${live.length} connected apps: ${live.map((r) => r.id).join(', ')}`);
    if (matches.length) {
      // The one seen last (a relaunched app reconnects as a new record), not an old one of the same app.
      const r = [...matches].sort((a, b) => String(b.lastSeenAt || '').localeCompare(String(a.lastSeenAt || '')))[0];
      throw httpError(409, `${r.id} (${r.appName || r.bundleId}) is disconnected, last seen ${r.lastSeenAt || 'at an unknown time'}`);
    }
    // Only flag-looking text gets the zsh hint; device names such as "iPhone 17e" contain spaces too.
    const hint = /(^|\s)-{1,2}[a-z]/i.test(s) ? ` "${s}" looks like several options in one argument (zsh does not split "$VAR" into words).` : '';
    throw httpError(404, `No device matches all of: ${terms.map((t) => `"${t}"`).join(', ')}.${hint} Run: uitq devices`);
  }

  forget(id) {
    const r = this.records.get(id);
    if (!r) throw httpError(404, `No device "${id}"`);
    if (r.state === 'connected') throw httpError(409, `${id} is connected; only disconnected devices can be forgotten`);
    this.records.delete(id);
    this.save();
  }

  prune() {
    let removed = 0;
    for (const [id, r] of this.records) {
      if (r.state !== 'connected') {
        this.records.delete(id);
        removed++;
      }
    }
    if (removed) this.save();
    return removed;
  }
}

function httpError(status, message) {
  return Object.assign(new Error(message), { status });
}

module.exports = { Registry, sanitizeHello, deviceIdOf, defaultStorePath, httpError };
