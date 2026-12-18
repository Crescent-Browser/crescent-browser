#!/usr/bin/env node
// Sidebar latency harness (docs/sidebar-rows-design.md, "Test plan").
//
// Launches a Crescent build on a fresh synthetic Profile with
// --crescent-sidebar-bench (the build seeds Spaces, folders, unloaded pins and
// Today tabs, then drives its own sidebar with synthetic mouse events and
// records click-to-present times), records a Chromium trace over CDP while it
// runs, and prints per-scenario timings plus where the main thread's time went.
// Never point it at a real Profile: it always makes a new --user-data-dir and
// deletes it afterwards (unless --keep).
//
//   node tools/sidebar-latency-harness.mjs --app /path/CrescentQA.app --scale large [--host macmini] [--port 9361]
//        [--out ./sidebar-latency] [--restore] [--keep] [--iterations 10] [--flags "--some-switch=1 --other"]
//   node tools/sidebar-latency-harness.mjs --analyze bench.json trace.json
//
// --scale small | large | a bench spec such as spaces=4,pins=500,folders=80,today=100,favorites=8,collapsed=50
// --host runs the app on another Mac over ssh (the port is tunnelled; paths are on that Mac, under ~/crescent-qa).
// --restore quits after the run and starts the same Profile again (session restore) with a startup trace, then runs
//   the scenarios once more on the restored window.
import {spawn, execFileSync} from 'node:child_process';
import {mkdirSync, writeFileSync, readFileSync, existsSync, rmSync, createWriteStream} from 'node:fs';
import {join, resolve} from 'node:path';
import {connectCDP} from './chromium-cdp-client.mjs';

const SCALES = {
  small: 'spaces=1,pins=12,folders=3,today=6,favorites=2,collapsed=0',
  large: 'spaces=4,pins=500,folders=80,today=100,favorites=8,collapsed=50',
};
const CATEGORIES = ['views', 'ui', 'toplevel', 'cc', 'viz', 'benchmark', 'latencyInfo', 'input', 'browser',
  'disabled-by-default-devtools.timeline'];
const sleep = ms => new Promise(r => setTimeout(r, ms));

function args(argv) {
  const out = {port: 9361, out: './sidebar-latency', iterations: 10, scale: 'small'};
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--analyze') { out.analyze = [argv[++i], argv[++i]]; continue; }
    if (a === '--restore' || a === '--keep') { out[a.slice(2)] = true; continue; }
    if (a.startsWith('--')) out[a.slice(2)] = argv[++i];
  }
  out.port = Number(out.port);
  out.iterations = Number(out.iterations);
  return out;
}

// ---- Running on this Mac or on --host over ssh ----------------------------
function shell(host, command) {
  const options = {encoding: 'utf8', maxBuffer: 1 << 30};
  return host ? execFileSync('ssh', ['-o', 'BatchMode=yes', host, command], options)
              : execFileSync('/bin/zsh', ['-c', command], options);
}
const q = s => `'${String(s).replaceAll("'", `'\\''`)}'`;

function launch(o, dir, extra) {
  const flags = [`--user-data-dir=${dir}/profile`, '--no-first-run', '--no-default-browser-check', '--use-mock-keychain',
    '--disable-background-networking', '--disable-features=MacAppCodeSignClone',
    `--remote-debugging-port=${o.port}`, '--remote-debugging-address=127.0.0.1',
    `--crescent-sidebar-bench-out=${dir}/bench.json`, ...(o.flags ? String(o.flags).split(' ').filter(Boolean) : []), ...extra];
  // env -i: a test app must not inherit the agent's session (it would be killed with it).
  shell(o.host, `mkdir -p ${q(dir)} && env -i HOME="$HOME" USER="$USER" LOGNAME="$LOGNAME" SHELL=/bin/zsh ` +
    `PATH=/usr/bin:/bin:/usr/sbin:/sbin TMPDIR="$TMPDIR" LANG=en_US.UTF-8 /usr/bin/open -g -n ${q(o.app)} --args ` +
    flags.map(q).join(' '));
}

async function debuggerURL(port) {
  for (let i = 0; i < 240; i++) {
    try {
      const r = await fetch(`http://127.0.0.1:${port}/json/version`);
      if (r.ok) return (await r.json()).webSocketDebuggerUrl;
    } catch {}
    await sleep(500);
  }
  throw new Error('the browser never opened its debugger port');
}

