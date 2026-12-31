// Copyright 2026 Crescent Authors. MIT License.
// Every Profile in a Crescent Cloud library (docs/plans/all-profiles-sync.md): the real browser as a computer that joined, the real sync Worker (packages/cloud/worker) under Miniflare, and another computer of the
// same account (native/core/sync/tools/hosted_replica.cc) that founded the library, lets the browser in, makes changes and reads what arrived. The accounts service is played by this file. Everything is on loopback.
//   0. The browser founds a library of its own, with a second Profile here that is closed: that one is in the library too, with its pins, and no window of it was ever opened.
//   1. The browser signs in on Welcome, joins and gets both Profiles of the library; a Profile that was here before stays only on this computer.
//   2. A start with a window of the second Profile only: changes go both ways, also one that the account's Profile made just before it was closed, and nothing else in the library changes.
//   3. "Sync this Profile" puts the Profile that was here before in the library, with its Spaces, folders and pins, also when it is signed in to the account itself, as the account's first Profile still is.
//   4. The other computer removes this one: it is signed out in every Profile, open or not, and nothing but a sign-in by a person brings it back: no start, no crash, no session that was saved before. A page
//      that was shown to the other computer as an open tab, and pinned after the removal, is a pin on both once this computer is back.
// macOS and Windows, throwaway data. The Worker's own packages have to be there (npm ci in packages/cloud/worker), or CRESCENT_QA_DEPS names a folder whose node_modules has miniflare and esbuild.
// Usage: node tools/chromium-all-profiles-cloud-qa.mjs <browser binary> --replica <crescent_hosted_replica binary> [--only founding|joined] [--keep]
// Windows: a build that is not official. Point 0 is left out (a PC makes no library, cloud_account_policy.h: MayFoundCloudLibrary). The services are plain HTTP on 127.0.0.1 and the browser reaches the sync
// Worker by --crescent-sync-origin-qa (crescent/sync_cloud_qa.h), so there is no certificate and no openssl. A test run's files are in "Crescent Sync QA" inside its data folder, which the browser marks
// when it first starts on an empty one. TEMP is where the data folders are made.
import {execFileSync, spawn} from 'node:child_process';
import {createHash, randomUUID, X509Certificate} from 'node:crypto';
import {existsSync} from 'node:fs';
import {mkdtemp, mkdir, readFile, readdir, rm, writeFile} from 'node:fs/promises';
import {createServer as createPlainServer} from 'node:http';
import {createServer} from 'node:https';
import {createRequire} from 'node:module';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {createInterface} from 'node:readline';
import {setTimeout as pause} from 'node:timers/promises';
import {fileURLToPath, pathToFileURL} from 'node:url';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, onlyLocalHosts} from './chromium-test-process.mjs';
import {leftOver} from './windows-qa-processes.mjs';

