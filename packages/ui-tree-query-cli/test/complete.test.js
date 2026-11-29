'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { incomplete } = require('../src/complete');

test('a failed or partial React walk is never a complete answer', () => {
  for (const cmd of ['fits', 'squeezed', 'covered', 'touchmap', 'styles', 'measure', 'layers', 'testids', 'tree']) {
    assert.match(incomplete(cmd, { result: { error: 'JS thread did not respond in 3s', nodes: [] } }), /did not respond/);
    assert.match(incomplete(cmd, { result: { reactError: 'truncated', nodes: [{}] } }), /missing/);
    assert.match(incomplete(cmd, { result: { reactError: 'no-fiber-roots', nodes: [] } }), /no React tree/);
    assert.equal(incomplete(cmd, { result: { nodes: [] } }), null);
  }
  assert.equal(incomplete('screenshot', { result: { error: 'x' } }), null);
  assert.equal(incomplete('fits', { ok: false, error: 'offline' }), null);
});
