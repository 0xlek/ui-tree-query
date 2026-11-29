'use strict';
const test = require('node:test');
const assert = require('node:assert');
const { format, failed } = require('../src/align');

const off = (px, pt) => ({ px, pt, verdict: px ? 'off' : 'ok' });
const reply = {
  device: 'ios',
  result: {
    count: 1,
    parent: { testID: 'card', scale: 3, content: { x: 16, y: 16, w: 343, h: 168 }, flex: { flexDirection: 'column' } },
    axes: {
      x: {
        shared: 'left', sharedBy: 1, aligned: false,
        nodes: [
          { testID: 'title', measuredOn: 'layout box', offsets: { left: off(0, 0), center: off(-200, -66.67), right: off(-400, -133.33) } },
          { testID: 'badge', measuredOn: 'layout box', causes: ['marginLeft 1'], offsets: { left: off(3, 1), center: off(-200, -66.67), right: off(-400, -133.33) } },
        ],
      },
    },
    skipped: [{ testID: 'nope', why: 'no element with this test id inside card' }],
  },
};

test('align output names the node, edge, offset in px and pt, and cause', () => {
  const s = format(reply).replace(/\x1b\[[0-9;]*m/g, '');
  assert.match(s, /x {2}not aligned: 1 of 2 on left/);
  assert.match(s, /off +badge {2}left \+3 px \(\+1 pt\)/);
  assert.match(s, /marginLeft 1/);
  assert.match(s, /skipped nope: no element with this test id inside card/);
});

test('align fails on an unaligned axis or uneven spacing, passes on rounding', () => {
  assert.equal(failed(reply.result), true);
  assert.equal(failed({ axes: { x: { aligned: true } }, spacing: { verdict: 'rounding' } }), false);
  assert.equal(failed({ axes: { x: { aligned: true } }, spacing: { verdict: 'off' } }), true);
  assert.equal(failed({ error: 'x' }), false);
});
