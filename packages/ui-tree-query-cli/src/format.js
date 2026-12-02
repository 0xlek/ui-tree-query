'use strict';

// Formatters receive whatever the app or server sent. Every accessor below tolerates missing
// fields and wrong types, so a malformed response prints as "-" instead of crashing the CLI.

const useColor = process.stdout.isTTY && !process.env.NO_COLOR;
const paint = (code) => (s) => (useColor ? `\x1b[${code}m${s}\x1b[0m` : String(s));
const c = { dim: paint(2), bold: paint(1), red: paint(31), green: paint(32), yellow: paint(33), blue: paint(34), magenta: paint(35), cyan: paint(36), gray: paint(90) };

const obj = (v) => (v && typeof v === 'object' && !Array.isArray(v) ? v : {});
const arr = (v) => (Array.isArray(v) ? v : []);
const str = (v) => (typeof v === 'string' ? v : typeof v === 'number' && Number.isFinite(v) ? String(v) : '');
const num = (v) => (typeof v === 'number' && Number.isFinite(v) ? v : null);
// Terminal control characters from app data must never reach the terminal.
const clean = (s) => str(s).replace(/[\u0000-\u001f\u007f-\u009f]/g, ' ');

const VERDICT_COLOR = {
  'invisible-text': c.red, truncated: c.red, squeezed: c.magenta, 'exceeds-screen': c.magenta, 'clipping-content': c.yellow, 'letters-cut': c.yellow,
  overflowing: c.yellow, wraps: c.blue, fits: c.green, 'under-keyboard': c.red,
};
const visibleLen = (s) => String(s).replace(/\x1b\[[0-9;]*m/g, '').length;
const pad = (s, n) => String(s) + ' '.repeat(Math.max(0, n - visibleLen(s)));

const r1 = (v) => Math.round(v * 10) / 10;

function rect(r) {
  const o = obj(r);
  const [x, y, w, h] = [num(o.x), num(o.y), num(o.w), num(o.h)];
  return x === null || y === null || w === null || h === null ? '-' : `${r1(x)},${r1(y)} ${r1(w)}×${r1(h)}`;
}

function size(r) {
  const o = obj(r);
  return num(o.w) === null || num(o.h) === null ? '-' : `${o.w}×${o.h}`;
}

function verdictOf(e) {
  return clean(obj(e.fit).verdict || e.verdict);
}

function verdict(e) {
  const v = verdictOf(e);
  if (e.status === 'hidden' || e.status === 'invisible' || e.status === 'zero-size' || e.status === 'offscreen') return c.gray(v || clean(e.status));
  // Own-property lookup: a verdict such as "valueOf" must not reach Object.prototype.
  return (Object.hasOwn(VERDICT_COLOR, v) ? VERDICT_COLOR[v] : c.gray)(v || '-');
}

function label(e) {
  const t = clean(e.text);
  return clean(e.testID) || (t ? `"${t.length > 28 ? t.slice(0, 27) + '…' : t}"` : '') || clean(e.type) || '?';
}

function issueText(i) {
  const o = obj(i);
  switch (o.kind) {
    case 'truncated': {
      const need = num(o.needsWidth) !== null ? `needs w ${str(o.needsWidth)}, has ${str(o.hasWidth) || '?'}` : `needs h ${str(o.needsHeight) || '?'}, has ${str(o.hasHeight) || '?'}`;
      return `${need}, ellipsis ${o.ellipsized === true ? clean(o.ellipsizeMode) || 'yes' : 'none'}`;
    }
    case 'squeezed': return `${clean(o.axis) || '?'} ${str(o.declared) || '?'} → ${str(o.assigned) || '?'}`;
    case 'overflowing': case 'clipping-content': return Object.entries(obj(o.by)).filter(([, v]) => num(v) > 0).map(([k, v]) => `${clean(k)} +${v}`).join(' ') || clean(o.kind);
    case 'exceeds-screen': return `at ${rect(o.screenFrame)}`;
    case 'wraps': return `natural w ${str(o.naturalWidth) || '?'} in ${str(o.hasWidth) || '?'}`;
    case 'invisible-text': return `nobody can read it: ${clean(o.why) || 'invisible'}`;
    case 'letters-cut': return `lineHeight ${str(o.lineHeight) || '?'} for fontSize ${str(o.fontSize) || '?'}: the letters are taller than their line and cut off`;
    case 'under-keyboard': return `${Math.round((num(o.covered) ?? 0) * 100)}% behind the keyboard${o.focused === true ? ', focused' : ''}`;
    default: return clean(o.kind) || '?';
  }
}

function issues(e) {
  return arr(obj(e.fit).issues || e.issues).map(issueText).join('; ');
}

function table(rows, headers) {
  const widths = headers.map((h, k) => Math.max(visibleLen(h), ...rows.map((r) => visibleLen(r[k]))));
  const line = (cells) => cells.map((v, k) => (k === cells.length - 1 ? v : pad(v, widths[k]))).join('  ');
  return [c.dim(line(headers)), ...rows.map(line)].join('\n');
}

function ago(iso) {
  const t = Date.parse(str(iso));
  if (Number.isNaN(t)) return '-';
  const s = Math.max(0, Math.round((Date.now() - t) / 1000));
  if (s < 60) return `${s}s ago`;
  if (s < 3600) return `${Math.round(s / 60)}m ago`;
  if (s < 86400) return `${Math.round(s / 3600)}h ago`;
  return `${Math.round(s / 86400)}d ago`;
}

function devices(list) {
  const items = arr(list).map(obj);
  if (!items.length) return c.dim('No apps have connected to this server yet.');
  return table(items.map((d) => [
    c.cyan(clean(d.id) || '?'),
    clean(d.appName) || '-',
    clean(d.bundleId) || '-',
    [clean(d.appVersion), d.buildNumber ? `(${clean(d.buildNumber)})` : ''].filter(Boolean).join(' ') || '-',
    clean(d.platform) || '-',
    clean(d.os) || '-',
    [clean(d.deviceName), d.emulator === true ? c.dim('sim') : ''].filter(Boolean).join(' ') || '-',
    d.state === 'connected' ? c.green('connected') : c.gray(clean(d.state) || 'unknown'),
    d.state === 'connected' ? '-' : ago(d.lastSeenAt),
    clean(d.label),
  ]), ['ID', 'APP', 'BUNDLE ID', 'VERSION', 'PLATFORM', 'OS', 'DEVICE', 'STATE', 'LAST SEEN', 'LABEL']);
}

function header(res, { keyboard: withKeyboard = true } = {}) {
  const r = obj(res);
  const kb = obj(obj(r.result).keyboard);
  const keyboard = withKeyboard && num(kb.h) ? ` · keyboard ${rect(kb)}` : '';
  return c.dim(`${clean(r.device) || '?'} · ${clean(r.app) || ''} · ${num(r.ms) === null ? '?' : r.ms} ms`) + (keyboard ? c.yellow(keyboard) : '');
}

/** One line for a text field: its text (or length when secure), focus, selection and placeholder. */
function inputText(input) {
  const i = obj(input);
  // Quoted with its control characters escaped: a new line reads \n, not a space.
  // JSON escapes C0 controls but not DEL and C1 (CSI is U+009B): those are escaped here.
  const quoted = JSON.stringify(str(i.text)).replace(/[\u007f-\u009f]/g, (ch) => `\\u${ch.charCodeAt(0).toString(16).padStart(4, '0')}`);
  const text = i.secure === true ? `secure, ${num(i.length) ?? '?'} characters` : quoted;
  const sel = obj(i.selection);
  const parts = [text, i.focused === true ? c.cyan('focused') : 'not focused'];
  if (num(sel.start) !== null) parts.push(`selection ${num(sel.start)}-${num(sel.end)}`);
  if (i.placeholder) parts.push(`placeholder "${clean(i.placeholder)}"`);
  if (i.editable === false) parts.push('read-only');
  if (i.multiline === true) parts.push('multiline');
  return parts.join(' · ');
}

function errors(res) {
  const result = obj(obj(res).result);
  const list = [result.reactError, result.error].map(clean).filter(Boolean);
  // React Native's native RedBox (a fatal native error, development) covers the app.
  const rb = obj(result.redBox);
  if (result.redBox) list.push(`A React Native RedBox (a native error, dev only) is over the app${rb.message ? `: ${clean(rb.message)}` : ''}`);
  return list.length ? '\n' + c.red(list.join('\n')) : '';
}

function fits(res) {
  const nodes = arr(obj(obj(res).result).nodes).map(obj);
  const body = nodes.length
    ? table(nodes.map((n) => [label(n), c.dim(clean(n.type)), clean(n.status), verdict(n), size(n.assigned), issues(n)]), ['ELEMENT', 'TYPE', 'STATUS', 'VERDICT', 'SIZE', 'DETAIL'])
    : c.green('Nothing to report: every node fits.');
  return `${header(res)}\n${body}${errors(res)}`;
}

function measure(res) {
  const joined = arr(obj(obj(res).result).joined).map(obj);
  const blocks = joined.map((j) => {
    const react = obj(j.react);
    const native = obj(j.native);
    const fit = obj(j.fit);
    const delta = obj(j.delta);
    const rows = [
      ['status', `${clean(j.status) || '-'}${j.mismatch === true ? c.red('  mismatch') : ''}`],
      ['verdict', `${verdict(j)}${issues(j) ? '  ' + issues(j) : ''}`],
      ['react', `layout ${rect(react.layout)}   box ${rect(react.box)}   screen ${rect(react.screenLayout)}`],
      ['native', j.native ? `${clean(native.cls) || '?'}  frame ${rect(native.frame)}   screen ${rect(native.screenFrame)}` : 'no native view'],
      ['visible', `${rect(native.screenVisibleRect)}${typeof j.drawnShare === 'number' ? c.yellow(`   ${Math.round(j.drawnShare * 1000) / 10}% of it drawn: a container's rounded corners clip the rest`) : ''}`],
      ['delta', j.delta ? `${str(delta.x) || 0},${str(delta.y) || 0} ${str(delta.w) || 0}×${str(delta.h) || 0}` : '-'],
    ];
    if (native.geometry) rows.push(['geometry', `${rect(native.geometry)}   ${c.dim('the SVG shape\'s own bounds, stroke not included; compare uses this')}`]);
    if (j.textSpan) {
      const ts = obj(j.textSpan);
      rows.push(['span', `${rect(ts.screenFrame)}   ${c.dim(`characters ${str(ts.start)}-${str(ts.end)} of its paragraph${arr(ts.rects).length > 1 ? `, ${arr(ts.rects).length} lines` : ''}`)}`]);
    } else if (j.status === 'flattened' && /Text/.test(String(j.type)) && j.type !== 'RCTText') {
      rows.push(['span', c.dim('nested Text without measurable runs in its paragraph')]);
    } else if (j.status === 'detached') {
      rows.push(['status', c.dim('on a screen that is not shown (an inactive tab, or under another screen): navigate there first')]);
    }
    if (j.contentRect) rows.push(['content', rect(j.contentRect)]);
    if (j.input) rows.push(['input', inputText(j.input)]);
    if (j.a11yHidden) rows.push(['a11y', c.yellow(`hidden from screen readers (${clean(j.a11yHidden)})`)]);
    const sd = arr(obj(j.styles).diffs).map(obj);
    if (sd.length) rows.push(['styles', c.red(sd.map((d) => `${clean(d.prop)} ${value(d.react)} → ${value(d.native)}`).join('; '))]);
    if (fit.natural) rows.push(['text', `natural ${size(fit.natural)}   wrapped ${size(fit.wrapped)}   lines ${str(fit.lines) || '?'}/${str(fit.renderedLines) || '?'}`]);
    return `${c.bold(label(j))} ${c.dim(`${clean(j.type)} #${str(j.tag) || '?'}`)}\n` + rows.map(([k, v]) => `  ${c.dim(pad(k, 8))} ${v}`).join('\n');
  });
  return `${header(res)}\n${blocks.join('\n\n') || c.dim('No matching nodes.')}${errors(res)}`;
}

function tree(res) {
  const result = obj(obj(res).result);
  const byTag = new Map(arr(result.joined).map(obj).map((j) => [j.tag, j]));
  const out = [];
  const seen = new Set();
  (function walk(list, depth) {
    if (depth > 200) return;
    for (const raw of arr(list)) {
      if (seen.has(raw)) continue;
      if (raw && typeof raw === 'object') seen.add(raw);
      const n = obj(raw);
      const j = byTag.get(n.tag);
      const t = clean(n.text);
      // Both the test id and the text: a labelled Text shows what it says.
      const quoted = t ? c.dim(`"${t.length > 30 ? t.slice(0, 29) + '…' : t}"`) : '';
      const name = [n.testID ? c.cyan(clean(n.testID)) : '', quoted].filter(Boolean).join(' ');
      const state = j ? `${j.status === 'visible' ? '' : c.gray(clean(j.status)) + ' '}${verdict(j)}` : '';
      // Spaces are collapsed in the line, never in the indent that shows the nesting.
      out.push('  '.repeat(depth) + `${clean(n.type) || '?'} ${name} ${state} ${c.dim(rect(n.screenLayout))}`.replace(/ +/g, ' ').trim());
      walk(n.children, depth + 1);
    }
  })(result.react, 0);
  return `${header(res)}\n${out.join('\n') || c.dim('Empty tree.')}${errors(res)}`;
}

function testids(res, { plain = false } = {}) {
  const result = obj(obj(res).result);
  const list = arr(result.testIDs).map(obj);
  if (plain) return list.map((e) => clean(e.testID)).filter(Boolean).join('\n');
  const dups = arr(result.duplicateTestIDs).map(clean).filter(Boolean);
  const body = list.length
    ? table(list.map((e) => [
      c.cyan(clean(e.testID)),
      clean(e.source),
      c.dim(clean(e.type)),
      e.status === 'visible' ? clean(e.status) : c.gray(clean(e.status)),
      rect(e.screenFrame),
      num(e.count) > 1 ? c.yellow(`×${e.count}`) : '',
    ]), ['TEST ID', 'SOURCE', 'TYPE', 'STATUS', 'SCREEN FRAME', 'REPEATS'])
    : c.dim('No test ids on screen.');
  const warn = dups.length ? `\n${c.yellow(`Duplicate test ids (ambiguous selectors): ${dups.join(', ')}`)}` : '';
  return `${header(res)} · ${list.length} test id${list.length === 1 ? '' : 's'}\n${body}${warn}${errors(res)}`;
}

// Date methods throw on timestamps outside JavaScript's range (±8.64e15 ms); app data can be anything.
function isoTime(t) {
  const d = new Date(num(t) ?? NaN);
  return Number.isNaN(d.getTime()) ? '' : d.toISOString();
}

function localTime(t) {
  const d = new Date(num(t) ?? NaN);
  return Number.isNaN(d.getTime()) ? '?' : d.toLocaleTimeString();
}

function fpsRecordingSummary(r) {
  const parts = [
    `${c.cyan(clean(r.id) || '?')} ${clean(r.status)}${r.stopReason && r.stopReason !== 'stopped' ? ` (${clean(r.stopReason)})` : ''}`,
    `${num(r.durationMs) === null ? '?' : (r.durationMs / 1000).toFixed(1)}s`,
    `avg ${str(r.avgFps) || '-'}`,
    `min ${str(r.minFps) || '-'}`,
    `max ${str(r.maxFps) || '-'}`,
    `1% low ${str(r.low1Fps) || '-'}`,
    `${str(r.frames) || 0} frames`,
    `${str(r.dropped) || 0} dropped`,
  ];
  if (num(r.expiresAt) !== null) parts.push(c.dim(`kept until ${localTime(r.expiresAt)}`));
  return parts.join(' · ');
}

function fps(res, { csv = false } = {}) {
  const result = obj(obj(res).result);
  if (result.error) return c.red(clean(result.error));
  const rec = result.recording ? obj(result.recording) : null;
  if (rec && csv) {
    const rows = arr(rec.samples).map(obj).filter((s) => num(s.t) !== null);
    return ['time_iso,elapsed_s,fps,frames,dropped', ...rows.map((s) =>
      `${isoTime(s.t)},${((s.t - (num(rec.startedAt) ?? s.t)) / 1000).toFixed(3)},${num(s.fps) ?? ''},${num(s.frames) ?? ''},${num(s.dropped) ?? ''}`)].join('\n');
  }
  if (rec) {
    const samples = arr(rec.samples).map(obj).filter((s) => num(s.t) !== null);
    const start = num(rec.startedAt) || 0;
    const head = `${header(res)}\n${fpsRecordingSummary(rec)}`;
    if (!samples.length) return head;
    const lines = samples.slice(-60).map((s) => {
      const value = num(s.fps) || 0;
      const bar = '█'.repeat(Math.max(0, Math.min(60, Math.round(value / 2))));
      const dropped = num(s.dropped) ? c.yellow(`${s.dropped} dropped`) : '';
      return `  ${c.dim(`+${((s.t - start) / 1000).toFixed(1)}s`.padStart(9))}  ${String(value).padStart(6)} fps  ${c.dim(bar)} ${dropped}`.trimEnd();
    });
    const note = samples.length > 60 ? `\n  ${c.dim(`… ${samples.length - 60} earlier samples (use --json or --csv for all)`)}` : '';
    return `${head}${note}\n${lines.join('\n')}`;
  }
  const recs = arr(result.recordings).map(obj);
  // No frame drawn in the last second is an idle screen (nothing changed), not a frozen one.
  const status = `${num(result.fps) ? c.bold(`${num(result.fps)} fps`) : `${c.bold('idle')} ${c.dim('(no frame drawn in the last second: nothing on screen changed)')}`} · ${num(result.refreshRate) ?? '?'} Hz display · overlay ${result.overlay === true ? 'on' : 'off'}`;
  return `${header(res)}\n${status}${recs.length ? '\n' + recs.map((r) => '  ' + fpsRecordingSummary(r)).join('\n') : ''}`;
}

function ping(res) {
  const r = obj(res);
  return r.ok === false ? c.red(clean(r.error) || 'The app returned an error') : `${c.green('pong')}  ${c.cyan(clean(r.device))}  ${clean(r.app)}  ${num(r.ms) === null ? '?' : r.ms} ms`;
}

/** `position`: for scroll, { offset, max, requested } read back from the app after it settled. */
function action(res, position) {
  const r = obj(obj(res).result);
  if (r.action === 'blur' && !r.testID) return `${header(res)} · dismissed the keyboard`;
  if (r.action === 'focus' || r.action === 'type' || r.action === 'blur') {
    const verb = { focus: 'focused', type: 'typed into', blur: 'blurred' }[r.action];
    const p = obj(position);
    const state = p.input || r.input;
    const cover = p.issue ? c.red(` · ${issueText(p.issue)}`) : '';
    const kb = num(obj(p.keyboard).h) ? c.yellow(` · keyboard ${rect(p.keyboard)}`) : (p.keyboard === null ? ' · keyboard hidden' : '');
    const timing = num(p.unsettled) ? c.yellow(` · still moving after ${num(p.unsettled)} ms (judged on the last read)`) : '';
    // Focused with no software keyboard: the platform is not showing one, so nothing can be covered.
    const noKeyboard = (r.action === 'focus' || r.action === 'type') && state && obj(state).focused === true && p.keyboard === null
      ? c.yellow(`\nThe field is focused but no software keyboard is on screen. On an iOS simulator a connected hardware keyboard hides it: run again with --software-keyboard (it then shows until the app restarts), or turn the hardware keyboard off in Device Hub (Device > Keyboard) or Simulator (I/O > Keyboard > Connect Hardware Keyboard). On Android, check the input method (for example Gboard's stylus handwriting mode).`)
      : '';
    // The keyboard is said once, after the field: as it is once the field settled.
    return `${header(res, { keyboard: !position })} · ${verb} ${c.cyan(clean(r.testID))}${state ? ` · ${inputText(state)}` : ''}${kb}${cover}${timing}${noKeyboard}`;
  }
  if (r.action !== 'scroll') {
    if (r.via === 'touch') return `${header(res)} · tapped ${c.cyan(clean(r.testID))}${c.dim(` (a finger at ${r1(num(obj(r.at).x) ?? 0)},${r1(num(obj(r.at).y) ?? 0)}${r.receiver ? `, taken by ${clean(r.receiver)}` : ''})`)}`;
    return `${header(res)} · tapped ${c.cyan(clean(r.testID))}${r.handler ? c.dim(` (onPress of ${clean(r.handler)}, called directly)`) : ''}`;
  }
  const p = obj(position);
  const at = (o) => `${r1(num(obj(o).x) ?? 0)},${r1(num(obj(o).y) ?? 0)}`;
  let where = '';
  if (p.offset) {
    where = ` · now at ${at(p.offset)} of max ${at(p.max)}`;
    const q = obj(p.requested);
    const clamped = ['x', 'y'].filter((k) => num(q[k]) !== null && Math.abs(num(q[k]) - (num(obj(p.offset)[k]) ?? 0)) > 0.5);
    if (clamped.length) where += c.yellow(` (requested ${clamped.map((k) => `${k} ${num(q[k])}`).join(', ')}; clamped to the scroll range)`);
  }
  return `${header(res)} · scrolled ${c.cyan(clean(r.testID))}${r.type ? c.dim(` (${clean(r.type)})`) : ''}${where}`;
}

/** Rows from compare(): only problems unless `all`, then a one-line summary. */
function compare(res, report, { all = false } = {}) {
  const rows = arr(obj(report).rows).map(obj);
  const n = (k) => rows.filter((r) => r.status === k).length;
  const fmt = (d) => (d ? ['x', 'y', 'w', 'h'].map((k) => `${k}${num(d[k]) >= 0 ? '+' : ''}${num(d[k])}`).join(' ') : '');
  const shown = rows.filter((r) => all || r.status !== 'ok');
  const body = shown.length
    ? table(shown.map((r) => [
      r.status === 'ok' ? c.green('ok') : r.status === 'off' ? c.red('OFF') : r.status === 'unmeasurable' ? c.dim('n/a') : c.yellow('MISSING'),
      c.cyan(clean(r.id)),
      rect(r.ref),
      r.app ? rect(r.app) : r.status === 'unmeasurable' ? c.dim('nested Text: no frame of its own') : c.dim('not mounted'),
      fmt(r.delta),
    ]), ['', 'TEST ID', 'REFERENCE', 'APP', 'DELTA'])
    : '';
  const o = obj(report.offset);
  const ignored = num(report.ignored) ? ` · ${num(report.ignored)} ignored` : '';
  const shift = num(o.x) || num(o.y) ? c.dim(` · reference shifted by ${num(o.x)},${num(o.y)}`) : '';
  const summary = `${rows.length} compared · ${n('ok')} ok · ${n('off')} off by more than ${num(report.tolerance)} (${clean(report.check)}) · ${n('missing')} missing${n('unmeasurable') ? ` · ${n('unmeasurable')} not measurable` : ''}${ignored}${shift}`;
  return `${header(res)} · ${summary}${body ? `\n${body}` : ''}`;
}

/** A color sample: truecolor block on a terminal, nothing otherwise. */
function swatch(v) {
  if (!useColor || typeof v !== 'string' || !/^#[0-9A-Fa-f]{8}$/.test(v)) return '';
  const [r, g, b] = [1, 3, 5].map((i) => parseInt(v.slice(i, i + 2), 16));
  return `\x1b[38;2;${r};${g};${b}m██\x1b[0m `;
}

function value(v) {
  if (v === undefined) return c.dim('—');
  if (v === null) return c.dim('none');
  if (typeof v === 'string') return swatch(v) + clean(v.length > 60 ? v.slice(0, 59) + '…' : v);
  if (typeof v === 'number') return Number.isFinite(v) ? String(Math.round(v * 100) / 100) : '-';
  if (typeof v === 'boolean') return String(v);
  const s = JSON.stringify(v);
  return clean(s && s.length > 60 ? s.slice(0, 59) + '…' : s);
}

/** Declared (React) vs rendered (native) styles per element, with differences marked. */
function styles(res, { diffsOnly = false } = {}) {
  const { flatten } = require('./styles');
  const nodes = arr(obj(obj(res).result).nodes).map(obj);
  const blocks = nodes.map((n) => {
    const react = flatten(n.react);
    const native = flatten(n.native);
    const diffs = new Set(arr(n.diffs).map(obj).map((d) => clean(d.prop)));
    // A declared value the platform never draws: the diff says why, in the native column.
    const why = Object.fromEntries(arr(n.diffs).map(obj).filter((d) => typeof d.native === 'string' && d.native.startsWith('not drawn')).map((d) => [clean(d.prop), d.native]));
    let keys = [...new Set([...Object.keys(react), ...Object.keys(native)])].sort();
    if (diffsOnly) keys = keys.filter((k) => diffs.has(k) || [...diffs].some((d) => k.startsWith(d + '.')));
    // Long values (SVG path data, point lists) are shortened so they do not stretch the table; --json has them whole.
    const cell = (v) => {
      const text = typeof v === 'string' ? v : Array.isArray(v) ? JSON.stringify(v) : null;
      return text !== null && text.length > 40 ? c.dim(`${text.slice(0, 32)}… (${text.length} chars)`) : value(v);
    };
    // A font size the system's text size setting scaled (allowFontScaling): said, so it is not taken for a mismatch.
    const fontScale = num(obj(obj(res).result).fontScale);
    // Larger or smaller than default (a phone set to small text scales fonts down, ×0.82).
    const scaled = (k) => {
      if (k !== 'text.fontSize' || !fontScale || Math.abs(fontScale - 1) < 0.01 || !num(react[k]) || !num(native[k])) return false;
      const ratio = native[k] / react[k];
      return fontScale > 1 ? ratio > 1.001 && ratio <= fontScale + 0.05 : ratio < 0.999 && ratio >= fontScale - 0.05;
    };
    // Well under the system's size: capped (maxFontSizeMultiplier). Android scales large sizes a little
    // less than its setting (nonlinear from Android 14), so only a clear gap counts as a cap.
    const r2 = (v) => Math.round(v * 100) / 100;
    // The cap is read back from whole pixels (19.2 dp is 51 px at density 2.625, read as 19.43): to the
    // nearest 0.05, as maxFontSizeMultiplier values are written.
    const r05 = (v) => Math.round(v * 20) / 20;
    const scaleNote = (ratio) => fontScale > 1 && ratio < 0.9 * fontScale
      ? ` (system text size ×${r2(fontScale)}, capped at ×${r05(ratio)} by maxFontSizeMultiplier)`
      : ` (system text size ×${r2(ratio)})`;
    const rows = keys.map((k) => [
      diffs.has(k) ? c.red('≠') : k in react && k in native ? c.green('=') : c.dim('·'),
      c.dim(clean(k)), cell(react[k]), (k in native || !why[k] ? cell(native[k]) : c.yellow(clean(why[k]))) +
        (diffs.has(k) && scaled(k) ? c.dim(scaleNote(native[k] / react[k])) : ''),
    ]);
    const count = diffs.size ? c.red(` · ${diffs.size} difference${diffs.size === 1 ? '' : 's'}`) : '';
    const head = `${c.bold(label(n))} ${c.dim(`${clean(n.type)} #${str(n.tag) || '-'} · ${clean(n.status)}`)}${count}`;
    return rows.length ? `${head}\n${table(rows, ['', 'PROPERTY', 'REACT (declared)', 'NATIVE (rendered)'])}` : head;
  });
  return `${header(res)}\n${blocks.join('\n\n') || c.dim(diffsOnly ? 'No differences between declared and rendered styles.' : 'No styled elements matched.')}${errors(res)}`;
}

/** Rows from compareStyles(): problems unless `all`, then a summary. */
function compareStyles(res, rows, { all = false } = {}) {
  const list = arr(rows).map(obj);
  const n = (k) => list.filter((r) => r.status === k).length;
  const shown = list.filter((r) => all || r.status !== 'ok');
  const body = shown.length
    ? table(shown.map((r) => [
      r.status === 'ok' ? c.green('ok') : r.status === 'off' ? c.red('OFF') : c.yellow('MISSING'),
      c.cyan(clean(r.id)), c.dim(clean(r.prop)), value(r.ref), value(r.app), c.dim(clean([r.source, r.note].filter(Boolean).join('; '))),
      r.delta === null || r.delta === undefined ? '' : (String(r.prop).includes('olor') || /^svg\.(fill|stroke)$/.test(r.prop) ? `ΔE ${r.delta}` : `${r.delta >= 0 ? '+' : ''}${r.delta}`),
    ]), ['', 'TEST ID', 'PROPERTY', 'DESIGN', 'APP', 'FROM', 'DELTA'])
    : '';
  return `${header(res)} · ${list.length} style checks · ${n('ok')} ok · ${n('off')} off · ${n('missing')} missing${body ? `\n${body}` : ''}`;
}

module.exports = { c, devices, fits, squeezed: fits, measure, tree, ping, testids, fps, action, compare, compareStyles, styles, value, issueText, inputText, rect, clean };
