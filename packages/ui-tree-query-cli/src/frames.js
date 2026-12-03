'use strict';

// `uitq frames`: the app records one raw row per frame (the module's Frames.cpp), the analyzer judges
// them (FramesAnalyze.cpp). This file prints the report, the recording list and the raw rows as CSV.

const STAGE_HINTS = {
  delay: 'the UI thread started the frame late (busy with something else)',
  input: 'input handling',
  animation: 'Choreographer callbacks: React Native mounts views and runs native-driver animations here',
  layout: 'measure and layout of native views',
  draw: 'recording the draw commands (onDraw)',
  sync: 'uploading bitmaps and layers to the GPU',
  commands: 'issuing the draw commands to the GPU',
  swap: 'handing the frame to the display',
  gpu: 'the GPU drawing the frame',
};

const n2 = (v) => (typeof v === 'number' && Number.isFinite(v) ? String(Math.round(v * 100) / 100) : '?');

function recordingLine(r, c) {
  const parts = [
    `${c.cyan(String(r.id || '?'))} ${r.status || ''}${r.stopReason && r.stopReason !== 'stopped' ? ` (${r.stopReason})` : ''}`,
    `${typeof r.durationMs === 'number' ? (r.durationMs / 1000).toFixed(1) : '?'}s`,
    `${r.frameCount ?? 0} frames`,
  ];
  if (r.truncated) parts.push(c.yellow('truncated'));
  if (typeof r.expiresAt === 'number') parts.push(c.dim(`kept until ${new Date(r.expiresAt).toLocaleTimeString()}`));
  return parts.join(' · ');
}

function list(res, c) {
  const recs = (res.result && res.result.recordings) || [];
  if (!recs.length) return `${res.device || '?'} · no frames recordings. Start one with: uitq frames start`;
  return `${res.device || '?'} · ${recs.length} frames recording${recs.length === 1 ? '' : 's'}\n${recs.map((r) => `  ${recordingLine(r, c)}`).join('\n')}`;
}

