'use strict';

const { createServer } = require('./server');

class NoServer extends Error {}

async function call(port, path, init) {
  let res;
  try {
    res = await fetch(`http://127.0.0.1:${port}${path}`, init);
  } catch (e) {
    if (e.cause && e.cause.code === 'ECONNREFUSED') throw new NoServer(`No server on port ${port}. Start one with: uitq serve`);
    throw e;
  }
  let body;
  try {
    body = await res.json();
  } catch {
    throw new Error(`Unexpected response from port ${port} (HTTP ${res.status}). Is something else listening there?`);
  }
  if (!res.ok) {
    const e = new Error(body && body.error ? body.error : `HTTP ${res.status}`);
    e.status = res.status;
    throw e;
  }
  return body;
}

/** Calls the server's JSON API; fails with a clear message when no server is running. */
function api({ port, method = 'GET', path, body }) {
  return call(port, path, { method, headers: body ? { 'content-type': 'application/json' } : undefined, body: body ? JSON.stringify(body) : undefined });
}

/** Runs a command through a server already listening on `port`, or starts one just for this call. */
async function query({ port, device, cmd, params, waitMs }) {
  const qs = device ? `?device=${encodeURIComponent(device)}` : '';
  try {
    return await api({ port, method: 'POST', path: `/api/${cmd}${qs}`, body: params });
  } catch (e) {
    if (!(e instanceof NoServer)) throw e;
  }
  const server = createServer({ port });
  await server.listen();
  try {
    // Stored perf sessions are read without an app.
    if (cmd === 'perf' && params && (['list', 'dump', 'rm'].includes(params.action) || (params.action === 'stop' && params.session))) return await server.request(device, cmd, params);
    const id = await server.waitForDevice(device, waitMs);
    return await server.request(id, cmd, params);
  } finally {
    await server.close();
  }
}

module.exports = { query, api, NoServer };
