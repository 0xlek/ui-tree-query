'use strict';

// `uitq startup`: relaunches the app cold, collects each launch's raw record (the app's own
// timestamps, see the module's Startup.cpp), and leaves every number to the analyzer
// (StartupAnalyze.cpp). This file only drives the simulator / emulator and prints the report.

const { execFile } = require('child_process');

function run(cmd, args, timeout = 20000) {
  return new Promise((resolve, reject) => {
    execFile(cmd, args, { timeout }, (err, stdout, stderr) => {
      if (err) return reject(new Error(`${cmd} ${args.join(' ')}: ${String(stderr || err.message).trim().split('\n').pop()}`));
      resolve(String(stdout));
    });
  });
}

/** The serial of the adb device where the app runs as process `pid` (ANDROID_ID is per app, so it cannot tell). */
async function adbSerial(bundleId, pid, { serial } = {}) {
  if (serial) return serial;
  const lines = (await run('adb', ['devices'])).split('\n').slice(1);
  const serials = lines.map((l) => l.split('\t')).filter((p) => p[1] === 'device').map((p) => p[0]);
  for (const s of serials) {
    const pids = (await run('adb', ['-s', s, 'shell', 'pidof', bundleId]).catch(() => '')).trim().split(/\s+/);
    if (pid && pids.includes(String(pid))) return s;
  }
  throw new Error(`no adb device runs ${bundleId} as process ${pid}: pass --serial`);
}

