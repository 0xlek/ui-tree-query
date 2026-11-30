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

module.exports = { FUZZ, hello, fakeApp, startServer, connectedCount, api, tmpDir, fixture };
