'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { parseExpectation, evaluate, check, summary, list, findSeries } = require('../src/trace');
const { validateParams } = require('../src/server');

const dump = {
  ok: true,
  tag: 'open-sheet',
  status: 'stopped',
  stopReason: 'stopped',
  durationMs: 900,
  refreshHz: 120,
  entries: 210,
  lost: 0,
  frames: { count: 108, dropped: 2, longestGapMs: 25, avgFps: 118, refreshHz: 120 },
  marks: [{ t: 0, name: 'press', thread: 'js' }],
  nativeEvents: [{ t: 5, name: 'sheet', data: { event: 'ca-animation', keyPath: 'opacity' } }],
  series: [
    {
      name: 'style:sheet.translateY', source: 'style', target: 'sheet', prop: 'translateY', thread: 'ui', samples: 50, first: 600, last: 0,
      segments: [{ start: 10, end: 330, durationMs: 320, from: 600, to: 0, min: -12, max: 600, overshoot: 0.02, reversals: 2, peakVelocity: 4100,
        curve: 'spring-oscillating', updates: 38, fps: 118.2, frames: 39, expectedFrames: 39, dropped: 0, longestFrameGapMs: 8.4, slowestUpdateMs: 8.5 }],
    },
    {
      name: 'view:sheet.translateY', source: 'view', target: 'sheet', prop: 'translateY', thread: 'ui', samples: 40, first: 600, last: 0,
      segments: [{ start: 18, end: 340, durationMs: 322, from: 600, to: 0, min: -12, max: 600, overshoot: 0.02, reversals: 2, peakVelocity: 4000,
        curve: 'spring-oscillating', updates: 37, fps: 59.5, frames: 39, expectedFrames: 39, dropped: 2, longestFrameGapMs: 25, slowestUpdateMs: 25,
        stalls: { count: 1, causes: { 'frame-dropped': 1 }, worstMs: 25, worstAt: 120, worstCause: 'frame-dropped' } }],
    },
    { name: 'view:backdrop.opacity', source: 'view', target: 'backdrop', prop: 'opacity', thread: 'ui', samples: 1, first: 0.4, last: 0.4, segments: [] },
    { name: 'log:progress', source: 'log', target: 'progress', prop: '', thread: 'js', samples: 10, first: 0, last: 1,
      segments: [{ start: 0, end: 100, durationMs: 100, from: 0, to: 1, min: 0, max: 1, overshoot: 0, reversals: 0, peakVelocity: 10, curve: 'linear',
        updates: 2, fps: 0, frames: 12, expectedFrames: 13, dropped: 0, longestFrameGapMs: 8, slowestUpdateMs: 50 }] },
  ],
  joins: [{ target: 'sheet', prop: 'translateY', declared: 0, rendered: 0, applied: true, lag: [{ at: 10, lagMs: 9, lagFrames: 1.08 }] }],
  interpolations: [{ label: 'src/Sheet.tsx:12:5', calls: 40, inputRange: [0, 1], outputRange: [0, 0.4], extrapolate: { left: 'extend', right: 'extend' },
    input: { min: 0, max: 1.1 }, extrapolated: { left: 0, right: 3, maxBeyondOutput: 0.04 }, findings: [] }],
  findings: [{ severity: 'warning', kind: 'dropped-frames', target: 'view:sheet.translateY', message: '2 frame(s) dropped', t: 18 }],
};

test('parseExpectation reads every form and rejects the rest', () => {
  assert.deepEqual(parseExpectation('sheet.translateY: 600 -> 0 in 200..400ms'),
    { text: 'sheet.translateY: 600 -> 0 in 200..400ms', kind: 'segment', series: 'sheet.translateY', from: 600, to: 0, minMs: 200, maxMs: 400 });
  assert.equal(parseExpectation('a.b:-1.5->2').to, 2);
  assert.equal(parseExpectation('a.b:-1.5->2').minMs, null);
  assert.equal(parseExpectation('overshoot a.b <= 10%').max, 0.1);
  assert.equal(parseExpectation('overshoot a.b <= 0.1').max, 0.1);
  assert.equal(parseExpectation('lag a.b <= 2 frames').unit, 'frames');
  assert.equal(parseExpectation('lag a.b <= 30ms').unit, 'ms');
  assert.equal(parseExpectation('no-findings error').severity, 'error');
  assert.equal(parseExpectation('no-drops').max, 0);
  assert.throws(() => parseExpectation('sheet goes down'), /Cannot read expectation/);
});

test('findSeries prefers the rendered view, then the declared style, then logs', () => {
  assert.equal(findSeries(dump, 'sheet.translateY').name, 'view:sheet.translateY');
  assert.equal(findSeries(dump, 'style:sheet.translateY').name, 'style:sheet.translateY');
  assert.equal(findSeries(dump, 'progress').name, 'log:progress');
  assert.equal(findSeries(dump, 'nope.x'), null);
});