/** {kill, launch, where} for a connected app (a device record from /api/devices). */
async function launcher(rec, opts = {}) {
  if (rec.platform === 'ios') {
    // A simulator's app is a process of this Mac: its executable lives under Devices/<UDID>/.
    const exe = opts.pid ? (await run('ps', ['-p', String(opts.pid), '-o', 'comm=']).catch(() => '')).trim() : '';
    const udid = (/\/CoreSimulator\/Devices\/([0-9A-F-]{36})\//i.exec(exe) || [])[1];
    if (!rec.emulator || !udid) throw new Error('uitq startup relaunches iOS apps on a simulator of this Mac only');
    return {
      where: `simulator ${udid}`,
      kill: () => run('xcrun', ['simctl', 'terminate', udid, rec.bundleId]).catch(() => {}),
      launch: () => run('xcrun', ['simctl', 'launch', udid, rec.bundleId]),
    };
  }
  if (rec.platform === 'android') {
    const serial = await adbSerial(rec.bundleId, opts.pid, opts);
    const resolved = (await run('adb', ['-s', serial, 'shell', 'cmd', 'package', 'resolve-activity', '--brief', '-c', 'android.intent.category.LAUNCHER', rec.bundleId])).trim().split('\n').pop();
    if (!resolved || !resolved.includes('/')) throw new Error(`no launcher activity for ${rec.bundleId} on ${serial}`);
    return {
      where: `adb ${serial}`,
      kill: () => run('adb', ['-s', serial, 'shell', 'am', 'force-stop', rec.bundleId]),
      launch: () => run('adb', ['-s', serial, 'shell', 'am', 'start', '-n', resolved]),
    };
  }
  throw new Error(`uitq startup does not know how to relaunch a ${rec.platform} app`);
}

/** Whether a launch record has seen the screen settle: React rendered, then `quietMs` without React
 * changing the screen (mounts when the record has no React commits). Animation frames do not count. */
function settled(record, quietMs) {
  if (!record || typeof record.now !== 'number') return false;
  let commits = Array.isArray(record.reactCommits) ? record.reactCommits : [];
  // Commits that created views; a props-only commit (an animation's values pushed to React) is not new content.
  const created = Array.isArray(record.reactCreated) ? record.reactCreated : null;
  if (created && created.length === commits.length) commits = commits.filter((_, i) => created[i] > 0);
  const ev = commits.length ? commits : Array.isArray(record.mounts) ? record.mounts : [];
  if (!ev.length) return false;
  return record.now - ev[ev.length - 1] >= quietMs + 300;
}

/** A run that crashed: React Native's fatal-error screen (LogBox inspector) or its native RedBox. */
function failure(res) {
  const r = (res && res.result) || {};
  if (r.fatalError) return [r.fatalError.title, r.fatalError.message].filter(Boolean).join(': ') || 'a fatal JS error (LogBox)';
  if (r.redBox) return `RedBox: ${r.redBox.message || 'a fatal error'}`;
  return null;
}

const ms = (v) => (typeof v === 'number' && Number.isFinite(v) ? `${Math.round(v)}` : '-');
const pct = (v) => (typeof v === 'number' ? `${Math.round(v * 100)}%` : '');

function format(saved, c) {
  const r = saved.report || {};
  const lines = [];
  const warm = (r.perRun || []).filter((x) => x.warmup).length;
  lines.push(`${saved.device} · startup · ${r.counted} of ${r.runs - warm} runs counted${warm ? ` (+${warm} warm-up)` : ''} · ${saved.where}`);
  if (r.failed) lines.push(c.red(`${r.failed} run${r.failed === 1 ? '' : 's'} failed (a fatal error on screen) and ${r.failed === 1 ? 'is' : 'are'} not counted: the app does not start cleanly.`));
  if (saved.debug) lines.push(c.yellow('Debug build: the bundle comes from Metro and JS is not optimised. Compare runs with each other (uitq startup --compare), not with a release build.'));
  const ready = (r.milestones || []).find((m) => m.key === 'ready');
  if (r.counted && !r.settled) lines.push(c.red(`No run settled: React kept rendering with less than ${ms(r.quietMs)} ms between renders (a timer or a poll re-rendering?). Try a smaller --quiet.`));
  if (ready) lines.push(`${c.bold(`ready ${ms(ready.at.median)} ms`)} median (p90 ${ms(ready.at.p90)}, ${ms(ready.at.min)}–${ms(ready.at.max)}) after the process started; ready = React's last render on screen before ${ms(r.quietMs)} ms without one (animation frames do not count)`);
  const mw = Math.max(9, ...(r.milestones || []).map((m) => m.label.length));
  lines.push('', `${'MILESTONE'.padEnd(mw)} ${'MEDIAN'.padStart(7)} ${'P90'.padStart(7)} ${'MIN'.padStart(7)} ${'MAX'.padStart(7)}`);
  for (const m of r.milestones || []) lines.push(`${m.label.padEnd(mw)} ${ms(m.at.median).padStart(7)} ${ms(m.at.p90).padStart(7)} ${ms(m.at.min).padStart(7)} ${ms(m.at.max).padStart(7)}`);
  const pw = Math.max(5, ...(r.phases || []).map((p) => p.label.length));
  lines.push('', `${'PHASE'.padEnd(pw)} ${'MEDIAN'.padStart(7)} ${'SHARE'.padStart(6)}`);
  const slow = r.slowestPhase && r.slowestPhase.label;
  for (const p of r.phases || []) {
    const row = `${p.label.padEnd(pw)} ${ms(p.ms.median).padStart(7)} ${pct(p.ms.shareOfReady).padStart(6)}`;
    lines.push(p.label === slow ? c.red(row) : row);
  }
  if (r.slowestPhase) lines.push('', `Slowest: ${c.bold(r.slowestPhase.label)}, ${ms(r.slowestPhase.ms.median)} ms median${r.slowestPhase.ms.shareOfReady !== undefined ? ` (${pct(r.slowestPhase.ms.shareOfReady)} of ready)` : ''}.`);
  const noted = (r.perRun || []).filter((x) => x.notes);
  for (const x of noted) lines.push(c.yellow(`run ${x.run}${x.warmup ? ' (warm-up)' : ''}: ${x.notes.join('; ')}`));
  return lines.join('\n');
}

function formatCompare(cmp, a, b, c) {
  const lines = [`startup · ${a} → ${b} · ${cmp.verdict ? c.bold(cmp.verdict) : 'no ready in both'}${typeof cmp.readyChange === 'number' ? ` (ready ${cmp.readyChange > 0 ? '+' : ''}${ms(cmp.readyChange)} ms)` : ''}`];
  if (typeof cmp.loadBefore === 'number') lines.push((cmp.loadDiffers ? c.yellow : c.dim)(`host load ${cmp.loadBefore} → ${cmp.loadAfter}${cmp.loadDiffers ? ': very different, timings may have moved with it; run both on a similar load' : ''}`));
  if (typeof cmp.readyNeeded === 'number' && cmp.verdict === 'within noise') lines.push(c.dim(`a change needs more than ${ms(cmp.readyNeeded)} ms here (twice the runs' spread, at least 5 % of ready)${typeof cmp.pValue === 'number' ? ' and runs that differ beyond luck (rank test p < 0.05)' : ''} to count`));
  if (typeof cmp.pValue === 'number') lines.push(c.dim(`rank test (Mann-Whitney) on the runs' ready: p = ${cmp.pValue}`));
  if (cmp.failedAfter) lines.push(c.red(`${cmp.failedAfter} run${cmp.failedAfter === 1 ? '' : 's'} of ${b} failed (a fatal error on screen): the change breaks startup.`));
  if (cmp.failedBefore) lines.push(c.yellow(`${cmp.failedBefore} run${cmp.failedBefore === 1 ? '' : 's'} of ${a} failed.`));
  for (const [title, list] of [['MILESTONE', cmp.milestones], ['PHASE', cmp.phases]]) {
    const w = Math.max(title.length, ...(list || []).map((x) => String(x.label || x.key).length));
    lines.push('', `${title.padEnd(w)} ${'BEFORE'.padStart(7)} ${'AFTER'.padStart(7)} ${'CHANGE'.padStart(8)}`);
    for (const x of list || []) {
      const change = `${x.change > 0 ? '+' : ''}${ms(x.change)}`;
      const row = `${String(x.label || x.key).padEnd(w)} ${ms(x.before).padStart(7)} ${ms(x.after).padStart(7)} ${change.padStart(8)}`;
      lines.push(!x.beyondNoise ? c.dim(row) : x.change > 0 ? c.red(row) : c.green(row));
    }
  }
  lines.push('', c.dim('Dimmed: within the runs\' own spread (twice the larger MAD).'));
  return lines.join('\n');
}

module.exports = { launcher, settled, failure, format, formatCompare };
