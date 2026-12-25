#!/usr/bin/env node
// Reads the bench output of --crescent-sidebar-bench (chromium/crescent/sidebar_bench.cc) and reports, for the Cmd+D scenarios, what
// the sidebar's rows did frame by frame after the key: when the first row moved, when the last one stopped, how far the pinned row
// jumped in one frame, whether a row went missing for a frame, and the longest gap between frames that changed anything.
//
//   node tools/pin-frames-report.mjs bench.json [more.json ...] [--json] [--frames]
//
// Times are milliseconds from the action (the command run; the key itself comes a little before it). "shown" is the first frame
// the display presented after the commit that changed the rows.
import {readFileSync} from 'node:fs';

const files = process.argv.slice(2).filter(a => !a.startsWith('--'));
const asJson = process.argv.includes('--json');
const showFrames = process.argv.includes('--frames');

const median = xs => { const v = xs.filter(x => x != null).sort((a, b) => a - b); return v.length ? v[Math.floor((v.length - 1) / 2)] : null; };
const max = xs => { const v = xs.filter(x => x != null); return v.length ? Math.max(...v) : null; };
const fmt = x => x == null ? '-' : (Math.round(x * 10) / 10).toString();

const byName = tabs => new Map(tabs.map(t => [t.n, t]));
function differs(a, b) {
  const A = byName(a), B = byName(b);
  if (A.size !== B.size) return true;
  for (const [n, x] of A) {
    const y = B.get(n);
    if (!y || x.y !== y.y || x.x !== y.x || x.h !== y.h || x.c !== y.c || (x.o ?? 1) !== (y.o ?? 1)) return true;
  }
  return false;
}

function analyse(sample) {
  const rec = sample.recording;
  if (!rec) return null;
  // The 'sync' snapshot is taken right after the command, before any layout: rows hold the old lists' coordinates. Only real frames count.
  const frames = rec.frames.filter(f => f.kind !== 'sync');
  const before = frames[0];
  const token = sample.target;
  const rowOf = f => f.tabs.find(t => t.n.includes(token));
  let first = null, last = null, prev = before, changed = [];
  for (const f of frames.slice(1)) {
    if (differs(prev.tabs, f.tabs)) { changed.push(f.t); if (first == null) first = f.t; last = f.t; }
    prev = f;
  }
  // The row's path through the frames that changed anything.
  const path = frames.map(f => ({t: f.t, row: rowOf(f)}));
  let maxStep = 0, reversals = 0, lastDir = 0, missingFrames = 0, seen = false, ended = false;
  const finalRow = rowOf(frames[frames.length - 1]);
  for (let i = 1; i < path.length; i++) {
    const a = path[i - 1].row, b = path[i].row;
    if (a && b) {
      const dy = b.y - a.y;
      if (Math.abs(dy) > maxStep) maxStep = Math.abs(dy);
      const dir = Math.sign(dy);
      if (dir && lastDir && dir !== lastDir) reversals++;
      if (dir) lastDir = dir;
    }
  }
  // A row that is there before and at the end but not between (a flash), ignoring the row that left the visible part.
  const names = new Set(before.tabs.map(t => t.n));
  const finalNames = new Set(frames[frames.length - 1].tabs.map(t => t.n));
  let flashRows = 0;
  for (const n of names) {
    if (!finalNames.has(n)) continue;
    if (frames.some(f => !f.tabs.some(t => t.n === n))) flashRows++;
  }
  for (const p of path.slice(1)) {
    if (p.row) seen = true;
    else if (seen && finalRow) missingFrames++;
  }
  const gaps = changed.slice(1).map((t, i) => t - changed[i]);
  const present = t => t == null ? null : (rec.presented.find(p => p >= t) ?? null);
  const travel = path[0].row && finalRow ? Math.abs(finalRow.y - path[0].row.y) : null;
  return {
    iteration: sample.iteration,
    handled_ms: sample.handled_ms,
    first_change_ms: first,
    first_shown_ms: present(first),
    last_change_ms: last,
    last_shown_ms: present(last),
    changed_frames: changed.length,
    longest_gap_ms: gaps.length ? Math.max(...gaps) : null,
    row_travel_px: travel,
    row_max_step_px: maxStep,
    row_reversals: reversals,
    row_missing_frames: missingFrames,
    rows_flashed: flashRows,
    from: path[0].row?.c, to: finalRow?.c,
    target_before: path[0].row?.y, target_after: finalRow?.y,
  };
}

const out = [];
for (const file of files) {
  const data = JSON.parse(readFileSync(file, 'utf8'));
  // The rename cases are required: a row or a name field that was not there is a failure, not a case left out.
  for (const [scenario, samples] of Object.entries(data.scenarios || {}))
    if (scenario.startsWith('rename:') && samples.some(s => s.skipped)) {
      console.error(`FAILED ${scenario}: the case did not run (${samples.map(s => s.skipped).filter(Boolean).join(', ')})`);
      process.exitCode = 1;
    }
  for (const [scenario, samples] of Object.entries(data.scenarios || {})) {
    const rows = [];
    for (const s of samples) {
      if (s.skipped) continue;
      const a = analyse(s);
      if (a) rows.push(a);
    }
    if (!rows.length) continue;
    out.push({file, scenario, spec: data.spec, rows});
  }
}

if (asJson) { console.log(JSON.stringify(out, null, 1)); process.exit(process.exitCode || 0); }
for (const o of out) {
  console.log(`\n${o.file}  ${o.scenario}  (${JSON.stringify(o.spec)})`);
  for (const dir of ['even', 'odd']) {
    const rows = o.rows.filter(r => (r.iteration % 2 === 0) === (dir === 'even'));
    if (!rows.length) continue;
    const label = o.scenario === 'pin_toggle_today' ? (dir === 'even' ? 'pin (Today -> pins)' : 'unpin (pins -> Today)') : `iteration ${dir}`;
    console.log(`  ${label}: n=${rows.length}`);
    for (const k of ['handled_ms', 'first_change_ms', 'first_shown_ms', 'last_change_ms', 'last_shown_ms', 'changed_frames', 'longest_gap_ms',
                     'row_travel_px', 'row_max_step_px', 'row_reversals', 'row_missing_frames', 'rows_flashed']) {
      console.log(`    ${k.padEnd(20)} median ${fmt(median(rows.map(r => r[k]))).padStart(7)}   max ${fmt(max(rows.map(r => r[k]))).padStart(7)}`);
    }
  }
  if (showFrames) for (const r of o.rows) console.log(JSON.stringify(r));
}
