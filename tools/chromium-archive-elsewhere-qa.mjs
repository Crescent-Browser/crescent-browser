// Copyright 2026 Crescent Authors. MIT License.
// macOS and Windows. A tab archived from another computer (SPEC 6.14, docs/plans/all-profiles-sync.md step 8), on the side of the computer that has the tab: one packaged build as a JOINED computer (A) against the headless
// dev Hub (native/core/sync/tools/dev_hub.cc) on this computer's private address; throwaway data only, no account. The Hub's own commands stand for the computer that asks, so a request can be
// late, damaged, repeated or taken back at will; the asking side, with its row and its question, is played by a second browser in a window (--ui).
// Every safety rule is tried twice: as built, where the tab must stay, and with that one rule taken out (--crescent-archive-elsewhere-qa-without, test builds only), where it must not. A case that ends the same both
// ways proves nothing and fails.
// Usage: node tools/chromium-archive-elsewhere-qa.mjs <browser binary> --dev-hub <crescent_dev_hub binary> [--only name,name] [--out file.json]
//   --ui <folder for pictures> [--cua <cua-driver>] [--scheme light|dark]: the asking side: a second browser (B) in a window of its own, driven through its real row, question and Undo. It moves the pointer: run it
//   alone. --binary-a <path>: A runs another build (the released one): B must offer nothing.
// Windows: node tools/chromium-archive-elsewhere-qa.mjs <chrome.exe> [the same, without --dev-hub]. The dev Hub cannot be built there: the Hub is the same browser, headless, on 127.0.0.1, and a member of the
// JavaScript protocol paired with it stands for the computer that asks (windows-archive-elsewhere-hub.mjs). A build that is not official; TEMP is where the data folders are made. With --ui, B runs headless too and is
// driven through UI Automation: nothing moves the pointer, and a row's "×" is brought by the keyboard instead.
import {execFileSync, spawn} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
import {cp, mkdtemp, mkdir, readFile, readdir, rename, rm, stat, writeFile} from 'node:fs/promises';
import {createServer} from 'node:net';
import {createServer as createHttpServer} from 'node:http';
import {networkInterfaces, tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {AskingWindow} from './chromium-archive-elsewhere-window.mjs';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';
import {inRun, markDataFolder, oneFeatureList, WindowsHub, WINDOWS_OFFLINE} from './windows-archive-elsewhere-hub.mjs';
import {killTree, leftOver} from './windows-qa-processes.mjs';

const WINDOWS = process.platform === 'win32';
if ((process.platform !== 'darwin' && !WINDOWS) || !process.argv[2]) throw Error('Run on macOS or Windows with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const devHub = flag('--dev-hub');
if (!devHub && !WINDOWS) throw Error('Give --dev-hub <crescent_dev_hub binary>.');
const only = flag('--only')?.split(','), outFile = flag('--out'), pictures = flag('--ui');
const binaryA = flag('--binary-a') ? await findTestBrowser(flag('--binary-a')) : binary;
const lan = WINDOWS ? {address: '127.0.0.1'} : Object.values(networkInterfaces()).flat().find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address));
if (!lan) throw Error('This test needs a private IPv4 address on this computer.');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '127.0.0.1', () => { const {port} = s.address(); s.close(() => done(port)); }); });
const dir = await mkdtemp(join(tmpdir(), 'crescent-archive-elsewhere-'));
const profileDir = join(dir, 'profile'), extension = join(dir, 'driver');
// (On Windows a sync switch's value names no file: the browser reads and writes its own names inside the data folder it marked.)
const files = WINDOWS ? {code: inRun(profileDir, 'join-code.txt'), trace: inRun(profileDir, 'client-trace.jsonl'), edits: inRun(profileDir, 'client-edits.json')}
  : {code: join(dir, 'code.txt'), trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json')};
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
const PDF = (() => {  // one page with a text field
  const objects = ['<</Type/Catalog/Pages 2 0 R/AcroForm<</Fields[4 0 R]/DA(/Helv 12 Tf 0 g)/DR<</Font<</Helv 5 0 R>>>>>>>>', '<</Type/Pages/Kids[3 0 R]/Count 1>>', '<</Type/Page/Parent 2 0 R/MediaBox[0 0 300 300]/Annots[4 0 R]>>',
    '<</Type/Annot/Subtype/Widget/FT/Tx/T(name)/Rect[20 20 280 280]/P 3 0 R/F 4/DA(/Helv 12 Tf 0 g)>>', '<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>'];
  let out = '%PDF-1.7\n';
  const at = objects.map((o, i) => { const start = out.length; out += `${i + 1} 0 obj${o}endobj\n`; return start; }), xref = out.length;
  return Buffer.from(out + `xref\n0 6\n0000000000 65535 f \n${at.map(a => String(a).padStart(10, '0') + ' 00000 n \n').join('')}trailer<</Size 6/Root 1 0 R>>\nstartxref\n${xref}\n%%EOF`);
})();
const site = createHttpServer((req, res) => {
  if (req.url.startsWith('/pdf')) { res.writeHead(200, {'content-type': 'application/pdf'}); return res.end(PDF); }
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
// (On Windows the Hub's own Profile and Space, read from the library.)
let PROFILE = randomUUID(), SPACE = `${PROFILE}_${randomUUID()}`;
let hub, hubPort, hubOut = '', hubDevice, hubVault = '';
let pc;  // Windows: the Hub and the member that asks
function startHub(port = hubPort) {
  // Windows: the Hub is not started anew. Another port is one the joined computers do not know: they stay cut off until the old one is back.
  if (pc) return port === hubPort ? pc.back() : undefined;
  hub = spawn(devHub, ['--state', join(dir, 'hub'), '--host', lan.address, '--port', String(port), '--auto-approve', '--no-bonjour', '--hub-mac-profile', PROFILE, '--hub-mac-name', 'Hub Mini', '--code-file', files.code], {stdio: ['pipe', 'pipe', 'pipe']});
  hub.stdout.on('data', d => { hubOut += d; }); hub.stderr.on('data', d => { hubOut += d; });
}
const stopHub = async () => { if (pc) return pc.cut(); const gone = new Promise(r => hub.once('exit', r)); hubSay('quit'); await Promise.race([gone, pause(5000)]); hub.kill('SIGTERM'); };
const hubSay = line => hub.stdin.write(line + '\n');
const revoke = device => pc ? pc.revoke(device) : hubSay('revoke ' + device);
let dumps = 0;
async function vault() {
  if (pc) return pc.vault();
  const file = join(dir, `tree-${++dumps}.json`);
  hubSay('dump ' + file);
  const {state} = await until(async () => { try { return JSON.parse(await readFile(file, 'utf8')); } catch { return null; } }, 'the Hub wrote its tree', 20000, 60);
  await rm(file, {force: true});
  return {nodes: state.nodes, settings: Object.fromEntries(Object.entries(state.collections?.settings ?? {}).map(([k, r]) => [k, r.value]))};
}
const command = ops => pc ? void pc.command(ops) : hubSay('command ' + JSON.stringify({actor: {type: 'user', name: 'archive-request'}, ops}));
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
// Windows: nothing leaves this computer, nothing makes the firewall ask, and one list of features that are off.
const forThisSystem = args => WINDOWS ? oneFeatureList([...args, ...WINDOWS_OFFLINE]) : args;
// (`clock`: how much two clocks may differ, in seconds; null: the ten minutes of the rule, which every tab made for a test would fall into)
async function startBrowser({without = '', used = usual.used, front, idle = 9999, screen = 'on', clock = 0, args = []} = {}) {
  await rm(join(profileDir, 'DevToolsActivePort'), {force: true});
  browser = launchTestBrowser(binaryA, profileDir, extension, 'Default', forThisSystem(['--crescent-join-hub-qa', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits,
    `--crescent-archive-elsewhere-qa-used-seconds=${used}`, `--crescent-archive-elsewhere-qa-idle-seconds=${idle}`, `--crescent-archive-elsewhere-qa-screen=${screen}`, ...(clock === null ? [] : [`--crescent-archive-elsewhere-qa-clock-seconds=${clock}`]), ...(front === undefined ? [] : [`--crescent-archive-elsewhere-qa-front-seconds=${front}`]), ...(without ? ['--crescent-archive-elsewhere-qa-without=' + without] : []), '--headless=new', '--disable-features=MacAppCodeSignClone,DisableLoadExtensionCommandLineSwitch', ...args]));
  await connect();
  await until(async () => (await events('state')).length > seenStates, 'A synced after its start', 90000);
  running = true;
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
  running = false;
  if (how === 'stop') {
    driver.send('Browser.close').catch(() => {});
    if (!await Promise.race([browser.exited.then(() => true), pause(60000).then(() => false)])) throw Error('the browser did not quit');
  }
  try { driver?.close(); } catch {}
  await browser[how]();
  // Windows: its other processes let go of the folder a moment later.
  if (WINDOWS && (await leftOver(profileDir, 10000)).length) await killTree({pid: browser.pid, exitCode: 0, signalCode: null}, profileDir);
  seenStates = (await events('state')).length;
  await pause(500);
}
let running = false;
async function ensureRunning() { if (!running) await startBrowser(); }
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
async function operation(op) { await until(async () => !(await stat(files.edits).catch(() => null)), 'the last operation was read'); await writeFile(files.edits + '.tmp', JSON.stringify([op])); await rename(files.edits + '.tmp', files.edits); }
const localFolder = async () => { for (const name of await readdir(profileDir)) { const prefs = JSON.parse(await readFile(join(profileDir, name, 'Preferences'), 'utf8').catch(() => '{}')); if (prefs?.crescent?.profile_id === PROFILE) return name; } return 'Default'; };
async function closeWindows() {
  const seen = (await events('qa-closed-windows')).length;
  await operation({op: 'close-windows', profile: await localFolder()});
  await until(async () => (await events('qa-closed-windows')).length > seen, 'the windows closed');
}
const inArchive = async (text, root = profileDir) => { for (const name of await readdir(join(root, 'Default', 'Sessions')).catch(() => [])) if (name.startsWith('Tabs_') && (await readFile(join(root, 'Default', 'Sessions', name))).includes(text)) return true; return false; };
const reopenArchived = () => inBrowser('chrome.sessions.restore().then(s => s.tab ? (s.tab.url || s.tab.pendingUrl) : null)', {once: true});
// After a new start the entry last closed is another one (the window that was quit): the archived page is picked by its address.
const reopenArchivedPage = url => inBrowser(`chrome.sessions.getRecentlyClosed().then(l => { const tab = l.flatMap(s => s.tab ? [s.tab] : s.window?.tabs ?? []).find(t => t.url === ${JSON.stringify(url)}); return tab ? chrome.sessions.restore(tab.sessionId).then(() => tab.url) : null; })`, {once: true});

async function callIt(folder, name) {  // what a computer is called, as Settings keeps it
  await mkdir(join(folder, SHARE[0]), {recursive: true, mode: 0o700});
  await writeFile(join(folder, ...SHARE), JSON.stringify({open_tabs: true, name}));
}
async function setup() {
  if (WINDOWS) await markDataFolder(binaryA, profileDir, ['--crescent-join-hub-qa', '--crescent-mac-sync-qa']);
  await mkdir(join(profileDir, 'Default'), {recursive: true, mode: 0o700});
  await writeFile(join(profileDir, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Home'}]}}}));
  await mkdir(extension);
  await writeFile(join(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'driver', version: '1', permissions: ['tabs', 'sessions'], background: {service_worker: 'driver.js'}}));
  await writeFile(join(extension, 'driver.js'), 'chrome.runtime.onInstalled.addListener(() => {});');
  await callIt(profileDir, 'Study Mac');
  if (WINDOWS) await setupHubHere();
  else {
    hubPort = await freePort();
    startHub();
    await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub made a pairing code', 20000);
    command([{op: 'node.create', id: PROFILE, type: 'profile', parent: 'root', pos: 'a', meta: {name: 'Work'}}, {op: 'node.create', id: SPACE, type: 'space', parent: PROFILE, pos: 'a', meta: {name: 'Garden'}},
      {op: 'node.create', id: `${PROFILE}_${randomUUID()}`, type: 'pin', parent: SPACE, pos: 'a', content: {url: 'https://example.com/pin', title: 'Pin'}}]);
    hubSay('status');
    hubDevice = await until(() => /device ([A-Za-z0-9_-]{22}), vault/.exec(hubOut)?.[1], 'the Hub said who it is', 20000);
    hubVault = /vault ([A-Za-z0-9_-]+)/.exec(hubOut.slice(hubOut.indexOf('device ' + hubDevice)))[1];
    command([{op: 'collection.put', collection: 'devices', key: hubDevice, value: {name: 'Kitchen Mac', platform: 'macos'}}]);
  }
  await startBrowser();
  const can = await until(async () => Object.keys((await vault()).settings).find(k => k.startsWith('closetab.can.')), 'A said that it can archive a tab when asked', 60000).catch(() => null);
  if (binaryA === binary) record('setup', 'A joined, and said that it can archive a tab when asked', !!can);
}

// Windows: the Hub, the member that asks (`hubDevice`: who the requests are from), and a code for A.
async function setupHubHere() {
  pc = new WindowsHub({binary, dir});
  await pc.start();
  hubPort = pc.hubPort;
  hubDevice = pc.device;
  hubVault = pc.vaultId;
  const own = await until(async () => { const {nodes} = await vault(); const space = nodes.find(n => n.type === 'space' && n.meta?.name === 'Garden'); return space && {profile: space.parent, space: space.id}; }, 'the library of the Hub has its Profile and Space', 90000);
  PROFILE = own.profile;
  SPACE = own.space;
  command([{op: 'node.create', id: `${PROFILE}_${randomUUID()}`, type: 'pin', parent: SPACE, pos: 'a', content: {url: 'https://example.com/pin', title: 'Pin'}},
    {op: 'collection.put', collection: 'devices', key: hubDevice, value: {name: 'Kitchen Mac', platform: 'macos'}}]);
  await vault();
  await pc.codeFor(profileDir);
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
    // (with no window a round of sync applies nothing, and a request could not be carried out: the vault is then read once in two minutes)
    const t = await listed(page());
    await closeWindows();
    await pause(2000);
    const looks = (await events('archive-request')).length, r = ask(t.row);
    if (without) await answered(r.key, 150000).catch(() => null);
    else {
      await until(async () => (await events('archive-request')).slice(looks).some(e => e.step === 'wait'), 'A looked at the request', 150000);
      await pause(8000);
    }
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
    await until(async () => (await looks()) > before, 'A has the request', 150000);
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
  async since() {
    // Asked an hour ago, while A was away; used since.
    const t = await listed(page());
    await inBrowser(`chrome.tabs.update(${t.id}, {active: true})`);
    await openTab(page(), true);
    await pause(usual.used * 1000 + 1500);
    return {...t, ...ask(t.row, {at: Date.now() - HOUR}), answer: 'refused:used'};
  },
  async taken_back() {
    // Archived for one computer and taken back out; then another computer's older request arrives, after a new start of A too.
    const t = await listed(page()), older = requestFor(t.row, {at: Date.now() - 60000}), first = ask(t.row);
    if (await answered(first.key) !== 'done') throw Error('the first request was not carried out');
    del(first.key);
    if (await reopenArchived() !== t.url) throw Error('the page did not come back from the Archive');
    await openTab(page(), true);
    await pause(3000);
    await restart(current);
    await pause(usual.used * 1000 + 1500);
    put(older.key, older.value);
    return {...t, ...older, answer: 'refused:used'};
  },
  async one() { throw Error('played apart'); },
};
async function splitPair() {
  const seen = (await events('qa-split-tabs')).length;
  await operation({op: 'split-tabs', profile: await localFolder()});
  const made = await until(async () => (await events('qa-split-tabs'))[seen], 'the split was made');
  if (!made.split) throw Error('no split was made');
}

// (a rule that stands behind another is taken out with it: an older request is also one the holder cannot know of whether the tab was used since)
const outOf = {age: 'age,since', handled: 'handled,since', taken_back: 'since'};
let current;
async function keep(name) {
  for (const without of ['', name]) {
    const label = without ? `without the rule` : 'as built';
    current = {without: without && (outOf[name] ?? name), used: name === 'used' ? 600 : usual.used};
    await restart(current);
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
        await stopHub(); await startHub(); await pause(15000);
        if (!without) record(name, 'as built: and it stays open once A reaches the Hub again', await isOpen(t.url));
      }
      del(t.key);
    } catch (error) { record(name, `${label}: looked at`, false, String(error.message).slice(0, 200)); if (t.offline) { await stopHub().catch(() => {}); await startHub(); } }
  }
}

// Until the function returned is called, `file` cannot be written: by its flag on a Mac; on Windows another program holds it, letting it be read and nothing else, so no file takes its place.
async function takeNothing(file) {
  if (!WINDOWS) {
    execFileSync('/usr/bin/chflags', ['uchg', file]);
    return () => execFileSync('/usr/bin/chflags', ['nouchg', file]);
  }
  const holder = spawn('powershell', ['-NoProfile', '-NonInteractive', '-Command',
    "$f = [IO.File]::Open($env:QA_HELD, 'Open', 'Read', 'Read'); [Console]::Out.WriteLine('held'); [Console]::In.ReadLine() | Out-Null; $f.Close()"], {env: {...process.env, QA_HELD: file}, stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true});
  await new Promise((done, fail) => { holder.stdout.on('data', data => { if (String(data).includes('held')) done(); }); holder.once('exit', () => fail(Error('could not hold ' + file))); });
  return async () => { const gone = new Promise(done => holder.once('exit', done)); holder.stdin.end('\n'); await gone; };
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
    // Windows: a running browser keeps its session files closed to every other program (command_storage_backend.cc), so they are read with A quit, and what follows is then from the Archive after a new start.
    if (WINDOWS) await stopBrowser();
    record('plain', 'it is in the Archive of that computer, with who asked', await until(async () => await inArchive(t.url) && await inArchive('crescent.archived_from.v1') && await inArchive('Kitchen Mac'), 'the Archive has it', 20000).catch(() => false));
    if (WINDOWS) await startBrowser();
    // Taken out of the Archive, it stays: now, and after a new start.
    record('plain', 'it comes back from the Archive', await (WINDOWS ? reopenArchivedPage(t.url) : reopenArchived()) === t.url);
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
    record('lose_more', 'a page with a download under way is kept', await answered(b.key) === 'refused:busy' && await isOpen(gets.url), (await vault()).settings[b.key]?.answer);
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
  async draft() {
    // Typed text survives a quit with the page; whether it would survive the Archive too is not certain.
    await restart();
    const typed = await listed(page('form')), empty = await listed(page('form'));
    await inBrowser(`chrome.tabs.update(${typed.id}, {active: true})`);
    const id = await pageSession(typed.url);
    await driver.send('Runtime.evaluate', {expression: 'document.getElementById("i").focus()'}, id);
    for (const c of 'words') { await driver.send('Input.dispatchKeyEvent', {type: 'keyDown', text: c, key: c, unmodifiedText: c}, id); await driver.send('Input.dispatchKeyEvent', {type: 'keyUp', key: c}, id); }
    await openTab(page(), true);
    await pause(3000);
    await restart();
    await pause(usual.used * 1000 + 1500);
    const a = ask(typed.row), b = ask(empty.row);
    record('draft', 'a tab that came back with typed text is kept', await answered(a.key) === 'refused:unsaved' && await isOpen(typed.url), (await vault()).settings[a.key]?.answer);
    record('draft', 'the same page with nothing typed is archived', await answered(b.key) === 'done' && !(await isOpen(empty.url)), (await vault()).settings[b.key]?.answer);
    del(a.key);
    // The page loaded again, its text with it.
    await inBrowser(`chrome.tabs.query({url: ${JSON.stringify(typed.url)}}).then(l => chrome.tabs.update(l[0].id, {active: true}))`);
    await pause(2500);
    const back = (await driver.send('Runtime.evaluate', {expression: 'document.getElementById("i").value', returnByValue: true}, await pageSession(typed.url))).result.value;
    await openTab(page(), true);
    await pause(usual.used * 1000 + 1500);
    const c = ask(typed.row);
    record('draft', 'and is kept when the page has loaded again with its text', await answered(c.key) === 'refused:unsaved' && await isOpen(typed.url), `the page has “${back}”`);
    del(b.key); del(c.key);
  },
  async pdf() {
    await restart();
    const seen = await listed(page('pdf')), pressed = await listed(page('pdf'));
    for (const t of [seen, pressed]) { await inBrowser(`chrome.tabs.update(${t.id}, {active: true})`); await pause(3500); }
    const id = await pageSession(pressed.url);
    for (const type of ['mousePressed', 'mouseReleased']) await driver.send('Input.dispatchMouseEvent', {type, x: 400, y: 300, button: 'left', clickCount: 1}, id);
    for (const c of 'abc') { await driver.send('Input.dispatchKeyEvent', {type: 'keyDown', text: c, key: c, unmodifiedText: c}, id); await driver.send('Input.dispatchKeyEvent', {type: 'keyUp', key: c}, id); }
    await openTab(page(), true);
    await pause(usual.used * 1000 + 1500);
    const a = ask(seen.row), b = ask(pressed.row);
    record('pdf', 'a PDF that was only looked at is archived', await answered(a.key) === 'done' && !(await isOpen(seen.url)), (await vault()).settings[a.key]?.answer);
    record('pdf', 'one that may have been filled in is kept', await answered(b.key) === 'refused:unsaved' && await isOpen(pressed.url), (await vault()).settings[b.key]?.answer);
    del(a.key); del(b.key);
  },
  async front() {
    // A page in front of nobody: later than one in the background; the short time with the screen locked; never in a full-screen window.
    for (const screen of ['on', 'locked', 'full']) {
      await restart({used: 3, front: 25, screen: screen === 'full' ? 'on' : screen});
      const t = await listed(page());
      await inBrowser(`chrome.tabs.update(${t.id}, {active: true})`);
      if (screen === 'full') {
        const target = (await driver.send('Target.getTargets')).targetInfos.find(x => x.type === 'page' && x.url === t.url), {windowId} = await driver.send('Browser.getWindowForTarget', {targetId: target.targetId});
        await driver.send('Browser.setWindowBounds', {windowId, bounds: {windowState: 'fullscreen'}});
      }
      await pause(5000);
      const early = ask(t.row), first = await answered(early.key);
      del(early.key);
      if (screen === 'locked') { record('front', 'screen locked: archived after the short time', first === 'done' && !(await isOpen(t.url)), first); continue; }
      await pause(24000);
      const late = ask(t.row), second = await answered(late.key);
      del(late.key);
      if (screen === 'on') record('front', 'screen on: kept at first, archived after the longer time', first === 'refused:used' && second === 'done', `${first}, ${second}`);
      else record('front', 'full screen: kept, however long nobody touched it', first === 'refused:used' && second === 'refused:used' && await isOpen(t.url), `${first}, ${second}`);
    }
  },
  async disk() {
    // Local State cannot be written: nothing is closed, it is tried again after a minute and not all the time, and it works once it can be.
    await restart();
    const t = await listed(page()), file = join(profileDir, 'Local State'), tries = async () => (await events('archive-close')).length;
    await pause(12000);
    const before = await tries();
    const letGo = await takeNothing(file);
    let r, early, later;
    try {
      r = ask(t.row);
      await until(async () => (await tries()) > before, 'a write was tried');
      await pause(45000);
      early = (await tries()) - before;
      record('disk', 'nothing is closed while the disk takes nothing', await isOpen(t.url) && await unanswered(r.key));
      record('disk', 'and it is not tried all the time', early === 1, `${early} in 45 s`);
      await until(async () => (await tries()) - before > 1, 'it was tried again', 60000).catch(() => {});
      later = (await tries()) - before;
      record('disk', 'but again after a minute', later === 2, `${later} tries`);
    } finally { await letGo(); }
    record('disk', 'carried out once the disk takes it', await answered(r.key, 180000) === 'done' && !(await isOpen(t.url)));
    del(r.key);
  },
  async waiting() {
    // A request that waits for a window is not looked at all the time.
    await restart();
    const t = await listed(page());
    await closeWindows();
    await pause(2000);
    const r = ask(t.row), looks = async () => (await events('archive-request')).length;
    await until(async () => (await events('archive-request')).at(-1)?.step === 'wait', 'A looked at the request', 150000);
    await pause(3000);
    // (each round of sync brings a look, one that searches no tab; nothing else does)
    const rounds = async () => (await events('pull')).length, before = await looks(), roundsBefore = await rounds();
    await pause(30000);
    const more = (await looks()) - before, synced = (await rounds()) - roundsBefore;
    record('waiting', 'no look but with a round of sync, in half a minute', more <= synced + 1, `${more} looks, ${synced} rounds`);
    await operation({op: 'open-window', profile: await localFolder()});
    const t0 = Date.now();
    record('waiting', 'and at once when the window is there', await answered(r.key) === 'done', `${((Date.now() - t0) / 1000).toFixed(1)} s`);
    del(r.key);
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
  async crashed() {
    // Asked while the computer was down after a crash. Its tabs come back by themselves (also a while after its window): the tab is archived then, and never called closed before.
    for (const again of [1, 3]) {  // (after three stops that came soon the browser waits before it brings them back)
      await restart();
      const t = await listed(page());
      for (let n = 0; n < again; n++) {
        await stopBrowser('kill');
        if (n + 1 < again) { await startBrowser(); await pause(1500); }
      }
      const r = ask(t.row);
      await startBrowser();
      const said = await answered(r.key, again === 1 ? 60000 : 100000).catch(() => null), open = await isOpen(t.url);
      record('crashed', `${again === 1 ? 'after one crash' : 'after three'}: it is never called closed already`, (said === 'done' && !open) || (said === null && await unanswered(r.key)), `${said}, open ${open}`);
      del(r.key);
      await pause(1000);
    }
  },
  async bound() {
    // A tab that has its id from another computer (it was a pin made there). Right after a start the ids are not read yet: it must not be called gone.
    await restart();
    const id = randomUUID(), url = page();
    command([{op: 'node.create', id, type: 'pin', parent: SPACE, pos: 'c', content: {url, title: 'From elsewhere'}}]);
    const tab = await until(async () => (await tabs()).find(t => t.url === url), 'the pin is here', 60000);
    await inBrowser(`chrome.tabs.update(${tab.id}, {pinned: false})`);
    const row = await until(() => rowOf(url), 'it is an open tab in the vault', 60000);
    record('bound', '(it keeps the id it has from elsewhere)', row.id === id, row.id.slice(0, 8));
    await openTab(page(), true);
    await pause(usual.used * 1000 + 1500);
    for (const n of [1, 2]) {
      await stopBrowser();
      const r = ask(row, n === 1 ? {url_hash: sha('https://example.com/another')} : {});
      await startBrowser();
      const said = await answered(r.key, 90000).catch(() => null);
      if (n === 1) record('bound', 'found by its id right after a start', said === 'refused:moved' && await isOpen(url), said);
      else record('bound', 'and archived', said === 'done' && !(await isOpen(url)), said);
      del(r.key);
      await pause(1000);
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
  async clock() {
    // With the rule's real ten minutes: a use just before the request may have been after it, by the other computer's clock.
    await restart({clock: null});
    const t = await listed(page());
    await inBrowser(`chrome.tabs.update(${t.id}, {active: true})`);
    await openTab(page(), true);
    await pause(usual.used * 1000 + 1500);
    const a = ask(t.row);
    record('clock', 'a tab used a moment before it was asked for is kept', await answered(a.key) === 'refused:used' && await isOpen(t.url));
    del(a.key);
    await pause(65000);
    const b = ask(t.row, {at: Date.now() + 9 * 60000});
    const said = await answered(b.key);
    record('clock', 'one used more than ten minutes before it is archived (by a clock nine minutes ahead)', said === 'done' && !(await isOpen(t.url)), said);
    del(b.key);
    const u = await listed(page()), c = ask(u.row, {at: Date.now() + 15 * 60000});
    record('clock', 'a request from further ahead than two clocks can be is refused', await answered(c.key) === 'refused:used' && await isOpen(u.url));
    del(c.key);
  },
  async files() {
    // What stays on the disk, and for how long.
    const file = join(profileDir, 'Local State'), read = async (at = file) => JSON.parse(await readFile(at, 'utf8')).crescent ?? {};
    await restart({idle: 0});
    await openTab(page(), true);
    await pause(25000);
    const quit = Date.now();
    await stopBrowser();
    const last = Math.max(...Object.values((await read()).tab_use.last).map(Number));
    record('files', 'the last minute of use is written at a quit', quit - last < 9000, `${((quit - last) / 1000).toFixed(1)} s before it`);
    const state = JSON.parse(await readFile(file, 'utf8')), one = days => ({began: 0, sent: true, request: {...requestFor({id: 'profile_tab', held: {device: 'AAAAAAAAAAAAAAAAAAGone'}, content: {url: 'https://example.com/secret'}}).value, at: Date.now() - days * DAY}});
    const asked = days => ({...one(days), title: `Title of day ${days}`, url: 'https://example.com/secret', name: 'Old Mac', folder: 'Profile 9', space: 's', undone: false});
    state.crescent.archive_requests = {...state.crescent.archive_requests, 'library-left': JSON.stringify({v: 1, handled: [one(9), one(1)], asked: [asked(9), asked(1)], broken: {}, missing: {}}), 'library-old': JSON.stringify({v: 1, handled: [], asked: [asked(9)], broken: {}, missing: {}})};
    state.crescent.tab_use.last['an-old-tab'] = String(Date.now() - 9 * DAY);
    await writeFile(file, JSON.stringify(state));
    await startBrowser();
    await pause(8000);
    await stopBrowser();
    const now = await read(), text = JSON.stringify(now.archive_requests ?? {});
    record('files', 'another library: what is past its time goes, the rest stays', !text.includes('Title of day 9') && text.includes('Title of day 1') && !('library-old' in now.archive_requests));
    record('files', 'kept by the id of the library', Object.keys(now.archive_requests).every(k => k === hubVault || k === 'library-left'), Object.keys(now.archive_requests).join(' '));
    // Damaged, while this computer shares no tabs: it recovers all the same.
    const spoilt = JSON.parse(await readFile(file, 'utf8')), share = JSON.parse(await readFile(join(profileDir, ...SHARE), 'utf8'));
    spoilt.crescent.archive_requests = {[hubVault]: 'x'};
    await writeFile(file, JSON.stringify(spoilt));
    await writeFile(join(profileDir, ...SHARE), JSON.stringify({...share, open_tabs: false}));
    await startBrowser();
    await pause(20000);
    await stopBrowser();
    const recovered = (await read()).archive_requests?.[hubVault];
    record('files', 'a damaged memory recovers while no tabs are shared', recovered !== 'x' && recovered !== 'damaged', String(recovered).slice(0, 40));
    await writeFile(join(profileDir, ...SHARE), JSON.stringify(share));
    record('files', 'an old time goes from the disk too', !('an-old-tab' in now.tab_use.last) && Object.keys(now.tab_use.last).length > 0);
    // A browser that has no library notes no times.
    const alone = join(dir, 'alone');
    await mkdir(join(alone, 'Default'), {recursive: true, mode: 0o700});
    await writeFile(join(alone, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}}}));
    await callIt(alone, 'Attic');
    const third = launchTestBrowser(binaryA, alone, extension, 'Default', forThisSystem(['--headless=new', '--crescent-archive-elsewhere-qa-idle-seconds=0', '--crescent-archive-elsewhere-qa-screen=on', '--disable-features=MacAppCodeSignClone,DisableLoadExtensionCommandLineSwitch']));
    const address = await until(async () => { const text = await readFile(join(alone, 'DevToolsActivePort'), 'utf8').catch(() => ''); return text.includes('\n') && text.trim().split('\n'); }, 'the third browser is there', 60000);
    const cdp = await until(() => connectCDP(`ws://127.0.0.1:${address[0]}${address[1]}`).catch(() => null), 'it answers');
    await pause(15000);
    cdp.send('Browser.close').catch(() => {});
    await Promise.race([third.exited, pause(30000)]);
    try { cdp.close(); } catch {}
    await third.stop();
    record('files', 'a computer with no library keeps no times', !('tab_use' in await read(join(alone, 'Local State'))), Object.keys(await read(join(alone, 'Local State'))).filter(k => /archive|tab_use/.test(k)).join(' '));
    await startBrowser();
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
    const kept = async () => Object.entries(JSON.parse(await readFile(join(profileDir, 'Local State'), 'utf8')).crescent).filter(([k, v]) => /archive|tab_use/.test(k) && JSON.stringify(v) !== '{}').map(([k]) => k);
    const whole = JSON.parse(await readFile(join(profileDir, 'Local State'), 'utf8')).crescent;
    record('off', 'no request, title or time is kept on the disk', !(await kept()).some(k => k !== 'archive_can_said'), JSON.stringify([whole.archive_requests, whole.tab_use]).slice(0, 150));
    record('off', 'nor, a round later, that it once could', !!await until(async () => !(await kept()).length, 'all is gone', 90000).catch(() => false), (await kept()).join(' '));
    del(r.key);
    await restart();
    record('off', 'switched on again, it says that it can', !!await until(async () => Object.keys((await vault()).settings).some(k => k.startsWith('closetab.can.')), 'the record is back', 30000).catch(() => false));
  },
};

// ---- computer B, which asks: a browser in a window ----
// (Windows: A's processes are found by its folder on their command lines, so B's must not have it there: not as the start of its own folder's name, and not in a switch's value, which names nothing there)
const profileB = join(dir, WINDOWS ? 'asker' : 'profileB');
let B;
async function startB() {
  const scheme = flag('--scheme') ?? 'light';
  if (!B) {
    B = new AskingWindow({binary, profile: profileB, other: 'Study Mac', cua: flag('--cua'), pictures, scheme,
      args: [`--crescent-config-dir=${join(dir, 'configB')}`, '--crescent-join-hub-qa', WINDOWS ? '--crescent-join-hub-qa-pair' : '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + join(dir, 'traceB.jsonl'), '--crescent-archive-elsewhere-qa-used-seconds=2', '--crescent-archive-elsewhere-qa-clock-seconds=0']});
    if (WINDOWS) await markDataFolder(binary, profileB, ['--crescent-join-hub-qa', '--crescent-mac-sync-qa']);  // (B's code and trace then have their places inside its folder)
    await mkdir(join(profileB, 'Default'), {recursive: true, mode: 0o700});
    await writeFile(join(profileB, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, theme: {id: 'afterglow', defaults_version: 2, options: {afterglow: {custom1: '#CDDA7F', custom2: '#82A2DC', scheme}}},
      workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Home'}]}}}));
    await writeFile(join(profileB, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false}}));
    await callIt(profileB, 'Kitchen Mac');
    if (WINDOWS) await pc.codeFor(profileB);
    else {
      const old = await readFile(files.code, 'utf8');
      hubSay('pair');
      await until(async () => (await readFile(files.code, 'utf8').catch(() => old)) !== old, 'the Hub made another pairing code', 20000);
    }
  }
  await B.start(`${origin}/called/Start`);
}
const requests = async () => Object.entries((await vault()).settings).filter(([k]) => /^closetab\.[0-9a-f]{32}$/.test(k));
const called = title => `${origin}/called/${encodeURIComponent(title)}`;

async function askFromMenu(title) {  // (a menu goes when another program comes to the front: again then)
  for (let attempt = 0; ; attempt++) {
    try { await B.menuOf(title); await B.choose('Archive on Study Mac…', 'Archive'); return; } catch (error) { if (attempt === 3) throw error; await pause(1500); }
  }
}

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
    record('look', 'no “×” at rest', !(await B.seen('Archive “Tomato soup” on Study Mac')));
    record('look', WINDOWS ? 'the “×” is there with the keyboard on the row (Windows: the pointer is not moved)' : 'the “×” is there under the pointer', !!await B.hover('Tomato soup'));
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
    record('away', 'the row says that it is being archived', !!await B.waitFor('Archiving on Study Mac…', 10000).catch(() => false));
    record('away', 'and after a while that it waits', !!await B.waitFor(waiting, 50000).catch(() => false));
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
    await B.waitFor('Archiving on Study Mac…', 10000);
    await B.stop(); await startB();  // B may be quit meanwhile
    await B.open();
    record('away', 'B still says so after a new start', !!await B.waitFor(waiting, 60000).catch(() => false));
    await startBrowser();
    record('away', 'asked while A was away: archived once it is back', !!await until(async () => !(await isOpen(called('Train times'))), 'it closed', 60000).catch(() => false));
    record('away', 'and B has it in its Archive', !!await until(async () => (await B.listedInArchive()).some(r => r.url === called('Train times')), 'the Archive of B has it', 60000).catch(() => false));
  },
  async kept() {
    await ensureRunning();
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
  async menu() {
    await ensureRunning();
    // The same without the pointer resting on the row: from its menu. Two pages archived one right after the other are one notice.
    for (const title of ['Bread', 'Butter', 'Seeds to buy']) await listed(called(title));
    await B.waitFor('Seeds to buy, on Study Mac', 60000);
    const items = await B.menuOf('Bread');
    record('menu', 'the row\'s menu has Archive on Study Mac…', items.includes('Archive on Study Mac…'), items.join(', '));
    await B.screen('6-menu');
    await B.choose('Archive on Study Mac…', 'Archive');
    await B.menuOf('Butter');
    await B.choose('Archive on Study Mac…', 'Archive');
    record('menu', 'both are archived', !!await until(async () => !(await isOpen(called('Bread'))) && !(await isOpen(called('Butter'))), 'they closed', 40000).catch(() => false));
  },
  async lost_row() {
    await ensureRunning();
    if (!(await isOpen(called('Seeds to buy')))) await listed(called('Seeds to buy'));
    await B.waitFor('Seeds to buy, on Study Mac', 60000);
    // A is away, the request waits, and A's rows go (as when it closed the tab before it slept).
    await stopBrowser();
    await B.menuOf('Seeds to buy');  // (it may be past the end of what the list shows)
    await B.choose('Archive on Study Mac…', 'Archive');
    await B.waitFor('Archiving on Study Mac…', 10000);
    const seeds = (await rowOf(called('Seeds to buy'))).id;  // (the pages before it may wait for their answers still)
    const [key, {holder}] = await until(async () => (await requests()).find(([, r]) => r.tab === seeds), 'the request is in the vault', 20000);
    command([{op: 'tab.forget', device: holder}]);
    await pause(60000);
    record('lost_row', 'the row may come back: a minute later the request still stands', (await requests()).some(([k]) => k === key));
    record('lost_row', 'the request is taken back', !!await until(async () => (await requests()).length === 0, 'no request is left', 420000).catch(() => false));
    const said = await B.waitFor('no longer listed on Study Mac', 8000).then(e => e.label ?? e.title, () => '');
    record('lost_row', 'and B says that it is no longer listed', !!said, said);
    await startBrowser();
    await pause(9000);
    record('lost_row', 'A keeps the tab', await isOpen(called('Seeds to buy')));
  },
  async notices() {
    // Answers that come one after the other, while the notice before is there, as it goes, and after: each is told.
    await ensureRunning();
    const titles = ['Oats', 'Barley', 'Rye', 'Wheat', 'Millet', 'Maize'];
    for (const title of titles) await listed(called(title));
    await B.waitFor('Maize, on Study Mac', 60000);
    await stopBrowser();
    for (const title of titles) await askFromMenu(title);
    const waiting = await until(async () => { const r = await requests(); return r.length === titles.length ? r : null; }, 'the requests are in the vault', 20000);
    await pause(8500);  // (longer than notices are put together)
    const spaces = (process.env.SPACES ?? '3000,3300,3600,4000,5000').split(',').map(Number);
    let told = 0, missed = 0;
    for (const [key, value] of waiting) {
      const t0 = Date.now(), seen = [];
      put(key, {...value, answer: 'refused:gone', answered_at: Date.now()});
      told++;
      const until_ = t0 + (spaces[told - 1] ?? 5000);
      while (Date.now() < until_) {
        const all = (await B.elements('Study Mac')).map(e => e.label ?? e.title ?? '').filter(x => x.includes('no longer listed'));
        const now = [...new Set(all)].join(' | ');
        if (now !== seen.at(-1)?.[1]) { seen.push([Date.now() - t0, now]); if (process.env.SHOTS) B.picture(`n-${told}-${Date.now() - t0}`).catch(() => {}); }
        await pause(50);
      }
      // (one that comes after its time here is told with the next: the last notice counts them all)
      const heard = seen.some(([, now]) => now.includes(told === 1 ? 'is no longer listed' : `${told} pages no longer listed`));
      if (heard) missed = 0; else missed++;
      if (told < waiting.length) log(`answer ${told}`, heard ? 'told' : 'not yet', JSON.stringify(seen.map(([ms]) => ms)));
      else record('notices', 'every answer is told, each page once', heard && missed === 0, JSON.stringify(seen.at(-1)));
    }
    await startBrowser();
  },
  async quits() {
    // B quit at the worst moments. What its own file says then is written here by hand: that its request had not left, and that it was taken back.
    await ensureRunning();
    const page = 'Garden plan', file = join(profileB, 'Local State');
    await B.waitFor(`${page}, on Study Mac`, 60000);
    const tab = (await rowOf(called(page))).id, mine = async () => (await requests()).filter(([, r]) => r.tab === tab).map(([key]) => key);  // (other pages may wait for their answers still)
    await stopBrowser();
    const askAndQuit = async change => {
      await askFromMenu(page);
      const key = await until(async () => (await mine())[0], 'the request is in the vault', 20000);
      await pause(3000);
      await B.stop();
      const state = JSON.parse(await readFile(file, 'utf8'));
      let changed = 0;
      for (const [library, text] of Object.entries(state.crescent.archive_requests)) {
        const memory = JSON.parse(text);
        for (const one of memory.asked) if (one.title === page && !one.undone) { Object.assign(one, change); changed++; }  // (one that was taken back before is remembered too)
        state.crescent.archive_requests[library] = JSON.stringify(memory);
      }
      if (changed !== 1) throw Error(changed + ' requests in the file of B');
      await writeFile(file, JSON.stringify(state));
      return key;
    };
    const first = await askAndQuit({sent: false});
    del(first);  // another computer takes it back
    await until(async () => (await mine()).length === 0, 'it was taken back');
    await startB();
    let came = false;
    for (let i = 0; i < 30; i++) { await pause(1000); came = came || (await mine()).length > 0; }
    record('quits', 'a request that was taken back elsewhere is not sent again', !came);
    for (const key of await mine()) del(key);  // (without the rule: there it is again)
    await pause(4000);
    await B.open();
    await askAndQuit({undone: true});
    record('quits', '(the deletion had not left)', (await mine()).length === 1);
    await startB();
    record('quits', 'an Undo made right before a quit is carried out after it', !!await until(async () => (await mine()).length === 0, 'the request is gone', 60000).catch(() => false));
    await startBrowser();
    await pause(9000);
    record('quits', 'A, back online, keeps the tab', await isOpen(called(page)));
    await B.open();
  },
  async place() {
    await ensureRunning();
    // A long list keeps its place when something in it changes.
    for (let n = 1; n <= 12; n++) await openTab(called(`Entry ${n}`));
    await until(() => rowOf(called('Entry 12')), 'the tabs are in the vault', 60000);
    await B.waitFor('Entry 1, on Study Mac', 60000);
    const at = async () => (await B.elements('Entry 9, on Study Mac')).find(e => /Entry 9, on/.test(e.label ?? ''))?.frame.y, top = await at();
    // (the pointer has to be on a row that can be seen)
    const first = (await B.elements(', on Study Mac')).filter(e => /, on Study Mac/.test(e.label ?? '') && e.frame).sort((a, b) => a.frame.y - b.frame.y)[0];
    await B.scrollList(first.label.split(', on Study Mac')[0], 6);
    const before = await at();
    await openTab(called('One more'));
    await until(async () => (await B.elements('tabs, expanded')).some(e => /, 1[5-9] tabs/.test(e.label ?? '')), 'B has the change', 60000).catch(() => {});
    await pause(1500);
    const after = await at();
    record('place', 'the list stays where it was scrolled to', before !== undefined && before !== top && Math.abs(before - after) <= 2, `${top}, scrolled to ${before}, then ${after}`);
  },
  async taken() {
    // B has the tabs now, and the Hub's computer asks for three of them at once.
    const mine = ['Rice', 'Beans', 'Salt'];
    for (const title of mine) await B.openTab(called(title));
    const rows = [];
    for (const title of mine) rows.push(await until(() => rowOf(called(title)), 'B told of its tabs', 60000));
    await pause(3000);
    const asked = rows.map(row => ask(row));
    const said = []; for (const r of asked) said.push(await answered(r.key));
    record('taken', 'all three are archived', said.every(a => a === 'done'), String(said));
    record('taken', 'one notice says so', !!await B.waitFor('Archived from Kitchen Mac: 3 pages', 6000).catch(() => false));
    await B.screen('7-taken');
    for (const r of asked) del(r.key);
    await B.archive();
    // (what the entries say is in the picture; the driver reads their names only)
    record('taken', 'they are in the Archive here', (await Promise.all(mine.map(title => B.waitFor('Restore: ' + title, 10000).then(() => true, () => false)))).every(Boolean));
    const withWho = async () => record('taken', 'with who asked', !!await until(() => inArchive('Kitchen Mac', profileB), 'it is on the disk', 20000).catch(() => false));
    if (!WINDOWS) await withWho();  // (Windows: at the end, with B quit: its session files are closed to others while it runs)
    const elsewhere = await B.listedInArchive();
    record('taken', 'and each page archived elsewhere with where it was', elsewhere.length > 0 && elsewhere.every(r => r.archivedOn === 'Study Mac'), `${elsewhere.length} entries`);
    await pause(800);
    await B.picture('8-archive');
    if (WINDOWS) { await B.stop(); await withWho(); await startB(); }
  },
  async removed() {
    // The computer with the tab is removed from the library while a request waits for it (last: it does not come back here).
    await ensureRunning();
    await listed(called('Old lamp'));
    await B.stop(); await startB();
    await B.open();
    await B.waitFor('Old lamp, on Study Mac', 60000);
    await stopBrowser();
    await askFromMenu('Old lamp');
    const row = await rowOf(called('Old lamp')), [key] = await until(async () => (await requests()).find(([, r]) => r.tab === row.id), 'the request is in the vault', 20000);
    await revoke(row.held.device);
    await pause(5000);
    record('removed', '(its rows are still in the vault)', !!(await rowOf(called('Old lamp'))));
    record('removed', 'the request for it is taken back within minutes', !!await until(async () => !(await requests()).some(([k]) => k === key), 'it is gone', 480000).catch(() => false));
    record('removed', 'and B says so', !!await B.waitFor('is no longer listed on Study Mac', 8000).catch(() => false));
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
  // (those that kill the browser last: a Profile that was killed with tabs in it may not get them back at the next start, which is another matter)
  const {killed, crashed, lose_more, ...others} = scenarios;
  if (!pictures) for (const [name, run] of [...Object.entries(others), ...Object.keys(keeps).filter(k => k !== 'one').map(k => [k, () => keep(k)]), ['killed', killed], ['crashed', crashed], ['lose_more', lose_more]]) {
    if (only && !only.includes(name)) continue;
    log('== scenario', name);
    try { await run(); } catch (error) { record(name, 'ran to its end', false, String(error.message ?? error).slice(0, 200)); }
  }
} catch (error) {
  console.log('STOPPED: ' + (error.stack ?? error));
  if (!WINDOWS) console.log('Hub said: ' + hubOut.slice(-2000));
  results.push({scenario: 'setup', what: 'ran', ok: false, more: String(error.message ?? error)});
} finally {
  const failed = results.filter(r => !r.ok);
  console.log(`\n${results.length - failed.length} of ${results.length} checks passed; data in ${dir}`);
  if (outFile) await writeFile(outFile, JSON.stringify(results, null, 1));
  try { await browser?.stop(); } catch {}
  try { await B?.stop(); } catch {}
  site.close();
  if (WINDOWS) await pc?.quit().catch(() => {});
  else try { hubSay('quit'); await pause(500); hub?.kill('SIGTERM'); } catch {}
  process.exit(failed.length ? 1 : 0);
}
