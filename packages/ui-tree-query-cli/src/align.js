'use strict';

// Text output of `uitq align` and its verdict. Pure, for the CLI and its tests.

const { c, clean } = require('./format');

const num = (v) => (Math.round(v * 100) / 100).toString();
const signed = (v) => (v > 0 ? `+${num(v)}` : num(v));
const name = (n) => (n.testID ? clean(n.testID) : `${clean(n.type || 'view')}${n.text ? ` "${clean(n.text)}"` : ''}`);

/** Whether the reply is a failure: a checked axis that is not aligned, or uneven spacing. */
function failed(r) {
  if (!r || !r.axes) return false;
  // Not on a shared relation to the parent: fine when they line up with each other, unless
  // --expect asked for that relation.
  const ok = (a) => a.aligned || (!r.expected && a.together && a.together.verdict !== 'off');
  if (Object.values(r.axes).some((a) => !ok(a))) return true;
  return !!(r.spacing && r.spacing.verdict === 'off');
}

function format(res) {
  const r = res.result || {};
  const p = r.parent || {};
  const lines = [];
  const ct = p.content || {};
  const flex = p.flex || {};
  const flexText = Object.entries(flex).map(([k, v]) => `${k} ${v}`).join(' · ');
  lines.push(`${res.device || ''} · parent ${clean(p.testID)}${r.count > 1 ? ` (1 of ${r.count}, --index picks)` : ''} · content box x ${num(ct.x)}..${num(ct.x + ct.w)} y ${num(ct.y)}..${num(ct.y + ct.h)} · scale ${p.scale}`);
  if (flexText) lines.push(c.dim(`  ${flexText}`));
  for (const [axis, a] of Object.entries(r.axes || {})) {
    const total = (a.nodes || []).length;
    if (!total) {
      lines.push(c.red(`${axis}  nothing to check: no element matched`));
      continue;
    }
    const together = a.together && a.together.verdict !== 'off';
    const head = a.aligned ? c.green(`${axis}  aligned: ${a.shared}`)
      : together && !r.expected ? c.green(`${axis}  aligned with each other on their ${a.together.edge}`) + c.dim(` (not on the parent's edge or centre: ${a.sharedBy} of ${total} on ${a.shared})`)
      : c.red(`${axis}  not aligned: ${a.sharedBy} of ${total} on ${a.shared}`);
    lines.push(head + c.dim(`  (offsets from the parent's content ${axis === 'x' ? 'left, centre, right' : 'top, centre, bottom'}; + is towards the ${axis === 'x' ? 'right' : 'bottom'})`));
    if (a.together) {
      const t = a.together;
      const tc = t.verdict === 'off' ? c.red : t.verdict === 'ok' ? c.green : c.yellow;
      const from = a.aligned || t.verdict === 'off' || t.edge === 'baseline' ? '' : `, ${signed(t.atPx)} px from the parent's ${t.edge}`;
      lines.push(`    ${tc(`with each other: ${t.verdict}`)} on their ${t.edge}, ${num(t.spreadPx)} px apart${from}`);
    }
    for (const n of a.nodes || []) {
      const o = n.offsets || {};
      const rel = o[a.shared] || {};
      const v = rel.verdict || '?';
      const color = v === 'off' ? c.red : v === 'ok' ? c.green : c.yellow;
      const others = Object.entries(o).filter(([k, x]) => k !== a.shared && x.verdict !== 'off').map(([k]) => k);
      let line = `    ${color(v.padEnd(8))} ${name(n)}  ${a.shared} ${signed(rel.px)} px (${signed(rel.pt)} pt)`;
      if (others.length) line += c.dim(`  also on ${others.join(', ')}`);
      if (n.measuredOn && n.measuredOn !== 'layout box') {
        const b = (n.boxOffsets || {})[a.shared];
        line += c.dim(`  measured on ${n.measuredOn}${b ? `; its box: ${signed(b.px)} px` : ''}`);
      }
      lines.push(line);
      if (n.causes && v !== 'ok') lines.push(c.dim(`             ${n.causes.join('; ')}`));
    }
  }
  if (r.spacing) {
    const s = r.spacing;
    const color = s.verdict === 'off' ? c.red : s.verdict === 'ok' ? c.green : c.yellow;
    const declared = s.declaredGap != null ? `, declared gap ${s.declaredGap} pt` : '';
    lines.push(`${color(`spacing ${s.verdict}`)}  gaps along ${s.axis}: ${(s.gapsPx || []).map(num).join(', ')} px${declared}${s.verdict === 'rounding' ? ' (1 px from rounding to the pixel grid)' : ''}`);
  }
  for (const s of r.skipped || []) lines.push(c.yellow(`  skipped ${name(s)}: ${s.why}`));
  return lines.join('\n');
}

module.exports = { format, failed };
