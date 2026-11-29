'use strict';

// Trace recordings: checks ("expectations") against a dumped recording and a readable summary.
// Pure functions over the JSON the app's recorder returns for `trace dump`.

const fin = (v) => typeof v === 'number' && Number.isFinite(v);

const SOURCES = ['view', 'style', 'log'];

/** Series for a spec like "sheet.translateY", "style:sheet.translateY" or "log:progress". */
function findSeries(dump, spec) {
  const list = (dump && Array.isArray(dump.series) ? dump.series : []).filter((s) => s && typeof s.name === 'string');
  if (spec.includes(':')) return list.find((s) => s.name === spec) || null;
  for (const src of SOURCES) {
    const hit = list.find((s) => s.name === `${src}:${spec}`);
    if (hit) return hit;
  }
  return null;
}

const PATTERNS = [
  [/^no-drops$/, () => ({ kind: 'dropped', max: 0 })],
  [/^dropped\s*<=\s*(\d+)$/, (m) => ({ kind: 'dropped', max: Number(m[1]) })],
  [/^no-findings(?:\s+(error|warning|info))?$/, (m) => ({ kind: 'findings', severity: m[1] || 'warning' })],
  [/^no-overshoot\s+(\S+)$/, (m) => ({ kind: 'overshoot', series: m[1], max: 0.01 })],
  [/^overshoot\s+(\S+)\s*<=\s*(\d*\.?\d+)(%?)$/, (m) => ({ kind: 'overshoot', series: m[1], max: Number(m[2]) / (m[3] ? 100 : 1) })],
  [/^fps\s+(\S+)\s*>=\s*(\d*\.?\d+)$/, (m) => ({ kind: 'fps', series: m[1], min: Number(m[2]) })],
  [/^lag\s+(\S+)\s*<=\s*(\d*\.?\d+)\s*(frames?|ms)$/, (m) => ({ kind: 'lag', target: m[1], max: Number(m[2]), unit: m[3].startsWith('frame') ? 'frames' : 'ms' })],
  [/^applied\s+(\S+)$/, (m) => ({ kind: 'applied', target: m[1] })],
  [/^curve\s+(\S+)\s+(\S+)$/, (m) => ({ kind: 'curve', series: m[1], curve: m[2] })],
  [
    /^(\S+?)\s*:\s*(-?\d*\.?\d+)\s*->\s*(-?\d*\.?\d+)(?:\s+in\s+(\d*\.?\d+)\s*\.\.\s*(\d*\.?\d+)\s*ms)?$/,
    (m) => ({ kind: 'segment', series: m[1], from: Number(m[2]), to: Number(m[3]), minMs: m[4] !== undefined ? Number(m[4]) : null, maxMs: m[5] !== undefined ? Number(m[5]) : null }),
  ],
];

const GRAMMAR = [
  "'<id.prop>: <from> -> <to> [in <min>..<max>ms]'   an animation of that value happened",
  "'no-overshoot <id.prop>'  /  'overshoot <id.prop> <= 10%'",
  "'fps <id.prop> >= 55'     every animation of the value updated at least that often",
  "'curve <id.prop> spring|linear|ease-in|ease-out|ease-in-out|step'",
  "'lag <id.prop> <= 2 frames'  /  '... <= 30ms'   rendered vs declared (needs trace.style + watch)",
  "'applied <id.prop>'        the rendered value ended where the declared value did",
  "'no-drops'  /  'dropped <= 2'   dropped frames over the whole recording",
  "'no-findings [error|warning|info]'   no findings at or above that severity (default warning)",
];

/** Parses one expectation; throws with the grammar on anything else. */
function parseExpectation(text) {
  const s = String(text).trim();
  for (const [re, make] of PATTERNS) {
    const m = re.exec(s);
    if (m) return { text: s, ...make(m) };
  }
  throw new Error(`Cannot read expectation "${s}". Use one of:\n  ${GRAMMAR.join('\n  ')}`);
}

const RANK = { error: 0, warning: 1, info: 2 };

function near(a, b, tol) {
  return fin(a) && fin(b) && Math.abs(a - b) <= tol;
}

