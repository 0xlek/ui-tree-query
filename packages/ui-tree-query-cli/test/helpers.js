'use strict';

const WebSocket = require('ws');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { createServer } = require('../src/server');
const { Registry } = require('../src/registry');

const FUZZ = !!process.env.FUZZ;

function hello(overrides = {}) {
  return {
    type: 'hello', protocol: 2, platform: 'ios', bundleId: 'com.example.app', appName: 'Example', appVersion: '1.2.3',
    buildNumber: '45', deviceId: 'DEVICE-1', deviceName: 'iPhone Test', model: 'iPhone17,1', os: 'iOS 27.2',
    emulator: true, sessionId: 'session-1', units: 'pt', ...overrides,
  };
}

/** A fake app: connects, says hello, and answers commands with `answer(msg)` (null = stay silent). */
function fakeApp(port, helloMsg = hello(), answer = (m) => ({ type: 'response', id: m.id, ok: true, pong: true })) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(`ws://127.0.0.1:${port}`);
    ws.on('error', reject);
    ws.on('open', () => {
      ws.send(JSON.stringify(helloMsg));
      resolve(ws);
    });
    ws.on('message', (data) => {
      // An answer may be a promise: a slow app, or one that replies later (a native timer).
      Promise.resolve(answer(JSON.parse(data.toString()))).then((reply) => {
        if (reply) ws.send(typeof reply === 'string' ? reply : JSON.stringify(reply));
      });
    });
  });
}

async function startServer(options = {}) {
  const perfRoot = require('fs').mkdtempSync(require('path').join(require('os').tmpdir(), 'uitq-perf-'));
  const server = createServer({ port: 0, registry: new Registry({ persist: false }), timeoutMs: 1500, perfRoot, ...options });
  const { port } = await server.listen();
  return { server, port, url: `http://127.0.0.1:${port}` };
}

/** Resolves once the registry reports `count` connected devices. */
function connectedCount(server, count, ms = 3000) {
  return new Promise((resolve, reject) => {
    const check = () => server.devices().filter((d) => d.state === 'connected').length === count;
    if (check()) return resolve();
    const timer = setTimeout(() => reject(new Error(`expected ${count} connected devices`)), ms);
    const on = () => {
      if (!check()) return;
      clearTimeout(timer);
      server.events.off('devices', on);
      resolve();
    };
    server.events.on('devices', on);
  });
}

async function api(url, pathname, init) {
  const res = await fetch(url + pathname, init);
  const text = await res.text();
  let body;
  try {
    body = JSON.parse(text);
  } catch {
    body = text;
  }
  return { status: res.status, body };
}

function tmpDir() {
  return fs.mkdtempSync(path.join(os.tmpdir(), 'uitq-test-'));
}

const fixture = (name) => JSON.parse(fs.readFileSync(path.join(__dirname, 'fixtures', name), 'utf8'));

const ANDROID_FIELDS = ['intendedVsync', 'vsync', 'total', 'deadline', 'delay', 'input', 'animation', 'layout', 'draw', 'sync', 'commands', 'swap', 'gpu', 'firstDraw'];

// A recording as the app hands it over (Frames.cpp): 97 frames of 5 ms, 3 of 25 ms spent in animation.
function androidRecording() {
  const rows = [];
  for (let i = 0; i < 100; i++) {
    const slow = i % 33 === 32;
    const t = 1000 + i * 8.333;
    rows.push([t, t + 0.1, slow ? 25 : 5, 8.333, 0.2, 0.1, slow ? 20 : 0.5, 0.3, 1, 0.2, 0.5, 0.4, 1, 0]);
  }
  return { id: 'frames-1', status: 'stopped', startedAt: 1000, durationMs: 1000, refreshHz: 120, source: 'android-framemetrics', frameCount: 100, fields: ANDROID_FIELDS, frames: rows };
}

module.exports = { FUZZ, hello, fakeApp, startServer, connectedCount, api, tmpDir, fixture, androidRecording };