function report(rep, rec, device, c, { maxJanky, judged, windows, windowsUnreachable, platform } = {}) {
  // No frame at all leaves no source: the platform says which one it was.
  const ios = rep.source === 'ios-displaylink' || (rep.source === 'none' && platform === 'ios');
  const android = rep.source === 'android-framemetrics' || (rep.source === 'none' && platform === 'android');
  const lines = [];
  const what = ios ? 'iOS display link' : android ? 'Android FrameMetrics' : 'no frame source';
  lines.push(`${device || '?'} · ${c.cyan(String(rep.id || rec.id || '?'))} · ${typeof rep.durationMs === 'number' ? (rep.durationMs / 1000).toFixed(1) : '?'}s · ${what} · ${ios ? `display up to ${n2(rep.refreshHz)} Hz` : `${n2(rep.refreshHz)} Hz`}`);
  if (typeof windows === 'number' && windows > 1) lines.push(c.dim(`${windows} windows recorded (the activity and its dialogs)`));
  if (windowsUnreachable) lines.push(c.yellow(`${windowsUnreachable} dialog window${windowsUnreachable === 1 ? '' : 's'} could not be recorded: ${windowsUnreachable === 1 ? 'its' : 'their'} frames are missing from these numbers.`));
  if (rec && rec.truncated) lines.push(c.yellow('The recording reached its frame limit: later frames are not in it.'));
  const pauses = rep.pauses ? c.dim(`${rep.pauses} pause${rep.pauses === 1 ? '' : 's'} (the app in the background) not counted`) : null;
  if (!rep.frames) {
    if (pauses) lines.push(pauses);
    // "Nothing changed" only when a window was listened to; with none attached, nothing could be recorded.
    lines.push(android && windows > 0
      ? 'No frames drawn: nothing on screen changed while recording (Android draws only when something changes). Nothing to judge.'
      : android && windows === 0
        ? c.yellow('No frames recorded: no window of the app could be listened to (no activity in the foreground?). Nothing to judge.')
        : 'No frames recorded: nothing to judge.');
    return lines.join('\n');
  }
  const jankyPct = rep.jankyPct ?? 0;
  const over = typeof maxJanky === 'number' && jankyPct > maxJanky;
  const jankyText = `${rep.janky} janky (${n2(jankyPct)}%)`;
  lines.push(`${rep.frames} frames · ${rep.janky ? (over ? c.red(jankyText) : c.yellow(jankyText)) : c.green(jankyText)} · ${rep.missedVsyncs} missed vsync${rep.missedVsyncs === 1 ? '' : 's'} · hitch ${n2(rep.hitchMsPerS)} ms/s · ${ios ? 'vsync' : 'deadline'} ${n2(rep.budgetMs)} ms (median)`);
  const f = rep.frameMs || {};
  lines.push(`frame time  p50 ${n2(f.p50)} · p90 ${n2(f.p90)} · p95 ${n2(f.p95)} · p99 ${n2(f.p99)} · max ${n2(f.max)} ms`);
  if (rep.slowestStage) {
    const st = (rep.stages || []).find((s) => s.name === rep.slowestStage) || {};
    lines.push(`janky frames spend most in ${c.bold(rep.slowestStage)} (mean ${n2(st.jankyMeanMs)} ms): ${STAGE_HINTS[rep.slowestStage] || ''}`);
  }
  if (rep.stagesUnexplained) {
    lines.push(`janky frames: no measured stage explains their time (none holds a quarter of it)${rep.gpuReported === false ? '; no GPU time was reported (Android reports it from 12 on)' : ''}`);
  }
  if (rep.stages && rep.stages.length) {
    lines.push(c.dim(`stages, mean ms (all / janky): ${rep.stages.map((s) => `${s.name} ${n2(s.meanMs)}${s.jankyMeanMs !== undefined ? `/${n2(s.jankyMeanMs)}` : ''}`).join(' · ')}`));
  }
  if (rep.worst && rep.worst.length) {
    lines.push('slowest janky frames');
    for (const w of rep.worst) {
      lines.push(`  ${c.dim(`+${(w.atMs / 1000).toFixed(2)}s`.padStart(8))}  ${`${n2(w.ms)} ms`.padStart(9)} of ${n2(w.budgetMs)}  ${w.missed} vsync${w.missed === 1 ? '' : 's'} missed${w.stage ? `  ${w.stage}` : ''}`);
    }
  }
  if (pauses) lines.push(pauses);
  if (rep.lostReports) lines.push(c.yellow(`Android could not report ${rep.lostReports} frame${rep.lostReports === 1 ? '' : 's'}: they are missing from these numbers.`));
  lines.push(c.dim(ios
    ? 'iOS: a frame is the time between two display link callbacks on the main thread, idle vsyncs included; janky = longer than 1.5 vsync periods (a whole vsync missed); a hang counts as one long frame. Stalls in the render server are not seen.'
    : 'Android: FrameMetrics, the data behind `dumpsys gfxinfo`. Frame time runs from the intended vsync until the frame is done (FrameMetrics TOTAL_DURATION); janky = done after its deadline. Under load gfxinfo\'s numbers can differ: it also forgives frames that triple buffering absorbs. Only drawn frames count. Debug build: compare runs with each other.'));
  if (over) lines.push(c.red(`${n2(jankyPct)}% janky frames is over --max-janky ${maxJanky}%`));
  else if (judged === null) lines.push(c.yellow(`Not judged against --max-janky ${maxJanky}%: frames are missing from the recording.`));
  return lines.join('\n');
}

function csv(rec) {
  const fields = rec.fields || [];
  return [fields.join(','), ...(rec.frames || []).map((row) => row.join(','))].join('\n');
}

module.exports = { list, report, csv, recordingLine };
