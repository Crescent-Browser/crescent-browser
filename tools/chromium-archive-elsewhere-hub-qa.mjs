// Copyright 2026 Crescent Authors. MIT License.
// macOS and Windows. A tab archived from another computer (SPEC 6.14) where one of the two HOSTS the Hub: two real browsers, each a "computer", and a fixture accounts service on loopback; throwaway data only, everything
// synthetic. First the joined computer asks the Hub computer, then the Hub computer asks the joined one. The one that asks is in a window and is driven through its real row and question
// (chromium-archive-elsewhere-window.mjs: it moves the pointer, run it alone); the one that has the tab runs headless. The dev Hub's test, with every rule, is chromium-archive-elsewhere-qa.mjs.
// Usage: node tools/chromium-archive-elsewhere-hub-qa.mjs <browser binary> [--cua <cua-driver>] [--pictures <folder>]
// Windows: a build that is not official. Each data folder is first started empty, so that the browser marks it as a test run's (sync_qa_folder.h): only then does its Hub listen on 127.0.0.1 alone, and a test
// run's traces go to "Crescent Sync QA" inside the data folder, whatever a switch names. TEMP is where the data folders are made. The second computer does not sign in there: a PC is not linked through the
// account (cloud_account_policy.h: MayLinkThroughAccount), and a code that names only this computer (the test Hub's, on 127.0.0.1) is followed by the manual QA enrollment alone (--crescent-join-hub-qa), so
// the second one joins with that, by a code of the Hub's. The Hub is set up through Welcome with the account as on a Mac.
import {spawn} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
import {mkdtemp, mkdir, readFile, readdir, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {AskingWindow} from './chromium-archive-elsewhere-window.mjs';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
import {inRun, markDataFolder, oneFeatureList, WindowsHub, WINDOWS_OFFLINE} from './windows-archive-elsewhere-hub.mjs';
import {killTree, leftOver} from './windows-qa-processes.mjs';

const WINDOWS = process.platform === 'win32';
if ((process.platform !== 'darwin' && !WINDOWS) || !process.argv[2]) throw Error('Run on macOS or Windows with a browser binary.');
// What the two roles write of what they do (Windows: inside the marked data folder).
const TRACES = {'phone-sync.jsonl': 'hub-trace.jsonl', 'mac-sync.jsonl': 'client-trace.jsonl'};
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const account = {email: 'archive@example.invalid', token: 'sessionTokenArchiveQa1234567890', id: 'acct-archive', name: 'Archive'};
const sha = text => createHash('sha256').update(text).digest('hex');
const results = [];
const record = (what, ok, more = '') => { results.push(!!ok); console.log(`${new Date().toISOString().slice(11, 19)} ${ok ? 'OK  ' : 'FAIL'} ${what}${more ? ' (' + more + ')' : ''}`); };
async function until(read, why, ms = 90000) {
  const deadline = Date.now() + ms;
  for (;;) { const value = await Promise.resolve().then(read).catch(() => undefined); if (value) return value; if (Date.now() > deadline) throw Error('Timed out: ' + why); await pause(250); }
}

// ---- the accounts service: one Hub, whose computer answers the pairing of the other ----
const row = {owner: null, relationship: randomUUID(), ready: false, initialized: false}, links = new Map();
const server = createServer(async (req, res) => {
  const json = (body, status = 200) => { res.writeHead(status, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'}); res.end(JSON.stringify(body)); };
  const path = new URL(req.url, 'http://x').pathname, chunks = [];
  for await (const chunk of req) chunks.push(chunk);
  if (path.startsWith('/called/')) { res.writeHead(200, {'Content-Type': 'text/html'}); return res.end(`<!doctype html><title>${decodeURIComponent(path.slice(8))}</title><p>synthetic</p>`); }
  const body = chunks.length ? JSON.parse(Buffer.concat(chunks)) : {}, who = sha(req.headers['crescent-installation'] ?? '');
  if (path === '/api/config') return json({providers: [], nativeOAuthLoopback: false});
  if (path === '/api/auth/sign-in/email') return json({token: account.token, user: {id: account.id, email: account.email, emailVerified: true, name: account.name}});
  if (path === '/api/auth/get-session') return json({session: {id: 'qa'}, user: {id: account.id, name: account.name, email: account.email, emailVerified: true}});
  if (path === '/api/hub-setup') {
    if (body.action === 'claim') row.owner ??= who;
    if (body.action === 'ready' && row.owner === who) row.ready = true;
    if (body.action === 'initialized' && row.owner === who) row.initialized = row.ready = true;
    return json(row.owner ? {role: row.owner === who ? 'host' : 'client', hosting: 'personal', relationship: row.relationship, ready: row.ready, initialized: row.initialized, canRelease: false, moveSeq: 0, move: null}
      : {role: 'none', initialized: false, ready: false, relationship: null, moveSeq: 0, move: null});
  }
  if (path === '/api/link' && req.method === 'POST') { const id = 'link-' + randomUUID().replace(/-/g, '').slice(0, 20); links.set(id, {name: body.name, platform: body.platform, code: null}); return json({id}, 201); }
  if (path === '/api/link') return json({requests: row.owner !== who ? [] : [...links].filter(([, v]) => !v.code).map(([id, v]) => ({id, name: v.name, platform: v.platform}))});
  const code = /^\/api\/link\/([\w-]+)\/code$/.exec(path), one = /^\/api\/link\/([\w-]+)$/.exec(path);
  if (code && req.method === 'PUT') { links.get(code[1]).code = body.code; return json({}); }
  if (one) { const entry = links.get(one[1]); return entry ? json(entry.code ? {code: entry.code} : {}) : json({}, 404); }
  return json({}, 404);
});
await new Promise(ok => server.listen(0, '127.0.0.1', ok));
const origin = 'http://127.0.0.1:' + server.address().port;
const called = title => `${origin}/called/${encodeURIComponent(title)}`;

// ---- the two computers ----
const dir = await mkdtemp(join(tmpdir(), 'crescent-archive-hub-')), driver = join(dir, 'driver');
await mkdir(driver);
await writeFile(join(driver, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'driver', version: '1', permissions: ['tabs'], background: {service_worker: 'driver.js'}}));
await writeFile(join(driver, 'driver.js'), '');
class Computer {
  constructor(id, name) { Object.assign(this, {id, name, root: join(dir, id), profile: join(dir, id, 'profile')}); }
  trace(name) { return WINDOWS ? inRun(this.profile, TRACES[name]) : join(this.root, name); }
  args() {
    return ['--crescent-config-dir=' + join(this.root, 'config'), ONLY_LOCAL_HOSTS, '--crescent-import-source-root=' + join(this.root, 'sources'), '--crescent-accounts-origin=' + origin, '--crescent-phone-sync-qa=' + this.trace('phone-sync.jsonl'),
      '--crescent-mac-sync-qa=' + this.trace('mac-sync.jsonl'), '--crescent-join-prompt-qa=allow', '--crescent-archive-elsewhere-qa-used-seconds=2', '--crescent-archive-elsewhere-qa-clock-seconds=0', '--crescent-archive-elsewhere-qa-idle-seconds=9999', '--crescent-archive-elsewhere-qa-screen=on',
      // Windows: the Hub's computer makes the code the other one pastes (QA edits; the code is written beside its trace).
      ...(WINDOWS && this.id === 'study' ? ['--crescent-phone-sync-qa-secrets', '--crescent-phone-sync-qa-edits'] : []),
      ...(WINDOWS && this.id === 'kitchen' ? ['--crescent-join-hub-qa', '--crescent-join-hub-qa-pair'] : [])];
  }
  async prepare() {
    // (first, on nothing: a folder that holds anything is not marked)
    if (WINDOWS) await markDataFolder(binary, this.profile, this.id === 'study' ? ['--crescent-phone-sync-qa', '--crescent-mac-sync-qa'] : ['--crescent-join-hub-qa', '--crescent-mac-sync-qa']);
    for (const folder of ['sources', 'downloads', 'profile/Default', 'profile/Crescent Share']) await mkdir(join(this.root, folder), {recursive: true, mode: 0o700});
    await writeFile(join(this.profile, 'Default', 'Preferences'), JSON.stringify({download: {default_directory: join(this.root, 'downloads'), prompt_for_download: false}}));
    await writeFile(join(this.profile, 'Crescent Share', 'share.json'), JSON.stringify({open_tabs: true, name: this.name}));
  }
  async headless(...more) {
    await rm(join(this.profile, 'DevToolsActivePort'), {force: true});
    const all = ['--user-data-dir=' + this.profile, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--headless=new', '--no-default-browser-check', '--use-mock-keychain', '--load-extension=' + driver,
      '--disable-features=SystemNotifications,MacAppCodeSignClone,DisableLoadExtensionCommandLineSwitch', '--disable-background-networking', ...this.args(), ...more];
    // Windows: nothing leaves this computer, nothing makes the firewall ask, and one list of features that are off.
    this.child = spawn(binary, WINDOWS ? oneFeatureList([...all, ...WINDOWS_OFFLINE, '--crescent-safe-browsing-proxy=off']) : all, {stdio: 'ignore'});
    const [port, path] = (await until(() => readFile(join(this.profile, 'DevToolsActivePort'), 'utf8'), this.name + ': the debugging port')).trim().split('\n');
    this.cdp = await connectCDP('ws://127.0.0.1:' + port + path);
  }
  async attach(find) {
    const target = await until(async () => (await this.cdp.send('Target.getTargets')).targetInfos.find(find), this.name + ': the page to drive', 60000);
    this.session = (await this.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
  }
  async page(expression) {
    const r = await this.cdp.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture: true}, this.session);
    if (r.exceptionDetails) throw Error(r.exceptionDetails.exception?.description ?? 'page error');
    return r.result.value;
  }
  async welcome() {
    await this.headless('--force-first-run');
    await this.attach(t => t.url === 'chrome://crescent-welcome/');
    const step = n => until(async () => await this.page('window.crescentWelcome?.step') === n, `${this.name}: step ${n} of Welcome`);
    this.step = step;
    await step(1);
    await until(() => this.page("!document.getElementById('setup-signin').closest('[hidden]')"), this.name + ': the email form');
    await this.page(`(() => { document.getElementById('setup-email-address').value = ${JSON.stringify(account.email)}; document.getElementById('setup-password').value = 'synthetic-password'; document.getElementById('setup-email').requestSubmit(); })()`);
  }
  async stop() {
    if (!this.child) return;
    const child = this.child, gone = new Promise(ok => child.once('exit', ok));
    this.child = null;
    this.cdp.send('Browser.close').catch(() => {});
    const timer = setTimeout(() => WINDOWS ? killTree(child, this.profile) : child.kill('SIGKILL'), 20000);
    await gone;
    clearTimeout(timer);
    try { this.cdp.close(); } catch {}
    // Windows: its other processes let go of the folder a moment later.
    if (WINDOWS && (await leftOver(this.profile, 10000)).length) await killTree(child, this.profile);
    await pause(1000);
  }
  async finishWelcome(space) {
    const file = join(this.profile, 'Default', 'Preferences'), prefs = JSON.parse(await readFile(file, 'utf8'));
    prefs.crescent ??= {};
    prefs.crescent.onboarding = {...prefs.crescent.onboarding, completed: true};
    if (space && !prefs.crescent.workspace_registry?.spaces?.length) prefs.crescent.workspace_registry = {version: 1, spaces: [{id: randomUUID(), name: space}]};
    await writeFile(file, JSON.stringify(prefs));
    const state = JSON.parse(await readFile(join(this.profile, 'Local State'), 'utf8'));
    state.browser = {...state.browser, confirm_to_quit: false};
    await writeFile(join(this.profile, 'Local State'), JSON.stringify(state));
  }
  log(name) { return readFile(this.trace(name), 'utf8').catch(() => ''); }
  // With tabs open, in the background.
  async withTabs(titles) {
    await this.headless('--no-first-run', 'about:blank');
    await this.attach(t => t.type === 'service_worker' && t.url.endsWith('/driver.js'));
    for (const title of titles) await this.page(`chrome.tabs.create({url: ${JSON.stringify(called(title))}, active: false}).then(() => 1)`);
  }
  async isOpen(title) { return this.page(`chrome.tabs.query({}).then(l => l.some(t => t.url === ${JSON.stringify(called(title))}))`); }
}
const study = new Computer('study', 'Study Mac'), kitchen = new Computer('kitchen', 'Kitchen Mac');
const windowOf = (computer, other) => new AskingWindow({binary, profile: computer.profile, other: other.name, args: computer.args(), cua: flag('--cua'), pictures: flag('--pictures') ?? dir, scheme: 'light'});
let window;

// `asker` archives a tab of `holder`.
async function play(asker, holder, titles) {
  const what = `${asker.name}${asker === study ? ' (the Hub)' : ''} asks ${holder.name}${holder === study ? ' (the Hub)' : ''}`;
  await holder.withTabs(titles);
  window = windowOf(asker, holder);
  await window.start('about:blank');
  await window.open();
  await window.waitFor(`${titles[0]}, on ${holder.name}`, 60000);
  await pause(3000);
  await window.ask(titles[0], 'Archive');
  record(`${what}: the tab is archived there`, await until(async () => !(await holder.isOpen(titles[0])), 'it closed', 60000).catch(() => false));
  record(`${what}: the other tab stays`, await holder.isOpen(titles[1]));
  record(`${what}: its row goes`, await until(async () => !(await window.row(titles[0])), 'the row went', 45000).catch(() => false));
  const here = await until(async () => (await window.listedInArchive()).filter(r => r.url === called(titles[0])).length === 1, 'listed here', 45000).catch(() => false);
  // Windows: a running browser keeps its session files closed to every other program, so the one that had the tab is quit before they are read.
  if (WINDOWS) await holder.stop();
  record(`${what}: the page is in the Archive of both`, here &&
    await until(async () => { for (const f of await readdir(join(holder.profile, 'Default', 'Sessions'))) if (f.startsWith('Tabs_') && (await readFile(join(holder.profile, 'Default', 'Sessions', f))).includes(called(titles[0]))) return true; return false; }, 'listed there', 30000).catch(() => false));
  await window.stop();
  await holder.stop();
}

try {
  await study.prepare(); await kitchen.prepare();
  await study.welcome();
  await study.step(9);
  await until(() => study.page("!!document.getElementById('plan-go-free') && !document.getElementById('plan-go-free').disabled"), 'the free plan');
  await study.page("document.getElementById('devices-panel').hidden && document.getElementById('use-devices').click()");
  await study.page("document.getElementById('plan-go-free').click()");
  await study.step(10);
  await until(() => study.page("!document.getElementById('kit-continue').disabled && !document.getElementById('kit-save').disabled"), 'the Recovery Kit');
  await study.page("document.getElementById('kit-continue').click()");
  await until(() => row.ready, 'the Hub is ready');
  row.initialized = true;
  await study.stop(); await study.finishWelcome('Garden');
  await study.withTabs([]);
  await until(async () => (await study.log('phone-sync.jsonl')).includes('"event":"published"'), 'the Hub told of its Profile');
  if (WINDOWS) {
    const code = await Object.assign(new WindowsHub({binary, dir}), {data: study.profile}).newCode();
    await kitchen.finishWelcome('Home');
    await writeFile(inRun(kitchen.profile, 'join-code.txt'), code);
    await kitchen.headless('--no-first-run', 'about:blank');
    await until(async () => (await kitchen.log('mac-sync.jsonl')).includes('"links":1'), 'the other computer is paired', 120000);
  } else {
    await kitchen.welcome();
    await until(async () => Object.keys(JSON.parse(await readFile(join(kitchen.profile, 'Local State'), 'utf8')).crescent?.account_replicas ?? {}).length > 0, 'the other computer is paired', 120000);
  }
  await kitchen.cdp.send('Target.createTarget', {url: 'about:blank', newWindow: true});
  await until(async () => (await kitchen.log('mac-sync.jsonl')).includes('"phase":6'), 'the other computer is up to date', 180000);
  record('two computers, one of them the Hub', true);
  await kitchen.stop(); await kitchen.finishWelcome(); await study.stop();
  await play(kitchen, study, ['Tomato soup', 'Garden plan']);
  await play(study, kitchen, ['Train times', 'Letter to Ada']);
  // The Hub's computer keeps what it remembers by the library's id, as a joined one does: moving the Hub loses nothing. What it kept as "hub" before is carried over.
  const file = join(study.profile, 'Local State'), kept = async () => JSON.parse(await readFile(file, 'utf8')).crescent?.archive_requests ?? {};
  const [library, ...more] = Object.keys(await kept()), text = (await kept())[library];
  record('the Hub keeps its memory by the id of the library', !!library && library !== 'hub' && !more.length && library in (JSON.parse(await readFile(join(kitchen.profile, 'Local State'), 'utf8')).crescent?.archive_requests ?? {}));
  const state = JSON.parse(await readFile(file, 'utf8'));
  state.crescent.archive_requests = {hub: text};
  await writeFile(file, JSON.stringify(state));
  await study.withTabs(['Garden plan']);
  await pause(12000);
  await study.stop();
  const keys = value => JSON.parse(value ?? '{"handled":[]}').handled.map(one => one.request.tab).sort().join();
  record('and carries over what it kept as "hub"', !('hub' in await kept()) && keys((await kept())[library]) === keys(text) && keys(text) !== '');
} catch (error) {
  record('the run went to its end', false, String(error.message ?? error).slice(0, 400));
} finally {
  const failed = results.filter(ok => !ok).length;
  console.log(`\n${results.length - failed} of ${results.length} checks passed; data in ${dir}`);
  await window?.stop().catch(() => {});
  await study.stop().catch(() => {}); await kitchen.stop().catch(() => {});
  server.close(); server.closeAllConnections();
  process.exit(failed ? 1 : 0);
}