async function runOnce(o, dir, local, spec, label, extra = []) {
  const benchSpec = `${spec},iterations=${o.iterations}`;
  launch(o, dir, [`--crescent-sidebar-bench=${benchSpec}`, ...extra]);
  const tunnel = o.host ? spawn('ssh', ['-o', 'BatchMode=yes', '-N', '-L', `${o.port}:127.0.0.1:${o.port}`, o.host],
                                {stdio: 'ignore'}) : null;
  try {
    const traceFile = join(local, `${label}-trace.json`);
    let stream = null, done;
    const complete = new Promise(r => { done = r; });
    const cdp = await connectCDP(await debuggerURL(o.port), {onEvent: m => {
      if (m.method === 'Tracing.tracingComplete') { stream = m.params.stream; done(); }
    }});
    await cdp.send('Tracing.start', {transferMode: 'ReturnAsStream', streamFormat: 'json',
      traceConfig: {recordMode: 'recordAsMuchAsPossible', includedCategories: CATEGORIES}});
    await sleep(1000);
    shell(o.host, `touch ${q(dir + '/bench.json.go')}`);
    const started = Date.now();
    for (;;) {
      await sleep(2000);
      if (shell(o.host, `test -f ${q(dir + '/bench.json.done')} && echo yes || true`).trim() === 'yes') break;
      if (Date.now() - started > 15 * 60_000) throw new Error('the bench did not finish in 15 minutes');
    }
    await cdp.send('Tracing.end');
    await complete;
    const out = createWriteStream(traceFile);
    for (;;) {
      const chunk = await cdp.send('IO.read', {handle: stream, size: 4 << 20});
      out.write(chunk.base64Encoded ? Buffer.from(chunk.data, 'base64') : chunk.data);
      if (chunk.eof) break;
    }
    await new Promise(r => out.end(r));
    await cdp.send('IO.close', {handle: stream});
    const benchFile = join(local, `${label}-bench.json`);
    writeFileSync(benchFile, shell(o.host, `cat ${q(dir + '/bench.json')}`));
    shell(o.host, `rm -f ${q(dir + '/bench.json')} ${q(dir + '/bench.json.go')} ${q(dir + '/bench.json.done')}`);
    await cdp.send('Browser.close').catch(() => {});
    cdp.close();
    // Wait for the process to go (its session is written on the way out).
    for (let i = 0; i < 60; i++) {
      await sleep(500);
      try { await fetch(`http://127.0.0.1:${o.port}/json/version`); } catch { break; }
    }
    await sleep(2000);
    return {benchFile, traceFile};
  } finally {
    tunnel?.kill();
  }
}

// ---- Analysis -----------------------------------------------------------
const median = a => { if (!a.length) return NaN; const s = [...a].sort((x, y) => x - y); return s[Math.floor((s.length - 1) / 2)]; };
const p90 = a => { if (!a.length) return NaN; const s = [...a].sort((x, y) => x - y); return s[Math.min(s.length - 1, Math.ceil(s.length * 0.9) - 1)]; };
const f = n => Number.isNaN(n) ? '–' : n < 0 ? 'none' : n.toFixed(1);

function loadTrace(file) {
  const text = readFileSync(file, 'utf8');
  const json = JSON.parse(text);
  const events = Array.isArray(json) ? json : json.traceEvents;
  // The browser's main thread.
  let browserPid = null, mainTid = null;
  for (const e of events)
    if (e.ph === 'M' && e.name === 'process_name' && /Browser/.test(e.args?.name ?? '')) browserPid = e.pid;
  for (const e of events)
    if (e.ph === 'M' && e.name === 'thread_name' && e.args?.name === 'CrBrowserMain' && (browserPid == null || e.pid === browserPid)) {
      browserPid = e.pid; mainTid = e.tid;
    }
  // Complete events on the main thread (B/E pairs folded into X).
  const main = [];
  const stack = [];
  for (const e of events) {
    if (e.pid !== browserPid || e.tid !== mainTid) continue;
    if (e.ph === 'X') main.push({name: e.name, ts: e.ts, dur: e.dur ?? 0, args: e.args ?? {}});
    else if (e.ph === 'B') stack.push(e);
    else if (e.ph === 'E') { const b = stack.pop(); if (b) main.push({name: b.name, ts: b.ts, dur: e.ts - b.ts, args: b.args ?? {}}); }
  }
  main.sort((a, b) => a.ts - b.ts || b.dur - a.dur);
  return main;
}

