'use strict';

// `uitq perf` sessions, stored by the server: what the app recorded arrives in chunks (perfChunk
// messages) and is written here before it is acknowledged, so a recording survives app restarts,
// server restarts and the app being closed. Layout under <root> (UITQ_HOME/perf):
//   sessions/<id>/session.json                  {v, id, tag, device, state, startedAt, stoppedAt}
//   sessions/<id>/chunks/p<proc>-s<seq>.json   one immutable file per chunk (tmp + rename)
// A chunk already stored is acknowledged again and dropped: the app resends what was in flight.

const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const ID = /^p-\d{8}-\d{6}-[0-9a-f]{4}$/;
const KEEP_SESSIONS = 50;

function chunkName(proc, seq) {
  return `p${String(proc).padStart(6, '0')}-s${String(seq).padStart(10, '0')}.json`;
}

function writeAtomic(file, text) {
  const tmp = `${file}.${process.pid}.${crypto.randomBytes(3).toString('hex')}.tmp`;
  fs.writeFileSync(tmp, text);
  fs.renameSync(tmp, file);
}

class SessionStore {
  constructor(root, { now = () => new Date() } = {}) {
    this.root = root;
    this.now = now;
    this.waiters = new Set();
  }

  dir(id) {
    return path.join(this.root, 'sessions', id);
  }

  newId() {
    const d = this.now();
    const p = (n, w = 2) => String(n).padStart(w, '0');
    const stamp = `${d.getFullYear()}${p(d.getMonth() + 1)}${p(d.getDate())}-${p(d.getHours())}${p(d.getMinutes())}${p(d.getSeconds())}`;
    return `p-${stamp}-${crypto.randomBytes(2).toString('hex')}`;
  }

  read(id) {
    if (!ID.test(id)) return null;
    try {
      return JSON.parse(fs.readFileSync(path.join(this.dir(id), 'session.json'), 'utf8'));
    } catch {
      return null;
    }
  }

  write(meta) {
    fs.mkdirSync(path.join(this.dir(meta.id), 'chunks'), { recursive: true });
    writeAtomic(path.join(this.dir(meta.id), 'session.json'), JSON.stringify(meta, null, 2));
    return meta;
  }

  /** A new session for a device: {id, tag, device, app, platform}. */
  create({ tag, device, app, platform }) {
    this.prune();
    const id = this.newId();
    return this.write({ v: 1, id, tag: tag || 'perf', device, app, platform, state: 'recording', startedAt: this.now().toISOString() });
  }

  update(id, fields) {
    const meta = this.read(id);
    if (!meta) return null;
    return this.write({ ...meta, ...fields });
  }

  remove(id) {
    if (!ID.test(id)) return false;
    fs.rmSync(this.dir(id), { recursive: true, force: true });
    return true;
  }

  /** Every session, newest first. */
  list() {
    let ids = [];
    try {
      ids = fs.readdirSync(path.join(this.root, 'sessions')).filter((d) => ID.test(d));
    } catch {
      return [];
    }
    return ids.sort().reverse().map((id) => this.read(id)).filter(Boolean);
  }

  /** The device's session still recording, if any. */
  active(device) {
    return this.list().find((s) => s.device === device && (s.state === 'recording' || s.state === 'stopping')) || null;
  }

  /** Resolves an id or an unambiguous prefix (or the newest session of `device`, or overall). */
  find(ref, device) {
    const all = this.list();
    if (!ref) return (device ? all.find((s) => s.device === device) : all[0]) || null;
    const hits = all.filter((s) => s.id === ref || s.id.startsWith(ref));
    if (hits.length > 1 && !hits.some((s) => s.id === ref)) {
      throw Object.assign(new Error(`"${ref}" matches ${hits.length} perf sessions: ${hits.map((s) => s.id).join(', ')}`), { status: 409 });
    }
    return hits.find((s) => s.id === ref) || hits[0] || null;
  }

