// Copyright 2026 Crescent Authors. MIT License.
// macOS only. One packaged build as a JOINED computer (the manual QA enrollment) against the headless dev Hub (native/core/sync/tools/dev_hub.cc) on this computer's private address; throwaway data only,
// no account and no real Hub of anyone's. The Hub's own commands stand for the other computer (B) and its tree is what a third member would read.
// Docs: docs/plans/all-profiles-sync.md, section 5B. The library is four Profiles with one Space each (600, 630, 740 and 10 pins at --scale full, a tenth of that at --scale small), folders, split views
// and Favorites. After every scenario one checker compares what this computer sees of every Profile with the Hub's tree in full, and fails on any removal the scenario did not make.
// Usage: node tools/chromium-all-profiles-qa.mjs <browser binary> --dev-hub <crescent_dev_hub binary> [--scale small|full] [--only name,name] [--out file.json] [--second] [--second-binary <path>] [--make-data | --reuse-data <folder>]
// The scenarios (names for --only): close-after-change (a pin, a rename, a move, an unpin, a deleted folder and a deleted Space, each with the Profile's last window closed a second later),
// close-then-quit, close-then-kill, b-edits-while-closed, offline-both, offline-busy, two-computers, kills, two-windows, browser-split, leave-site, split-pair, quiet (and latency, only when named). With --second a second browser of the same build joins the same Hub (computer B) and the
// checker compares it too.
import {spawn, execFileSync} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
import {mkdtemp, mkdir, readFile, readdir, rm, writeFile, stat, appendFile} from 'node:fs/promises';
import {createServer} from 'node:net';
import {createServer as createHttpServer} from 'node:http';
import {networkInterfaces, tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const binaryB = process.argv.includes('--second-binary') ? await findTestBrowser(process.argv[process.argv.indexOf('--second-binary') + 1]) : binary;
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const devHub = flag('--dev-hub');
if (!devHub) throw Error('Give --dev-hub <crescent_dev_hub binary>.');
const scale = flag('--scale') ?? 'small';
const only = flag('--only')?.split(',');
const outFile = flag('--out');
const makeData = process.argv.includes('--make-data');  // the library arrives, the browser quits, and the data folder is kept for a later run with --reuse-data (of another build: v0.1.5 makes the data of an upgrade)
const reuse = flag('--reuse-data');  // a data folder made by another build: this build starts on it (the "first start with old data" run)
const second = process.argv.includes('--second');
// --second-binary <path>: computer B runs another build (the release people have, as a test copy), on the same test data.
const lan = Object.values(networkInterfaces()).flat().find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address));
if (!lan) throw Error('This test needs a private IPv4 address on this computer.');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '127.0.0.1', () => { const {port} = s.address(); s.close(() => done(port)); }); });
const dir = reuse ? reuse : await mkdtemp(join(tmpdir(), 'crescent-all-profiles-'));
const files = {code: join(dir, 'code.txt'), trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json'), tree: join(dir, 'hub-tree.json'), traceB: join(dir, 'traceB.jsonl'), editsB: join(dir, 'editsB.json')};
const profileDir = join(dir, 'profile'), profileDirB = join(dir, 'profileB');
let browserB;
// Pages of this computer's own, for Today tabs.
const site = createHttpServer((req, res) => {
  const links = /^\/links\/(\d+)\?n=(\d+)$/.exec(req.url);
  if (req.url.startsWith('/moving')) return res.writeHead(200, {'content-type': 'text/html'}).end('<!doctype html><title>moving</title><script>setInterval(() => history.replaceState({}, "", "/moving?" + Date.now()), 700)</script>');  // (a page whose address never holds still)
  const body = links ? Array.from({length: Number(links[2])}, (_, n) => `<p><a id="l${n}" href="/today/${links[1]}/${n}">page ${n}</a></p>`).join('') : '<p>synthetic</p>';
  res.writeHead(200, {'content-type': 'text/html'}).end(`<!doctype html><title>${req.url}</title>${body}`);
});
await new Promise(r => site.listen(0, '127.0.0.1', r));
const siteOrigin = `http://127.0.0.1:${site.address().port}`;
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
  const doomed = (k === 1 || k === 2) ? Array.from({length: 3}, () => ({space: `${profile}_${randomUUID()}`, pins: Array.from({length: 3}, () => `${profile}_${randomUUID()}`)})) : [];
  return {profile, space, folders, pins, doomed, splits: [], favorites: []};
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
    l.doomed.forEach((d, i) => {
      ops.push(create(d.space, 'space', profile, 'r' + letters(i), {name: `Doomed ${i}`}));
      d.pins.forEach((p, j) => ops.push(create(p, 'pin', d.space, pos(j), {url: `https://example.com/${k}/doomed${i}/${j}`, title: `Doomed ${i}-${j}`})));
    });
    // two split views of two pages each, and (in the first Profile) Favorites
    for (let s = 0; s < 2 && COUNTS[k] > 20; s++) {
      const split = `${profile}_${randomUUID()}`, a = `${profile}_${randomUUID()}`, b = `${profile}_${randomUUID()}`;
      l.splits.push(split);
      ops.push({op: 'node.create', id: split, type: 'split', parent: l.space, pos: pos(5000 + s), layout: {orientation: 'horizontal', children: [a, b], ratios: [500000, 500000], focus: a}}, create(a, 'pin', split, 'i', {url: `https://example.com/${k}/split${s}a`, title: `Split ${k}${s}a`}), create(b, 'pin', split, 'r', {url: `https://example.com/${k}/split${s}b`, title: `Split ${k}${s}b`}));
    }
    if (k === 0) for (let f = 0; f < 4; f++) { const id = `${profile}_${randomUUID()}`; l.favorites.push(id); ops.push(create(id, 'pin', `fav:${profile}`, pos(f), {url: `https://example.com/fav${f}`, title: `Favorite ${f}`})); }
  });
  // Sent in batches of about 150, and never with a split cut from its pages: a split that reaches a computer with one page is taken apart there.
  for (let i = 0; i < ops.length;) {
    let end = Math.min(i + 150, ops.length);
    while (end < ops.length && lib.some(l => l.splits.includes(ops[end].parent))) end++;
    command(ops.slice(i, end)); i = end; await pause(300);
  }
}
// Every split of the library is on the Hub with its two pages, before any browser starts.
function splitsWhole(tree) {
  return lib.every(l => l.splits.every(s => tree.has(s) && [...tree.values()].filter(n => n.parent === s).length === 2));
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
const traceOf = async file => (await readFile(file, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(l => { try { return JSON.parse(l); } catch { return {}; } });
const lastStateB = async () => (await traceOf(files.traceB)).filter(e => e.event === 'state').at(-1);
async function startB() {
  await rm(join(profileDirB, 'DevToolsActivePort'), {force: true});
  browserB = launchTestBrowser(binaryB, profileDirB, null, 'Default', ['--crescent-join-hub-qa', '--crescent-check-removals', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + files.traceB,
    '--crescent-mac-sync-qa-edits=' + files.editsB, '--headless=new', '--disable-features=SystemNotifications,MacAppCodeSignClone']);
}
async function joinSecond() {
  await mkdir(join(profileDirB, 'Default'), {recursive: true, mode: 0o700});
  await writeFile(join(profileDirB, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Space 1'}]}}}));
  const old = await readFile(files.code, 'utf8');
  hubSay('pair');
  await until(async () => (await readFile(files.code, 'utf8').catch(() => old)) !== old, 'the Hub made another pairing code', 20000);
  await startB();
  await until(async () => { const s = await lastStateB(); return s && [0, 1, 2, 3].every(k => s.nodes.some(n => n.id === lib[k].pins.at(-1))); }, 'the library arrived on B', 600000, 3000);
  log('B is here');
}
async function editB(list) {
  const actions = list.filter(o => !['close-windows', 'open-window'].includes(o.op)).length;
  const seen = (await answers(files.traceB, actions)).length;
  await send(files.editsB, list);
  await until(async () => (await answers(files.traceB, actions)).length > seen, 'B made the edit', 90000);
  return (await answers(files.traceB, actions)).at(-1).made;
}
// A file of edits and operations is read by the browser at its next tick and removed: the next one waits for that, so that none is written over.
async function send(file, list) {
  await until(async () => !(await stat(file).catch(() => null)), 'the browser read the last edits', 90000, 250);
  await writeFile(file, JSON.stringify(list));
}
// The edit, and that it was really made (a Profile with no window takes none: then the scenario did not happen, and says so). An operation (close-windows, open-window) answers with no actions.
const answers = async (file, n) => (await traceOf(file)).filter(e => e.event === 'qa-edits' && e.edits === n);
async function edit(list, ms = 90000) {
  // (nothing made at all: the Profile's window may still be opening, or the start not settled; asked again for a while)
  for (let attempt = 0; ; attempt++) {
    const seen = (await answers(files.trace, list.length)).length;
    await send(files.edits, list);
    await until(async () => (await answers(files.trace, list.length)).length > seen, 'the browser made the edit ' + JSON.stringify(list).slice(0, 120), ms, 200);
    const made = (await answers(files.trace, list.length)).at(-1).made;
    if (made >= list.length) return;
    if (made > 0 || attempt >= 15) throw Error(`the harness edit was not made (${made} of ${list.length}): ${JSON.stringify(list).slice(0, 160)}`);
    await pause(2000);
  }
}
// An operation that tells what it did in an event of its own name (new-window, split-tabs).
async function operation(op) {
  const told = async () => (await trace()).filter(e => e.event === 'qa-' + op.op);
  const seen = (await told()).length;
  await opNoWait([op]);
  return until(async () => (await told())[seen], 'the browser did ' + op.op, 60000, 200);
}
const closedCount = async () => (await trace()).filter(e => e.event === 'qa-closed-windows').length;
// The last window of Profile k closed, as the person closes it. Fails when there was no window to close.
async function closeWindows(k, ms = 30000) {
  const seen = await closedCount();
  await opNoWait([{op: 'close-windows', profile: lib[k].local}]);
  await until(async () => (await closedCount()) > seen, 'the browser closed the windows', ms);
  const {count, asked} = (await trace()).filter(e => e.event === 'qa-closed-windows').at(-1);
  if (asked === 0 || (asked === undefined && !count)) throw Error(`Profile ${k} had no window to close`);
  if (asked !== undefined && count !== asked) throw Error(`Profile ${k}: ${count} of ${asked} windows closed`);
  closedProfiles.add(k);
}
async function openWindow(k) {
  const seen = (await answers(files.trace, 0)).length;
  await opNoWait([{op: 'open-window', profile: lib[k].local}]);
  await until(async () => (await answers(files.trace, 0)).length > seen, 'the browser was asked to open the Profile', 90000, 200);
  await pause(2500);
  closedProfiles.delete(k);
}
// A quit as the person quits: asked, and given the time it takes. True when the browser ended by itself.
async function quitBrowser() {
  const [port, path] = (await readFile(join(profileDir, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
  const socket = new WebSocket(`ws://127.0.0.1:${port}${path}`);
  await new Promise(r => socket.addEventListener('open', r, {once: true}));
  socket.send(JSON.stringify({id: 1, method: 'Browser.close'}));
  const ended = await Promise.race([browser.exited.then(() => true), pause(45000).then(() => false)]);
  await browser.stop(); await pause(1500);
  return ended;
}
const prefsOf = async folder => JSON.parse(await readFile(join(profileDir, folder, 'Preferences'), 'utf8').catch(() => '{}')).crescent ?? {};
async function opNoWait(list) { await send(files.edits, list); }
// The folder of a Profile of the browser, by the Hub Profile it holds (read from the Preferences files).
async function folderOfB(k) { return folderOf(k, profileDirB); }
async function folderOf(k, root = profileDir) {
  for (const name of await readdir(root).catch(() => [])) {
    if (name !== 'Default' && !/^Profile \d+$/.test(name)) continue;
    const prefs = JSON.parse(await readFile(join(root, name, 'Preferences'), 'utf8').catch(() => '{}'));
    if (prefs?.crescent?.profile_id === H[k]) return name;
  }
  return null;
}
async function stopBrowser() { await browser.stop(); await pause(1500); }
async function killBrowser() { await browser.kill(); await pause(1500); }

// ---- Today tabs: pages opened in each Profile as new tabs. (A headless browser takes no second process's request, and a page's window.open opens a Peek.) ----
async function pageTargets() {
  try {
    const [port, path] = (await readFile(join(profileDir, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    const cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
    const list = (await cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
    return {cdp, list};
  } catch { return null; }
}
// The debugger's browser context of Profile k: a page made with none named goes to the Profile that was used last, whichever that is. (Its window is closed and opened, and the context that appears is it.)
async function contextOf(k) {
  const contexts = async () => { const got = await pageTargets(); if (!got) return new Set(); got.cdp.close(); return new Set(got.list.map(t => t.browserContextId)); };
  if (!closedProfiles.has(k)) await closeWindows(k);
  await pause(1000);
  const before = await contexts();
  await openWindow(k);
  return until(async () => [...await contexts()].find(id => !before.has(id)), `a window of Profile ${k}`, 30000);
}
async function openTabs(loaded = false) {
  const got = await pageTargets();
  if (!got) return [];
  got.cdp.close();
  return got.list.filter(t => t.url.startsWith(siteOrigin + '/today/') && (!loaded || t.title === t.url.slice(siteOrigin.length))).map(t => t.url.slice(siteOrigin.length)).sort();
}
const todayMade = [];
async function makeTodayTabs(each = 3) {
  for (let k = 1; k < 4; k++) { if (!closedProfiles.has(k)) await closeWindows(k); await openWindow(k); }  // (real windows, as the person has: the first pull's own are never shown)
  const got = await pageTargets();
  const contexts = [...new Set(got.list.map(t => t.browserContextId))];
  // A Profile's blank tab is sent to a page of links, and each link is clicked with Command held: a background tab of that Profile, as the person makes one.
  const refused = [];
  for (const [c, context] of contexts.entries()) for (let attempt = 0; attempt < 3; attempt++) {  // (a busy computer may not answer in time: asked again)
    const target = (await got.cdp.send('Target.getTargets')).targetInfos.find(t => t.type === 'page' && t.browserContextId === context &&
      (t.url === 'about:blank' || /^(chrome|crescent):\/\/(newtab|new-tab-page)/.test(t.url) || t.url.startsWith(`${siteOrigin}/links/${c}?`)));
    if (!target) { refused.push('no blank tab'); break; }
    try {
      const {sessionId} = await got.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
      await got.cdp.send('Page.enable', {}, sessionId);
      await got.cdp.send('Page.navigate', {url: `${siteOrigin}/links/${c}?n=${each}`}, sessionId);
      await until(async () => (await got.cdp.send('Runtime.evaluate', {expression: `document.readyState === 'complete' && !!document.getElementById('l${each - 1}')`, returnByValue: true}, sessionId)).result.value, 'the page of links', 20000);
      await pause(500);
      for (let n = 0; n < each; n++) {
        if (todayMade.includes(`/today/${c}/${n}`)) continue;
        const point = (await got.cdp.send('Runtime.evaluate', {expression: `(() => { const r = document.getElementById('l${n}').getBoundingClientRect(); return {x: r.x + 5, y: r.y + 5}; })()`, returnByValue: true}, sessionId)).result.value;
        for (let click = 0; click < 2; click++) {  // (a busy computer can miss one)
          for (const type of ['mousePressed', 'mouseReleased']) await got.cdp.send('Input.dispatchMouseEvent', {type, ...point, button: 'left', clickCount: 1, modifiers: 4}, sessionId);
          if (await waited(async () => (await openTabs()).includes(`/today/${c}/${n}`), 20000, 900) !== null) break;
        }
        todayMade.push(`/today/${c}/${n}`);
      }
      break;
    } catch (error) { refused.push(String(error.message).slice(0, 120)); await pause(5000); }
  }
  if (refused.length) log('Today pages refused:', refused.join(' | '));
  got.cdp.close();
  await waited(async () => (await openTabs(true)).length >= todayMade.length, 60000);  // (a page that has not loaded is not in the saved session of a browser that ends)
  await pause(5000);
  const open = await openTabs();
  record('setup', `Today tabs opened in ${contexts.length} Profiles`, contexts.length === 4 && todayMade.length === 4 * each && todayMade.every(p => open.includes(p)), `${todayMade.filter(p => open.includes(p)).length} of ${todayMade.length}, ${contexts.length} Profiles with a window`);
}
async function todayCheck(scenarioName) {
  for (let k = 0; k < 4; k++) if (closedProfiles.has(k)) await openWindow(k);
  await pause(5000);
  const missingOf = open => todayMade.filter(p => !open.includes(p));
  // (After three starts in a row that each stopped soon, a Profile's pages wait until this start has lasted: a minute, or a little longer. docs/implementation-status.md.)
  const t0 = Date.now();
  let now = await openTabs();
  while (missingOf(now).length && Date.now() - t0 < 240000) { await pause(3000); now = await openTabs(); }
  const missing = missingOf(now), waited = Math.round((Date.now() - t0) / 1000);
  record(scenarioName, `Today tabs: ${todayMade.length} opened, ${todayMade.length - missing.length} are still there, none twice`, missing.length === 0 && new Set(now).size === now.length, [...missing, ...(waited > 3 ? [`after ${waited} s`] : [])].join(' '));
}

// ---- counts, and what must still be there ----
function countsOf(map, byProfile) {
  return H.map((_, k) => { const c = {space: 0, folder: 0, pin: 0}; for (const n of byProfile[k].values()) if (n.type in c) c[n.type]++; return `${c.space}/${c.folder}/${c.pin}`; });
}
const added = new Map();  // url -> the Profile it was pinned in
async function counts(scenarioName, when) {
  const {live} = await hubLive();
  const hubBy = H.map(() => new Map());
  for (const [id, n] of live) { const k = H.indexOf(profileOf(live, n)); if (k >= 0 && n.type !== 'profile') hubBy[k].set(id, n); }
  const row = {hub: countsOf(live, hubBy)};
  const a = await lastState();
  if (a) row.a = countsOf(null, mineByProfile(a));
  if (second) { const b = await lastStateB(); if (b) row.b = countsOf(null, mineByProfile(b)); }
  row.today = (await openTabs()).length;
  (measures.counts ??= []).push({scenario: scenarioName, when, ...row});
  log(`counts ${when} [${scenarioName}] spaces/folders/pins per Profile: ${JSON.stringify(row)}`);
}
// Every pin, folder and Space of the library that no scenario removed is still live on the Hub (not only "not in its Trash"), and every page a scenario pinned.
async function nothingLost(scenarioName) {
  const {live} = await hubLive();
  const must = [];
  for (const l of lib) must.push(l.space, ...l.folders, ...l.pins, ...l.favorites, ...l.doomed.flatMap(d => [d.space, ...d.pins]));
  const gone = must.filter(id => !expectedGone.has(id) && !live.has(id));
  const urls = new Set([...live.values()].map(urlOf));
  const lost = [...added.keys()].filter(u => !urls.has(u));
  record(scenarioName, `all ${must.length - [...expectedGone].filter(i => must.includes(i)).length} things nobody removed are still on the Hub, and every page pinned here`, gone.length === 0 && lost.length === 0, gone.length || lost.length ? `missing ${gone.length}, pinned pages missing ${lost.length}` : '');
}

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
// Everything the Hub has but the open tabs, node by node: where it is and what it says.
const hubShape = async () => new Map([...(await hubTree()).values()].filter(n => n.type !== 'tab' && !n.held && !n.held_device).map(n => [n.id, JSON.stringify([n.type, n.parent, n.meta ?? null, n.content ?? null])]));
const shapeChanges = (was, now) => [...new Set([...was.keys(), ...now.keys()])].filter(id => was.get(id) !== now.get(id)).map(id => `${id.slice(-12)}: ${was.get(id) ?? 'nothing'} -> ${now.get(id) ?? 'nothing'}`);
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
  if (second && browserB) {
    const okB = await waited(async () => {
      const [{live}, state] = await Promise.all([hubLive(), lastStateB()]);
      if (!state) return false;
      const mine = mineByProfile(state);
      let bad = 0;
      for (const k of profiles) {
        const hubIds = [...live.values()].filter(n => n.type !== 'profile' && H.indexOf(profileOf(live, n)) === k);
        for (const n of hubIds) { const m = mine[k].get(n.id); if (!m || (m.type !== 'pin' && m.name !== nameOf(n)) || (m.type === 'pin' && m.url !== urlOf(n))) bad++; }
        for (const id of mine[k].keys()) if (!live.has(id)) bad++;
      }
      return bad === 0;
    }, wait, 2000);
    record(scenarioName, 'B and the Hub agree on every Profile', okB !== null, okB === null ? '' : okB + ' s');
  }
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
  for (const id of (await hubLive()).trash) expectedGone.add(id);  // (what the earlier run removed on purpose, read before this build touches anything)
  const was = await hubShape();
  await startBrowser();
  for (const k of [1, 2, 3]) closedProfiles.add(k);
  measures.firstWindowMs = await pendingFirst;
  await until(async () => (await lastState())?.nodes.some(n => n.id === lib[0].pins[0]), 'the first Profile is read', 300000, 2000);  // (the state lists what a window shows)
  for (let k = 0; k < 4; k++) lib[k].local = await folderOf(k);
  measures.rssAfterSetupMb = rssMb();
  await until(async () => (await trace()).some(e => e.event === 'published' && !e.error), 'the first send', 120000);
  await pause(45000);
  const changes = shapeChanges(was, await hubShape());
  record('setup', `this build's first start on the earlier build's data, with one window, changes nothing on the Hub (${was.size} things looked at)`, changes.length === 0, changes.slice(0, 5).join(' | '));
  for (let k = 1; k < 4; k++) await openWindow(k);
  await pause(45000);
  const later = shapeChanges(was, await hubShape());
  record('setup', 'nor do the windows of the other three Profiles', later.length === 0, later.slice(0, 5).join(' | '));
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
  await until(async () => splitsWhole(await hubTree()), 'the Hub holds every split with its two pages', 30000);
  record('setup', `the Hub holds ${lib.flatMap(l => l.splits).length} splits, each with its two pages, before the first browser starts`, true);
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
// What the person does just before closing a Profile's last window, what the Hub must have afterwards, and what the Profile's own preferences must say on disk once the browser has ended.
const specOf = (what, k, round = 0) => {
  if (what === 'pin') { const id = randomUUID(), url = `https://example.com/new/${id.slice(0, 6)}`; return {edit: [{op: 'create', type: 'pin', id, profile: H[k], parent: lib[k].space, url, title: 'Pinned just before closing'}],
    note: () => added.set(url, k), test: live => [...live.values()].some(n => n.type === 'pin' && urlOf(n) === url), disk: c => JSON.stringify(c.kept_pins ?? []).includes(url)}; }
  if (what === 'rename') { const name = `${NAMES[k]} renamed ${Math.floor(Math.random() * 1000)}`; return {edit: [{op: 'rename', type: 'space', id: lib[k].space, profile: H[k], name}], test: live => nameOf(live.get(lib[k].space) ?? {}) === name,
    disk: c => JSON.stringify(c.workspace_registry ?? {}).includes(name)}; }
  if (what === 'move') { const id = pickPin(k, 6 + 18 * round), to = lib[k].folders[round] ?? lib[k].space; return {edit: [{op: 'move', type: 'pin', id, profile: H[k], parent: to}], test: live => live.get(id)?.parent === to}; }
  if (what === 'unpin') { const id = pickPin(k, 12 + 18 * round); return {edit: [{op: 'remove', type: 'pin', id, profile: H[k]}], note: () => expectedGone.add(id), test: live => !live.has(id),
    disk: c => !(c.kept_pins ?? []).some(p => id.endsWith(p.id))}; }
  if (what === 'delete-folder') { const f = lib[k].folders.at(-1 - round); return {edit: [{op: 'remove', type: 'folder', id: f, profile: H[k]}], before: async () => descendants((await hubLive()).live, f), test: live => !live.has(f),
    disk: c => !JSON.stringify(c.sidebar_folders ?? {}).includes(f.split('_')[1])}; }
  const d = lib[k].doomed[round];
  return {edit: [{op: 'remove', type: 'space', id: d.space, profile: H[k]}], before: async () => [d.space, ...d.pins], test: live => !live.has(d.space) && d.pins.every(p => !live.has(p)),
    disk: c => !JSON.stringify(c.workspace_registry ?? {}).includes(d.space.split('_')[1])};
};
const WHAT = ['pin', 'rename', 'move', 'unpin', 'delete-folder', 'delete-space'];
// One variant: edit, close the Profile's windows a second later, and the Hub must have it with nobody opening the Profile again. Then the window comes back.
async function closeAndCheck(name, k, what, round, {quit = false, kill = false, wait = 60000} = {}) {
  if (closedProfiles.has(k)) await openWindow(k);
  const v = specOf(what, k, round);
  const gone = v.before ? await v.before() : [];
  await edit(v.edit);
  for (const id of gone) expectedGone.add(id);
  v.note?.();
  await pause(1000);
  await closeWindows(k);
  let how = '';
  if (quit) { await pause(200); how = (await quitBrowser()) ? '' : 'the browser did not end by itself within 45 s'; }
  if (kill) { await pause(3000); await killBrowser(); }
  if (quit || kill) {
    if (v.disk) record(name, 'the change is in the Profile\'s preferences on disk after the browser ended', v.disk(await prefsOf(lib[k].local)), how);
    await startBrowser();
    for (const j of [1, 2, 3]) closedProfiles.add(j);  // (a start brings back the window of the Profile last used only)
    await pause(5000);
  }
  const arrived = await hubHas(name, 'the Hub has the change with no window open', v.test, wait);
  await noStray(name);
  await openWindow(k);
  if (!arrived) await hubHas(name, '... and has it once a window is open again', v.test, 60000);
  await compare(name, 60000, [0, k]);
}
const scenarios = {
  async 'close-after-change'() {
    const profileFor = {pin: 1, rename: 2, move: 2, unpin: 1, 'delete-folder': 2, 'delete-space': 1};  // (the move needs a Profile with a folder)
    for (const what of WHAT) await closeAndCheck(`close-after-change/${what}`, profileFor[what], what, 0);
  },
  async 'close-then-quit'() {
    for (const what of WHAT) await closeAndCheck(`close-then-quit/${what}`, 2, what, 1, {quit: true});
  },
  async 'close-then-kill'() {
    for (const what of WHAT) await closeAndCheck(`close-then-kill/${what}`, what === 'delete-space' || what === 'delete-folder' ? 1 : 2, what, what === 'delete-space' ? 1 : 2, {kill: true});
  },
  async 'b-edits-while-closed'() {
    const mine = [];
    for (let k = 1; k < 4; k++) {
      if (closedProfiles.has(k)) await openWindow(k);
      const url = `https://example.com/a-before-close/${k}`;
      await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[k], parent: lib[k].space, url, title: 'A, just before closing'}]);
      added.set(url, k); mine.push(url);
      await pause(500);
      await closeWindows(k);
    }
    const ids = [], ops = [];
    const renamed = [], deleted = [], moved = [];
    for (let k = 1; k < 4; k++) {
      const id = `${H[k]}_${randomUUID()}`; ids.push(id);
      ops.push(create(id, 'pin', lib[k].space, pos(9000 + k), {url: `https://example.com/b/${k}`, title: `B added ${k}`}));
      ops.push({op: 'node.setMeta', id: lib[k].space, meta: {name: `${NAMES[k]} by B`}});
      const r = lib[k].pins[3], d = lib[k].pins[9];
      ops.push({op: 'node.setContent', id: r, content: {url: `https://example.com/b/renamed/${k}`, title: `B renamed ${k}`}}); renamed.push([r, `https://example.com/b/renamed/${k}`]);
      ops.push({op: 'node.trash', id: d, pos: markPos('b' + k + randomUUID().slice(0, 6), H[k])}); deleted.push(d); expectedGone.add(d);
      if (lib[k].folders.length) { const m = lib[k].pins[21]; const to = lib[k].folders[0]; ops.push({op: 'node.move', id: m, parent: to, pos: pos(9900 + k)}); moved.push([m, to]); }
    }
    command(ops);
    await pause(30000);
    const hubNow = (await hubLive()).live;
    record('b-edits-while-closed', "A sent nothing back that undoes B's adds, renames, moves and deletions", ids.every(id => hubNow.has(id)) && [1, 2, 3].every(k => nameOf(hubNow.get(lib[k].space) ?? {}) === `${NAMES[k]} by B`)
      && renamed.every(([id, url]) => urlOf(hubNow.get(id) ?? {}) === url) && deleted.every(id => !hubNow.has(id)) && moved.every(([id, to]) => hubNow.get(id)?.parent === to));
    record('b-edits-while-closed', "and A's changes made just before closing are there too", mine.every(u => [...hubNow.values()].some(n => urlOf(n) === u)));
    await noStray('b-edits-while-closed');
    const shown = {};
    for (let k = 1; k < 4; k++) {
      const from = Date.now();
      await opNoWait([{op: 'open-window', profile: lib[k].local}]);
      shown[k] = await waited(async () => (await lastState())?.nodes.some(n => n.id === ids[k - 1]), 60000, 500);
      closedProfiles.delete(k);
      log('opened Profile', k, 'B\'s page shown after', shown[k], 's', Date.now() - from);
    }
    measures.shownAfterOpenS = shown;
    record('b-edits-while-closed', "B's page is here in all three once the window is open", Object.values(shown).every(s => s !== null), JSON.stringify(shown));
    await compare('b-edits-while-closed', 90000);
    await noStray('b-edits-while-closed');
    const after = (await hubLive()).live;
    record('b-edits-while-closed', 'and after the windows opened the Hub still has what B did', renamed.every(([id, url]) => urlOf(after.get(id) ?? {}) === url) && deleted.every(id => !after.has(id)) && moved.every(([id, to]) => after.get(id)?.parent === to));
  },
  async 'offline-both'() {
    await stopHub();
    if (closedProfiles.has(1)) await openWindow(1);
    await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[1], parent: lib[1].space, url: 'https://example.com/offline/a', title: 'Added on A offline'}]);
    added.set('https://example.com/offline/a', 1);
    const gone = lib[1].pins[33];
    await edit([{op: 'remove', type: 'pin', id: gone, profile: H[1]}]);
    expectedGone.add(gone);
    await pause(1000);
    await closeWindows(1);
    await pause(3000);
    startHub();
    await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub is back', 20000);
    const b = `${H[2]}_${randomUUID()}`;
    command([create(b, 'pin', lib[2].space, pos(9500), {url: 'https://example.com/offline/b', title: 'Added on B offline'})]);
    await hubHas('offline-both', 'the union: A\'s pin and B\'s pin are both on the Hub, and the pin A removed offline is gone', live => live.has(b) && !live.has(gone) && [...live.values()].some(n => urlOf(n) === 'https://example.com/offline/a'), 180000);
    await noStray('offline-both');
    await openWindow(1);
    await compare('offline-both', 90000);
  },
  // The prompt send fails (the Hub is away) while an open tab changes its address all the time. What was changed goes soon after the Hub is back all the same.
  async 'offline-busy'() {
    const got = await pageTargets(), context = await contextOf(0);
    const {targetId} = await got.cdp.send('Target.createTarget', {url: siteOrigin + '/moving', browserContextId: context});
    if (closedProfiles.has(1)) await openWindow(1);
    await pause(15000);
    await stopHub();
    const url = 'https://example.com/offline/busy';
    await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[1], parent: lib[1].space, url, title: 'Added offline, with a busy tab'}]);
    added.set(url, 1);
    await closeWindows(1);
    await pause(25000);
    startHub();
    await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub is back', 20000);
    await hubHas('offline-busy', 'a pin made offline is on the Hub soon after it is back, while a tab changes its address all the time', live => [...live.values()].some(n => urlOf(n) === url), 120000);  // (the wait after a failed pull doubles: 15, 30, 60 s)
    const still = (await pageTargets()).list.find(t => t.targetId === targetId);
    record('offline-busy', 'the tab was still changing its address', !!still && Date.now() - Number(still.url.split('?')[1]) < 5000, still?.url ?? 'gone');
    await got.cdp.send('Target.closeTarget', {targetId}).catch(() => {});
    got.cdp.close();
    await noStray('offline-busy');
    await openWindow(1);
    await compare('offline-busy', 90000);
  },
  async 'two-computers'() {
    if (!second) throw Error('two-computers needs --second');
    // A has no window of Profiles 1 to 3; the person works on B in them.
    for (let k = 1; k < 4; k++) { if (closedProfiles.has(k)) await openWindow(k); await closeWindows(k); }
    const made = [];
    for (let k = 1; k < 4; k++) {
      const url = `https://example.com/on-b/${k}`, gone = lib[k].pins[15 > lib[k].pins.length - 1 ? 1 : 15];
      await editB([{op: 'create', type: 'pin', id: randomUUID(), profile: H[k], parent: lib[k].space, url, title: 'Pinned on B'}, {op: 'remove', type: 'pin', id: gone, profile: H[k]}]);
      added.set(url, k); expectedGone.add(gone); made.push([url, gone]);
    }
    await hubHas('two-computers', "B's pins and removals are on the Hub", live => made.every(([url, gone]) => !live.has(gone) && [...live.values()].some(n => urlOf(n) === url)), 90000);
    await pause(20000);
    await hubHas('two-computers', "and stay while A has no window of those Profiles", live => made.every(([url, gone]) => !live.has(gone) && [...live.values()].some(n => urlOf(n) === url)), 1000);
    for (let k = 1; k < 4; k++) await openWindow(k);
    await compare('two-computers', 120000);
    // And the other way: B has no window of Profile 1, A removes and pins there and closes it; B opens it afterwards.
    await editB([{op: 'close-windows', profile: await folderOfB(1)}]).catch(() => {});
    const gone = lib[1].pins[36], url = 'https://example.com/on-a/after-b-closed';
    await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[1], parent: lib[1].space, url, title: 'Pinned on A'}, {op: 'remove', type: 'pin', id: gone, profile: H[1]}]);
    added.set(url, 1); expectedGone.add(gone);
    await pause(1000);
    await closeWindows(1);
    await hubHas('two-computers', "A's pin and removal in a Profile it closed are on the Hub", live => !live.has(gone) && [...live.values()].some(n => urlOf(n) === url), 90000);
    await send(files.editsB, [{op: 'open-window', profile: await folderOfB(1)}]);
    await pause(8000);
    await openWindow(1);
    await compare('two-computers', 120000);
    await noStray('two-computers');
  },
  async kills() {
    const count = Number(process.env.KILLS ?? 20);
    const made = [], onDisk = [], waits = [], unpinned = [];
    for (let i = 0; i < count; i++) {
      const k = 1 + i % 3;
      if (closedProfiles.has(k)) await openWindow(k);
      const url = `https://example.com/kill/${i}`, gone = lib[k].pins[40 + Math.floor(i / 3)];  // (a pin is made and another deleted, in the Profiles that have that many)
      try {
        await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[k], parent: lib[k].space, url, title: `Kill ${i}`}, ...(gone ? [{op: 'remove', type: 'pin', id: gone, profile: H[k]}] : [])], 60000);
      } catch (error) { log(String(error.message).slice(0, 120)); continue; }
      made.push(url);
      if (gone) expectedGone.add(gone);
      const wait = Math.floor(Math.random() * 12000);
      await pause(wait);
      if (i % 2) await closeWindows(k).catch(() => {});
      const more = Math.floor(Math.random() * 3000);
      await pause(more);
      await killBrowser();
      waits.push([url, wait + more, i % 2]);
      const kept = (await prefsOf(lib[k].local)).kept_pins ?? [];
      if (JSON.stringify(kept).includes(url)) onDisk.push(url);
      if (gone && !kept.some(p => gone.endsWith(p.id))) unpinned.push(gone);
      await startBrowser();
      for (const j of [1, 2, 3]) closedProfiles.add(j);
      await pause(4000);
    }
    for (let k = 1; k < 4; k++) await openWindow(k);
    await pause(30000);
    const live = (await hubLive()).live, hubNow = [...live.values()].map(urlOf);
    const back = unpinned.filter(id => live.has(id));
    record('kills', 'every deletion that was on disk when the browser was killed is on the Hub', back.length === 0 && unpinned.length > 0, `${unpinned.length} deletions on disk, ${back.length} not on the Hub`);
    const reached = made.filter(u => hubNow.includes(u));
    const lostAfterDisk = onDisk.filter(u => !hubNow.includes(u));
    record('kills', `${count} kills: every pin that was on disk when the browser was killed is on the Hub`, lostAfterDisk.length === 0, `made ${made.length}, on disk at the kill ${onDisk.length}, on the Hub ${reached.length}`);
    record('kills', 'no pin was made twice', made.every(u => hubNow.filter(x => x === u).length <= 1));
    measures.kills = {made: made.length, onDisk: onDisk.length, reached: reached.length, lostBeforeDisk: waits.filter(([u]) => !hubNow.includes(u)).map(([, ms, closed]) => ({ms, closed}))};
    for (const u of reached) added.set(u, 0);
    await compare('kills', 240000);
    await noStray('kills');
  },
  // How long a pin made just before the last window of its Profile closes takes to be on the Hub (not in the default list: run with --only latency).
  async latency() {
    const rounds = Number(process.env.ROUNDS ?? 9), took = [];
    for (let i = 0; i < rounds; i++) {
      const k = 1 + i % 3, url = `https://example.com/latency/${i}`;
      if (closedProfiles.has(k)) await openWindow(k);
      await pause(45000);  // (quiet again: the wait between two looks has grown to what it is when nothing is done)
      await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[k], parent: lib[k].space, url, title: `Latency ${i}`}]);
      const t0 = Date.now();
      await closeWindows(k);
      let seconds = null;
      while (Date.now() - t0 < 600000) {
        if ([...(await hubTree()).values()].some(n => n.parent !== 'trash' && n.content?.url === url)) { seconds = (Date.now() - t0) / 1000; break; }
        await pause(500);
      }
      took.push(seconds); added.set(url, k);
      log(`latency ${i} (Profile ${k}): ${seconds} s`);
    }
    measures.latency = took;
    record('latency', `a pin made just before a window closed was on the Hub within 15 s, ${rounds} times`, took.every(t => t !== null && t < 15), took.join(' '));
  },
  async 'two-windows'() {
    const k = 2;
    if (closedProfiles.has(k)) await openWindow(k);
    const two = await operation({op: 'new-window', profile: lib[k].local});
    record('two-windows', 'the Profile has two windows', two.windows === 2, String(two.windows));
    const pin = async name => { const url = `https://example.com/two-windows/${name}`; await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[k], parent: lib[k].space, url, title: name}]); added.set(url, k); return live => [...live.values()].some(n => urlOf(n) === url); };
    const first = await pin('with-two');
    const before = await closedCount();
    await opNoWait([{op: 'close-windows', profile: lib[k].local, one: true}]);
    await until(async () => (await closedCount()) > before, 'one window closed', 30000);
    await hubHas('two-windows', 'a pin made with two windows is on the Hub after one closed', first);
    const second = await pin('with-one');
    await pause(1000);
    await closeWindows(k);
    await hubHas('two-windows', 'and one made just before the other closed', second);
    await openWindow(k);
    await compare('two-windows', 90000);
    await noStray('two-windows');
  },
  async 'browser-split'() {
    const context = await contextOf(0);
    const hubSplits = async () => [...(await hubTree()).values()].filter(n => n.type === 'split').map(n => `${n.id} ${n.parent}`).sort().join();
    const splitsBefore = await hubSplits();
    const got = await pageTargets();
    for (const n of [1, 2]) await got.cdp.send('Target.createTarget', {url: `${siteOrigin}/today/split/${n}`, browserContextId: context});
    got.cdp.close();
    await pause(3000);
    const made = await operation({op: 'split-tabs', profile: lib[0].local});
    record('browser-split', 'a split view was made in the browser', made.split === true);
    const url = 'https://example.com/pinned-with-a-split';
    await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[0], parent: lib[0].space, url, title: 'beside a split'}]);
    added.set(url, 0);
    await hubHas('browser-split', 'a pin made beside it reaches the Hub', live => [...live.values()].some(n => urlOf(n) === url));
    await pause(10000);
    record('browser-split', "the Hub's splits are as they were (the browser's own split view is not sent)", await hubSplits() === splitsBefore);
    await compare('browser-split', 90000);
    await noStray('browser-split');
  },
  async 'leave-site'() {
    const context = await contextOf(0);
    let dialog = null;
    const [port, path] = (await readFile(join(profileDir, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    const cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`, {onEvent: e => { if (e.method === 'Page.javascriptDialogOpening') dialog = e; }});
    const address = `${siteOrigin}/leave-site`;
    const {targetId} = await cdp.send('Target.createTarget', {url: address, browserContextId: context});
    const {sessionId} = await cdp.send('Target.attachToTarget', {targetId, flatten: true});
    await cdp.send('Page.enable', {}, sessionId);
    await pause(2000);
    await cdp.send('Runtime.evaluate', {expression: "addEventListener('beforeunload', e => { e.preventDefault(); e.returnValue = 'x'; })", userGesture: true}, sessionId);
    for (const type of ['mousePressed', 'mouseReleased']) await cdp.send('Input.dispatchMouseEvent', {type, x: 20, y: 20, button: 'left', clickCount: 1}, sessionId);
    const url = 'https://example.com/pinned-before-a-cancelled-close';
    await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[0], parent: lib[0].space, url, title: 'before leave site'}]);
    added.set(url, 0);
    const seen = await closedCount();
    await opNoWait([{op: 'close-windows', profile: lib[0].local}]);
    await until(async () => dialog, 'the page asked "Leave site?"', 30000);
    await cdp.send('Page.handleJavaScriptDialog', {accept: false}, dialog.sessionId);
    await until(async () => (await closedCount()) > seen, 'the browser told what closed', 30000);
    const told = (await trace()).filter(e => e.event === 'qa-closed-windows').at(-1);
    record('leave-site', 'the person stayed: no window of the Profile closed', told.count === 0 && told.asked >= 1, `${told.count} of ${told.asked}`);
    await hubHas('leave-site', 'the pin made before it reaches the Hub', live => [...live.values()].some(n => urlOf(n) === url));
    const after = 'https://example.com/pinned-after-a-cancelled-close';
    await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[0], parent: lib[0].space, url: after, title: 'after leave site'}]);
    added.set(after, 0);
    await hubHas('leave-site', 'and sync goes on with the window that stayed', live => [...live.values()].some(n => urlOf(n) === after));
    await cdp.send('Runtime.evaluate', {expression: "window.addEventListener('beforeunload', e => e.stopImmediatePropagation(), true)"}, sessionId);
    await cdp.send('Target.closeTarget', {targetId}).catch(() => {});
    cdp.close();
    await compare('leave-site', 90000);
    await noStray('leave-site');
  },
  async 'split-pair'() {
    for (let k = 1; k < 3; k++) if (closedProfiles.has(k)) await openWindow(k);
    const before = (await hubTree());
    const pagesOf = (tree, s) => [...tree.values()].filter(n => n.parent === s && !inTrash(tree, n)).length;
    for (let k = 1; k < 3; k++) await closeWindows(k);
    await pause(25000);
    const after = await hubTree();
    const left = lib.slice(1, 3).flatMap(l => l.splits).filter(s => before.has(s) && !inTrash(before, before.get(s)));
    const same = lib.slice(1, 3).every(l => l.splits.every(s => after.has(s) === before.has(s) && (!before.has(s) || (inTrash(after, after.get(s)) === inTrash(before, before.get(s)) && after.get(s).parent === before.get(s).parent && pagesOf(after, s) === pagesOf(before, s)))));
    record('split-pair', `the Hub's splits of the closed Profiles are as they were (${left.length} splits left by the first pull)`, same);
    await noStray('split-pair');
    for (let k = 1; k < 3; k++) await openWindow(k);
  },
  async quiet() { await quietMinutes('quiet-with-windows'); for (let k = 1; k < 4; k++) { if (closedProfiles.has(k)) await openWindow(k); await closeWindows(k); }
    await pause(10000);
    await quietMinutes('quiet-three-profiles-with-no-window');
    for (let k = 1; k < 4; k++) await openWindow(k); },
};

try {
  await setup();
  await compare('setup', 120000);
  if (makeData) {
    record('setup', 'the browser ended by itself', await quitBrowser());
    console.log('DATA ' + dir);
    throw {done: true};
  }
  // What the Hub already has in its Trash once the first pull is done is not any scenario's removal: on main the first pull flattens a split view of the Hub's (its page goes to the Space, the split is trashed).
  const first = [...(await hubLive()).trash].filter(id => !expectedGone.has(id));
  for (const id of first) expectedGone.add(id);
  record('setup', reuse ? 'nothing was removed by this build\'s first start on the earlier build\'s data' : 'nothing at all was removed by the first pull', first.length === 0, first.length ? `${first.length} in the Trash after it: ` + first.map(id => (/split/.test(id) ? 'a split' : id.slice(-8))).join(',') : '');
  if (second) await joinSecond();
  await makeTodayTabs();
  for (const [name, run] of Object.entries(scenarios)) {
    if (only ? !only.includes(name) : name === 'latency' || (name === 'two-computers' && !second)) continue;
    log('== scenario', name);
    await counts(name, 'before');
    const trashBefore = (await hubLive()).trash;
    try { await run(); } catch (error) { record(name, 'ran to its end', false, String(error.message ?? error).slice(0, 200)); }
    try {
      await todayCheck(name);
      await pause(3000);
      await nothingLost(name);
      await counts(name, 'after');
      // Every removal of this scenario, by kind, and whether the scenario made it.
      const {trash, tree} = await hubLive();
      const removed = [...trash].filter(id => !trashBefore.has(id)), kinds = {};
      for (const id of removed) { const what = `${tree.get(id)?.type}${expectedGone.has(id) ? '' : ' NOT EXPLAINED'}`; kinds[what] = (kinds[what] ?? 0) + 1; }
      (measures.removals ??= []).push({scenario: name, removed: removed.length, kinds});
      log(`removed in [${name}]: ${removed.length} ${JSON.stringify(kinds)}`);
    } catch (error) { record(name, 'the final count ran', false, String(error.message ?? error).slice(0, 200)); }
  }
} catch (error) {
  if (!error.done) {
    console.log('STOPPED: ' + (error.stack ?? error));
    console.log('Hub said: ' + hubOut.join('').split('\n').filter(l => !/tree written/.test(l)).join('\n').slice(-3000));
    results.push({scenario: 'setup', what: 'ran', ok: false, more: String(error.message ?? error)});
  }
} finally {
  const failed = results.filter(r => !r.ok);
  console.log('MEASURES ' + JSON.stringify(measures));
  console.log(`\n${results.length - failed.length} of ${results.length} checks passed; data in ${dir}`);
  if (outFile) await writeFile(outFile, JSON.stringify({scale, results, measures}, null, 1));
  try { await browser?.stop(); } catch {}
  try { await browserB?.stop(); } catch {}
  site.close();
  try { hubSay('quit'); await pause(500); hub?.kill('SIGTERM'); } catch {}
  process.exit(failed.length ? 1 : 0);
}
