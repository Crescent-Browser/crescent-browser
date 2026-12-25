// Copyright 2026 Crescent Authors. MIT License.
// What a Profile with no window must never do (docs/plans/all-profiles-sync.md, section 9): send over newer data, speak for another account, use a read that is out of date, write the Profile's lists,
// or duplicate things whose ids were lost. Starts as chromium-account-launch-qa.mjs does: a signed-in computer joined to its account's Hub, two Profiles.
// macOS only, throwaway data.
// Usage: node tools/chromium-all-profiles-risk-qa.mjs <browser binary> --dev-hub <crescent_dev_hub binary> [--only account,cache,readonly,ids,pack]
import {execFileSync, spawn} from 'node:child_process';
import {createHash, generateKeyPairSync, randomUUID, sign} from 'node:crypto';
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
// (the second Profile's pins have ids of a phone's making: the browser's own id for each is not the Hub's)
const lib = H.map((p, k) => ({space: `${p}_${randomUUID()}`, pins: Array.from({length: 8}, (_, i) => k ? `phone-pin-${i}-${p.slice(0, 8)}` : `${p}_${randomUUID()}`)}));
const only = flag('--only')?.split(',');
const wants = name => !only || only.includes(name);
const accounts = await startFakeAccounts({link: async () => (await readFile(files.code, 'utf8')).trim()});
accounts.hub.role = 'client';
accounts.hub.initialized = accounts.hub.ready = true;

const common = () => [`--crescent-accounts-origin=${accounts.origin}`, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits, '--headless=new',
  '--crescent-allow-welcome-tab', '--disable-features=SystemNotifications,MacAppCodeSignClone', `--crescent-import-source-root=${join(dir, 'sources')}`];