const windows = process.platform === 'win32';
if ((process.platform !== 'darwin' && !windows) || !process.argv[2]) throw Error('Run on macOS or Windows with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const replicaBinary = process.argv[process.argv.indexOf('--replica') + 1];
if (!process.argv.includes('--replica') || !replicaBinary) throw Error('Give --replica <crescent_hosted_replica binary> (cmake --build <build of native/core/sync> --target crescent_hosted_replica).');
const workerDir = fileURLToPath(new URL('../packages/cloud/worker/', import.meta.url));
const deps = process.env.CRESCENT_QA_DEPS;
const need = createRequire(join(deps ?? workerDir, 'package.json'));
const {build} = await import(pathToFileURL(need.resolve('esbuild')));
const {Miniflare} = await import(pathToFileURL(need.resolve('miniflare')));

const results = [];
const record = (what, ok, more = '') => { results.push(!!ok); console.log(`${ok ? 'OK  ' : 'FAIL'} ${what}${more ? ' (' + more + ')' : ''}`); };
const waited = async (f, ms) => { const t0 = Date.now(); for (;;) { if (await Promise.resolve().then(f).catch(() => false)) return Math.round((Date.now() - t0) / 100) / 10; if (Date.now() - t0 > ms) return null; await pause(1000); } };
const until = async (f, why, ms = 90000) => { const t0 = Date.now(); for (;;) { const v = await Promise.resolve().then(f).catch(() => null); if (v) return v; if (Date.now() - t0 > ms) throw Error('Timed out: ' + why); await pause(500); } };
const took = s => s === null ? 'never' : s + ' s';

const only = process.argv.includes('--only') ? process.argv[process.argv.indexOf('--only') + 1] : '';
const ACCOUNTS = 'accounts-dev.crescentbrowser.com', SYNC = 'sync-dev.crescentbrowser.com', PAGES = 'pages.example.test', syncOrigin = 'https://' + SYNC;
const user = {id: 'acct-cloud-qa', email: 'cloud-qa@example.invalid', emailVerified: true, name: 'Cloud QA', hostedAccess: 'active', plan: 'cloud'}, token = 'sessionTokenCloudQa1234567890';
const dir = await mkdtemp(join(tmpdir(), 'crescent-all-profiles-cloud-'));
let mf, server, driver, browser, profileDir = join(dir, 'profile');
// (On Windows a sync switch's value names no file: the browser reads and writes in the folder it marked.)
const files = windows ? {get trace() { return join(profileDir, 'Crescent Sync QA', 'client-trace.jsonl'); }, get edits() { return join(profileDir, 'Crescent Sync QA', 'client-edits.json'); }}
  : {trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json')};

// ---- the Worker ----
async function startWorker() {
  const script = await build({entryPoints: [join(workerDir, 'index.mjs')], bundle: true, format: 'esm', platform: 'neutral', external: ['cloudflare:*', 'node:*'], write: false,
    ...(deps ? {nodePaths: [join(deps, 'node_modules')], mainFields: ['module', 'main'], conditions: ['workerd', 'worker', 'browser']} : {})});
  mf = new Miniflare({cf: false, workers: [{
    name: 'crescent-sync', modules: true, script: script.outputFiles[0].text, compatibilityDate: '2026-07-01', compatibilityFlags: ['nodejs_compat'], bindings: {SYNC_ORIGIN: syncOrigin},
    durableObjects: {VAULTS: {className: 'HostedVault', useSQLite: true}}, r2Buckets: ['FILES'],
  }, {
    name: 'accounts', modules: true, compatibilityDate: '2026-07-01', serviceBindings: {SYNC: {name: 'crescent-sync', entrypoint: 'AccountProvisioning'}},
    script: 'export default { async fetch(request, env) { return Response.json(await env.SYNC[new URL(request.url).pathname.slice(1)](await request.json())); } };',
  }]});
  await mf.ready;
  const accounts = await mf.getWorker('accounts');
  return async (path, input) => (await accounts.fetch('https://accounts.test/' + path, {method: 'POST', body: JSON.stringify(input)})).json();
}
const toWorker = (method, target, headers, body) => mf.dispatchFetch(syncOrigin + target, {method, body: body?.length ? body : undefined,
  headers: {...Object.fromEntries(Object.entries(headers).filter(([name]) => name.toLowerCase().startsWith('crescent-'))), ...(body?.length ? {'Content-Type': headers['content-type'] ?? 'application/json'} : {})}});

// ---- the other computer ----
let turn = Promise.resolve(), client = 'other';
const other = command => turn = turn.catch(() => {}).then(async () => {
  driver.child.stdin.write(JSON.stringify({client, ...command}) + '\n');
  for (;;) {
    const {value, done} = await driver.lines.next();
    if (done) throw Error('The other computer stopped');
    const line = JSON.parse(value);
    if ('result' in line) return line.result;
    const {method, target, headers, body} = line.http;
    const answer = await toWorker(method, target, headers, body);
    driver.child.stdin.write(JSON.stringify({status: answer.status, body: await answer.text(), signature: answer.headers.get('Crescent-Hub-Signature') ?? ''}) + '\n');
  }
});
const must = (result, what) => { if (!result.ok) throw Error(what + ': ' + JSON.stringify(result)); return result; };
const hosted = async (action, args = {}) => must(await other({do: 'hosted', action, args}), action);
const command = async ops => {
  must(await other({do: 'call', action: 'command', args: JSON.stringify({command: {id: randomUUID(), actor: {type: 'user'}, ops}})}), 'a change on the other computer');
  must(await other({do: 'sync'}), 'the other computer sends');
};
const tree = async () => { must(await other({do: 'pull'}), 'the other computer reads'); return new Map((await other({do: 'call', action: 'tree', args: '{}'})).state.nodes.map(n => [n.id, n])); };
const live = nodes => { const up = n => n && n.parent !== 'trash' && (n.parent === 'root' || String(n.parent).startsWith('fav:') || up(nodes.get(n.parent))); return [...nodes.values()].filter(up); };
const urls = async () => live(await tree()).map(n => n.content?.url).filter(Boolean);
// Everything the library holds, in its Trash too, but the open tabs.
const shape = async () => new Map([...(await tree()).values()].filter(n => n.type !== 'tab').map(n => [n.id, JSON.stringify([n.type, n.parent, n.pos, n.meta ?? null, n.content ?? null])]));
const changes = (was, now) => [...new Set([...was.keys(), ...now.keys()])].filter(id => was.get(id) !== now.get(id)).map(id => `${id.slice(-14)}: ${was.get(id) ?? 'nothing'} -> ${now.get(id) ?? 'nothing'}`);

// ---- the accounts service ----
const enrollments = new Map();
let grant, found;  // (`found`: makes the vault of a founder; set while the browser is the one that founds the library)
async function answerAccounts(req, res, body) {
  const json = (value, status = 200) => res.writeHead(status, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'}).end(JSON.stringify(value));
  const path = new URL(req.url, 'https://' + ACCOUNTS).pathname;
  if (path === '/api/config') return json({providers: [], nativeOAuthLoopback: false});
  if (path === '/api/auth/sign-in/email') return json({token, user});
  if (req.headers.authorization !== 'Bearer ' + token) return json({error: 'unauthorized'}, 401);
  if (path === '/api/auth/get-session') return json({session: {id: 'qa'}, user});
  if (path === '/api/billing') return json({plan: 'cloud', subscription: {status: 'active'}});
  if (path === '/api/hub-setup' && !grant) return json({role: 'none', ready: false, initialized: false});
  if (path === '/api/hub-setup') return json({role: 'client', hosting: 'cloud', relationship: 'qa-cloud-relationship', ready: true, initialized: true});
  if (path === '/api/link') return json({requests: []});
  if (path === '/api/hosted-hub' && req.method === 'POST' && found && !grant) grant = await found(JSON.parse(body));
  if (path === '/api/hosted-hub') return grant ? json(grant) : json({error: 'not_found'}, 404);
  if (path === '/api/hosted-hub/enroll' && req.method === 'POST') {
    const id = randomUUID(), asked = JSON.parse(body);
    enrollments.set(id, {state: 'pending'});
    const approval = await other({do: 'hosted', action: 'approve', args: asked});
    enrollments.set(id, approval.ok ? {state: 'ready', expiresAt: Date.now() + 600000, record: approval.record, membership: approval.membership} : {state: 'refused', error: approval.error});
    return json({id});
  }
  if (path === '/api/hosted-hub/enroll') return json({requests: [...enrollments].filter(([, one]) => one.state === 'pending' && one.device).map(([id, one]) => ({id, device: one.device, publicKey: one.publicKey}))});
  if (path.startsWith('/api/hosted-hub/enroll/') && req.method === 'PUT') {
    const {record: approval, membership} = JSON.parse(body);
    enrollments.set(path.split('/').at(-1), {state: 'ready', expiresAt: Date.now() + 600000, record: approval, membership});
    return json({ok: true});
  }
  if (path.startsWith('/api/hosted-hub/enroll/')) { const one = enrollments.get(path.split('/').at(-1)); return one ? json(one) : json({error: 'not_found'}, 404); }
  return json({error: 'not_found'}, 404);
}

// ---- the browser ----
let hostFlags, accountsOrigin = 'https://' + ACCOUNTS, pageOrigin = 'https://' + PAGES;
const plain = [];  // Windows: the accounts service, the sync service and the pages, each on a port of its own
async function start(folder, addresses = ['about:blank']) {
  await rm(join(profileDir, 'DevToolsActivePort'), {force: true});
  await rm(files.trace, {force: true});
  // Windows: a web link on the command line opens in a Quick Window (Settings > Links), whose page is no tab of the Profile. It is opened as a tab once the window is there.
  const links = windows ? addresses.filter(url => /^https?:/.test(url)) : [];
  browser = launchTestBrowser(binary, profileDir, null, folder, [`--crescent-accounts-origin=${accountsOrigin}`, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits, '--crescent-join-prompt-qa=allow', '--headless=new', ...hostFlags,
    '--no-proxy-server', '--crescent-allow-welcome-tab', `--crescent-config-dir=${join(dir, 'config')}`, `--disable-features=SystemNotifications,${windows ? 'MediaRouter,DialMediaRouteProvider' : 'MacAppCodeSignClone'}`, `--crescent-import-source-root=${join(dir, 'sources')}`], links.length ? ['about:blank'] : addresses);
  if (links.length) await until(() => withBrowser(async cdp => {
    const page = (await cdp.send('Target.getTargets')).targetInfos.find(t => t.type === 'page' && t.url === 'about:blank');
    if (!page) return false;
    for (const url of links) await cdp.send('Target.createTarget', {url, browserContextId: page.browserContextId});
    return true;
  }), 'the window to open the pages in');
}
const debuggerAt = async () => (await until(async () => { const text = await readFile(join(profileDir, 'DevToolsActivePort'), 'utf8'); return text.includes('\n') && text; }, 'the debugger')).trim().split('\n');
async function withBrowser(run) { const [port, path] = await debuggerAt(); const cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`); try { return await run(cdp); } finally { cdp.close(); } }
// Windows: every quit that was asked for must end the browser by itself and leave no process of it (a Profile loaded with no window must not keep it running).
const notQuit = [];
async function quit() {
  await withBrowser(cdp => Promise.race([cdp.send('Browser.close'), pause(3000)])).catch(() => {});
  const ended = await Promise.race([browser.exited.then(() => true), pause(45000).then(() => false)]);
  if (windows) { const left = ended ? await leftOver(profileDir) : []; if (!ended || left.length) notQuit.push(ended ? `${left.length} processes left` : 'still running 45 s after it was asked to quit'); }
  await browser.stop(); await pause(1500);
}
// Windows: the first start of a data folder, on nothing, marks it as a test run's (crescent/sync_qa_folder.h); no QA switch is honoured in an unmarked one.
async function markFolder() {
  if (!windows) return;
  await mkdir(profileDir, {recursive: true});
  await start('Default');
  await until(async () => existsSync(join(profileDir, 'Crescent Sync QA', 'mark')), 'the browser marked its data folder', 60000);
  await quit();
}
const targets = async () => (await (await fetch(`http://127.0.0.1:${(await debuggerAt())[0]}/json/list`)).json()).filter(t => t.type === 'page');
async function inWelcome(expression) {
  const page = (await targets()).find(t => t.url.startsWith('chrome://crescent-welcome'));
  if (!page) return undefined;
  const cdp = await connectCDP(page.webSocketDebuggerUrl);
  try { return (await cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true, awaitPromise: true})).result.value; } finally { cdp.close(); }
}
const events = async () => (await readFile(files.trace, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(l => { try { return JSON.parse(l); } catch { return {}; } });
// What Settings lists (nothing before sync has started: phase 0).
const listed = async () => (await events()).filter(e => e.event === 'profiles' && e.phase).at(-1)?.lines ?? [];
const settingsSays = async folder => (await listed()).find(l => l.folder === folder);
async function edit(list, answer) {
  const before = (await events()).filter(e => e.event === 'qa-edits').length;
  await writeFile(files.edits, JSON.stringify(list));
  await waited(async () => (await events()).filter(e => e.event === 'qa-edits').length > before, 60000);
  return answer ? until(async () => (await events()).filter(e => e.event === answer).at(-1), 'the answer of ' + answer, 60000) : null;
}
const prefs = async folder => JSON.parse(await readFile(join(profileDir, folder, 'Preferences'), 'utf8').catch(() => '{}'));
const writePrefs = async (folder, change) => { const p = await prefs(folder); p.crescent ??= {}; change(p.crescent); await writeFile(join(profileDir, folder, 'Preferences'), JSON.stringify(p)); };
const finishWelcome = async folders => {
  for (const folder of folders) await writePrefs(folder, c => { c.onboarding = {...c.onboarding, completed: true}; });
  const path = join(profileDir, 'Local State'), local = JSON.parse(await readFile(path, 'utf8'));
  delete local.crescent?.first_run_pending;
  await writeFile(path, JSON.stringify(local));
};
const kept = async folder => ((await prefs(folder)).crescent?.kept_pins ?? []).map(p => p.url);
// The browser's own command, on Ctrl+Shift and a function key (chromium-crash-fixture.mjs: the command, the Windows key code, the macOS key code).
const PIN = [35013, 'F11', 122, 103];
async function bindPinKey() {
  const state = await localState();
  state.crescent.shortcut_overrides = {version: 2, bindings: {[PIN[0]]: {key: PIN[2], modifiers: 2 | 4, priority: 'browser'}}};
  delete state.crescent.shortcut_overrides_moved;
  await writeFile(join(profileDir, 'Local State'), JSON.stringify(state));
}
async function pressPin(url) {
  const page = await until(async () => (await targets()).find(t => t.url === url), 'the page ' + url, 30000), cdp = await connectCDP(page.webSocketDebuggerUrl);
  // (Windows gives a command key only to the window that is active, which one shown by a program in the background is not)
  if (windows) { await cdp.send('Target.activateTarget', {targetId: page.id}).catch(() => {}); await pause(100); }
  for (const type of ['rawKeyDown', 'keyUp']) cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: PIN[2], nativeVirtualKeyCode: windows ? PIN[2] : PIN[3], key: PIN[1], code: PIN[1]}).catch(() => {});
  await pause(700);
  cdp.close();
}
const pinIn = async (folder, url) => writePrefs(folder, c => { c.kept_pins = [...(c.kept_pins ?? []), {id: randomUUID(), url, title: 'Made here', space: c.workspace_registry.spaces[0].id}]; });

async function signIn() {
  await withBrowser(cdp => cdp.send('Target.createTarget', {url: 'chrome://crescent-welcome/'}));
  await until(() => inWelcome(`!!document.getElementById('setup-email-address')`), 'Welcome');
  await inWelcome(`document.getElementById('setup-open-email')?.click()`); await pause(800);
  await inWelcome(`(() => { document.getElementById('setup-email-address').value = ${JSON.stringify(user.email)}; document.getElementById('setup-password').value = 'synthetic-password'; document.getElementById('setup-email').requestSubmit(); })()`);
}
// (Windows: the accounts service is on this computer, so its session has a file of its own, cloud_session_store.cc.)
const SESSION = windows ? 'session-local' : 'session';
const sessionFile = folder => join(profileDir, folder, 'Crescent Cloud', SESSION);
const signedIn = async () => { const out = []; for (const name of await readdir(profileDir)) if (await readFile(sessionFile(name)).then(() => true, () => false)) out.push(name); return out; };
const localState = async () => JSON.parse(await readFile(join(profileDir, 'Local State'), 'utf8'));
// The computers of the library, without the other one of this test.
const members = async () => { must(await other({do: 'pull'}), 'the other computer reads'); const status = await other({do: 'call', action: 'status', args: '{}'}); return (status.members ?? []).filter(m => m.device !== status.device && ['member', 'founder'].includes(m.role)).map(m => m.device); };

try {
  await mkdir(profileDir, {recursive: true, mode: 0o700}); await mkdir(join(dir, 'sources'));
  const rpc = await startWorker();
  const asked = new Map();
  const service = host => async (req, res) => {
    const chunks = []; for await (const chunk of req) chunks.push(chunk);
    const body = Buffer.concat(chunks), what = `${host ?? req.headers.host} ${req.method} ${req.url.replace(/[0-9a-zA-Z_-]{22,}/g, '…').split('?')[0]}`;
    asked.set(what, (asked.get(what) ?? 0) + 1);
    const name = host ?? req.headers.host;
    try {
      if (name === ACCOUNTS) return await answerAccounts(req, res, body.toString());
      if (name === PAGES) return res.writeHead(200, {'Content-Type': 'text/html'}).end('<title>A page</title><p>A page.</p>');
      if (name !== SYNC) return res.writeHead(404).end();
      const answer = await toWorker(req.method, req.url, req.headers, body);
      const headers = Object.fromEntries([...answer.headers].filter(([name]) => !['content-encoding', 'content-length', 'transfer-encoding', 'connection'].includes(name)));
      res.writeHead(answer.status, headers).end(Buffer.from(await answer.arrayBuffer()));
    } catch (error) { console.log('service: ' + error.message); if (!res.headersSent) res.writeHead(500); res.end('{}'); }
  };
  if (windows) {
    const listen = async host => { const one = createPlainServer(service(host)); plain.push(one); await new Promise(ok => one.listen(0, '127.0.0.1', ok)); return 'http://127.0.0.1:' + one.address().port; };
    accountsOrigin = await listen(ACCOUNTS);
    pageOrigin = await listen(PAGES);
    hostFlags = [onlyLocalHosts(), '--crescent-sync-origin-qa=' + await listen(SYNC), '--disable-component-update', '--media-router=0'];
  } else {
    execFileSync('openssl', ['req', '-x509', '-nodes', '-newkey', 'rsa:2048', '-keyout', join(dir, 'key.pem'), '-out', join(dir, 'cert.pem'), '-days', '1', '-subj', '/CN=' + ACCOUNTS, '-addext', `subjectAltName=DNS:${ACCOUNTS},DNS:${SYNC},DNS:${PAGES}`], {stdio: 'ignore'});
    const key = await readFile(join(dir, 'key.pem')), cert = await readFile(join(dir, 'cert.pem'));
    server = createServer({key, cert}, service());
    await new Promise(ok => server.listen(0, '127.0.0.1', ok));
    const at = '127.0.0.1:' + server.address().port;
    hostFlags = [onlyLocalHosts([`MAP ${ACCOUNTS} ${at}`, `MAP ${SYNC} ${at}`, `MAP ${PAGES} ${at}`]), '--ignore-certificate-errors-spki-list=' + createHash('sha256').update(new X509Certificate(cert).publicKey.export({type: 'spki', format: 'der'})).digest('base64')];
  }
  const child = spawn(replicaBinary, [], {stdio: ['pipe', 'pipe', 'inherit']});
  driver = {child, lines: createInterface({input: child.stdout})[Symbol.asyncIterator]()};

  // ---- 0. the browser founds a library, and its second Profile stays closed ----
  const paid = () => ({revision: 1, plan: 'cloud', interval: 'month', state: 'active', paidThrough: Date.now() + 86400000});
  if (only !== 'joined' && !windows) {
    client = 'second'; profileDir = join(dir, 'founder');
    await mkdir(profileDir, {recursive: true, mode: 0o700});
    found = async ({record: founding}) => {
      const made = await rpc('provision', {accountId: user.id, vault: founding.vault, founder: founding.device, entitlement: paid()});
      if (!made.ok) throw Error('no vault: ' + JSON.stringify(made));
      return {vault: made.vault, hubPublicKey: made.hubPublicKey};
    };
    const CLOSED = 'Profile 7', pins = [0, 1, 2].map(i => `https://example.com/closed/${i}`);
    await start(CLOSED); await pause(9000); await quit();
    await writePrefs(CLOSED, c => { c.onboarding = {...c.onboarding, completed: true}; });
    for (const url of pins) await pinIn(CLOSED, url);
    await start('Default');
    await debuggerAt(); await pause(3000);
    await signIn();
    // (The plan is there already, so what the checkout page does once it is active is asked for here: the library on Crescent Cloud.)
    let said;
    const made = await waited(async () => {
      said = await inWelcome(`new Promise(done => { const id = 'qa-' + Math.random(), was = cr.webUIResponse; cr.webUIResponse = (...args) => args[0] === id ? (cr.webUIResponse = was, done(args[2]?.state)) : was(...args); chrome.send('accountSetup', [id, 'cloud']); })`);
      return ['cloudReady', 'host'].includes(said);
    }, 90000);
    record('[founding] the browser makes the account\'s library on Crescent Cloud', made !== null && !!grant, `${took(made)}, ${said}`);
    if (!grant) throw Error('no library was made: ' + said);
    // Another computer of the account asks to join, and the browser lets it in.
    const identity = await hosted('prepare'), id = randomUUID();
    await hosted('bind', grant);
    enrollments.set(id, {state: 'pending', device: identity.device, publicKey: identity.publicKey});
    const let_in = await waited(async () => enrollments.get(id).state === 'ready', 120000);
    record('[founding] it lets another computer in', let_in !== null, took(let_in));
    must(await other({do: 'hosted', action: 'accept', args: enrollments.get(id)}), 'the other computer joins');
    await quit();
    await finishWelcome(['Default']);  // (while Welcome is open the browser adds no other Profile)
    await start('Default');
    const has = await waited(async () => { const list = await urls(); return pins.every(url => list.includes(url)); }, 120000);
    const pages = (await withBrowser(cdp => cdp.send('Target.getTargets'))).targetInfos.filter(t => t.type === 'page'), profiles = new Set(pages.map(t => t.browserContextId));
    record('[founding] the pins of the second Profile are in the library', has !== null, `${took(has)}, ${JSON.stringify((await events()).filter(e => String(e.event).startsWith('library-')))}`);
    record('[founding] and no window of it was opened: every page is the first Profile\'s', pages.length > 0 && profiles.size === 1, `${pages.length} pages of ${profiles.size} Profile`);
    const nodes = await tree(), names = [...nodes.values()].filter(n => n.type === 'profile').map(n => n.meta?.name);
    record('[founding] each Profile is there once', names.length === 2, names.join(', '));
    // What is changed on disk while it is closed goes too, at the next start of the other Profile.
    await pause(15000); await quit();
    await pinIn(CLOSED, 'https://example.com/closed/later');
    await start('Default');
    const later = await waited(async () => (await urls()).includes('https://example.com/closed/later'), 120000);
    record('[founding] and what is added in it later is sent with no window too', later !== null, took(later));
    await quit();
    found = grant = undefined; enrollments.clear(); client = 'other'; profileDir = join(dir, 'profile');
  }
  if (only === 'founding') throw {done: true};

  // The library: two Profiles, a Space each with a folder and eight pins.
  const H = [randomUUID(), randomUUID()];
  const lib = H.map(p => ({space: `${p}_${randomUUID()}`, folder: `${p}_${randomUUID()}`, pins: Array.from({length: 8}, () => `${p}_${randomUUID()}`)}));
  {
    const identity = await hosted('prepare', {founder: true});
    grant = await rpc('provision', {accountId: user.id, vault: identity.vault, founder: identity.device, entitlement: paid()});
    if (!grant.ok) throw Error('no vault: ' + JSON.stringify(grant));
    grant = {vault: grant.vault, hubPublicKey: grant.hubPublicKey};
    await hosted('bind', grant);
    const first = {local: 'Default', profile: H[0], name: 'Work'};
    await hosted('setup', first); await hosted('confirmKit', first);
    await hosted('addProfile', {local: 'Profile 1', profile: H[1], name: 'Home'});
    await command(H.flatMap((p, k) => [{op: 'node.create', id: lib[k].space, type: 'space', parent: p, pos: 'i', meta: {name: `${k ? 'Home' : 'Work'} space`}}, {op: 'node.create', id: lib[k].folder, type: 'folder', parent: lib[k].space, pos: 'f', meta: {name: 'Folder'}},
      ...lib[k].pins.map((id, i) => ({op: 'node.create', id, type: 'pin', parent: i < 2 ? lib[k].folder : lib[k].space, pos: 'm' + 'abcdefgh'[i] + 'a', content: {url: `https://example.com/${k}/${i}`, title: `Page ${k}-${i}`}}))]));
  }

  // ---- 1. a Profile that was here before, then sign in, join, get the library ----
  const SIDE = 'Profile 7';
  await markFolder();
  await start(SIDE); await pause(9000); await quit();
  await writePrefs(SIDE, c => { c.onboarding = {...c.onboarding, completed: true}; });
  record('a Profile of this computer only was made first', !!(await prefs(SIDE)).crescent.workspace_registry?.spaces?.length);
  for (const i of [0, 1, 2]) await pinIn(SIDE, `https://example.com/side/${i}`);
  await start('Default');
  await debuggerAt(); await pause(3000);
  await signIn();
  const folderOf = async id => { for (const name of await readdir(profileDir)) if ((name === 'Default' || /^Profile \d+$/.test(name)) && (await prefs(name)).crescent?.profile_id === id) return name; return null; };
  const joined = await waited(async () => { const s = (await events()).filter(e => e.event === 'state').at(-1); return s && lib.every(l => s.nodes.some(n => n.id === l.pins.at(-1))); }, 180000);
  record('signed in on Welcome, let in by the other computer, and the library is here', joined !== null, joined === null ? `welcome: ${await inWelcome(`document.body.dataset.step + ' ' + document.body.innerText.slice(0, 300)`).catch(() => '?')} asked: ${JSON.stringify([...asked])}` : took(joined));
  if (joined === null) throw Error('no library, nothing more can be tried');
  await pause(25000);
  const home = await folderOf(H[1]), work = await folderOf(H[0]);
  record('both Profiles of the library are Profiles here, each with its own pins', work === 'Default' && !!home && (await kept(work)).filter(u => u.startsWith('https://example.com/0/')).length === 8 && (await kept(home)).filter(u => u.startsWith('https://example.com/1/')).length === 8, `${work}, ${home}: ${(await kept(work)).length} and ${home ? (await kept(home)).length : 0} pins`);
  record('nothing of the Profile that was here before is in the library', !(await urls()).some(u => u.includes('/side/')));
  await quit();
  await finishWelcome([work, home]);

  // ---- 2. a window of the second Profile only ----
  const before = await shape();
  await pinIn(work, 'https://example.com/work-closed');
  await start(home);
  const closed = await waited(async () => (await urls()).includes('https://example.com/work-closed'), 120000);
  record('a pin the account\'s Profile made before it was closed is in the library, with a window of another Profile only', closed !== null, took(closed));
  await command([{op: 'node.create', id: `${H[1]}_${randomUUID()}`, type: 'pin', parent: lib[1].space, pos: 'q', content: {url: 'https://example.com/home-from-other', title: 'From the other computer'}},
    {op: 'node.create', id: `${H[0]}_${randomUUID()}`, type: 'pin', parent: lib[0].space, pos: 'q', content: {url: 'https://example.com/work-from-other', title: 'From the other computer'}}]);
  const arrived = await waited(async () => (await kept(home)).includes('https://example.com/home-from-other'), 90000);
  record('a pin the other computer makes in the open Profile is here', arrived !== null, took(arrived));
  record('what it makes in the closed one waits, and is not written into that Profile\'s files', !(await kept(work)).includes('https://example.com/work-from-other'));
  await quit();
  await start(work);
  const opened = await waited(async () => (await kept(work)).includes('https://example.com/work-from-other'), 90000);
  record('and is there when a window of that Profile opens', opened !== null, took(opened));
  await pause(20000);
  await quit();
  {
    const now = await shape(), made = changes(before, now), expected = ['work-closed', 'home-from-other', 'work-from-other'];
    record('nothing else in the library changed', made.length === 3 && expected.every(u => made.some(c => c.includes('nothing -> ') && c.includes(u))), made.join(' ; ').slice(0, 600) || 'nothing');
  }

  // ---- 3. Sync this Profile, for a Profile that was here before and is signed in to the account too ----
  {
    const path = join(profileDir, 'Local State'), local = JSON.parse(await readFile(path, 'utf8'));
    await mkdir(join(profileDir, SIDE, 'Crescent Cloud'), {recursive: true, mode: 0o700});
    await writeFile(sessionFile(SIDE), await readFile(sessionFile(work)), {mode: 0o600});
    local.crescent.profile_accounts = {...local.crescent.profile_accounts, [SIDE]: local.crescent.profile_accounts[work]};
    await writeFile(path, JSON.stringify(local));
    const was = await shape();
    await start(SIDE);
    await edit([{op: 'open-window', profile: work}]).catch(() => {});  // (both Profiles that are signed in to the account are loaded)
    const said = await waited(async () => await settingsSays(SIDE), 90000);
    await waited(async () => (await listed()).filter(l => l.folder !== SIDE).every(l => ['Synced', 'Updates when you open it'].includes(l.summary)), 60000);
    record('Settings lists it as only on this computer, and the two others as synced or updated when they are opened', said !== null && (await settingsSays(SIDE)).summary === 'Only on this computer' && (await listed()).filter(l => l.folder !== SIDE).every(l => ['Synced', 'Updates when you open it'].includes(l.summary)), JSON.stringify((await listed()).map(l => [l.folder, l.summary])));
    await pause(30000);
    record('nothing of it is sent before the person asks', changes(was, await shape()).length === 0, changes(was, await shape()).join(' ; ').slice(0, 300));
    const answer = await edit([{op: 'sync-this-profile', profile: SIDE}], 'sync-this-profile');
    record('"Sync this Profile" is offered, and it is linked', answer.offered && ['profileLinked', 'profileQueued'].includes(answer.result), JSON.stringify(answer));
    const added = await waited(async () => { const list = await urls(); return [0, 1, 2].every(i => list.includes(`https://example.com/side/${i}`)); }, 120000);
    record('its pins are in the library', added !== null, took(added));
    await pause(20000);
    const now = await shape();
    record('what was in the library is as it was', [...was].every(([id, one]) => now.get(id) === one), changes(was, now).filter(c => !c.includes(': nothing ->')).join(' ; ').slice(0, 400));
    const signed = await signedIn();
    record('and Settings says it is synced', ['Synced', 'Syncing'].includes((await settingsSays(SIDE))?.summary), JSON.stringify((await listed()).map(l => [l.folder, l.summary])));
    record('both Profiles are still signed in', [work, SIDE].every(f => signed.includes(f)), signed.join(', '));
    record('nothing the other Profiles have is lost here', (await kept(work)).length >= 10 && (await kept(home)).length >= 9, `${(await kept(work)).length} and ${(await kept(home)).length} pins`);
    await quit();
  }

  // ---- 4. the other computer removes this one ----
  {
    // A page is open here, and shown to the other computer; one pin is deleted, so that there is a finished deletion to remember.
    const page = `${pageOrigin}/shown-then-pinned`, gone = 'https://example.com/0/7';
    await bindPinKey();
    await start(work, [page]);
    await waited(async () => (await settingsSays(work))?.summary === 'Synced', 90000);
    const rowOf = async url => [...(await tree()).values()].find(n => n.content?.url === url && n.parent !== 'trash');
    const shown = await waited(async () => (await rowOf(page))?.type === 'tab', 90000), row = (await rowOf(page))?.id;
    record('a page that is open here is shown to the other computer', shown !== null, took(shown));
    await edit([{op: 'remove', type: 'pin', profile: H[0], id: lib[0].pins[7]}]);
    record('a pin deleted here is in the Trash there', await waited(async () => (await tree()).get(lib[0].pins[7])?.parent === 'trash', 60000) !== null && !(await kept(work)).includes(gone));
    const here = await members(), asked = () => enrollments.size, saved = await readFile(sessionFile(SIDE)), before = asked();
    record('this computer is one of the library\'s', here.length === 1 && (await signedIn()).length === 2, `${here.length} besides the other one`);
    await other({do: 'revoke', device: here[0]});
    const out = await waited(async () => (await signedIn()).length === 0, 120000);
    record('removed: it is signed out in both Profiles that were signed in, the closed one too', out !== null, out === null ? 'still signed in: ' + (await signedIn()).join(', ') : out + ' s');
    record('and it is written down that it was removed', (await localState()).crescent?.removed_by_hub === user.id, String((await localState()).crescent?.removed_by_hub));
    await pressPin(page);
    await pause(45000);  // (another Profile of the account would have been loaded by now)
    const pins = [await kept(work), await kept(home), await kept(SIDE)].map(list => list.length).join(), pinned = (await prefs(work)).crescent.kept_pins.find(p => p.url === page);
    record('that page is pinned after the removal, and keeps the id of its open tab', !!pinned && !!row && row.endsWith(pinned.id), `${pinned?.id} ${row}`);
    record('it does not ask to be let in again', asked() === before && (await members()).length === 0, `${asked() - before} requests`);
    // A crash, and a session from before the removal that is found again: neither is a sign-in.
    await browser.stop(); await browser.exited; browser = null; await pause(2000);
    await mkdir(join(profileDir, SIDE, 'Crescent Cloud'), {recursive: true, mode: 0o700});
    await writeFile(sessionFile(SIDE), saved, {mode: 0o600});
    { const local = await localState(); local.crescent.profile_accounts = {...local.crescent.profile_accounts, [SIDE]: user.id}; await writeFile(join(profileDir, 'Local State'), JSON.stringify(local)); }
    await start(work);
    await pause(45000);
    record('nor after a crash, with a session from before in a Profile that is closed', asked() === before && (await members()).length === 0, `${asked() - before} requests`);
    await quit();
    await start(SIDE);
    const ended = await waited(async () => (await signedIn()).length === 0, 60000);
    record('that session ends when its Profile is opened', ended !== null && asked() === before && (await members()).length === 0, `${took(ended)}, ${asked() - before} requests`);
    record('nothing in the Profiles was touched', [await kept(work), await kept(home), await kept(SIDE)].map(list => list.length).join() === pins, pins);
    await quit();
    // A person signs in.
    await start(work); await debuggerAt(); await pause(3000);
    await signIn();
    const back = await waited(async () => asked() > before && (await members()).length === 1, 120000);
    record('a sign-in by a person brings it back', back !== null, took(back));
    await command([{op: 'node.create', id: `${H[0]}_${randomUUID()}`, type: 'pin', parent: lib[0].space, pos: 'r', content: {url: 'https://example.com/after-return', title: 'After the return'}}]);
    const synced = await waited(async () => (await kept(work)).includes('https://example.com/after-return'), 180000);
    record('and it syncs again', synced !== null, took(synced));
    const again = await waited(async () => [...(await tree()).values()].some(n => n.type === 'pin' && n.content?.url === page && n.parent !== 'trash'), 60000);
    await pause(15000);
    record('the page that was pinned meanwhile is a pin on both computers, once', again !== null && live(await tree()).filter(n => n.content?.url === page && n.type === 'pin').length === 1 && (await kept(work)).filter(u => u === page).length === 1, `${took(again)}, ${(await kept(work)).filter(u => u === page).length} here`);
    const finished = async prefix => JSON.parse(await readFile(join(profileDir, (await readdir(profileDir)).find(name => name.startsWith(prefix)), 'removals.json'), 'utf8')).finished;
    const [then, now] = [await finished('Crescent Retired Client'), await finished('Crescent Sync Client')];
    record('what has come of the deletions made here is known after the return', then.length > 0 && then.every(id => now.includes(id)), `${then.length} then, ${now.length} now`);
    record('the pin deleted before the removal stays deleted', !(await kept(work)).includes(gone) && !(await urls()).includes(gone));
    await quit();
    await start(work);
    await pause(20000);
    record('and stays signed in at the next start', (await signedIn()).includes(work), (await signedIn()).join(', '));
    await quit();
  }
} catch (error) {
  if (!error.done) record('the run', false, error.stack);
} finally {
  await browser?.stop().catch(() => {});
  driver?.child.kill();
  server?.closeAllConnections(); server?.close();
  for (const one of plain) { one.closeAllConnections(); one.close(); }
  await mf?.dispose().catch(() => {});
  if (windows) record('every quit that was asked for ended the browser by itself and left no process of it', notQuit.length === 0, notQuit.join('; '));
  if (process.argv.includes('--keep')) console.log('kept: ' + dir); else await rm(dir, {recursive: true, force: true, maxRetries: 5});
}
console.log(`${results.filter(Boolean).length} of ${results.length} passed`);
process.exit(results.every(Boolean) && results.length ? 0 : 1);
