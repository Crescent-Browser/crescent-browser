// Copyright 2026 Crescent Authors. MIT License.
// macOS only, throwaway data. A computer that really is signed in to an account (a synthetic accounts service on loopback, welcome-fake-accounts.mjs) and joined to that account's Hub (the headless dev
// Hub on this computer's private address), for what only an account can show (docs/plans/all-profiles-sync.md, G1 and G4):
//   1. sign in on Welcome, join, and get the library (two Profiles);
//   2. start with a window of the SECOND Profile only: sync must run (the account's Profile is loaded with no window), what changes here and on the Hub travels, and no window of the account's Profile is made;
//   3. two Profiles signed in to the same account: sync goes on;
//   4. a person who does not sync: a browser with two Profiles and no account loads no other Profile and writes nothing in it.
// Usage: node tools/chromium-account-launch-qa.mjs <browser binary> --dev-hub <crescent_dev_hub binary> [--measure]
// --measure: after the join, five starts with a window of the second Profile only (time to the first page, memory of all processes after 30 s), then two quiet minutes (looks, applies, sends, files written).
import {execFileSync, spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {cp, mkdtemp, mkdir, readFile, readdir, rm, stat, writeFile} from 'node:fs/promises';
import {createServer as createHttpServer} from 'node:http';
import {createServer} from 'node:net';
import {networkInterfaces, tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';
import {FAKE_ACCOUNT, startFakeAccounts} from './welcome-fake-accounts.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const devHub = flag('--dev-hub');
if (!devHub) throw Error('Give --dev-hub <crescent_dev_hub binary>.');
const lan = Object.values(networkInterfaces()).flat().find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address));
if (!lan) throw Error('This test needs a private IPv4 address on this computer.');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '127.0.0.1', () => { const {port} = s.address(); s.close(() => done(port)); }); });
const dir = await mkdtemp(join(tmpdir(), 'crescent-account-launch-'));
const files = {code: join(dir, 'code.txt'), trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json'), tree: join(dir, 'hub-tree.json')};
const profileDir = join(dir, 'profile');
const results = [];
// Pages of this computer's own: the account Profile's Today tabs, which must be there however it was loaded.
const site = createHttpServer((req, res) => res.writeHead(200, {'content-type': 'text/html'}).end(`<!doctype html><title>${req.url}</title>`));
await new Promise(r => site.listen(0, '127.0.0.1', r));
const todayOrigin = `http://127.0.0.1:${site.address().port}/today/`;
const todayOpen = async () => (await targets()).filter(t => t.url.startsWith(todayOrigin)).map(t => t.url.slice(todayOrigin.length)).sort().join();
// (Once they have loaded: a page that has not is not in the saved session of a browser that quits, however it is quit.)
const todayLoaded = async () => (await targets()).filter(t => t.url.startsWith(todayOrigin) && t.title === new URL(t.url).pathname).length;
const record = (what, ok, more = '') => { results.push(!!ok); console.log(`${ok ? 'OK  ' : 'FAIL'} ${what}${more ? ' (' + more + ')' : ''}`); };
async function until(check, why, ms = 90000, step = 500) {
  const deadline = Date.now() + ms;
  for (;;) { const value = await check(); if (value) return value; if (Date.now() > deadline) throw Error('Timed out: ' + why); await pause(step); }
}
const waited = async (f, ms) => { const t0 = Date.now(); for (;;) { if (await Promise.resolve().then(f).catch(() => false)) return Math.round((Date.now() - t0) / 100) / 10; if (Date.now() - t0 > ms) return null; await pause(1000); } };
const lines = async () => (await readFile(files.trace, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(l => { try { return JSON.parse(l); } catch { return {}; } });
const lastState = async () => (await lines()).filter(e => e.event === 'state').at(-1);
const hubOut = [];
let hub, browser;
const hubSay = line => hub.stdin.write(line + '\n');
async function hubTree() {
  await rm(files.tree, {force: true});
  hubSay('dump ' + files.tree);
  const {state} = await until(async () => { try { return JSON.parse(await readFile(files.tree, 'utf8')); } catch { return null; } }, 'the Hub dumped its tree', 20000);
  return new Map(state.nodes.map(n => [n.id, n]));
}
const hubUrls = async () => [...(await hubTree()).values()].filter(n => n.parent !== 'trash').map(n => n.content?.url ?? '');
const command = ops => hubSay('command ' + JSON.stringify({actor: {type: 'user', name: 'hub-mac'}, ops}));
const create = (id, type, parent, pos, group) => ({op: 'node.create', id, type, parent, pos, [type === 'pin' ? 'content' : 'meta']: group});

const H = [randomUUID(), randomUUID()];
const lib = H.map(p => ({space: `${p}_${randomUUID()}`, pins: Array.from({length: 8}, () => `${p}_${randomUUID()}`)}));
const accounts = await startFakeAccounts({link: async () => (await readFile(files.code, 'utf8')).trim()});
accounts.hub.role = 'client';
accounts.hub.initialized = accounts.hub.ready = true;

const common = () => [`--crescent-accounts-origin=${accounts.origin}`, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits, '--headless=new',
  '--crescent-allow-welcome-tab', '--disable-features=SystemNotifications,MacAppCodeSignClone', `--crescent-import-source-root=${join(dir, 'sources')}`];
async function start(profile, addresses = ['about:blank']) {
  await rm(join(profileDir, 'DevToolsActivePort'), {force: true});
  browser = launchTestBrowser(binary, profileDir, null, profile, common(), addresses);
}
async function port() {
  return until(async () => (await readFile(join(profileDir, 'DevToolsActivePort'), 'utf8').catch(() => '')).split('\n')[0], 'the debugger', 60000);
}
const targets = async () => (await (await fetch(`http://127.0.0.1:${await port()}/json/list`)).json()).filter(t => t.type === 'page');
async function inWelcome(expression) {
  const page = (await targets()).find(t => t.url.startsWith('chrome://crescent-welcome'));
  if (!page) return undefined;
  const cdp = await connectCDP(page.webSocketDebuggerUrl);
  try { return (await cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true, awaitPromise: true})).result.value; }
  finally { cdp.close(); }
}
async function quit() {
  const [p, path] = (await readFile(join(profileDir, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
  const socket = new WebSocket(`ws://127.0.0.1:${p}${path}`);
  await new Promise(r => socket.addEventListener('open', r, {once: true}));
  socket.send(JSON.stringify({id: 1, method: 'Browser.close'}));
  await Promise.race([browser.exited, pause(45000)]);
  await browser.stop(); await pause(1500);
}
const prefs = async folder => JSON.parse(await readFile(join(profileDir, folder, 'Preferences'), 'utf8').catch(() => '{}'));
const local = async () => JSON.parse(await readFile(join(profileDir, 'Local State'), 'utf8'));
async function folderOf(k) {
  for (const name of await readdir(profileDir)) {
    if (name !== 'Default' && !/^Profile \d+$/.test(name)) continue;
    if ((await prefs(name)).crescent?.profile_id === H[k]) return name;
  }
  return null;
}
const listing = async folder => {
  const out = [];
  for (const name of await readdir(join(profileDir, folder), {recursive: true})) {
    const s = await stat(join(profileDir, folder, name)).catch(() => null);
    if (s?.isFile()) out.push(`${name} ${s.mtimeMs}`);
  }
  return out.sort();
};
async function edit(list) {
  const seen = (await lines()).filter(e => e.event === 'qa-edits').length;
  await writeFile(files.edits, JSON.stringify(list));
  return waited(async () => (await lines()).filter(e => e.event === 'qa-edits').length > seen, 60000);
}

try {
  await mkdir(profileDir, {recursive: true, mode: 0o700});
  await mkdir(join(dir, 'sources'));
  const hubPort = await freePort();
  hub = spawn(devHub, ['--state', join(dir, 'hub'), '--host', lan.address, '--port', String(hubPort), '--auto-approve', '--no-bonjour', '--hub-mac-profile', H[0], '--hub-mac-name', 'Hub Mini', '--code-file', files.code], {stdio: ['pipe', 'pipe', 'pipe']});
  hub.stdout.on('data', d => hubOut.push(d.toString())); hub.stderr.on('data', d => hubOut.push(d.toString()));
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub made a pairing code', 20000);
  command(H.flatMap((p, k) => [create(p, 'profile', 'root', k ? 'r' : 'i', {name: k ? 'Home' : 'Work'}), create(lib[k].space, 'space', p, 'i', {name: `${k ? 'Home' : 'Work'} space`}),
    ...lib[k].pins.map((id, i) => create(id, 'pin', lib[k].space, 'm' + 'abcdefgh'[i] + 'a', {url: `https://example.com/${k}/${i}`, title: `Page ${k}-${i}`}))]));
  await until(async () => (await hubTree()).has(lib[1].pins.at(-1)), 'the Hub holds its library');

  // ---- 1. sign in on Welcome, join, get the library ----
  await start('Default');
  await pause(3000);
  {
    const version = await (await fetch(`http://127.0.0.1:${await port()}/json/version`)).json();
    const cdp = await connectCDP(version.webSocketDebuggerUrl);
    await cdp.send('Target.createTarget', {url: 'chrome://crescent-welcome/'});
    cdp.close();
  }
  await until(() => inWelcome(`!!document.getElementById('setup-email-address')`), 'Welcome: ' + (await targets()).map(t => t.url).join(' '), 60000);
  await inWelcome(`document.getElementById('setup-open-email')?.click()`);
  await pause(800);
  await inWelcome(`(() => { document.getElementById('setup-email-address').value = ${JSON.stringify(FAKE_ACCOUNT.email)}; document.getElementById('setup-password').value = ${JSON.stringify(FAKE_ACCOUNT.password)}; document.getElementById('setup-email').requestSubmit(); })()`);
  const joined = await waited(async () => { const s = await lastState(); return s && lib.every(l => s.nodes.some(n => n.id === l.pins.at(-1))); }, 180000);
  record('signed in on Welcome, joined the account\'s Hub and got both Profiles', joined !== null, joined === null ? 'welcome: ' + String(await inWelcome(`document.body.dataset.step + ' ' + document.body.innerText.slice(0, 300)`).catch(() => '?')) : joined + ' s');
  if (joined === null) throw Error('no library, nothing more can be tried. Hub: ' + hubOut.join('').split('\n').filter(l => !/tree written/.test(l)).slice(-12).join('\n') + ' accounts asked: ' + [...new Set(accounts.requests)].join(' '));
  await pause(20000);
  const second = await folderOf(1);
  record('the second Profile of the library is a Profile here', !!second && second !== 'Default', String(second));
  {
    const version = await (await fetch(`http://127.0.0.1:${await port()}/json/version`)).json();
    const cdp = await connectCDP(version.webSocketDebuggerUrl);
    const context = (await cdp.send('Target.getTargets')).targetInfos.find(t => t.type === 'page' && t.url.startsWith('chrome://crescent-welcome'))?.browserContextId;
    for (const n of [1, 2, 3]) await cdp.send('Target.createTarget', {url: todayOrigin + n, ...(context ? {browserContextId: context} : {})});
    cdp.close();
    await waited(async () => await todayLoaded() === 3, 60000);
    await pause(5000);
    record('three Today pages opened in the account\'s Profile', await todayOpen() === '1,2,3', await todayOpen());
  }
  await quit();
  // (Welcome's later pages are not the point: mark it done, as the person finishing it does.)
  for (const folder of ['Default', second]) {
    const p = await prefs(folder);
    p.crescent ??= {}; p.crescent.onboarding = {...p.crescent.onboarding, completed: true};
    await writeFile(join(profileDir, folder, 'Preferences'), JSON.stringify(p));
  }
  const state = await local();
  if (state.crescent) delete state.crescent.first_run_pending;
  await writeFile(join(profileDir, 'Local State'), JSON.stringify(state));
  record('Local State records the Profile the account is signed in on, and the pairing', Object.keys(state.crescent?.profile_accounts ?? {}).includes('Default') && Object.keys(state.crescent?.account_replicas ?? {}).length > 0,
    JSON.stringify(Object.keys(state.crescent?.profile_accounts ?? {})));

  if (process.argv.includes('--measure')) {
    // The memory of every process of the browser as the system counts it (phys_footprint, shared pages once per process), summed; and how many processes there are.
    const memory = () => {
      const pids = execFileSync('ps', ['-axo', 'pgid=,pid=']).toString().split('\n').map(l => l.trim().split(/\s+/).map(Number)).filter(([g]) => g === browser.pid).map(([, p]) => String(p));
      const out = execFileSync('footprint', pids).toString();
      const unit = {KB: 1 / 1024, MB: 1, GB: 1024};
      const mb = [...out.matchAll(/phys_footprint: (\d+) (KB|MB|GB)/g)].reduce((sum, [, n, u]) => sum + Number(n) * unit[u], 0);
      return {mb: Math.round(mb), processes: pids.length};
    };
    const runs = [];
    for (let i = 0; i < 5; i++) {
      await rm(files.trace, {force: true});
      const t0 = Date.now();
      await start(second, []);
      await until(async () => (await targets().catch(() => [])).length > 0, 'a window', 60000, 25);
      const firstMs = Date.now() - t0;
      await pause(30000);
      runs.push({firstMs, ...memory()});
      if (i < 4) await quit();
    }
    const from = (await lines()).length, marker = join(dir, 'marker');
    await writeFile(marker, '');
    await pause(120000);
    const events = (await lines()).slice(from), count = name => events.filter(e => e.event === name).length;
    const written = Number(execFileSync('sh', ['-c', `find "${profileDir}" -type f -newer "${marker}" | wc -l`]).toString().trim());
    const median = key => runs.map(r => r[key]).sort((a, b) => a - b)[2];
    console.log('MEASURE ' + JSON.stringify({firstPageMs: median('firstMs'), footprintMb: median('mb'), processes: median('processes'), runs, quiet: {looks: count('look'), pulls: count('pull'), applied: count('applied'), published: count('published'), filesWritten: written}}));
    await quit();
    record('measured', true);
    throw {done: true};
  }

  // ---- 2. a window of the second Profile only ----
  const fromHub = async (tag, k) => {
    const url = `https://example.com/from-hub/${tag}`;
    command([create(`${H[k]}_${randomUUID()}`, 'pin', lib[k].space, 'n' + tag, {url, title: tag})]);
    return waited(async () => (await lastState())?.nodes.some(n => n.url === url), 90000);
  };
  const toHub = async (tag, k) => {
    const url = `https://example.com/from-here/${tag}`;
    if ((await edit([{op: 'create', type: 'pin', id: randomUUID(), profile: H[k], parent: lib[k].space, url, title: tag}])) === null) return null;
    return waited(async () => (await hubUrls()).includes(url), 90000);
  };
  await rm(files.trace, {force: true});
  await start(second);
  const arrived = await fromHub('launch', 1);
  record('started with a window of the second Profile only: what changes on the Hub arrives in it', arrived !== null, arrived === null ? 'not within 90 s' : arrived + ' s');
  const sent = await toHub('launch', 1);
  record('... and what is pinned in it reaches the Hub', sent !== null, sent === null ? 'not sent' : sent + ' s');
  record('... the account\'s Profile was loaded with no window of it (trace)', (await lines()).some(e => e.event === 'account-launch'), '');
  const version = await (await fetch(`http://127.0.0.1:${await port()}/json/version`)).json();
  const inspector = await connectCDP(version.webSocketDebuggerUrl);
  const contexts = new Set((await inspector.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page').map(t => t.browserContextId));
  inspector.close();
  record('... and no window of the account\'s Profile was made: every page is of one Profile', contexts.size === 1, `${contexts.size} Profile(s) have pages`);
  await edit([{op: 'open-window', profile: 'Default'}]);
  await pause(3000);
  command([create(`${H[0]}_${randomUUID()}`, 'pin', lib[0].space, 'nother', {url: 'https://example.com/from-hub/work', title: 'work'})]);
  const work = await waited(async () => (await lastState())?.nodes.some(n => n.url === 'https://example.com/from-hub/work'), 90000);
  record('the account\'s own Profile gets its changes once a window of it opens', work !== null, work === null ? '' : work + ' s');
  await waited(async () => await todayOpen() === '1,2,3', 60000);
  record('... and its Today pages are back, though it was loaded with no window', await todayOpen() === '1,2,3', await todayOpen());
  await quit();

  // ---- 3. two Profiles signed in to the same account ----
  await mkdir(join(profileDir, second, 'Crescent Cloud'), {recursive: true});
  await cp(join(profileDir, 'Default', 'Crescent Cloud', 'session'), join(profileDir, second, 'Crescent Cloud', 'session'));
  const both = await local();
  both.crescent.profile_accounts[second] = both.crescent.profile_accounts.Default;
  await writeFile(join(profileDir, 'Local State'), JSON.stringify(both));
  await rm(files.trace, {force: true});
  await start('Default');
  await pause(3000);
  await edit([{op: 'open-window', profile: second}]).catch(() => {});
  await pause(8000);
  const twoIn = await fromHub('two', 1);
  record('two Profiles signed in to one account: sync goes on, to here', twoIn !== null, twoIn === null ? 'not within 90 s' : twoIn + ' s');
  const twoOut = await toHub('two', 1);
  record('... and from here', twoOut !== null, twoOut === null ? 'not sent' : twoOut + ' s');
  await quit();

  // ---- 4. a person who does not sync ----
  const plain = join(dir, 'plain');
  for (const folder of ['Default', 'Profile 1']) {
    await mkdir(join(plain, folder), {recursive: true, mode: 0o700});
    await writeFile(join(plain, folder, 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}}}));
  }
  const before = (await readdir(join(plain, 'Profile 1'), {recursive: true})).sort().join();
  const beforeMtime = (await stat(join(plain, 'Profile 1', 'Preferences'))).mtimeMs;
  const other = launchTestBrowser(binary, plain, null, 'Default', [`--crescent-accounts-origin=${accounts.origin}`, '--headless=new', '--disable-features=SystemNotifications,MacAppCodeSignClone'], ['about:blank']);
  await pause(45000);
  const after = (await readdir(join(plain, 'Profile 1'), {recursive: true})).sort().join();
  const afterMtime = (await stat(join(plain, 'Profile 1', 'Preferences'))).mtimeMs;
  await other.stop(); await pause(1500);
  record('a person who does not sync: the other Profile is not loaded and nothing is written in it', before === after && beforeMtime === afterMtime, before === after ? '' : 'files: ' + after);
} catch (error) {
  if (!error.done) record('the run went to its end', false, String(error.message ?? error).slice(0, 1500));
} finally {
  console.log(`\n${results.filter(Boolean).length} of ${results.length} checks passed; data in ${dir}`);
  try { await browser?.stop(); } catch {}
  try { hubSay('quit'); await pause(500); hub?.kill('SIGTERM'); } catch {}
  await accounts.close();
  site.close();
  process.exit(results.every(Boolean) ? 0 : 1);
}