  /**
   * Stores one chunk (the parsed message). Returns {stored, duplicate, meta}. A chunk for a session this
   * server never registered (another server, a wiped store) is adopted: its data is kept, never refused.
   */
  put(chunk, { device, app, platform } = {}) {
    const id = chunk.session;
    if (typeof id !== 'string' || !ID.test(id)) throw new Error('perf chunk without a valid session');
    if (!Number.isInteger(chunk.proc) || chunk.proc < 0 || !Number.isInteger(chunk.seq) || chunk.seq < 0) throw new Error('perf chunk without proc / seq');
    let meta = this.read(id);
    if (!meta) meta = this.write({ v: 1, id, tag: chunk.tag || 'perf', device, app, platform, state: 'adopted', startedAt: this.now().toISOString() });
    // Ended here while the app was gone: a process started after that (it resumed the recording on
    // launch) is not part of it. Its chunks come after everything the old process left (the app sends
    // oldest first), so from now on nothing more of the recording is on the device.
    if (meta.state === 'stopped' && !meta.final && Number.isInteger(meta.stoppedProc) && chunk.proc > meta.stoppedProc) {
      if (!meta.drained) meta = this.update(id, { drained: true });
      for (const w of this.waiters) w(id, chunk);
      return { stored: false, duplicate: false, ignored: true, meta };
    }
    const file = path.join(this.dir(id), 'chunks', chunkName(chunk.proc, chunk.seq));
    const duplicate = fs.existsSync(file);
    if (!duplicate) writeAtomic(file, JSON.stringify(chunk));
    if (chunk.final && !meta.final) meta = this.update(id, { state: 'stopped', final: true, stoppedAt: meta.stoppedAt || this.now().toISOString() });
    for (const w of this.waiters) w(id, chunk);
    return { stored: !duplicate, duplicate, meta };
  }

  /** The stored chunks' text, ordered by (proc, seq): one JSON chunk per line, for the analyzer. */
  chunksText(id) {
    const dir = path.join(this.dir(id), 'chunks');
    let names = [];
    try {
      names = fs.readdirSync(dir).filter((n) => /^p\d{6}-s\d{10}\.json$/.test(n)).sort();
    } catch {
      return { text: '', count: 0 };
    }
    const lines = [];
    for (const n of names) {
      try {
        lines.push(fs.readFileSync(path.join(dir, n), 'utf8').replace(/\n/g, ' '));
      } catch {
        // Removed meanwhile.
      }
    }
    return { text: lines.join('\n') + '\n', count: lines.length };
  }

  /** The highest app process number among the stored chunks (0 when none). */
  maxProc(id) {
    let max = 0;
    try {
      for (const n of fs.readdirSync(path.join(this.dir(id), 'chunks'))) {
        const m = /^p(\d{6})-s\d{10}\.json$/.exec(n);
        if (m) max = Math.max(max, Number(m[1]));
      }
    } catch {
      // No chunks yet.
    }
    return max;
  }

  has(id, proc, seq) {
    return fs.existsSync(path.join(this.dir(id), 'chunks', chunkName(proc, seq)));
  }

  /** Waits until `test(sessionId, chunk)` is true for an arriving chunk, or `ms` passed. Resolves true / false. */
  waitFor(test, ms) {
    return new Promise((resolve) => {
      const done = (v) => {
        clearTimeout(timer);
        this.waiters.delete(waiter);
        resolve(v);
      };
      const waiter = (id, chunk) => {
        if (test(id, chunk)) done(true);
      };
      const timer = setTimeout(() => done(false), ms);
      timer.unref?.();
      this.waiters.add(waiter);
    });
  }

  /** Keeps the newest KEEP_SESSIONS sessions (never one still recording); removes stray partial writes. */
  prune() {
    const all = this.list();
    for (const s of all.slice(KEEP_SESSIONS)) {
      if (s.state !== 'recording' && s.state !== 'stopping') this.remove(s.id);
    }
  }
}

module.exports = { SessionStore, chunkName, SESSION_ID: ID };