async function start(profile, addresses = ['about:blank'], extra = []) {
  await rm(join(profileDir, 'DevToolsActivePort'), {force: true});
  browser = launchTestBrowser(binary, profileDir, null, profile, [...common(), ...extra], addresses);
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
  await port();  // (a browser asked to quit right after its start may not have said where it listens yet)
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

  const paths = {local: join(profileDir, 'Local State'), prefs: folder => join(profileDir, folder, 'Preferences')};
  const writePrefs = async (folder, change) => { const p = await prefs(folder); change(p.crescent); await writeFile(paths.prefs(folder), JSON.stringify(p)); };
  const hubPins = async () => [...(await hubTree()).values()].filter(n => n.type === 'pin' && n.parent !== 'trash');
  // A second library state on disk: the copy of the second Profile as it is now, to put back later.
  const run = async (profile, seconds) => { await rm(files.trace, {force: true}); await start(profile); await pause(seconds * 1000); await quit(); };

  if (wants('readonly')) {
    // The account's Profile is loaded at launch with no window; its folder list names a Space its Space list lacks. Nothing of it may be rewritten.
    const orphan = randomUUID();
    await writePrefs('Default', c => { c.sidebar_folders = {version: 1, folders: [{id: orphan, name: 'Orphan', space_id: randomUUID(), parent_id: ''}]}; });
    await run(second, 45);
    const after = (await prefs('Default')).crescent.sidebar_folders;
    record('[readonly] a Profile with no window is not rewritten: its folder records are still there', !!after?.folders?.some(f => f.id === orphan), JSON.stringify(after ?? null).slice(0, 120));
    await writePrefs('Default', c => { delete c.sidebar_folders; });
  }

  if (wants('ids')) {
    // ids.json is lost (both copies) while the second Profile has no window.
    const client = (await readdir(profileDir)).find(n => n.startsWith('Crescent Sync Client'));
    const before = (await hubPins()).length;
    for (const name of await readdir(join(profileDir, client), {recursive: true})) if (/(^|\/)ids[^/]*\.json/.test(name)) await rm(join(profileDir, client, name), {force: true});
    await run('Default', 75);
    const urls = (await hubPins()).map(n => n.content?.url);
    record('[ids] with ids.json lost, a Profile with no window makes nothing twice', urls.length === new Set(urls).size && urls.length === before, `${before} pins before, ${urls.length} after, ${urls.length - new Set(urls).size} doubled`);
  }

  if (wants('cache')) {
    // Every Profile is read from the disk at the start; then both are loaded, the second is changed and closed. No read from before may be sent.
    await rm(files.trace, {force: true});
    await start('Default');
    await pause(15000);
    await edit([{op: 'open-window', profile: second}]);
    await pause(6000);
    const newName = 'Renamed after the first read ' + Math.floor(Math.random() * 1e6);
    const url = 'https://example.com/pinned-after-the-first-read';
    await edit([{op: 'rename', type: 'space', id: lib[1].space, profile: H[1], name: newName}, {op: 'create', type: 'pin', id: randomUUID(), profile: H[1], parent: lib[1].space, url, title: 'late'}]);
    await until(async () => { const t = await hubTree(); return t.get(lib[1].space)?.meta?.name === newName && [...t.values()].some(n => n.content?.url === url); }, 'the change is on the Hub', 90000);
    await edit([{op: 'close-windows', profile: second}]);
    const reverted = await waited(async () => { const t = await hubTree(); return t.get(lib[1].space)?.meta?.name !== newName || ![...t.values()].some(n => n.content?.url === url && n.parent !== 'trash'); }, 45000);
    record('[cache] after it closes, a change made while it was open is never taken back', reverted === null, reverted === null ? '' : `taken back after ${reverted} s`);
    await quit();
  }

  if (wants('pack')) {
    // A blocking pack of this test's own, from a loopback server: the Profile loaded with no window is given none; the one with a window is, and so is the first once it has a window.
    process.env.CRESCENT_DNR_APP = binary;
    process.env.CRESCENT_DNR_WORK = join(dir, 'pack');
    const H2 = await import('../research/content-blocking/dnr-measurement/harness.mjs');
    const folder = join(dir, 'pack', 'stand-in');
    await mkdir(folder, {recursive: true});
    await writeFile(join(folder, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'Stand-in Pack', version: '1.0.0', permissions: ['declarativeNetRequest', 'storage']}));
    const made = await H2.packCrx(folder, null);
    const id = await H2.crxId(made.crx), body = await readFile(made.crx);
    const {privateKey, publicKey} = generateKeyPairSync('ed25519');
    const payload = Buffer.from(JSON.stringify({type: 'crescent-blocking-pack', schemaVersion: 1, sequence: 1, packId: id, minAppVersion: '0.0.1',
      pack: {version: '1.0.0', url: 'https://pack.invalid.example/pack.crx', size: body.length, sha256: createHash('sha256').update(body).digest('hex')}}));
    const manifest = JSON.stringify({payload: payload.toString('base64'), signatures: [{keyId: 'test-only-pack', signature: sign(null, payload, privateKey).toString('base64')}]});
    const server = createHttpServer((req, res) => req.url === '/pack-manifest.json' ? res.writeHead(200).end(manifest) : req.url === '/pack.crx' ? res.writeHead(200).end(body) : res.writeHead(404).end());
    await new Promise(r => server.listen(0, '127.0.0.1', r));
    const switches = [`--crescent-blocking-pack-id=${id}`, `--crescent-blocking-pack-url=http://127.0.0.1:${server.address().port}/pack-manifest.json`,
      `--crescent-blocking-pack-key=test-only-pack:${publicKey.export({type: 'spki', format: 'der'}).subarray(-32).toString('base64')}`];
    const has = folderName => stat(join(profileDir, folderName, 'Extensions', id)).then(() => true, () => false);
    await start(second, ['about:blank'], switches);
    await waited(() => has(second), 90000);
    await pause(30000);
    record('[pack] the Profile with a window has the pack; the one loaded with no window was given none', await has(second) && !await has('Default'), `with a window ${await has(second)}, with none ${await has('Default')}`);
    await quit();
    await start('Default', ['about:blank'], switches);
    record('[pack] it is given the pack once it has a window', await waited(() => has('Default'), 90000) !== null);
    await quit();
    server.close();
  }

  if (wants('account')) {
    // The second Profile (linked under this account) is signed in to another account now, and is not loaded. Nothing of it may be sent.
    const other = {email: 'other-qa@example.invalid', password: 'synthetic-other-password', token: 'sessionTokenOtherQa12345678901', id: 'acct-other-qa', name: 'Other QA'};
    const theirs = await startFakeAccounts({account: other});
    const otherDir = join(dir, 'other');
    await mkdir(otherDir, {recursive: true, mode: 0o700});
    const b = launchTestBrowser(binary, otherDir, null, 'Default', [`--crescent-accounts-origin=${theirs.origin}`, '--headless=new', '--crescent-allow-welcome-tab', '--disable-features=SystemNotifications,MacAppCodeSignClone']);
    const otherPort = await until(async () => (await readFile(join(otherDir, 'DevToolsActivePort'), 'utf8').catch(() => '')).split('\n')[0], 'the other browser', 60000);
    const version = await (await fetch(`http://127.0.0.1:${otherPort}/json/version`)).json();
    const cdp = await connectCDP(version.webSocketDebuggerUrl);
    const {targetId} = await cdp.send('Target.createTarget', {url: 'chrome://crescent-welcome/'});
    const {sessionId} = await cdp.send('Target.attachToTarget', {targetId, flatten: true});
    const ask = async e => (await cdp.send('Runtime.evaluate', {expression: e, returnByValue: true, userGesture: true}, sessionId)).result.value;
    await until(() => ask(`!!document.getElementById('setup-email-address')`), 'Welcome', 60000);
    await ask(`document.getElementById('setup-open-email')?.click()`);
    await pause(800);
    await ask(`(() => { document.getElementById('setup-email-address').value = ${JSON.stringify(other.email)}; document.getElementById('setup-password').value = ${JSON.stringify(other.password)}; document.getElementById('setup-email').requestSubmit(); })()`);
    await until(() => stat(join(otherDir, 'Default', 'Crescent Cloud', 'session')).then(() => true, () => false), 'the other account is signed in', 60000);
    await pause(3000);
    cdp.close(); await b.stop(); await theirs.close();
    await mkdir(join(profileDir, second, 'Crescent Cloud'), {recursive: true});
    await cp(join(otherDir, 'Default', 'Crescent Cloud', 'session'), join(profileDir, second, 'Crescent Cloud', 'session'));
    const state = await local();
    state.crescent.profile_accounts[second] = other.id;
    await writeFile(paths.local, JSON.stringify(state));
    const url = 'https://example.com/belongs-to-the-other-account';
    await writePrefs(second, c => { c.kept_pins.push({id: randomUUID(), url, space: c.workspace_registry.spaces[0].id, title: 'theirs'}); });
    await run('Default', 75);
    record('[account] nothing of a Profile that is signed in to another account is sent', !(await hubUrls()).includes(url), '');
    // With two accounts on this computer sync stops as a whole; when the other one is signed out, it goes on and nothing that waited is lost.
    const fromHub = 'https://example.com/added-on-the-hub-meanwhile', mine = 'https://example.com/pinned-here-meanwhile';
    command([create(`${H[0]}_${randomUUID()}`, 'pin', lib[0].space, 'n', {url: fromHub, title: 'from the Hub'})]);
    await writePrefs('Default', c => { c.kept_pins.push({id: randomUUID(), url: mine, space: c.workspace_registry.spaces[0].id, title: 'mine'}); });
    await run('Default', 45);
    record('[account] while two accounts are here nothing moves either way', !(await hubUrls()).includes(mine) && !JSON.stringify((await prefs('Default')).crescent.kept_pins).includes(fromHub));
    await rm(join(profileDir, second, 'Crescent Cloud', 'session'), {force: true});
    const after = await local();
    delete after.crescent.profile_accounts[second];
    await writeFile(paths.local, JSON.stringify(after));
    await run('Default', 75);
    record('[account] with one account again, both changes arrive', (await hubUrls()).includes(mine) && JSON.stringify((await prefs('Default')).crescent.kept_pins).includes(fromHub));
  }
} catch (error) {
  record('the run went to its end', false, String(error.message ?? error).slice(0, 1500));
} finally {
  console.log(`\n${results.filter(Boolean).length} of ${results.length} checks passed; data in ${dir}`);
  try { await browser?.stop(); } catch {}
  try { hubSay('quit'); await pause(500); hub?.kill('SIGTERM'); } catch {}
  await accounts.close();
  site.close();
  process.exit(results.every(Boolean) ? 0 : 1);
}
