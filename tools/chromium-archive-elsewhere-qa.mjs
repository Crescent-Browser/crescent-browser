// Copyright 2026 Crescent Authors. MIT License.
// macOS only. A tab archived from another computer (SPEC 6.14, docs/plans/all-profiles-sync.md step 8), on the side of the computer that has the tab: one packaged build as a JOINED computer (A) against the headless
// dev Hub (native/core/sync/tools/dev_hub.cc) on this computer's private address; throwaway data only, no account. The Hub's own commands stand for the computer that asks, so a request can be
// late, damaged, repeated or taken back at will; the asking side, with its row and its question, is played by a second browser in a window (--ui).
// Every safety rule is tried twice: as built, where the tab must stay, and with that one rule taken out (--crescent-archive-elsewhere-qa-without, test builds only), where it must not. A case that ends the same both
// ways proves nothing and fails.
// Usage: node tools/chromium-archive-elsewhere-qa.mjs <browser binary> --dev-hub <crescent_dev_hub binary> [--only name,name] [--out file.json]
//   --ui <folder for pictures> [--cua <cua-driver>] [--scheme light|dark]: the asking side: a second browser (B) in a window of its own, driven through its real row, question and Undo. It moves the pointer: run it
//   alone. --binary-a <path>: A runs another build (the released one): B must offer nothing.
import {spawn} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
import {cp, mkdtemp, mkdir, readFile, readdir, rm, stat, writeFile} from 'node:fs/promises';
import {createServer} from 'node:net';
import {createServer as createHttpServer} from 'node:http';
import {networkInterfaces, tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {AskingWindow} from './chromium-archive-elsewhere-window.mjs';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const devHub = flag('--dev-hub');
if (!devHub) throw Error('Give --dev-hub <crescent_dev_hub binary>.');
const only = flag('--only')?.split(','), outFile = flag('--out'), pictures = flag('--ui');
const binaryA = flag('--binary-a') ? await findTestBrowser(flag('--binary-a')) : binary;
const lan = Object.values(networkInterfaces()).flat().find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address));
if (!lan) throw Error('This test needs a private IPv4 address on this computer.');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '127.0.0.1', () => { const {port} = s.address(); s.close(() => done(port)); }); });
const dir = await mkdtemp(join(tmpdir(), 'crescent-archive-elsewhere-'));
const files = {code: join(dir, 'code.txt'), trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json')};
const profileDir = join(dir, 'profile'), extension = join(dir, 'driver');
const SHARE = ['Crescent Share', 'share.json'];
const DAY = 86400000, HOUR = 3600000;
const results = [];
const log = (...a) => console.log(new Date().toISOString().slice(11, 19), ...a);
const record = (scenario, what, ok, more = '') => { results.push({scenario, what, ok: !!ok, more}); log(`${ok ? 'OK  ' : 'FAIL'} [${scenario}] ${what}${more ? ' (' + more + ')' : ''}`); };
async function until(check, why, ms = 60000, step = 300) {
  const deadline = Date.now() + ms;
  for (;;) { const value = await check(); if (value) return value; if (Date.now() > deadline) throw Error('Timed out: ' + why); await pause(step); }
}

// ---- pages ----
const site = createHttpServer((req, res) => {
  if (req.url.startsWith('/slow')) {  // a download that does not end
    res.writeHead(200, {'content-type': 'application/octet-stream', 'content-disposition': 'attachment; filename="slow.bin"', 'content-length': '1000000'});
    res.write(Buffer.alloc(1000));
    return;
  }
  const title = req.url.startsWith('/called/') ? decodeURIComponent(req.url.split('/')[2]) : req.url;
  const body = req.url.startsWith('/form') || req.url.startsWith('/called/Letter') ? '<input id="i" autofocus>' : req.url.startsWith('/leave') ? '<button id="b">x</button><script>addEventListener("beforeunload", e => { e.preventDefault(); e.returnValue = "x"; })</script>'
    : req.url.startsWith('/gets') ? '<a id="d" href="/slow">get</a>' : '<p>synthetic</p>';
  res.writeHead(200, {'content-type': 'text/html'}).end(`<!doctype html><title>${title}</title>${body}`);
});
await new Promise(r => site.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${site.address().port}`;
let pageCount = 0;
const page = (kind = 'page') => `${origin}/${kind}/${++pageCount}`;

// ---- the Hub, which is also the computer that asks ----
const PROFILE = randomUUID(), SPACE = `${PROFILE}_${randomUUID()}`;
let hub, hubPort, hubOut = '', hubDevice = '';
function startHub(port = hubPort) {
  hub = spawn(devHub, ['--state', join(dir, 'hub'), '--host', lan.address, '--port', String(port), '--auto-approve', '--no-bonjour', '--hub-mac-profile', PROFILE, '--hub-mac-name', 'Hub Mini', '--code-file', files.code], {stdio: ['pipe', 'pipe', 'pipe']});
  hub.stdout.on('data', d => { hubOut += d; }); hub.stderr.on('data', d => { hubOut += d; });
}
const stopHub = async () => { const gone = new Promise(r => hub.once('exit', r)); hubSay('quit'); await Promise.race([gone, pause(5000)]); hub.kill('SIGTERM'); };
const hubSay = line => hub.stdin.write(line + '\n');
let dumps = 0;
async function vault() {
  const file = join(dir, `tree-${++dumps}.json`);
  hubSay('dump ' + file);
  const {state} = await until(async () => { try { return JSON.parse(await readFile(file, 'utf8')); } catch { return null; } }, 'the Hub wrote its tree', 20000, 60);
  await rm(file, {force: true});
  return {nodes: state.nodes, settings: Object.fromEntries(Object.entries(state.collections?.settings ?? {}).map(([k, r]) => [k, r.value]))};
}
const command = ops => hubSay('command ' + JSON.stringify({actor: {type: 'user', name: 'archive-request'}, ops}));
const put = (key, value) => command([{op: 'collection.put', collection: 'settings', key, scope: 'all', value}]);
const del = key => command([{op: 'collection.delete', collection: 'settings', key}]);
const sha = text => createHash('sha256').update(text, 'utf8').digest('hex');
const keyOf = r => 'closetab.' + sha([r.tab, r.holder, r.url_hash, r.asked_by, r.at].join('\n')).slice(0, 32);
const rowOf = async url => (await vault()).nodes.find(n => n.type === 'tab' && n.held && n.content?.url === url);
const requestFor = (row, changes = {}) => { const value = {v: 1, tab: row.id, holder: row.held.device, url_hash: sha(row.content.url), asked_by: hubDevice, at: Date.now(), ...changes}; return {key: keyOf(value), value}; };
function ask(row, changes) { const r = requestFor(row, changes); put(r.key, r.value); return r; }
const answered = (key, ms = 45000) => until(async () => (await vault()).settings[key]?.answer, 'the computer answered', ms);
const unanswered = async key => { const value = (await vault()).settings[key]; return value !== undefined && value.answer === undefined; };

// ---- computer A ----
let browser, driver, session;
const usual = {used: 2};
async function startBrowser({without = '', used = usual.used, idle = 9999, args = []} = {}) {
  await rm(join(profileDir, 'DevToolsActivePort'), {force: true});
  browser = launchTestBrowser(binaryA, profileDir, extension, 'Default', ['--crescent-join-hub-qa', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits,
    `--crescent-archive-elsewhere-qa-used-seconds=${used}`, `--crescent-archive-elsewhere-qa-idle-seconds=${idle}`, ...(without ? ['--crescent-archive-elsewhere-qa-without=' + without] : []), '--headless=new', '--disable-features=MacAppCodeSignClone,DisableLoadExtensionCommandLineSwitch', ...args]);
  await connect();
  await until(async () => (await events('state')).length > seenStates, 'A synced after its start', 90000);
}
let seenStates = 0;
const events = async name => (await readFile(files.trace, 'utf8').catch(() => '')).split('\n').filter(Boolean).flatMap(l => { try { return [JSON.parse(l)]; } catch { return []; } }).filter(e => e.event === name);
async function connect() {
  const address = await until(async () => { const text = await readFile(join(profileDir, 'DevToolsActivePort'), 'utf8').catch(() => ''); return text.includes('\n') && text.trim().split('\n'); }, 'the debugger is there', 60000);
  driver = await until(() => connectCDP(`ws://127.0.0.1:${address[0]}${address[1]}`).catch(() => null), 'the debugger answers', 60000);
  await attach();
}
async function attach() {
  const worker = await until(async () => (await driver.send('Target.getTargets')).targetInfos.find(t => t.type === 'service_worker' && t.url.endsWith('/driver.js')), 'the driver extension runs', 30000);
  session = (await driver.send('Target.attachToTarget', {targetId: worker.targetId, flatten: true})).sessionId;
}
// A quit as a person quits, with the time it takes: one cut short is a kill, after which a Profile's Today tabs may not come back (another matter).
async function stopBrowser(how = 'stop') {
  if (how === 'stop') {
    driver.send('Browser.close').catch(() => {});
    if (!await Promise.race([browser.exited.then(() => true), pause(60000).then(() => false)])) throw Error('the browser did not quit');
  }
  try { driver?.close(); } catch {}
  await browser[how]();
  seenStates = (await events('state')).length;
  await pause(500);
}
async function restart(options) { await stopBrowser(); await startBrowser(options); }
// Asked again when no answer came (a computer that builds something at the same time is slow): so an expression may run twice, unless `once`.
async function inBrowser(expression, {once = false} = {}) {
  let answer;
  for (let attempt = 0; !answer; attempt++) {
    try { answer = await driver.send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, session); } catch (error) {
      if (once || attempt >= 4 || !/timed out|closed/.test(error.message)) throw error;
      try { driver.close(); } catch {}
      await connect();
    }
  }
  if (answer.exceptionDetails) throw Error(answer.exceptionDetails.exception?.description ?? answer.exceptionDetails.text);
  return answer.result.value;
}
const tabs = () => inBrowser('chrome.tabs.query({}).then(l => l.map(t => ({id: t.id, url: t.pendingUrl || t.url, pinned: t.pinned, active: t.active, index: t.index, window: t.windowId})))');
const isOpen = async url => (await tabs()).some(t => t.url === url);
async function openTab(url, active = false) {
  const id = await inBrowser(`chrome.tabs.query({}).then(l => l.find(t => (t.pendingUrl || t.url) === ${JSON.stringify(url)}) || chrome.tabs.create({url: ${JSON.stringify(url)}, active: ${active}})).then(t => t.id)`);
  await until(async () => (await tabs()).some(t => t.id === id && t.url === url), 'the tab opened');
  for (const twin of (await tabs()).filter(t => t.url === url && t.id !== id)) await inBrowser(`chrome.tabs.remove(${twin.id})`);  // (the expression ran twice)
  return id;
}
// A tab in the background that the other computers have in their list, not used for a moment.
async function listed(url) { const id = await openTab(url); const row = await until(() => rowOf(url), 'the tab is in the vault', 60000); await pause(usual.used * 1000 + 700); return {id, row, url}; }
async function pageSession(url) {
  const target = await until(async () => (await driver.send('Target.getTargets')).targetInfos.find(t => t.type === 'page' && t.url === url), 'the page is there');
  return (await driver.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
}
async function operation(op) { await until(async () => !(await stat(files.edits).catch(() => null)), 'the last operation was read'); await writeFile(files.edits, JSON.stringify([op])); }
const localFolder = async () => { for (const name of await readdir(profileDir)) { const prefs = JSON.parse(await readFile(join(profileDir, name, 'Preferences'), 'utf8').catch(() => '{}')); if (prefs?.crescent?.profile_id === PROFILE) return name; } return 'Default'; };
async function closeWindows() {
  const seen = (await events('qa-closed-windows')).length;
  await operation({op: 'close-windows', profile: await localFolder()});
  await until(async () => (await events('qa-closed-windows')).length > seen, 'the windows closed');
}
const inArchive = async url => { for (const name of await readdir(join(profileDir, 'Default', 'Sessions')).catch(() => [])) if (name.startsWith('Tabs_') && (await readFile(join(profileDir, 'Default', 'Sessions', name))).includes(url)) return true; return false; };
const reopenArchived = () => inBrowser('chrome.sessions.restore().then(s => s.tab ? (s.tab.url || s.tab.pendingUrl) : null)', {once: true});

async function callIt(folder, name) {  // what a computer is called, as Settings keeps it
  await mkdir(join(folder, SHARE[0]), {recursive: true, mode: 0o700});
  await writeFile(join(folder, ...SHARE), JSON.stringify({open_tabs: true, name}));
}
async function setup() {
  await mkdir(join(profileDir, 'Default'), {recursive: true, mode: 0o700});
  await writeFile(join(profileDir, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Space 1'}]}}}));
  await mkdir(extension);
  await writeFile(join(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'driver', version: '1', permissions: ['tabs', 'sessions'], background: {service_worker: 'driver.js'}}));
  await writeFile(join(extension, 'driver.js'), 'chrome.runtime.onInstalled.addListener(() => {});');
  await callIt(profileDir, 'Study Mac');
  hubPort = await freePort();
  startHub();
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub made a pairing code', 20000);
  command([{op: 'node.create', id: PROFILE, type: 'profile', parent: 'root', pos: 'a', meta: {name: 'Work'}}, {op: 'node.create', id: SPACE, type: 'space', parent: PROFILE, pos: 'a', meta: {name: 'Garden'}},
    {op: 'node.create', id: `${PROFILE}_${randomUUID()}`, type: 'pin', parent: SPACE, pos: 'a', content: {url: 'https://example.com/pin', title: 'Pin'}}]);
  hubSay('status');
  hubDevice = await until(() => /device ([A-Za-z0-9_-]{22}), vault/.exec(hubOut)?.[1], 'the Hub said who it is', 20000);
  await startBrowser();
  const can = await until(async () => Object.keys((await vault()).settings).find(k => k.startsWith('closetab.can.')), 'A said that it can archive a tab when asked', 60000).catch(() => null);
  if (binaryA === binary) record('setup', 'A joined, and said that it can archive a tab when asked', !!can);
}

// ---- cases where the tab must stay, each with the rule that keeps it ----
// play({url}) makes the situation and the request, and returns {url, key, answer}: what must be said, or null when nothing may be said.
const keeps = {
  async member() { const t = await listed(page()); const r = ask(t.row, {asked_by: 'AAAAAAAAAAAAAAARemoved'}); return {...t, ...r, answer: null}; },
  async age() { const t = await listed(page()); const r = ask(t.row, {at: Date.now() - 7 * DAY - HOUR}); return {...t, ...r, answer: null}; },
  async address() {
    const t = await listed(page()), next = page();
    await inBrowser(`chrome.tabs.update(${t.id}, {url: ${JSON.stringify(next)}})`);
    await until(() => rowOf(next), 'the tab is on its next page in the vault');
    await pause(2500);
    return {...t, url: next, ...ask(t.row), answer: 'refused:moved'};
  },
  async pin() { const t = await listed(page()); await inBrowser(`chrome.tabs.update(${t.id}, {pinned: true})`); await pause(3000); return {...t, ...ask(t.row), answer: 'refused:pinned'}; },
  async split() {
    const a = await listed(page()), b = await listed(page());
    // (the operation splits the first two tabs of the window: no pin may stand before them)
    await inBrowser('chrome.tabs.query({pinned: true}).then(l => Promise.all(l.map(t => chrome.tabs.update(t.id, {pinned: false}))))');
    await inBrowser(`chrome.tabs.move([${a.id}, ${b.id}], {index: 0})`);
    await splitPair();
    const views = await inBrowser(`Promise.all([${a.id}, ${b.id}].map(id => chrome.tabs.get(id))).then(l => l.map(t => t.splitViewId))`);
    if (views[0] === undefined || views[0] === -1 || views[0] !== views[1]) throw Error('the two tabs are not in one split view: ' + views);
    await openTab(page(), true);
    await pause(usual.used * 1000 + 1500);
    return {...b, ...ask(b.row), answer: 'refused:split'};
  },
  async lose() {
    const t = await listed(page('form'));
    await inBrowser(`chrome.tabs.update(${t.id}, {active: true})`);
    const id = await pageSession(t.url);
    await driver.send('Runtime.evaluate', {expression: 'document.getElementById("i").focus()'}, id);
    for (const c of 'words') { await driver.send('Input.dispatchKeyEvent', {type: 'keyDown', text: c, key: c, unmodifiedText: c}, id); await driver.send('Input.dispatchKeyEvent', {type: 'keyUp', key: c}, id); }
    const typed = (await driver.send('Runtime.evaluate', {expression: 'document.getElementById("i").value', returnByValue: true}, id)).result.value;
    if (typed !== 'words') throw Error('nothing was typed: ' + typed);
    await openTab(page(), true);
    await pause(usual.used * 1000 + 1000);
    return {...t, ...ask(t.row), answer: 'refused:unsaved'};
  },
  async used() {
    const t = await listed(page());
    await inBrowser(`chrome.tabs.update(${t.id}, {active: true})`);
    await openTab(page(), true);  // (looked at a moment ago, and not in front now)
    return {...t, ...ask(t.row), answer: 'refused:used'};
  },
  async ready(without) {
    const t = await listed(page());
    await closeWindows();
    await pause(2000);
    const looks = (await events('archive-request')).length, r = ask(t.row);
    if (without) await answered(r.key, 60000).catch(() => null);
    else await until(async () => (await events('archive-request')).slice(looks).filter(e => e.step === 'wait').length > 1, 'A looked at the request, twice', 60000);
    const waits = await unanswered(r.key);
    await operation({op: 'open-window', profile: await localFolder()});
    await pause(3000);
    await attach().catch(() => {});
    return {...t, ...r, waits, after: true};
  },
  async handled() {
    const t = await listed(page());
    const r = ask(t.row);
    if (await answered(r.key) !== 'done') throw Error('the first request was not carried out');
    del(r.key);
    const back = await reopenArchived();
    if (back !== t.url) throw Error('the page did not come back from the Archive: ' + back);
    await inBrowser(`chrome.tabs.query({}).then(l => { const other = l.find(t => !(t.url || t.pendingUrl).endsWith(${JSON.stringify(new URL(t.url).pathname)}) && !t.pinned); return other && chrome.tabs.update(other.id, {active: true}); })`);
    await pause(usual.used * 1000 + 1500);
    put(r.key, r.value);  // the same request again
    return {...t, ...r, answer: 'done', replay: true};
  },
  async fresh(without) {
    // A has the request but cannot act yet (no window). It is taken back while A cannot reach the Hub; then a window opens.
    const t = await listed(page());
    await closeWindows();
    const looks = async () => (await events('archive-request')).length, before = await looks(), r = ask(t.row);
    await until(async () => (await looks()) > before, 'A has the request', 60000);
    await stopHub();
    startHub(await freePort());
    await pause(1500);
    del(r.key);
    await until(async () => (await vault()).settings[r.key] === undefined, 'the request was taken back');
    const away = await looks();
    await operation({op: 'open-window', profile: await localFolder()});
    await attach().catch(() => {});
    if (without) await until(async () => !(await isOpen(t.url)), 'the tab closed', 60000).catch(() => {});
    // (it saw the tab, and that it would have to ask the Hub first)
    else await until(async () => (await events('archive-request')).slice(away).some(e => e.step === 'archive' && !e.fresh), 'A looked at the request with its window there', 60000);
    return {...t, ...r, answer: undefined, offline: true};
  },
  async one() { throw Error('played apart'); },
};
async function splitPair() {
  const seen = (await events('qa-split-tabs')).length;
  await operation({op: 'split-tabs', profile: await localFolder()});
  const made = await until(async () => (await events('qa-split-tabs'))[seen], 'the split was made');
  if (!made.split) throw Error('no split was made');
}

async function keep(name) {
  for (const without of ['', name]) {
    const label = without ? `without the rule` : 'as built';
    await restart({without, used: name === 'used' ? 600 : usual.used});
    let t;
    try { t = await keeps[name](without); } catch (error) { record(name, `${label}: the situation was made`, false, String(error.message).slice(0, 200)); continue; }
    try {
      if (name === 'ready') {
        // It waits, and is carried out when the window is back. Without the rule it is answered while the Profile cannot be looked at.
        const said = await answered(t.key).catch(() => null);
        if (!without) record(name, 'as built: it waited for the window, and then the tab was archived', t.waits && said === 'done' && !(await isOpen(t.url)), `waited ${t.waits}, ${said}`);
        else record(name, 'without the rule: it is answered, wrongly, with no window', !t.waits, `waited ${t.waits}, ${said}`);
      } else if (t.answer) {
        const said = await answered(t.key).catch(() => null);
        await pause(1500);
        const open = await isOpen(t.url);
        if (!without) record(name, `as built: the tab stays, and the answer is ${t.answer}`, open && said === t.answer, `open ${open}, ${said}`);
        // (what closes a tab of Today refuses a pin too: without the rule the tab stays all the same, but only because of that)
        else if (name === 'pin') record(name, 'without the rule: only the closing itself keeps it', open && said === 'refused:kept', `open ${open}, ${said}`);
        else record(name, 'without the rule: the tab is closed', !open, `open ${open}, ${said}`);
      } else {
        await pause(name === 'fresh' ? 1000 : 12000);
        const open = await isOpen(t.url), said = (await vault()).settings[t.key]?.answer;
        if (!without) record(name, 'as built: the tab stays, and nothing is said', open && !said, `open ${open}, ${said}`);
        else record(name, 'without the rule: the tab is closed', !open, `open ${open}, ${said}`);
      }
      if (t.offline) {  // the Hub is back where it was: still nothing
        await stopHub(); startHub(); await pause(15000);
        if (!without) record(name, 'as built: and it stays open once A reaches the Hub again', await isOpen(t.url));
      }
      del(t.key);
    } catch (error) { record(name, `${label}: looked at`, false, String(error.message).slice(0, 200)); if (t.offline) { await stopHub().catch(() => {}); startHub(); } }
  }
}

// ---- the other scenarios ----
const scenarios = {
  async plain() {
    await restart();
    const t = await listed(page()), other = await listed(page());
    const t0 = Date.now(), r = ask(t.row);
    const said = await answered(r.key);
    record('plain', 'the tab is archived, and said so', said === 'done' && !(await isOpen(t.url)), `${((Date.now() - t0) / 1000).toFixed(1)} s`);
    record('plain', 'the other tab stays', await isOpen(other.url));
    record('plain', 'its row is gone from the vault', !!await until(async () => !(await rowOf(t.url)), 'the row went', 30000).catch(() => false));
    del(r.key);
    record('plain', 'it is in the Archive of that computer', await until(() => inArchive(t.url), 'the Archive has it', 20000).catch(() => false));
    // Taken out of the Archive, it stays: now, and after a new start.
    record('plain', 'it comes back from the Archive', await reopenArchived() === t.url);
    await pause(12000);
    record('plain', 'and stays open', await isOpen(t.url));
    await restart();
    await pause(12000);
    record('plain', 'also after a new start', await isOpen(t.url));
  },
  async asleep() {
    await restart();
    const t = await listed(page()), u = await listed(page());
    await stopBrowser();
    const r = ask(t.row), undone = ask(u.row);
    await pause(3000);
    record('asleep', 'nothing is said while A is away', await unanswered(r.key));
    del(undone.key);
    await startBrowser();
    const said = await answered(r.key).catch(() => null);
    record('asleep', 'archived once A is back', said === 'done' && !(await isOpen(t.url)), `${said}`);
    if (said !== 'done') log((await events('archive-request')).slice(-3).map(e => JSON.stringify(e)).join(' '));
    await pause(8000);
    record('asleep', 'the one taken back meanwhile stays open', await isOpen(u.url));
    del(r.key);
  },
  async gone() {
    await restart();
    const t = await listed(page());
    await inBrowser(`chrome.tabs.remove(${t.id})`);
    const r = ask(t.row);
    record('gone', 'a tab closed meanwhile is answered as gone', await answered(r.key) === 'refused:gone');
    del(r.key);
  },
  async twice() {
    await restart();
    const t = await listed(page()), other = await listed(page());
    const one = ask(t.row), two = ask(t.row, {at: Date.now() + 5});
    const said = [await answered(one.key), await answered(two.key)].sort();
    record('twice', 'two requests for one tab: one close, and the other hears that it is gone', String(said) === 'done,refused:gone' && !(await isOpen(t.url)) && await isOpen(other.url), String(said));
    del(one.key); del(two.key);
  },
  async damaged() {
    await restart();
    const t = await listed(page());
    const good = requestFor(t.row), before = (await tabs()).length;
    const bad = {
      'another key': ['closetab.' + '0'.repeat(32), good.value], 'a changed address': [good.key, {...good.value, url_hash: sha('x')}], 'a member too many': [good.key.replace(/.$/, c => c === '0' ? '1' : '0'), {...good.value, url: t.url}],
      'a later format': ['closetab.' + '1'.repeat(32), {v: 2}], 'text': ['closetab.' + '2'.repeat(32), 'close it'], 'another holder': (r => [r.key, r.value])(requestFor(t.row, {holder: 'AAAAAAAAAAAAAAAAAOther'})),
    };
    for (const [key, value] of Object.values(bad)) put(key, value);
    await pause(15000);
    const after = await vault();
    record('damaged', `${Object.keys(bad).length} damaged or foreign records: nothing is closed and nothing is said`, await isOpen(t.url) && (await tabs()).length === before && Object.values(bad).every(([key]) => after.settings[key]?.answer === undefined));
    const r = ask(t.row, {at: Date.now()});
    record('damaged', 'and a good one beside them works', await answered(r.key) === 'done' && !(await isOpen(t.url)));
    for (const [key] of Object.values(bad)) del(key);
    del(r.key);
  },
  async lose_more() {
    await restart();
    const leave = await listed(page('leave'));
    await inBrowser(`chrome.tabs.update(${leave.id}, {active: true})`);
    let id = await pageSession(leave.url);
    for (const type of ['mousePressed', 'mouseReleased']) await driver.send('Input.dispatchMouseEvent', {type, x: 20, y: 20, button: 'left', clickCount: 1}, id);
    const gets = await listed(page('gets'));
    await inBrowser(`chrome.tabs.update(${gets.id}, {active: true})`);
    id = await pageSession(gets.url);
    await driver.send('Runtime.evaluate', {expression: 'document.getElementById("d").click()', userGesture: true}, id);
    await openTab(page(), true);
    await pause(4000);
    const a = ask(leave.row), b = ask(gets.row);
    record('lose_more', 'a page that asks before it is left is kept', await answered(a.key) === 'refused:unsaved' && await isOpen(leave.url), (await vault()).settings[a.key]?.answer);
    record('lose_more', 'a page with a download under way is kept', await answered(b.key) === 'refused:unsaved' && await isOpen(gets.url), (await vault()).settings[b.key]?.answer);
    del(a.key); del(b.key);
    await stopBrowser('kill');  // (with such pages it asks before it quits)
    await startBrowser();
  },
  async left() {
    // Looked at for longer than the rule's time, and left just now, by somebody who is at the computer.
    await restart({used: 14, idle: 0});
    const t = await listed(page());
    await inBrowser(`chrome.tabs.update(${t.id}, {active: true})`);
    await pause(17000);
    await openTab(page(), true);
    const a = ask(t.row);
    record('left', 'a page left just now is in use, however long ago it was opened', await answered(a.key) === 'refused:used' && await isOpen(t.url));
    del(a.key);
    await pause(16000);
    const b = ask(t.row);
    record('left', 'and is archived when nobody went back to it', await answered(b.key) === 'done' && !(await isOpen(t.url)));
    del(b.key);
    // The page in front, with somebody there.
    const front = await listed(page());
    await inBrowser(`chrome.tabs.update(${front.id}, {active: true})`);
    await pause(17000);
    const c = ask(front.row);
    record('left', 'a page in front of somebody is in use', await answered(c.key) === 'refused:used' && await isOpen(front.url));
    del(c.key);
  },
  async back() {
    // With the rule's real five minutes: a tab that came back with its window, or with the browser, is not in use.
    await restart();
    const t = await listed(page()), u = await listed(page());
    await openTab(page(), true);
    await restart({used: 300});
    const a = ask(t.row);
    record('back', 'archived right after a start, with the real five minutes', await answered(a.key) === 'done' && !(await isOpen(t.url)), (await vault()).settings[a.key]?.answer);
    del(a.key);
    await closeWindows();
    await pause(2000);
    const b = ask(u.row);
    await pause(5000);
    await operation({op: 'open-window', profile: await localFolder()});
    record('back', 'and right after its window opened again', await answered(b.key) === 'done' && !(await isOpen(u.url)), (await vault()).settings[b.key]?.answer);
    del(b.key);
  },
  async last() {
    await restart();
    const t = await listed(page());
    for (const other of await tabs()) if (other.id !== t.id && !other.pinned) await inBrowser(`chrome.tabs.remove(${other.id})`);
    await pause(3000);
    const windows = new Set((await tabs()).map(x => x.window)).size, r = ask(t.row);
    const said = await answered(r.key).catch(() => null);
    const left = await tabs();
    record('last', 'the last tab, in front of nobody, is archived', said === 'done' && !(await isOpen(t.url)), said);
    record('last', 'and its window stays', new Set(left.map(x => x.window)).size === windows, `${left.length} tabs left`);
    del(r.key);
  },
  async killed() {
    // The browser is killed at different moments after a request. Whatever it had done, the tab is archived once, or kept and said so; never closed again after it was taken out of the Archive.
    for (const ms of [0, 60, 150, 400, 900]) {
      await restart();
      const t = await listed(page()), r = ask(t.row);
      await until(async () => (await readFile(join(profileDir, 'Local State'), 'utf8')).includes(r.value.url_hash), 'A has the request on its disk', 20000, 15).catch(() => {});
      await pause(ms);
      await stopBrowser('kill');
      await startBrowser();
      const said = await answered(r.key, 80000).catch(() => null), open = await isOpen(t.url);
      record('killed', `killed ${ms} ms after the key was on the disk: ${said}`, (said === 'done' && !open) || (said === 'refused:kept' && open), `open ${open}`);
      del(r.key);
      await pause(4000);
      record('killed', 'and nothing more happens to it', await isOpen(t.url) === open);
    }
  },
  async copy() {
    // The Profile's folder copied and opened as another Profile: two tabs with one id. Neither is closed.
    for (const without of ['', 'one']) {
      await restart();
      const t = await listed(page());
      await stopBrowser();
      const local = await localFolder(), copy = join(profileDir, 'Profile 7');
      await rm(copy, {recursive: true, force: true});
      await cp(join(profileDir, local), copy, {recursive: true});
      const statePath = join(profileDir, 'Local State'), state = JSON.parse(await readFile(statePath, 'utf8'));
      state.profile.info_cache['Profile 7'] = {...state.profile.info_cache[local], name: 'Copy'};
      await writeFile(statePath, JSON.stringify(state));
      await startBrowser({without});
      await operation({op: 'open-window', profile: 'Profile 7'});
      const both = await until(async () => (await driver.send('Target.getTargets')).targetInfos.filter(x => x.type === 'page' && x.url === t.url).length === 2 || null, 'both tabs are there', 20000).catch(() => false);
      await pause(4000);
      const r = ask(t.row), said = await answered(r.key).catch(() => null);
      const stay = (await driver.send('Target.getTargets')).targetInfos.filter(x => x.type === 'page' && x.url === t.url).length;
      if (!without) record('copy', 'two tabs with one id: neither is closed', both && stay === 2 && said === 'refused:twice', `${stay} open, ${said}`);
      // (no single tab is ever named when two have the id, so nothing can be closed; the rule itself, with and without, is in archive_request_test.cc)
      else record('copy', 'without the rule: only that no one tab can be named keeps them', both && stay === 2 && said === 'refused:kept', `${stay} open, ${said}`);
      del(r.key);
      await stopBrowser();
      await rm(copy, {recursive: true, force: true});
      const after = JSON.parse(await readFile(statePath, 'utf8'));
      delete after.profile.info_cache['Profile 7'];
      after.profile.last_active_profiles = [local];
      await writeFile(statePath, JSON.stringify(after));
      await startBrowser();
    }
  },
  async off() {
    // The feature switched off: this computer takes back what it said, and does nothing.
    await restart();
    const t = await listed(page());
    await restart({args: ['--disable-features=CrescentArchiveElsewhere,MacAppCodeSignClone,SystemNotifications,DisableLoadExtensionCommandLineSwitch']});
    record('off', 'it no longer says that it can', !!await until(async () => !Object.keys((await vault()).settings).some(k => k.startsWith('closetab.can.')), 'the record went', 30000).catch(() => false));
    const r = ask(t.row);
    await pause(12000);
    record('off', 'and a request does nothing', await isOpen(t.url) && await unanswered(r.key));
    del(r.key);
    await restart();
    record('off', 'switched on again, it says that it can', !!await until(async () => Object.keys((await vault()).settings).some(k => k.startsWith('closetab.can.')), 'the record is back', 30000).catch(() => false));
  },
};

// ---- computer B, which asks: a browser in a window ----
const profileB = join(dir, 'profileB');
let B;
async function startB() {
  const scheme = flag('--scheme') ?? 'light';
  if (!B) {
    B = new AskingWindow({binary, profile: profileB, other: 'Study Mac', cua: flag('--cua'), pictures, scheme,
      args: [`--crescent-config-dir=${join(dir, 'configB')}`, '--crescent-join-hub-qa', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + join(dir, 'traceB.jsonl')]});
    await mkdir(join(profileB, 'Default'), {recursive: true, mode: 0o700});
    await writeFile(join(profileB, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, theme: {id: 'afterglow', defaults_version: 2, options: {afterglow: {custom1: '#CDDA7F', custom2: '#82A2DC', scheme}}},
      workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Space 1'}]}}}));
    await writeFile(join(profileB, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false}}));
    await callIt(profileB, 'Kitchen Mac');
    const old = await readFile(files.code, 'utf8');
    hubSay('pair');
    await until(async () => (await readFile(files.code, 'utf8').catch(() => old)) !== old, 'the Hub made another pairing code', 20000);
  }
  await B.start(`${origin}/called/Start`);
}
const requests = async () => Object.entries((await vault()).settings).filter(([k]) => /^closetab\.[0-9a-f]{32}$/.test(k));
const called = title => `${origin}/called/${encodeURIComponent(title)}`;

const uiScenarios = {
  async look() {
    for (const title of ['Tomato soup', 'Letter to Ada', 'Train times', 'Garden plan']) await listed(called(title));
    await openTab(page(), true);
    await startB();
    const header = await B.waitFor('On Study Mac', 90000);
    record('look', 'B shows the tabs of A', !!header);
    await B.open();
    await B.waitFor('Tomato soup, on Study Mac');
    await B.front(); await B.point(900, 500);
    await pause(1500);
    await B.picture('1-at-rest');
    if (binaryA !== binary) {
      const none = await B.hover('Tomato soup').then(() => false, () => true);
      const can = Object.keys((await vault()).settings).filter(k => k.startsWith('closetab.can.')), device = (await rowOf(called('Tomato soup'))).held.device;
      record('look', 'an older A is not asked: no “×” on its rows', none && !can.includes('closetab.can.' + device), can.length + ' that can');
      // The records of the others are in the vault all the same: the older A keeps them, and goes on syncing past them.
      const good = requestFor(await rowOf(called('Train times')));
      put(good.key, good.value);
      await listed(called('Seeds to buy'));
      record('look', 'the older A goes on syncing with a request in the vault, and does nothing about it', !!await B.waitFor('Seeds to buy, on Study Mac', 60000).catch(() => false) && await isOpen(called('Train times')) && await unanswered(good.key));
      return;
    }
    record('look', 'no “×” at rest', !(await B.seen('Archive on Study Mac')));
    record('look', 'the “×” is there under the pointer', !!await B.hover('Tomato soup'));
    await pause(500);
    await B.screen('2-hovered');
  },
  async ask() {
    const dialog = await B.ask('Tomato soup');
    record('ask', 'the question names the page and the computer', !!await B.seen('It is open on Study Mac. Archiving it closes the page there too.', dialog.window_id));
    await B.screen('3-question');
    await B.cua('press_key', {pid: B.pid, window_id: dialog.window_id, key: 'escape'});
    record('ask', 'Escape closes it', !!await until(async () => !(await B.question()), 'the question went', 8000).catch(() => false));
    await B.ask('Tomato soup', 'Cancel');
    await pause(4000);
    record('ask', 'Escape and Cancel change nothing', (await requests()).length === 0 && await isOpen(called('Tomato soup')));
    await B.ask('Tomato soup', 'Archive');
    record('ask', 'the tab is archived on A', !!await until(async () => !(await isOpen(called('Tomato soup'))), 'it closed', 40000).catch(() => false));
    record('ask', 'and the other tabs of A stay', (await Promise.all(['Letter to Ada', 'Train times', 'Garden plan'].map(t => isOpen(called(t))))).every(Boolean));
    record('ask', 'its row goes from B', !!await until(async () => !(await B.seen('Tomato soup, on Study Mac')), 'the row went', 40000).catch(() => false));
    record('ask', 'the record is deleted once B has the answer', !!await until(async () => (await requests()).length === 0, 'no request is left', 30000).catch(() => false));
    record('ask', 'the page is in the Archive of B too, once', !!await until(async () => (await B.listedInArchive()).filter(r => r.url === called('Tomato soup')).length === 1, 'the Archive of B has it', 40000).catch(() => false));
  },
  async away() {
    await stopBrowser();
    await B.ask('Train times', 'Archive');
    const waiting = 'Will be archived when Study Mac is online';
    record('away', 'the row says that it waits', !!await B.waitFor(waiting, 10000).catch(() => false));
    await B.front();
    await B.point(900, 500);
    await pause(800);
    await B.picture('4-waiting');
    record('away', 'one request waits', (await until(async () => { const r = await requests(); return r.length ? r : null; }, 'the request is in the vault', 20000).catch(() => [])).length === 1);
    await B.press('Undo archiving “Train times”');
    record('away', 'Undo: the row is as it was, and the request is gone', !!await until(async () => !(await B.seen(waiting)) && (await requests()).length === 0, 'undone', 20000).catch(() => false));
    await startBrowser();
    await pause(8000);
    record('away', 'and A, back online, keeps the tab', await isOpen(called('Train times')));
    await stopBrowser();
    await B.ask('Train times', 'Archive');
    await B.waitFor(waiting, 10000);
    await B.stop(); await startB();  // B may be quit meanwhile
    await B.open();
    record('away', 'B still says so after a new start', !!await B.waitFor(waiting, 30000).catch(() => false));
    await startBrowser();
    record('away', 'asked while A was away: archived once it is back', !!await until(async () => !(await isOpen(called('Train times'))), 'it closed', 60000).catch(() => false));
    record('away', 'and B has it in its Archive', !!await until(async () => (await B.listedInArchive()).some(r => r.url === called('Train times')), 'the Archive of B has it', 60000).catch(() => false));
  },
  async kept() {
    const url = called('Letter to Ada'), tab = (await tabs()).find(t => t.url === url);
    await inBrowser(`chrome.tabs.update(${tab.id}, {active: true})`);
    await pause(1500);
    const id = await pageSession(url);
    await driver.send('Runtime.evaluate', {expression: 'document.getElementById("i").focus()'}, id);
    for (const c of 'Dear Ada') { await driver.send('Input.dispatchKeyEvent', {type: 'keyDown', text: c, key: c, unmodifiedText: c}, id); await driver.send('Input.dispatchKeyEvent', {type: 'keyUp', key: c}, id); }
    await openTab(page(), true);
    await pause(4000);
    await B.ask('Letter to Ada', 'Archive');
    const why = 'Study Mac kept it open. It may have unsaved changes.';
    record('kept', 'B says why the page was kept', !!await B.waitFor(why, 40000).catch(() => false));
    await pause(500);
    await B.screen('5-kept');
    record('kept', 'and it is open on A', await isOpen(url));
    record('kept', 'it can be asked again', !!await B.hover('Letter to Ada').catch(() => false));
  },
};

try {
  await setup();
  if (pictures) {
    await mkdir(pictures, {recursive: true});
    for (const [name, run] of Object.entries(uiScenarios)) {
      if ((binaryA !== binary && name !== 'look') || (only && !only.includes(name))) continue;
      log('== scenario', name);
      try { await run(); } catch (error) { record(name, 'ran to its end', false, String(error.message ?? error).slice(0, 200)); }
    }
  }
  // (the two that kill the browser last: a Profile that was killed with tabs in it may not get them back at the next start, which is another matter)
  const {killed, lose_more, ...others} = scenarios;
  if (!pictures) for (const [name, run] of [...Object.entries(others), ...Object.keys(keeps).filter(k => k !== 'one').map(k => [k, () => keep(k)]), ['killed', killed], ['lose_more', lose_more]]) {
    if (only && !only.includes(name)) continue;
    log('== scenario', name);
    try { await run(); } catch (error) { record(name, 'ran to its end', false, String(error.message ?? error).slice(0, 200)); }
  }
} catch (error) {
  console.log('STOPPED: ' + (error.stack ?? error));
  console.log('Hub said: ' + hubOut.slice(-2000));
  results.push({scenario: 'setup', what: 'ran', ok: false, more: String(error.message ?? error)});
} finally {
  const failed = results.filter(r => !r.ok);
  console.log(`\n${results.length - failed.length} of ${results.length} checks passed; data in ${dir}`);
  if (outFile) await writeFile(outFile, JSON.stringify(results, null, 1));
  try { await browser?.stop(); } catch {}
  try { await B?.stop(); } catch {}
  site.close();
  try { hubSay('quit'); await pause(500); hub?.kill('SIGTERM'); } catch {}
  process.exit(failed.length ? 1 : 0);
}
