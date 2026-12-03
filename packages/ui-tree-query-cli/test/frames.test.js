'use strict';

process.env.UITQ_BIN = process.env.UITQ_BIN || require('path').join(require('os').tmpdir(), 'uitq-test-bin');

const test = require('node:test');
const assert = require('node:assert/strict');
const analyzer = require('../src/analyzer');
const frames = require('../src/frames');
const format = require('../src/format');
const { androidRecording } = require('./helpers');

test('frames: the analyzer counts janky frames by deadline and names the stage; the report says it', async () => {
  const rec = androidRecording();
  const rep = await analyzer.analyze(`${JSON.stringify(rec)}\n`, { args: ['frames'] });
  assert.equal(rep.frames, 100);
  assert.equal(rep.janky, 3);
  assert.equal(rep.missedVsyncs, 9);  // 25 ms at an 8.33 ms deadline: 3 vsyncs late each
  assert.equal(rep.slowestStage, 'animation');
  assert.equal(rep.frameMs.p50, 5);
  assert.equal(rep.swapMs, undefined);
  assert.equal(rep.worst.length, 3);
  const text = frames.report(rep, rec, 'android-x', format.c, { maxJanky: 2 });
  assert.match(text, /100 frames · 3 janky \(3%\) · 9 missed vsyncs/);
  assert.match(text, /frame time {2}p50 5 · p90 5 · p95 5 · p99 25 · max 25 ms/);
  assert.match(text, /janky frames spend most in animation .*React Native mounts/);
  assert.match(text, /\+0\.27s {6}25 ms of 8\.33  3 vsyncs missed  animation/);
  assert.match(text, /3% janky frames is over --max-janky 2%/);
  assert.match(frames.csv(rec).split('\n')[0], /^intendedVsync,vsync,total,deadline/);
});

test('frames: nothing drawn on Android is said as such', async () => {
  const rec = { ...androidRecording(), frames: [], frameCount: 0 };
  const rep = await analyzer.analyze(`${JSON.stringify(rec)}\n`, { args: ['frames'] });
  assert.equal(rep.frames, 0);
  assert.match(frames.report(rep, rec, 'android-x', format.c, { windows: 1 }), /No frames drawn: nothing on screen changed/);
  // An Android recording with no frame has no source: the platform still says why.
  const none = await analyzer.analyze(`${JSON.stringify({ ...rec, source: 'none' })}\n`, { args: ['frames'] });
  assert.match(frames.report(none, rec, 'android-x', format.c, { platform: 'android', windows: 1 }), /Android FrameMetrics[\s\S]*No frames drawn/);
  assert.match(frames.report(none, rec, 'android-x', format.c, { platform: 'android', windows: 0 }), /no window of the app could be listened to/);
  assert.match(frames.report(none, rec, 'android-x', format.c, { platform: 'android' }), /No frames recorded: nothing to judge/);
});