/** Evaluates one parsed expectation against a dump: {text, ok, detail}. */
function evaluate(dump, e) {
  const out = (ok, detail) => ({ text: e.text, ok, detail });
  const series = e.series ? findSeries(dump, e.series) : null;
  if (e.series && !series) {
    const names = (dump.series || []).map((s) => s.name).slice(0, 12).join(', ');
    return out(false, `no series "${e.series}"${names ? ` (have: ${names})` : ''}`);
  }
  const segs = series ? (series.segments || []) : [];
  switch (e.kind) {
    case 'dropped': {
      const d = dump.frames && fin(dump.frames.dropped) ? dump.frames.dropped : null;
      if (d === null) return out(false, 'no frame data');
      return out(d <= e.max, `${d} dropped of ${dump.frames.count} frames`);
    }
    case 'findings': {
      const bad = (dump.findings || []).filter((f) => RANK[f.severity] <= RANK[e.severity]);
      return out(!bad.length, bad.length ? bad.map((f) => `${f.severity} ${f.kind}${f.target ? ` ${f.target}` : ''}: ${f.message}`).join('; ') : 'none');
    }
    case 'overshoot': {
      if (!segs.length) return out(false, `${series.name} never animated`);
      const worst = Math.max(...segs.map((s) => s.overshoot || 0));
      return out(worst <= e.max, `overshoot ${(worst * 100).toFixed(1)}%`);
    }
    case 'fps': {
      const counted = segs.filter((s) => (s.updates || 0) >= 3);
      if (!counted.length) return out(false, `${series.name} has no animation with 3+ updates`);
      const worst = Math.min(...counted.map((s) => s.fps || 0));
      return out(worst >= e.min, `slowest animation updated at ${worst} fps`);
    }
    case 'curve': {
      if (!segs.length) return out(false, `${series.name} never animated`);
      const curves = segs.map((s) => s.curve);
      return out(curves.some((c) => c === e.curve || c.startsWith(`${e.curve}-`)), `curves: ${curves.join(', ')}`);
    }
    case 'segment': {
      const range = Math.abs(e.to - e.from);
      const tol = Math.max(0.01, range * 0.01);
      const hit = segs.find((s) => near(s.from, e.from, tol) && near(s.to, e.to, tol) &&
        (e.minMs === null || s.durationMs >= e.minMs) && (e.maxMs === null || s.durationMs <= e.maxMs));
      if (hit) return out(true, `${hit.from} -> ${hit.to} in ${hit.durationMs}ms (${hit.curve})`);
      const seen = segs.map((s) => `${s.from} -> ${s.to} in ${s.durationMs}ms`).join('; ');
      return out(false, seen ? `saw ${seen}` : `${series.name} never animated (stayed at ${series.last})`);
    }
    case 'lag':
    case 'applied': {
      const [target, ...rest] = e.target.split('.');
      const prop = rest.join('.');
      const j = (dump.joins || []).find((x) => x.target === target && x.prop === prop);
      if (!j) return out(false, `no declared-vs-rendered pair for ${e.target} (record the style with trace.style and watch "${target}")`);
      if (e.kind === 'applied') return out(j.applied === true, j.applied == null ? `not judged: ${j.why || 'unknown'}` : `declared ${j.declared}, rendered ${j.rendered}`);
      const lags = (j.lag || []).map((l) => (e.unit === 'frames' ? l.lagFrames : l.lagMs)).filter(fin);
      if (!lags.length) return out(false, 'no overlapping animations to compare');
      const worst = Math.max(...lags);
      return out(worst <= e.max, `worst lag ${worst} ${e.unit}`);
    }
    default:
      return out(false, 'unknown expectation');
  }
}

function check(dump, texts) {
  return texts.map((t) => evaluate(dump, parseExpectation(t)));
}

function pct(v) {
  return `${(v * 100).toFixed(1)}%`;
}