// Inclusive time per name for events that start in [from, to); nested events of the same name count once.
function summarize(main, from, to, filter) {
  const by = new Map();
  const open = new Map();  // name -> end of the outermost instance
  for (const e of main) {
    if (e.ts < from || e.ts >= to || !filter(e)) continue;
    const key = e.name.startsWith('View::Layout') ? `${e.name} ${e.args.class ?? ''}` : e.name;
    if ((open.get(key) ?? -1) > e.ts) continue;
    open.set(key, e.ts + e.dur);
    const s = by.get(key) ?? {count: 0, ms: 0};
    s.count++; s.ms += e.dur / 1000;
    by.set(key, s);
  }
  return by;
}

function analyze(benchFile, traceFile) {
  const bench = JSON.parse(readFileSync(benchFile, 'utf8'));
  const main = traceFile && existsSync(traceFile) ? loadTrace(traceFile) : [];
  // Align the trace clock with the bench's TimeTicks (normally identical on macOS).
  let offset = 0;
  const actions = main.filter(e => e.name === 'Crescent.Bench.Action');
  const samples = Object.values(bench.scenarios).flat().filter(s => s.t0_us);
  if (actions.length && samples.length) {
    const first = samples.reduce((a, b) => a.t0_us < b.t0_us ? a : b);
    const near = actions.reduce((a, b) => Math.abs(a.ts - first.t0_us) < Math.abs(b.ts - first.t0_us) ? a : b);
    offset = Math.abs(near.ts - first.t0_us) < 5e6 ? near.ts - first.t0_us : actions[0].ts - first.t0_us;
  }
  const lines = [];
  lines.push(`Spec ${JSON.stringify(bench.spec)}  marks ${JSON.stringify(bench.marks)}`);
  lines.push('');
  lines.push('| scenario | n | handled ms (med / p90) | first frame ms | main thread idle ms | frame after idle ms |');
  lines.push('|---|---|---|---|---|---|');
  const report = {spec: bench.spec, marks: bench.marks, scenarios: {}};
  for (const [name, list] of Object.entries(bench.scenarios)) {
    const ok = list.filter(s => !s.skipped);
    const col = k => ok.map(s => s[k]).filter(v => v >= 0);
    const row = {n: ok.length, skipped: list.length - ok.length};
    for (const k of ['handled_ms', 'present_ms', 'idle_ms', 'after_idle_present_ms'])
      row[k] = {median: median(col(k)), p90: p90(col(k)), none: ok.filter(s => s[k] < 0).length};
    // Where the time went, summed over the samples' windows (t0 .. idle, at least 50 ms).
    if (main.length) {
      const total = new Map();
      for (const s of ok) {
        const from = s.t0_us + offset, to = from + Math.max(50, s.idle_ms > 0 ? s.idle_ms : 3000) * 1000;
        for (const [k, v] of summarize(main, from, to, e => e.name.startsWith('Crescent.') ||
             e.name.startsWith('View::Layout') || e.name === 'ThreadControllerImpl::RunTask' ||
             e.name === 'View::Paint' || e.name.startsWith('Compositor'))) {
          const t = total.get(k) ?? {count: 0, ms: 0};
          t.count += v.count; t.ms += v.ms; total.set(k, t);
        }
      }
      row.costs = [...total.entries()].map(([k, v]) => ({name: k, count_per_sample: v.count / Math.max(1, ok.length),
        ms_per_sample: v.ms / Math.max(1, ok.length)})).sort((a, b) => b.ms_per_sample - a.ms_per_sample).slice(0, 14);
    }
    report.scenarios[name] = row;
    lines.push(`| ${name} | ${row.n}${row.skipped ? ` (+${row.skipped} skipped)` : ''} | ${f(row.handled_ms.median)} / ${f(row.handled_ms.p90)} | ` +
      `${f(row.present_ms.median)} / ${f(row.present_ms.p90)} | ${f(row.idle_ms.median)} / ${f(row.idle_ms.p90)} | ` +
      `${f(row.after_idle_present_ms.median)} / ${f(row.after_idle_present_ms.p90)}${row.after_idle_present_ms.none ? ` (${row.after_idle_present_ms.none} none)` : ''} |`);
  }
  if (main.length) {
    lines.push('');
    for (const [name, row] of Object.entries(report.scenarios)) {
      if (!row.costs?.length) continue;
      lines.push(`${name}: ` + row.costs.map(c => `${c.name} ${c.ms_per_sample.toFixed(1)} ms ×${c.count_per_sample.toFixed(1)}`).join('; '));
    }
    // Idle with titles ticking in the background.
    const {idle_begin_us: b, idle_end_us: e} = bench.marks;
    if (b && e) {
      const from = b + offset, to = e + offset, seconds = (e - b) / 1e6;
      const by = summarize(main, from, to, x => x.name.startsWith('Crescent.') || x.name === 'ThreadControllerImpl::RunTask' ||
                           x.name.startsWith('View::Layout'));
      const tasks = by.get('ThreadControllerImpl::RunTask');
      lines.push('');
      lines.push(`idle ${seconds.toFixed(1)} s: main-thread tasks ${(tasks?.ms ?? 0).toFixed(1)} ms (${((tasks?.ms ?? 0) / seconds).toFixed(1)} ms/s); ` +
        [...by.entries()].filter(([k]) => k !== 'ThreadControllerImpl::RunTask').sort((x, y) => y[1].ms - x[1].ms).slice(0, 10)
          .map(([k, v]) => `${k} ${v.ms.toFixed(1)} ms ×${v.count}`).join('; '));
      report.idle = Object.fromEntries(by);
    }
    // The whole run: the slowest single Crescent scopes.
    const worst = main.filter(e => e.name.startsWith('Crescent.') && !e.name.startsWith('Crescent.Bench'))
      .sort((a, b) => b.dur - a.dur).slice(0, 12);
    lines.push('');
    lines.push('slowest scopes: ' + worst.map(e => `${e.name} ${(e.dur / 1000).toFixed(1)} ms`).join('; '));
  }
  return {text: lines.join('\n'), report};
}

