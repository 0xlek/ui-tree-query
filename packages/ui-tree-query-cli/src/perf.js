'use strict';

// `uitq perf` output: a recording's report and the static node report. Pure.

const n = (v) => (typeof v === 'number' && Number.isFinite(v) ? v : 0);
const ms = (v) => `${Math.round(n(v) * 10) / 10} ms`;

function causes(c) {
  return Object.entries(c || {}).map(([k, v]) => `${k} ×${v}`).join(', ');
}

/** The report of `uitq perf dump` / `stop`. */
function report(res, c, { all = false } = {}) {
  const r = (res && res.result) || {};
  const lines = [];
  const dur = n(r.durationMs) >= 1000 ? `${Math.round(n(r.durationMs) / 100) / 10} s` : ms(r.durationMs);
  lines.push(`${res.device} · perf "${r.tag}" · ${dur}${r.running ? c.dim(' (still recording)') : ''} · ${n(r.commits)} commits (${n(r.reactCommits)} from React) · ${n(r.renders)} component renders`);
  if (r.truncated) lines.push(c.yellow('  the recording reached a limit (events, or fibers in one commit): some renders were not kept'));
  if (r.session) lines.push(c.dim(`  session ${r.session} (${r.state}, stored by the server: uitq perf dump ${r.session})`));
  for (const x of r.restarts || []) {
    const span = n(x.downMs) >= 1000 ? `${Math.round(n(x.downMs) / 100) / 10} s` : ms(x.downMs);
    const down = n(x.downMs) > 0 ? (x.reason === 'reload' ? ` (no React renders for ${span}, from the old screen's teardown to the new JS's first render)` : ` (nothing recorded for ${span}; the times after it include that gap)`) : '';
    lines.push(c.yellow(`  ${x.reason === 'reload' ? 'the app reloaded' : 'the app restarted'} at +${ms(x.atMs)}${down}; recording resumed`));
  }
  if (r.pendingOnDevice) lines.push(c.yellow('  some of the recording is still on the device (not sent yet): it arrives when the app connects; run uitq perf dump again then'));
  if (r.appEnded) lines.push(c.yellow('  the app had already ended this recording on its side (it started again without resuming it, or another recording replaced it): the session ends with what it sent before'));
  if (r.endedWithoutApp) lines.push(c.yellow('  stopped while the app was closed: everything it had stored arrived, but what it recorded in its last moments before closing (up to ~0.3 s, not yet written) is lost'));
  if (n(r.missingChunks)) lines.push(c.yellow(`  ${n(r.missingChunks)} chunks of the recording are missing (lost, or the app's storage was full)`));
  for (const iv of r.interactions || []) {
    const mut = Object.entries(iv.mutations || {}).map(([k, v]) => `${k} ${v}`).join(', ');
    const done = iv.screenDoneMs !== undefined ? ` · screen done ${ms(iv.screenDoneMs)} after it` : '';
    lines.push('', `${c.bold(iv.label)} ${c.dim(`at +${ms(iv.startMs)}`)}${done} · ${n(iv.commits)} commits · ${n(iv.renders)} renders${mut ? ` · mutations: ${mut}` : ' · nothing changed on screen'}`);
    if (n(iv.maxCommitMs) || n(iv.maxMountMs)) lines.push(c.dim(`  slowest commit ${ms(iv.maxCommitMs)}, commit to screen ${ms(iv.maxMountMs)}${n(iv.recordingMs) ? `; recording cost ${ms(iv.recordingMs)} on the JS thread` : ''}`));
    const comps = iv.components || [];
    for (const k of comps.slice(0, all ? comps.length : 8)) {
      const updated = n(k.views) ? ` · ${n(k.viewsUpdated)} of ${n(k.views)} views updated` : '';
      const props = k.changedProps ? ` · props: ${k.changedProps}` : '';
      const time = k.renderMs !== undefined ? ` · ${ms(k.renderMs)} with children${k.selfMs !== undefined ? `, ${ms(k.selfMs)} itself` : ''}` : '';
      lines.push(`  ${c.cyan(k.type)}${k.owner ? c.dim(` (from ${k.owner})`) : ''} ×${n(k.renders)} (${causes(k.causes)})${props}${updated}${time}`);
    }
    if (!all && comps.length > 8) lines.push(c.dim(`  … ${comps.length - 8} more (--all)`));
  }
  const findings = r.findings || [];
  lines.push('');
  if (!findings.length) lines.push(c.green('No findings above the thresholds.'));
  else {
    lines.push(c.bold('Findings'));
    for (const f of findings) lines.push(`  ${f.severity === 'warning' ? c.yellow('warning') : c.dim('info   ')} ${f.rule}: ${f.message}`);
  }
  return lines.join('\n');
}

/** `uitq perf nodes`. */
function nodes(res, c, { all = false } = {}) {
  const r = (res && res.result) || {};
  const lines = [];
  lines.push(`${res.device} · perf nodes · ${n(r.hosts)} host elements (shadow nodes) → ${n(r.nativeViews)} native views · Views: ${n(r.views)}, ${n(r.viewsFlattened)} flattened by Fabric`);
  if (n(r.notShown)) lines.push(c.dim(`  ${n(r.notShown)} elements of screens not shown (under a pushed screen, inactive tabs) are left out`));
  const reasons = r.reasons || [];
  if (reasons.length) lines.push('', c.bold('Why the native Views are native (Fabric\'s rule; a View can have several reasons)'), `  ${reasons.map((x) => `${x.reason} ${n(x.views)}`).join(' · ')}`);
  if (n(r.viewsForTestIDOnly)) {
    const ids = r.testIDOnly || [];
    const shown = all ? ids : ids.slice(0, 30);
    lines.push(c.dim(`  ${n(r.viewsForTestIDOnly)} Views are native only because they have a testID (a build without test ids flattens them)${shown.length ? `: ${shown.join(', ')}${n(r.viewsForTestIDOnly) > shown.length ? ', … (--all)' : ''}` : ''}`));
  }
  const rm = r.removable || [];
  if (rm.length) {
    lines.push('', c.bold('Wrappers native only because of collapsable={false} or removeClippedSubviews (one child, nothing drawn, no testID): without it Fabric can flatten them, if nothing relies on the native view'));
    for (const x of rm) lines.push(`  ${c.cyan(x.testID || `#${x.tag}`)} in ${x.owner}: ${x.reason}`);
  }
  const ch = r.chains || [];
  if (ch.length) {
    lines.push('', c.bold('Chains of single-child elements (each level is a shadow node and a layout pass)'));
    for (const x of ch) lines.push(`  ${n(x.length)} deep from ${c.cyan(x.testID || `#${x.tag}`)} in ${x.owner}`);
  }
  const by = r.byOwner || [];
  if (by.length) {
    lines.push('', c.bold('Host elements by the component that renders them'));
    for (const x of by.slice(0, 10)) lines.push(`  ${x.owner}  ${n(x.hosts)} elements, ${n(x.nativeViews)} native views`);
  }
  return lines.join('\n');
}

module.exports = { report, nodes };