/** A readable summary of a dump; `paint` is format.c. */
function summary(dump, paint, { all = false } = {}) {
  const c = paint || new Proxy({}, { get: () => (s) => s });
  const lines = [];
  const f = dump.frames || {};
  lines.push(`${c.bold(`trace "${dump.tag}"`)} · ${dump.status}${dump.stopReason ? ` (${dump.stopReason})` : ''} · ${dump.durationMs} ms · ` +
    `${f.count ?? 0} frames at ${dump.refreshHz ?? '?'} Hz · ${f.dropped ? c.red(`${f.dropped} dropped`) : '0 dropped'} · ` +
    `${dump.entries ?? 0} entries${dump.lost ? c.yellow(` · ${dump.lost} lost`) : ''}`);
  if (Array.isArray(f.drops) && f.drops.length) {
    const shown = f.drops.slice(0, 12).map((g) => `${g.at} ms (+${g.gapMs} ms, ${g.frames} lost${g.uitqRead ? `, during uitq's ${g.uitqRead} read` : ''})`);
    lines.push(c.dim(`drops at: ${shown.join(', ')}${f.drops.length > 12 ? `, … ${f.drops.length - 12} more` : ''}`));
  }
  if (fin(f.uitqReads) && f.uitqReads > 0) {
    lines.push(c.dim(`uitq read the screen ${f.uitqReads} time${f.uitqReads === 1 ? '' : 's'} during the recording; ${f.droppedDuringUitqReads || 0} of the dropped frames fall in those reads`));
  }
  if (dump.stopReason === 'max-duration' && fin(dump.maxMs)) lines.push(c.yellow(`stopped at its ${dump.maxMs} ms limit (start with --max to record longer)`));
  if (dump.sampler) lines.push(c.dim(`native sampler: ${dump.sampler.avgUs} µs per frame on average, ${dump.sampler.maxUs} µs at most, over ${dump.sampler.ticks} frames`));

  const findings = dump.findings || [];
  if (findings.length) {
    lines.push('', c.bold('Findings'));
    for (const x of findings) {
      const sev = x.severity === 'error' ? c.red(x.severity) : x.severity === 'warning' ? c.yellow(x.severity) : c.dim(x.severity);
      lines.push(`  ${sev.padEnd(7)} ${x.kind}${x.target ? ` ${c.cyan(x.target)}` : ''}${fin(x.t) ? c.dim(` @${x.t}ms`) : ''}: ${x.message}`);
    }
  }

  const series = (dump.series || []).filter((s) => all || (s.segments && s.segments.length));
  if (series.length) {
    lines.push('', c.bold('Animations'));
    for (const s of series) {
      if (!s.segments.length) {
        lines.push(`  ${c.cyan(s.name)}  ${c.dim(`constant ${s.last} (${s.samples} samples, ${s.thread})`)}`);
        continue;
      }
      for (const g of s.segments) {
        const extra = [];
        if (g.settled === false) extra.push(c.yellow('still moving at the end'));
        if (g.overshoot > 0) extra.push(`overshoot ${pct(g.overshoot)}`);
        if (g.anticipation > 0) extra.push(`anticipation ${pct(g.anticipation)}`);
        if (g.dropped) extra.push(c.red(`${g.dropped} dropped`));
        if (g.stalls) extra.push(c.yellow(`${g.stalls.count} stall${g.stalls.count === 1 ? '' : 's'} (${Object.keys(g.stalls.causes).join(', ')}) worst ${g.stalls.worstMs}ms`));
        lines.push(`  ${c.cyan(s.name)}  ${g.from} → ${g.to}  ${c.bold(g.curve)}  ${g.durationMs}ms  ${g.fps} fps (${g.updates} updates / ${g.frames} frames)` +
          `  peak ${g.peakVelocity}/s  ${c.dim(`${s.thread} @${g.start}ms`)}${extra.length ? `  ${extra.join('  ')}` : ''}`);
      }
    }
  }

  if ((dump.joins || []).length) {
    lines.push('', c.bold('Declared vs rendered'));
    for (const j of dump.joins) {
      const lag = (j.lag || []).map((l) => `${l.lagFrames} frames${fin(l.p90Frames) ? ` (p90 ${l.p90Frames})` : ''}`).join(', ');
      const state = j.applied === true ? c.green('applied') : j.applied == null ? c.dim(`not judged: ${j.why || 'unknown'}`) : c.red(`not applied: declared ${j.declared}, rendered ${j.rendered}`);
      lines.push(`  ${c.cyan(`${j.target}.${j.prop}`)}  ${state}${lag ? `  lag ${lag}` : ''}`);
    }
  }

  if ((dump.interpolations || []).length) {
    lines.push('', c.bold('Interpolations'));
    for (const i of dump.interpolations) {
      const extra = [];
      if (i.extrapolated) extra.push(c.yellow(`extrapolated ${i.extrapolated.left + i.extrapolated.right}× (max ${i.extrapolated.maxBeyondOutput} beyond)`));
      if (i.clamped) extra.push(`clamped ${i.clamped.left + i.clamped.right}× (pinned ${i.clamped.longestPinnedMs}ms)`);
      lines.push(`  ${c.cyan(i.label)}  ${i.calls} calls  input ${i.input.min}..${i.input.max} over [${(i.inputRange || []).join(', ')}] → [${(i.outputRange || []).join(', ')}]` +
        `  ${c.dim(`extrapolate ${i.extrapolate.left}/${i.extrapolate.right}`)}${extra.length ? `  ${extra.join('  ')}` : ''}`);
    }
  }

  const events = [...(dump.marks || []).map((m) => ({ ...m, kind: 'mark' })), ...(dump.nativeEvents || []).map((m) => ({ ...m, kind: 'native' }))]
    .sort((a, b) => a.t - b.t);
  if (events.length) {
    lines.push('', c.bold('Events'));
    for (const e of events) {
      const data = e.data ? ` ${c.dim(JSON.stringify(e.data))}` : '';
      lines.push(`  ${c.dim(`+${e.t}ms`.padStart(10))}  ${e.kind === 'native' ? c.magenta(e.name) : e.name}${data}`);
    }
  }
  if ((dump.screenEvents || []).length) {
    lines.push('', c.bold('Screen'));
    for (const e of dump.screenEvents) lines.push(`  ${c.dim(`+${e.t}ms`.padStart(10))}  ${c.cyan(e.target)} ${e.event}`);
  }
  if (!series.length && !(dump.interpolations || []).length && !events.length) {
    lines.push('', c.dim('Nothing changed during the recording. Log values with trace.log/trace.style, or watch views with --watch.'));
  }
  return lines.join('\n');
}

function list(result, paint) {
  const c = paint || new Proxy({}, { get: () => (s) => s });
  const recs = (result && result.recordings) || [];
  if (!recs.length) return 'No trace recordings. Start one with `uitq trace start <tag>` or trace.start() in the app.';
  return recs.map((r) => `${c.bold(r.tag)}  ${r.status === 'recording' ? c.green(`recording${fin(r.maxMs) ? `, stops after ${r.maxMs / 1000} s` : ''}`) : `stopped (${r.stopReason})`}  ${r.durationMs} ms · ` +
    `${r.slots}/${r.capacity} slots · ${r.frames} frames${r.lost ? c.yellow(` · ${r.lost} lost`) : ''}${r.watch ? ` · watch ${r.watch.join(', ')}` : ''}`).join('\n');
}

/** `trace dump --raw`: one line per recorded event, in time order. */
function events(result, c) {
  const evs = result.events || [];
  const val = (v) => (typeof v === 'number' ? String(Math.round(v * 1000) / 1000) : typeof v === 'string' ? v : JSON.stringify(v));
  const lines = [`${result.tag || ''} · ${evs.length} event${evs.length === 1 ? '' : 's'}${result.eventsTruncated ? c.yellow(` (${result.eventsTruncated} more not shown; raise --limit)`) : ''}`];
  for (const e of evs) {
    const data = Object.entries(e.data || {}).map(([k, v]) => `${k}=${val(v)}`).join(' ');
    lines.push(`${String(e.t).padStart(9)}ms ${c.dim(String(e.frame ?? '').padStart(5))} ${(e.thread || '').padEnd(4)} ${(e.kind || '').padEnd(6)} ${c.cyan(e.name || '')} ${data}`);
  }
  return lines.join('\n');
}

module.exports = { findSeries, parseExpectation, evaluate, check, summary, list, events, GRAMMAR };