// ---- Main -----------------------------------------------------------------
const o = args(process.argv.slice(2));
if (o.analyze) {
  const {text, report} = analyze(o.analyze[0], o.analyze[1]);
  console.log(text);
  writeFileSync(o.analyze[0].replace(/\.json$/, '') + '-summary.json', JSON.stringify(report, null, 1));
} else {
  if (!o.app) throw new Error('--app is required');
  const spec = SCALES[o.scale] ?? o.scale;
  const stamp = new Date().toISOString().replace(/[:.]/g, '-');
  const dir = o.host ? `${shell(o.host, 'echo $HOME').trim()}/crescent-qa/sidebar-latency-${stamp}`
                     : resolve(`${process.env.HOME}/crescent-qa/sidebar-latency-${stamp}`);
  const local = resolve(o.out, `${o.scale.replace(/[^a-z0-9]+/gi, '-')}-${stamp}`);
  mkdirSync(local, {recursive: true});
  try {
    const first = await runOnce(o, dir, local, spec, 'seeded');
    const outputs = [first];
    if (o.restore) {
      // The same Profile again: its session restores every tab unloaded.
      const cats = CATEGORIES.join(',');
      outputs.push(await runOnce(o, dir, local, 'noseed', 'restored',
        ['--restore-last-session', `--trace-startup=${cats}`, `--trace-startup-file=${dir}/startup-trace.json`, '--trace-startup-format=json',
         '--trace-startup-duration=20']));
      if (o.host) execFileSync('scp', ['-q', `${o.host}:${dir}/startup-trace.json`, join(local, 'startup-trace.json')]);
      else shell(null, `cp ${q(dir + '/startup-trace.json')} ${q(join(local, 'startup-trace.json'))}`);
    }
    for (const {benchFile, traceFile} of outputs) {
      const {text, report} = analyze(benchFile, traceFile);
      console.log(`\n== ${benchFile}\n${text}`);
      writeFileSync(benchFile.replace(/\.json$/, '-summary.json'), JSON.stringify(report, null, 1));
    }
    console.log(`\nOutputs in ${local}`);
  } finally {
    if (!o.keep) shell(o.host, `rm -rf ${q(dir)}`);
  }
}
