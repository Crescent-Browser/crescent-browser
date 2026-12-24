// Copyright 2026 Crescent Authors. MIT License.
// macOS only. One packaged build as a JOINED computer (the manual QA enrollment) against the headless dev Hub (native/core/sync/tools/dev_hub.cc) on this computer's private address; throwaway data only,
// no account and no real Hub of anyone's. The Hub's own commands stand for the other computer (B) and its tree is what a third member would read.
// Docs: docs/plans/all-profiles-sync.md, section 5B. The library is four Profiles with one Space each (600, 630, 740 and 10 pins at --scale full, a tenth of that at --scale small), folders, split views
// and Favorites. After every scenario one checker compares what this computer sees of every Profile with the Hub's tree in full, and fails on any removal the scenario did not make.
// Usage: node tools/chromium-all-profiles-qa.mjs <browser binary> --dev-hub <crescent_dev_hub binary> [--scale small|full] [--only name,name] [--out file.json]
// The scenarios (names for --only): close-after-change (a pin, a rename, a move, an unpin and a deleted folder, each with the Profile's last window closed a second later), close-then-quit,
// close-then-kill, b-edits-while-closed, offline-both, kills, split-pair, quiet, no-sync.
import {spawn, execFileSync} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
import {mkdtemp, mkdir, readFile, readdir, rm, writeFile, stat, appendFile} from 'node:fs/promises';
import {createServer} from 'node:net';
import {networkInterfaces, tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const devHub = flag('--dev-hub');
if (!devHub) throw Error('Give --dev-hub <crescent_dev_hub binary>.');
const scale = flag('--scale') ?? 'small';
const only = flag('--only')?.split(',');
const outFile = flag('--out');
const reuse = flag('--reuse-data');  // a data folder made by another build: this build starts on it (the "first start with old data" run)
const lan = Object.values(networkInterfaces()).flat().find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address));
if (!lan) throw Error('This test needs a private IPv4 address on this computer.');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '127.0.0.1', () => { const {port} = s.address(); s.close(() => done(port)); }); });
const dir = reuse ? reuse : await mkdtemp(join(tmpdir(), 'crescent-all-profiles-'));
const files = {code: join(dir, 'code.txt'), trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json'), tree: join(dir, 'hub-tree.json')};
const profileDir = join(dir, 'profile');
const NAMES = ['Work', 'Home', 'Side project', 'Tiny'];
const COUNTS = scale === 'full' ? [600, 630, 740, 10] : [60, 63, 74, 10];
const FOLDERS = scale === 'full' ? [34, 34, 67, 0] : [4, 4, 6, 0];  // (135 in all at full scale)
const results = [];
let hub, browser, port, hubArgs;
const hubOut = [];
const log = (...a) => console.log(new Date().toISOString().slice(11, 19), ...a);
const record = (scenario, what, ok, more = '') => { results.push({scenario, what, ok: !!ok, more}); log(`${ok ? 'OK  ' : 'FAIL'} [${scenario}] ${what}${more ? ' (' + more + ')' : ''}`); };
async function until(check, why, ms = 90000, step = 500) {
  const deadline = Date.now() + ms;
  for (;;) { const value = await check(); if (value) return value; if (Date.now() > deadline) throw Error('Timed out: ' + why); await pause(step); }
}
const waited = async (f, ms, step = 1000) => { const t0 = Date.now(); for (;;) { if (await Promise.resolve().then(f).catch(() => false)) return Math.round((Date.now() - t0) / 100) / 10; if (Date.now() - t0 > ms) return null; await pause(step); } };
const trace = async () => (await readFile(files.trace, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(l => { try { return JSON.parse(l); } catch { return {}; } });
const lastState = async () => (await trace()).filter(e => e.event === 'state').at(-1);
const hubSay = line => hub.stdin.write(line + '\n');
async function hubTree() {
  await rm(files.tree, {force: true});
  hubSay('dump ' + files.tree);
  const {state} = await until(async () => { try { return JSON.parse(await readFile(files.tree, 'utf8')); } catch { return null; } }, 'the Hub dumped its tree', 20000);
  return new Map(state.nodes.map(n => [n.id, n]));
}
const command = ops => hubSay('command ' + JSON.stringify({actor: {type: 'user', name: 'hub-mac'}, ops}));
const create = (id, type, parent, pos, group) => ({op: 'node.create', id, type, parent, pos, [type === 'pin' ? 'content' : 'meta']: group});
const markPos = (deletion, profileId) => 'rmark' + Buffer.concat([Buffer.from(deletion), Buffer.alloc(Math.max(0, 10 - deletion.length))]).toString('hex') + createHash('sha256').update(profileId).digest('hex').slice(0, 16) + 'z';
const letters = n => String.fromCharCode(97 + Math.floor(n / 676) % 26) + String.fromCharCode(97 + Math.floor(n / 26) % 26) + String.fromCharCode(97 + n % 26);
const pos = n => 'm' + letters(n);

// ---- the library the Hub holds ----
let H = NAMES.map(() => randomUUID());
let lib = H.map((profile, k) => {
  const space = `${profile}_${randomUUID()}`;
  const folders = Array.from({length: FOLDERS[k]}, () => `${profile}_${randomUUID()}`);
  const pins = Array.from({length: COUNTS[k]}, () => `${profile}_${randomUUID()}`);
  return {profile, space, folders, pins, splits: [], favorites: []};
});
async function makeLibrary() {
  const ops = [];
  H.forEach((profile, k) => {
    const l = lib[k];
    ops.push(create(profile, 'profile', 'root', pos(k), {name: NAMES[k]}), create(l.space, 'space', profile, 'i', {name: `${NAMES[k]} space`}));
    l.folders.forEach((f, i) => ops.push(create(f, 'folder', l.space, pos(i), {name: `Folder ${i}`})));
    l.pins.forEach((p, i) => {
      const parent = l.folders.length && i % 3 !== 0 ? l.folders[i % l.folders.length] : l.space;
      ops.push(create(p, 'pin', parent, pos(i + 1000), {url: `https://example.com/${k}/${i}`, title: `Page ${k}-${i}`}));
    });
    // two split views of two pages each, and (in the first Profile) Favorites
    for (let s = 0; s < 2 && COUNTS[k] > 20; s++) {
      const split = `${profile}_${randomUUID()}`, a = `${profile}_${randomUUID()}`, b = `${profile}_${randomUUID()}`;
      l.splits.push(split);
      ops.push({op: 'node.create', id: split, type: 'split', parent: l.space, pos: pos(5000 + s), layout: {orientation: 'horizontal', children: [a, b], ratios: [500000, 500000], focus: a}}, create(a, 'pin', split, 'i', {url: `https://example.com/${k}/split${s}a`, title: `Split ${k}${s}a`}), create(b, 'pin', split, 'r', {url: `https://example.com/${k}/split${s}b`, title: `Split ${k}${s}b`}));
    }
    if (k === 0) for (let f = 0; f < 4; f++) { const id = `${profile}_${randomUUID()}`; l.favorites.push(id); ops.push(create(id, 'pin', `fav:${profile}`, pos(f), {url: `https://example.com/fav${f}`, title: `Favorite ${f}`})); }
  });
  for (let i = 0; i < ops.length; i += 150) { command(ops.slice(i, i + 150)); await pause(300); }
}

// ---- the Hub, and the computer under test ----
function startHub() {
  hub = spawn(devHub, hubArgs, {stdio: ['pipe', 'pipe', 'pipe']});
  hub.stdout.on('data', d => hubOut.push(d.toString())); hub.stderr.on('data', d => hubOut.push(d.toString()));
}
const stopHub = async () => { hubSay('quit'); await pause(700); hub.kill('SIGTERM'); await pause(1500); };
let launchedAt = 0, pendingFirst = null;
async function startBrowser(extra = []) {
  await rm(join(profileDir, 'DevToolsActivePort'), {force: true});
  launchedAt = Date.now();
  browser = launchTestBrowser(binary, profileDir, null, 'Default', ['--crescent-join-hub-qa', '--crescent-check-removals', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + files.trace,
    '--crescent-mac-sync-qa-edits=' + files.edits, '--headless=new', '--disable-features=SystemNotifications,MacAppCodeSignClone', ...extra]);
  pendingFirst = firstWindowMs();
}
const editsSeen = async () => (await trace()).filter(e => e.event === 'qa-edits').length;
async function edit(list, ms = 90000) {
  const seen = await editsSeen();
  await writeFile(files.edits, JSON.stringify(list));
  await until(async () => (await editsSeen()) > seen, 'the browser made the edit ' + JSON.stringify(list).slice(0, 120), ms);
}
async function opNoWait(list) { await writeFile(files.edits, JSON.stringify(list)); }
// The folder of a Profile of the browser, by the Hub Profile it holds (read from the Preferences files).
async function folderOf(k) {
  for (const name of await readdir(profileDir).catch(() => [])) {
    if (name !== 'Default' && !/^Profile \d+$/.test(name)) continue;
    const prefs = JSON.parse(await readFile(join(profileDir, name, 'Preferences'), 'utf8').catch(() => '{}'));
    if (prefs?.crescent?.profile_id === H[k]) return name;
  }
  return null;
}
async function stopBrowser() { await browser.stop(); await pause(1500); }
async function killBrowser() { await browser.kill(); await pause(1500); }

// ---- the checker ----
const inTrash = (tree, n) => { for (let i = 0; i < 200 && n; i++) { if (n.parent === 'trash') return true; if (n.parent === 'root') return false; n = tree.get(String(n.parent).replace(/^fav:/, '')); } return false; };
const profileOf = (tree, n) => { for (let i = 0; i < 200 && n; i++) { if (n.type === 'profile') return n.id; if (n.parent === 'trash' || n.parent === 'root') return null; n = tree.get(String(n.parent).replace(/^fav:/, '')); } return null; };
const expectedGone = new Set();  // Hub ids the scenarios removed on purpose
const textOf = n => JSON.stringify([n.type, n.parent, n.meta?.name ?? n.content?.title ?? n.name ?? '', n.content?.url ?? n.url ?? '']);
async function hubLive() {
  const tree = await hubTree();
  const live = new Map(), trash = new Set();
  for (const n of tree.values()) {
    if (!['profile', 'space', 'folder', 'pin', 'split'].includes(n.type)) continue;
    if (n.held_device) continue;
    if (inTrash(tree, n)) { trash.add(n.id); continue; }
    if (n.type === 'split' || tree.get(n.parent)?.type === 'split') continue;  // (the pages of a split are not in what this computer's state lists; the split-pair scenario reads the Hub's own tree)
    live.set(n.id, n);
  }
  return {live, trash, tree};
}
const nameOf = n => n.meta?.name ?? n.name ?? '';
const urlOf = n => n.content?.url ?? n.url ?? '';
// The Profile of a node in this computer's own list (the trace's state): by walking its parents.
function mineByProfile(state) {
  const by = new Map(state.nodes.map(n => [n.id, n]));
  const out = H.map(() => new Map());
  for (const n of state.nodes) {
    if (n.type === 'profile') continue;
    let at = n;
    for (let i = 0; i < 50 && at && at.type !== 'profile'; i++) at = by.get(String(at.parent).replace(/^fav:/, ''));
    const k = at ? H.indexOf(at.id) : -1;
    if (k >= 0) out[k].set(n.id, n);
  }
  return out;
}
const closedProfiles = new Set();  // Profiles whose windows the scenario closed: this computer's own list of them is not what it sees with a window
// What this computer sees of every Profile that has a window (the QA trace's last "state"), against what the Hub has live; and the Hub's own tree for the closed ones is read by `hubHas`.
async function compare(scenarioName, wait = 60000, profiles = [0, 1, 2, 3]) {
  let last = null;
  const ok = await waited(async () => {
    const [{live}, state] = await Promise.all([hubLive(), lastState()]);
    if (!state) return false;
    const mine = mineByProfile(state);
    const hubBy = H.map(() => new Map());
    for (const [id, n] of live) { const k = H.indexOf(profileOf(live, n)); if (k >= 0 && n.type !== 'profile') hubBy[k].set(id, n); }
    const diff = {missingHere: [], missingOnHub: [], different: []};
    for (const k of profiles) {
      if (closedProfiles.has(k)) continue;
      for (const [id, n] of hubBy[k]) if (!mine[k].has(id)) diff.missingHere.push(id);
      for (const [id, n] of mine[k]) {
        const h = hubBy[k].get(id);
        if (!h) { diff.missingOnHub.push(id); continue; }
        if (n.type !== h.type || (n.type !== 'pin' && n.name !== nameOf(h)) || (n.type === 'pin' && n.url !== urlOf(h))) diff.different.push(id);
        if (String(n.parent) !== String(h.parent) && !(n.type === 'pin' && String(n.parent).startsWith('fav:'))) diff.different.push(id);
      }
    }
    last = diff;
    return !diff.missingHere.length && !diff.missingOnHub.length && !diff.different.length;
  }, wait, 2000);
  if (ok === null) record(scenarioName, 'A and the Hub agree on every Profile with a window', false, `missing here ${last.missingHere.length}, missing on the Hub ${last.missingOnHub.length}, different ${last.different.length}`);
  else record(scenarioName, 'A and the Hub agree on every Profile with a window', true, ok + ' s');
  return ok !== null;
}
// Whether a change reached the Hub (read from its own tree, whatever A shows), within `wait` ms; and that nothing else was removed.
async function hubHas(scenarioName, what, test, wait = 60000) {
  const t = await waited(async () => test((await hubLive()).live), wait, 1500);
  record(scenarioName, what, t !== null, t === null ? `not within ${wait / 1000} s` : t + ' s');
  return t !== null;
}
async function noStray(scenarioName) {
  const {trash, tree} = await hubLive();
  const stray = [...trash].filter(id => !expectedGone.has(id));
  record(scenarioName, 'nothing was removed that the scenario did not remove', stray.length === 0, stray.length ? `${stray.length}: ` + stray.slice(0, 2).map(id => `${tree.get(id)?.type} ${id.slice(-8)}`).join(',') : '');
}
const descendants = (live, id) => { const out = [id]; for (let i = 0; i < out.length; i++) for (const n of live.values()) if (n.parent === out[i]) out.push(n.id); return out; };

// ---- measurements ----
// The time from the start of the process to the first page of a window, and the memory of every process of the browser (resident size, summed).
async function firstWindowMs() {
  const t0 = launchedAt;
  for (let i = 0; i < 600; i++) {
    try {
      const [port] = (await readFile(join(profileDir, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      if (list.some(t => t.type === 'page')) return Date.now() - t0;
    } catch {}
    await pause(50);
  }
  return null;
}
function rssMb() {
  try {
    const out = execFileSync('ps', ['-axo', 'pgid=,rss=']).toString().split('\n').map(l => l.trim().split(/\s+/).map(Number));
    return Math.round(out.filter(([pgid]) => pgid === browser.pid).reduce((sum, [, rss]) => sum + (rss || 0), 0) / 1024);
  } catch { return null; }
}
const measures = {};
// Two quiet minutes: what this computer looks at, applies and writes while nothing is done (the trace's events, and the files of the data folder that changed).
async function quietMinutes(label, seconds = 120) {
  const before = (await trace()).length;
  const marker = join(dir, 'quiet-marker'); await writeFile(marker, '');
  const t0 = Date.now();
  await pause(seconds * 1000);
  const events = (await trace()).slice(before);
  const count = name => events.filter(e => e.event === name).length;
  let changed = 0;
  try { changed = Number(execFileSync('sh', ['-c', `find "${profileDir}" -type f -newer "${marker}" 2>/dev/null | grep -v -E "DevToolsActivePort|trace" | wc -l`]).toString().trim()); } catch {}
  measures[label] = {seconds, looks: count('look'), pulls: count('pull'), applied: count('applied'), published: count('published'), eventsInAll: events.length, filesChanged: changed, rssMb: rssMb()};
  log('quiet', label, JSON.stringify(measures[label]));
}

// ---- setup ----
// The data of an earlier run (--reuse-data): the same Hub, the same library, the same user data folder; what is started now is this build.
async function resume() {
  const saved = JSON.parse(await readFile(join(dir, 'lib.json'), 'utf8'));
  H = saved.H; lib = saved.lib; port = saved.port;
  hubArgs = ['--state', join(dir, 'hub'), '--host', lan.address, '--port', String(port), '--auto-approve', '--no-bonjour', '--hub-mac-profile', H[0], '--hub-mac-name', 'Hub Mini', '--code-file', files.code];
  startHub();
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub made a pairing code', 20000);
  await rm(files.trace, {force: true});
  await startBrowser();
  measures.firstWindowMs = await pendingFirst;
  await until(async () => { const s = await lastState(); return s && s.nodes.some(n => n.id === lib[3].pins.at(-1)) && s.nodes.some(n => n.id === lib[0].pins.at(-1)); }, 'the library is here again', 300000, 2000);
  for (let k = 0; k < 4; k++) lib[k].local = await folderOf(k);
  measures.rssAfterSetupMb = rssMb();
  const first = [...(await hubLive()).trash];
  for (const id of first) expectedGone.add(id);
}
async function setup() {
  if (reuse) return resume();
  await mkdir(join(profileDir, 'Default'), {recursive: true, mode: 0o700});
  await writeFile(join(profileDir, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Space 1'}]}}}));
  port = await freePort();
  hubArgs = ['--state', join(dir, 'hub'), '--host', lan.address, '--port', String(port), '--auto-approve', '--no-bonjour', '--hub-mac-profile', H[0], '--hub-mac-name', 'Hub Mini', '--code-file', files.code];
  startHub();
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub made a pairing code', 20000);
  await makeLibrary();
  await until(async () => (await hubTree()).has(lib[3].pins.at(-1)), 'the Hub holds its library', 120000);
  await startBrowser();
  // The first pull makes the Hub's other Profiles here, each with a window of its own, and brings in everything.
  await until(async () => { const s = await lastState(); return s && s.nodes.some(n => n.id === lib[3].pins.at(-1)) && s.nodes.some(n => n.id === lib[2].pins.at(-1)) && s.nodes.some(n => n.id === lib[1].pins.at(-1)) && s.nodes.some(n => n.id === lib[0].pins.at(-1)); }, 'the library arrived', 600000, 3000);
  await pause(5000);
  measures.firstWindowMs = await pendingFirst;
  measures.rssAfterSetupMb = rssMb();
  for (let k = 0; k < 4; k++) lib[k].local = await folderOf(k);
  log('folders', lib.map(l => l.local).join(', '));
  await writeFile(join(dir, 'lib.json'), JSON.stringify({H, lib, port}));
}

// ---- the scenarios ----
const pickPin = (k, i = 5) => lib[k].pins[i];
const expectedNew = new Set();
// What the person does just before closing a Profile's last window, and what the Hub must have afterwards.
const variants = (k, round = 0) => ({
  pin: () => { const id = randomUUID(); expectedNew.add(id); return {edit: [{op: 'create', type: 'pin', id, profile: H[k], parent: lib[k].space, url: `https://example.com/new/${id.slice(0, 6)}`, title: 'Pinned just before closing'}],
    test: live => [...live.values()].some(n => n.type === 'pin' && urlOf(n) === `https://example.com/new/${id.slice(0, 6)}`)}; },
  rename: () => { const name = `${NAMES[k]} renamed ${Math.floor(Math.random() * 1000)}`; return {edit: [{op: 'rename', type: 'space', id: lib[k].space, profile: H[k], name}], test: live => nameOf(live.get(lib[k].space) ?? {}) === name}; },
  move: () => { const id = pickPin(k, 7 + 20 * round), to = lib[k].folders[round] ?? lib[k].space; return {edit: [{op: 'move', type: 'pin', id, profile: H[k], parent: to}], test: live => live.get(id)?.parent === to}; },
  unpin: () => { const id = pickPin(k, 11 + 20 * round); expectedGone.add(id); return {edit: [{op: 'remove', type: 'pin', id, profile: H[k]}], test: live => !live.has(id)}; },
  'delete-folder': async () => { const f = lib[k].folders.at(-1 - round); for (const id of descendants((await hubLive()).live, f)) expectedGone.add(id); return {edit: [{op: 'remove', type: 'folder', id: f, profile: H[k]}], test: live => !live.has(f)}; },
});
// One variant: edit, close the Profile's windows a second later, and the Hub must have it with nobody opening the Profile again. Then the window comes back.
async function closeAndCheck(name, k, v, {quit = false, kill = false, wait = 60000} = {}) {
  await edit(v.edit);
  await pause(1000);
  closedProfiles.add(k);
  await opNoWait([{op: 'close-windows', profile: lib[k].local}]);
  if (quit) { await pause(200); await stopBrowser(); await startBrowser(); for (const j of [1, 2, 3]) closedProfiles.add(j); await pause(5000); }  // (a start brings back the window of the Profile last used only)
  if (kill) { await pause(3000); await killBrowser(); await startBrowser(); for (const j of [1, 2, 3]) closedProfiles.add(j); await pause(5000); }
  const arrived = await hubHas(name, 'the Hub has the change with no window open', v.test, wait);
  await noStray(name);
  await opNoWait([{op: 'open-window', profile: lib[k].local}]);
  await pause(4000);
  closedProfiles.delete(k);
  if (!arrived) await hubHas(name, '... and has it once a window is open again', v.test, 60000);
  await compare(name, 60000);
}
const scenarios = {
  async 'close-after-change'() {
    const profileFor = {pin: 1, rename: 2, move: 2, unpin: 1, 'delete-folder': 2};  // (the move needs a Profile with a folder)
    for (const what of Object.keys(profileFor)) { const k = profileFor[what]; await closeAndCheck(`close-after-change/${what}`, k, await variants(k, 0)[what]()); }
  },
  async 'close-then-quit'() {
    for (const what of Object.keys(variants(2))) await closeAndCheck(`close-then-quit/${what}`, 2, await variants(2, 1)[what](), {quit: true});
    for (const j of [1, 2, 3]) { await opNoWait([{op: 'open-window', profile: lib[j].local}]); closedProfiles.delete(j); await pause(2500); }
  },
  async 'close-then-kill'() {
    for (const what of Object.keys(variants(2))) await closeAndCheck(`close-then-kill/${what}`, 2, await variants(2, 2)[what](), {kill: true});
    for (const j of [1, 2, 3]) { await opNoWait([{op: 'open-window', profile: lib[j].local}]); closedProfiles.delete(j); await pause(2500); }
  },
  async 'b-edits-while-closed'() {
    for (let k = 1; k < 4; k++) { closedProfiles.add(k); await opNoWait([{op: 'close-windows', profile: lib[k].local}]); await pause(1500); }
    const added = [];
    const ops = [];
    for (let k = 1; k < 4; k++) {
      const id = `${H[k]}_${randomUUID()}`; added.push(id);
      ops.push(create(id, 'pin', lib[k].space, pos(9000 + k), {url: `https://example.com/b/${k}`, title: `B added ${k}`}));
      ops.push({op: 'node.setMeta', id: lib[k].space, meta: {name: `${NAMES[k]} by B`}});
    }
    command(ops);
    await pause(15000);
    await noStray('b-edits-while-closed');
    const hubNow = (await hubLive()).live;
    record('b-edits-while-closed', 'A sent nothing back that undoes B\'s changes', added.every(id => hubNow.has(id)) && [1, 2, 3].every(k => nameOf(hubNow.get(lib[k].space)) === `${NAMES[k]} by B`));
    const shown = {};
    for (let k = 1; k < 4; k++) {
      await opNoWait([{op: 'open-window', profile: lib[k].local}]);
      shown[k] = await waited(async () => (await lastState())?.nodes.some(n => n.id === added[k - 1]), 30000, 500);
      closedProfiles.delete(k);
    }
    record('b-edits-while-closed', "B's pin is here within 2 s of the window opening, in all three", Object.values(shown).every(s => s !== null && s <= 2), JSON.stringify(shown));
    await compare('b-edits-while-closed', 60000);
    await noStray('b-edits-while-closed');
  },
  async 'offline-both'() {
    await stopHub();
    const id = randomUUID();
    await edit([{op: 'create', type: 'pin', id, profile: H[1], parent: lib[1].space, url: 'https://example.com/offline/a', title: 'Added on A offline'}]);
    await pause(1000);
    closedProfiles.add(1);
    await opNoWait([{op: 'close-windows', profile: lib[1].local}]);
    await pause(3000);
    startHub();
    await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub is back', 20000);
    const b = `${H[2]}_${randomUUID()}`;
    command([create(b, 'pin', lib[2].space, pos(9500), {url: 'https://example.com/offline/b', title: 'Added on B offline'})]);
    await hubHas('offline-both', 'the union: A\'s pin and B\'s pin are both on the Hub', live => live.has(b) && [...live.values()].some(n => urlOf(n) === 'https://example.com/offline/a'), 180000);
    await noStray('offline-both');
    await opNoWait([{op: 'open-window', profile: lib[1].local}]);
    await pause(4000);
    closedProfiles.delete(1);
    await compare('offline-both', 90000);
  },
  async kills() {
    const count = Number(process.env.KILLS ?? 20);
    const made = [];
    for (let i = 0; i < count; i++) {
      const k = 1 + i % 3;
      const id = randomUUID();
      made.push(`https://example.com/kill/${i}`);
      await opNoWaitOk([{op: 'create', type: 'pin', id, profile: H[k], parent: lib[k].space, url: `https://example.com/kill/${i}`, title: `Kill ${i}`}]);
      await pause(Math.floor(Math.random() * 6000));
      if (i % 2) await opNoWait([{op: 'close-windows', profile: lib[k].local}]);
      await pause(Math.floor(Math.random() * 3000));
      await killBrowser();
      await startBrowser();
      await pause(4000);
    }
    for (let k = 1; k < 4; k++) await opNoWait([{op: 'open-window', profile: lib[k].local}]), await pause(2000);
    await pause(15000);
    await compare('kills', 240000);
    await noStray('kills');
    const hubNow = (await hubLive()).live;
    const urls = new Set([...hubNow.values()].map(urlOf));
    const missing = made.filter(u => !urls.has(u));
    record('kills', 'every pin made before a kill that took effect is on the Hub, or was never made (no pin made twice)', [...hubNow.values()].filter(n => made.includes(urlOf(n))).length <= made.length, `${made.length - missing.length} of ${made.length} reached the Hub`);
  },
  async quiet() { await quietMinutes('quiet-with-windows'); for (let k = 1; k < 4; k++) { closedProfiles.add(k); await opNoWait([{op: 'close-windows', profile: lib[k].local}]); await pause(1500); }
    await pause(10000);
    await quietMinutes('quiet-three-profiles-with-no-window');
    for (let k = 1; k < 4; k++) { await opNoWait([{op: 'open-window', profile: lib[k].local}]); closedProfiles.delete(k); }
    await pause(5000); },
  async 'split-pair'() {
    const before = (await hubTree());
    const pagesOf = (tree, s) => [...tree.values()].filter(n => n.parent === s && !inTrash(tree, n)).length;
    for (let k = 1; k < 3; k++) { closedProfiles.add(k); await opNoWait([{op: 'close-windows', profile: lib[k].local}]); await pause(1500); }
    await pause(25000);
    const after = await hubTree();
    const same = lib.slice(1, 3).every(l => l.splits.every(s => after.has(s) === before.has(s) && (!before.has(s) || (inTrash(after, after.get(s)) === inTrash(before, before.get(s)) && after.get(s).parent === before.get(s).parent && pagesOf(after, s) === pagesOf(before, s)))));
    record('split-pair', 'every split of the closed Profiles is on the Hub as it was, with its pages (the splits the first pull left)', same);
    await noStray('split-pair');
    for (let k = 1; k < 3; k++) { await opNoWait([{op: 'open-window', profile: lib[k].local}]); closedProfiles.delete(k); }
    await pause(5000);
    const again = await hubTree();
    record('split-pair', 'and after the windows open again', lib.slice(1, 3).every(l => l.splits.every(s => again.has(s) === before.has(s) && (!before.has(s) || (inTrash(again, again.get(s)) === inTrash(before, before.get(s)) && pagesOf(again, s) === pagesOf(before, s))))));
  },
};
async function opNoWaitOk(list) { try { await opNoWait(list); return true; } catch { return false; } }

try {
  await setup();
  await compare('setup', 120000);
  // What the Hub already has in its Trash once the first pull is done is not any scenario's removal: on main the first pull flattens a split view of the Hub's (its page goes to the Space, the split is trashed).
  const first = [...(await hubLive()).trash];
  for (const id of first) expectedGone.add(id);
  record('setup', 'nothing at all was removed by the first pull', first.length === 0, first.length ? `${first.length} in the Trash after it: ` + first.map(id => (/split/.test(id) ? 'a split' : id.slice(-8))).join(',') : '');
  for (const [name, run] of Object.entries(scenarios)) {
    if (only && !only.includes(name)) continue;
    log('== scenario', name);
    try { await run(); } catch (error) { record(name, 'ran to its end', false, String(error.message ?? error).slice(0, 200)); }
  }
} catch (error) {
  console.log('STOPPED: ' + (error.stack ?? error));
  console.log('Hub said: ' + hubOut.join('').split('\n').filter(l => !/tree written/.test(l)).join('\n').slice(-3000));
  results.push({scenario: 'setup', what: 'ran', ok: false, more: String(error.message ?? error)});
} finally {
  const failed = results.filter(r => !r.ok);
  console.log('MEASURES ' + JSON.stringify(measures));
  console.log(`\n${results.length - failed.length} of ${results.length} checks passed; data in ${dir}`);
  if (outFile) await writeFile(outFile, JSON.stringify({scale, results, measures}, null, 1));
  try { await browser?.stop(); } catch {}
  try { hubSay('quit'); await pause(500); hub?.kill('SIGTERM'); } catch {}
  process.exit(failed.length ? 1 : 0);
}