test('evaluate passes and fails with details', () => {
  const r = check(dump, [
    'sheet.translateY: 600 -> 0 in 200..400ms',
    'sheet.translateY: 600 -> 0 in 50..100ms',
    'overshoot sheet.translateY <= 5%',
    'no-overshoot sheet.translateY',
    'fps style:sheet.translateY >= 110',
    'fps sheet.translateY >= 110',
    'curve sheet.translateY spring',
    'lag sheet.translateY <= 2 frames',
    'lag sheet.translateY <= 5ms',
    'applied sheet.translateY',
    'applied card.opacity',
    'no-drops',
    'dropped <= 2',
    'no-findings error',
    'no-findings',
    'backdrop.opacity: 0 -> 0.4',
    'fps progress >= 1',
    'ghost.x: 0 -> 1',
  ]);
  assert.deepEqual(r.map((x) => x.ok), [true, false, true, false, true, false, true, true, false, true, false, false, true, true, false, false, false, false]);
  assert.match(r[1].detail, /saw 600 -> 0 in 322ms/);
  assert.match(r[10].detail, /trace.style/);
  assert.match(r[15].detail, /never animated \(stayed at 0.4\)/);
  assert.match(r[16].detail, /no animation with 3\+ updates/);
  assert.match(r[17].detail, /no series "ghost.x" \(have: /);
});

test('summary and list render every section', () => {
  const s = summary(dump);
  for (const part of ['trace "open-sheet"', '108 frames at 120 Hz', '2 dropped', 'Findings', 'dropped-frames', 'Animations', 'spring-oscillating',
    'overshoot 2.0%', 'stall (frame-dropped) worst 25ms', 'Declared vs rendered', 'applied', 'lag 1.08 frames', 'Interpolations',
    'src/Sheet.tsx:12:5', 'extrapolated 3×', 'Events', 'press', 'ca-animation']) {
    assert.ok(s.includes(part), `missing ${part}`);
  }
  assert.ok(!s.includes('backdrop.opacity'), 'constant series only with --all');
  assert.ok(summary(dump, null, { all: true }).includes('constant 0.4'));
  assert.match(summary({ tag: 'x', status: 'recording', durationMs: 1 }), /Nothing changed/);
  assert.match(list({ recordings: [] }), /No trace recordings/);
  assert.match(list({ recordings: [{ tag: 'a', status: 'recording', durationMs: 5, slots: 1, capacity: 256, frames: 3, watch: ['x*'] }] }), /a {2}recording .* watch x\*/);
});

test('validateParams checks trace params', () => {
  assert.deepEqual(validateParams({}, 'trace'), { action: 'list' });
  assert.deepEqual(validateParams({ action: 'start', tag: 't', max: 2000, keep: 'last', interpolations: false, watch: { ids: ['a*'], props: ['opacity'] } }, 'trace'),
    { action: 'start', tag: 't', max: 2000, keep: 'last', interpolations: false, watch: { ids: ['a*'], props: ['opacity'] } });
  assert.throws(() => validateParams({ action: 'start' }, 'trace'), /needs a tag/);
  assert.throws(() => validateParams({ action: 'watch', tag: 't' }, 'trace'), /needs ids/);
  assert.throws(() => validateParams({ action: 'nuke' }, 'trace'), /action must be/);
  assert.throws(() => validateParams({ action: 'start', tag: 't', max: 1 }, 'trace'), /max must be/);
  assert.throws(() => validateParams({ action: 'start', tag: 't', watch: { ids: [] } }, 'trace'), /watch.ids/);
  assert.throws(() => validateParams({ action: 'watch', tag: 't', ids: ['a'], props: ['size'] }, 'trace'), /props must be/);
  assert.throws(() => validateParams({ action: 'dump', bogus: 1 }, 'trace'), /Unknown trace field/);
  assert.throws(() => validateParams({ tag: 'x'.repeat(64) }, 'trace'), /tag must be/);
});

test('raw events print one line each', () => {
  const t = require('../src/trace');
  const c = new Proxy({}, { get: () => (s) => s });
  const out = t.events({ tag: 'x', events: [{ t: 1.5, frame: 2, thread: 'ui', kind: 'style', name: 'sheet', data: { translateY: 392.12345 } }], eventsTruncated: 3 }, c);
  assert.match(out, /3 more not shown/);
  assert.match(out, /1\.5ms .* style\s+sheet translateY=392\.123/);
});

test('summary shows drop times, the max-duration stop, not-judged joins and lag p90', () => {
  const t = require('../src/trace');
  const out = t.summary({
    tag: 'x', status: 'stopped', stopReason: 'max-duration', maxMs: 10000, durationMs: 10000, refreshHz: 60,
    frames: { count: 10, dropped: 2, drops: [{ at: 120.5, gapMs: 50, frames: 2 }] },
    joins: [
      { target: 'sheet', prop: 'translateY', applied: null, why: 'still moving when the recording ended', declared: 0.7, rendered: 0.9, lag: [{ lagFrames: 1.1, p90Frames: 1.4 }] },
      { target: 'sheet', prop: 'opacity', applied: true, declared: 1, rendered: 1 },
    ],
  });
  assert.match(out, /drops at: 120\.5 ms \(\+50 ms, 2 lost\)/);
  assert.match(out, /10000 ms limit/);
  assert.match(out, /not judged: still moving/);
  assert.doesNotMatch(out, /not applied/);
  assert.match(out, /1\.1 frames \(p90 1\.4\)/);
  assert.match(t.list({ recordings: [{ tag: 'a', status: 'recording', maxMs: 10000, durationMs: 1, slots: 0, capacity: 1, frames: 0 }] }), /stops after 10 s/);
});

test('summary marks drops that fall in uitq reads', () => {
  const t = require('../src/trace');
  const out = t.summary({ tag: 'x', status: 'stopped', durationMs: 600, refreshHz: 60, frames: { count: 30, dropped: 4, drops: [{ at: 100, gapMs: 50, frames: 2, uitqRead: 'layers' }, { at: 400, gapMs: 50, frames: 2 }], uitqReads: 1, droppedDuringUitqReads: 2 } });
  assert.match(out, /during uitq's layers read/);
  assert.match(out, /2 of the dropped frames fall in those reads/);
});
