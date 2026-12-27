// Copyright 2026 Crescent Authors. MIT License.
// What a Profile with no window must never do (docs/plans/all-profiles-sync.md, section 9): send over newer data, speak for another account, use a read that is out of date, write the Profile's lists,
// or duplicate things whose ids were lost; and that sync goes on, or stops, with the right account. Starts as chromium-account-launch-qa.mjs does: a signed-in computer joined to its account's Hub, two Profiles.
// macOS only, throwaway data. With --look <program> the browser has real windows, and at each state of Settings > Account worth a picture the program is run with that state's name and the browser's process id.
// Usage: node tools/chromium-all-profiles-risk-qa.mjs <browser binary> --dev-hub <crescent_dev_hub binary> [--look <program>] [--backwards] [--only readonly,ids,gone-elsewhere,pin-and-close,files-of-yesterday,ids-old,deleted-place,own-form,imported,marker,crash,crash-tabs,stale-record,takes-over,cache,pack,account,left-account,all-ended,other-account-ends,dead-session,delete-account-profile]
// Every scenario starts from the same copy of the computer and the Hub, so they may run in any order: as in this file, --backwards, or as --only names them.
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
import {FAKE_ACCOUNT, savedSession, startFakeAccounts} from './welcome-fake-accounts.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const devHub = flag('--dev-hub');
if (!devHub) throw Error('Give --dev-hub <crescent_dev_hub binary>.');
const lan = Object.values(networkInterfaces()).flat().find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address));
if (!lan) throw Error('This test needs a private IPv4 address on this computer.');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '127.0.0.1', () => { const {port} = s.address(); s.close(() => done(port)); }); });
const dir = await mkdtemp(join(tmpdir(), 'crescent-account-launch-'));
const files = {code: join(dir, 'code.txt'), trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json'), deletions: join(dir, 'deletions'), tree: join(dir, 'hub-tree.json')};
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
const hubPort = await freePort();
async function startHub() {
  await rm(files.code, {force: true});
  hub = spawn(devHub, ['--state', join(dir, 'hub'), '--host', lan.address, '--port', String(hubPort), '--auto-approve', '--no-bonjour', '--hub-mac-profile', H[0], '--hub-mac-name', 'Hub Mini', '--code-file', files.code], {stdio: ['pipe', 'pipe', 'pipe']});
  hub.stdout.on('data', d => hubOut.push(d.toString())); hub.stderr.on('data', d => hubOut.push(d.toString()));
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub made a pairing code', 20000);
}
async function stopHub() {
  const gone = new Promise(r => hub.once('exit', r));
  hub.kill('SIGCONT');
  hubSay('quit');
  if (!await Promise.race([gone.then(() => true), pause(10000)])) throw Error('The Hub did not quit');
}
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
// (and a Space and folders of a phone's making, with a page in each)
const phone = {space: `phone-space-${H[1].slice(0, 8)}`, spacePin: `phone-space-pin-${H[1].slice(0, 8)}`, spare: `phone-spare-${H[1].slice(0, 8)}`, folders: [0, 1].map(i => `phone-folder-${i}-${H[1].slice(0, 8)}`), folderPins: [0, 1].map(i => `phone-folder-pin-${i}-${H[1].slice(0, 8)}`)};
const only = flag('--only')?.split(',');
const scenarios = [];
const scenario = (names, run) => scenarios.push({names, run});
const accounts = await startFakeAccounts({ownTokens: true, link: async () => (await readFile(files.code, 'utf8')).trim()});
accounts.hub.role = 'client';
accounts.hub.initialized = accounts.hub.ready = true;

const common = () => [`--crescent-accounts-origin=${accounts.origin}`, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits, '--crescent-profile-deletion-qa=' + files.deletions, ...(flag('--look') ? [] : ['--headless=new']),
  '--crescent-allow-welcome-tab', '--disable-features=SystemNotifications,MacAppCodeSignClone', `--crescent-import-source-root=${join(dir, 'sources')}`, `--crescent-config-dir=${join(dir, 'config')}`];  // (one config folder for all starts: the keys move there)
async function start(profile, addresses = ['about:blank'], extra = []) {
  await rm(join(profileDir, 'DevToolsActivePort'), {force: true});
  browser = launchTestBrowser(binary, profileDir, null, profile, [...common(), ...extra], addresses);
}
const look = async state => { if (flag('--look')) { await pause(2000); execFileSync(flag('--look'), [state, String(browser.pid)], {stdio: 'inherit'}); } };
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
// What the person presses. The browser takes it only while a Profile is linked, or is asked about: nothing taken is no press, so the scenario ends there.
async function edit(list) {
  const taken = async () => (await lines()).filter(e => e.event === 'qa-edits' || e.event === 'choice').length;  // (the answer to the one question, given while nothing is linked, has an event of its own)
  const seen = await taken();
  await writeFile(files.edits, JSON.stringify(list));
  await until(async () => await taken() > seen, 'the browser did ' + list.map(one => one.op).join(), 60000);
}

try {
  await mkdir(profileDir, {recursive: true, mode: 0o700});
  await mkdir(join(dir, 'sources'));
  await startHub();
  command(H.flatMap((p, k) => [create(p, 'profile', 'root', k ? 'r' : 'i', {name: k ? 'Home' : 'Work'}), create(lib[k].space, 'space', p, 'i', {name: `${k ? 'Home' : 'Work'} space`}),
    ...lib[k].pins.map((id, i) => create(id, 'pin', lib[k].space, 'm' + 'abcdefgh'[i] + 'a', {url: `https://example.com/${k}/${i}`, title: `Page ${k}-${i}`}))]));
  command([create(phone.space, 'space', H[1], 'r', {name: 'Phone space'}), create(phone.spacePin, 'pin', phone.space, 'i', {url: 'https://example.com/phone-space', title: 'In the phone space'}), create(phone.spare, 'space', H[1], 't', {name: 'Spare'}),
    ...phone.folders.flatMap((id, i) => [create(id, 'folder', lib[1].space, `f${'ab'[i]}`, {name: `Phone folder ${i}`}), create(phone.folderPins[i], 'pin', id, 'i', {url: `https://example.com/phone-folder/${i}`, title: `In phone folder ${i}`})])]);
  await until(async () => (await hubTree()).has(phone.folderPins[1]), 'the Hub holds its library');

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
  const joined = await waited(async () => { const s = await lastState(); return s && lib.every(l => s.nodes.some(n => n.id === l.pins.at(-1))) && s.nodes.some(n => n.id === phone.folderPins[1]) && s.nodes.some(n => n.id === phone.spacePin); }, 180000);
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
  const run = async (profile, seconds) => { await rm(files.trace, {force: true}); await start(profile); await pause(seconds * 1000); await quit(); };

  scenario(['readonly'], async () => {
    // The account's Profile is loaded at launch with no window; its folder list names a Space its Space list lacks. Nothing of it may be rewritten.
    const orphan = randomUUID();
    await writePrefs('Default', c => { c.sidebar_folders = {version: 1, folders: [{id: orphan, name: 'Orphan', space_id: randomUUID(), parent_id: ''}]}; });
    await run(second, 45);
    const after = (await prefs('Default')).crescent.sidebar_folders;
    record('[readonly] a Profile with no window is not rewritten: its folder records are still there', !!after?.folders?.some(f => f.id === orphan), JSON.stringify(after ?? null).slice(0, 120));
  });

  // Everything the Hub has live or in its Trash, but the open tabs: what a run that changes nothing must leave exactly as it is.
  const shape = async () => new Map([...(await hubTree()).values()].filter(n => n.type !== 'tab' && !n.held).map(n => [n.id, JSON.stringify([n.type, n.parent, n.meta ?? null, n.content ?? null])]));
  const changes = (was, now) => [...new Set([...was.keys(), ...now.keys()])].filter(id => was.get(id) !== now.get(id)).map(id => `${id.slice(-14)}: ${was.get(id) ?? 'nothing'} -> ${now.get(id) ?? 'nothing'}`);
  const syncFiles = async pattern => { const client = (await readdir(profileDir)).find(n => n.startsWith('Crescent Sync Client')); return (await readdir(join(profileDir, client), {recursive: true})).filter(n => pattern.test(n)).map(n => join(profileDir, client, n)); };
  const lose = async pattern => { for (const file of await syncFiles(pattern)) await rm(file, {force: true}); };
  const sent = async () => (await lines()).filter(e => e.event === 'published' && !e.error).length;
  // Started, left until it has sent (or for `most` seconds) and a while longer, and quit.
  const runUntilSent = async (profile, more = 25, most = 75) => { await rm(files.trace, {force: true}); await start(profile); await waited(async () => await sent() > 0, most * 1000); await pause(more * 1000); await quit(); };
  // Started, and quit when `check` holds: how long it took, null when it never did.
  const runUntil = async (profile, check, ms = 90000) => { await rm(files.trace, {force: true}); await start(profile); const took = await waited(check, ms); await quit(); return took; };
  const took = seconds => seconds === null ? 'never' : seconds + ' s';
  const hubHasUrl = async url => (await hubUrls()).includes(url);
  // What Settings says of a Profile (the trace's last "profiles").
  const settingsSays = async folder => { const last = (await lines()).filter(e => e.event === 'profiles').at(-1); return {phase: last?.phase, differ: last?.differ ?? '', ...(last?.lines ?? []).find(l => l.folder === folder)}; };
  const pinOnDisk = (url, more = {}) => ({id: randomUUID(), url, title: 'on disk', ...more});

  scenario(['ids'], async () => {
    // ids.json is lost (both copies) while the second Profile has no window: read with its pins, and only listed (what an older build left has no list of pins). Then a window opens.
    const kept = await readFile(paths.prefs(second), 'utf8');
    for (const listed of [false, true]) {
      const what = listed ? 'a Profile that is only listed' : 'a Profile read with no window';
      const was = await shape();
      const others = async () => changes(was, await shape()).filter(d => !d.includes('Page 0-') && !d.includes('Page 1-'));  // (a page that a window shows gets its own title)
      if (listed) await writePrefs(second, c => { delete c.kept_pins; });
      await lose(/(^|\/)ids[^/]*\.json/);
      await runUntilSent('Default');
      let diff = await others();
      record(`[ids] with ids.json lost, ${what} makes nothing twice and changes nothing: Spaces, folders and pins`, diff.length === 0, diff.slice(0, 4).join(' | '));
      if (listed) await writeFile(paths.prefs(second), kept);
      await runUntilSent(second, 35);
      diff = await others();
      record(`[ids] and nor does the window that opens after`, diff.length === 0, diff.slice(0, 4).join(' | '));
    }
    // published.json lost, and the Hub has moved on: an old name does not come back, nor a Space that was trashed elsewhere with no mark (v0.1.5, a phone). With no window, read with its pins and only listed; and
    // then with a window: this computer does not know what was changed here, so the Hub's names stand there too.
    command([{op: 'node.setMeta', id: lib[1].space, meta: {name: 'Newer elsewhere'}}, {op: 'node.trash', id: phone.spare}]);
    await until(async () => (await hubTree()).get(phone.spare)?.parent === 'trash', 'the Hub has the newer name');
    const was = await shape();
    const diffNow = async () => changes(was, await shape()).filter(d => !d.includes('Page 0-') && !d.includes('Page 1-'));  // (a page that a window shows gets its own title)
    for (const listed of [false, true]) {
      if (listed) await writePrefs(second, c => { delete c.kept_pins; });
      await lose(/(^|\/)published[^/]*\.json/);
      await runUntilSent('Default');
      const diff = await diffNow();
      record(`[ids] with published.json lost, a Profile ${listed ? 'that is only listed' : 'read with no window'} writes over nothing newer and brings nothing out of the Trash`, diff.length === 0, diff.slice(0, 4).join(' | '));
    }
    await writeFile(paths.prefs(second), kept);
    await lose(/(^|\/)published[^/]*\.json/);
    await runUntilSent(second, 35);
    const diff = await diffNow(), registry = (await prefs(second)).crescent.workspace_registry.spaces.map(one => one.name);
    record('[ids] and with a window the Hub\'s names stand, here too', diff.length === 0 && registry.includes('Newer elsewhere') && !registry.includes('Home space'), [...diff.slice(0, 3), registry.join(', ')].join(' | '));
  });

  // A pin of the second Profile, by its address: on this computer's disk, and live on the Hub under any id.
  const onDisk = async url => ((await prefs(second)).crescent.kept_pins ?? []).some(one => one.url === url);
  const elsewhere = async (what, id, url) => {  // `id` goes away on the Hub in one of the ways a page goes
    const mark = 'rmark' + Buffer.from('elsewhere' + what).toString('hex') + createHash('sha256').update(H[1]).digest('hex').slice(0, 16) + 'z';
    command([what === 'marked' ? {op: 'node.trash', id, pos: mark} : {op: 'node.trash', id}]);
    if (what === 'purged') command([{op: 'node.purge', id}]);
    await until(async () => { const node = (await hubTree()).get(id); return what === 'purged' ? !node : node?.parent === 'trash'; }, `${url} is ${what} on the Hub`);
  };

  scenario(['gone-elsewhere'], async () => {
    // Pages go elsewhere (deleted with a mark, with none, purged) while the Profile has no window here, with what this computer knows of it whole, and lost. They do not come back, under their own id or another.
    for (const lost of [false, true]) {
      const made = ['marked', 'unmarked', 'purged'].map(what => ({what, id: `${H[1]}_${randomUUID()}`, url: `https://example.com/gone/${what}${lost ? '-lost' : ''}`}));
      command(made.map((one, i) => create(one.id, 'pin', lib[1].space, `w${'abc'[i]}${lost ? 'x' : 'a'}`, {url: one.url, title: one.what})));
      await runUntil(second, async () => { for (const one of made) if (!await onDisk(one.url)) return false; return true; });
      record(`[gone-elsewhere] three pages are here${lost ? ' (published.json is lost next)' : ''}`, (await Promise.all(made.map(one => onDisk(one.url)))).every(Boolean));
      for (const one of made) await elsewhere(one.what, one.id, one.url);
      if (lost) await lose(/(^|\/)published[^/]*\.json/);
      await runUntilSent('Default', 30);
      record('[gone-elsewhere] none of them is sent again with no window', !(await hubUrls()).some(url => made.some(one => one.url === url)), (await hubUrls()).filter(url => url.includes('/gone/')).join(' '));
      await runUntilSent(second, 35);
      record('[gone-elsewhere] nor with one, and they are gone here', !(await hubUrls()).some(url => made.some(one => one.url === url)) && !(await Promise.all(made.map(one => onDisk(one.url)))).some(Boolean),
        [...(await hubUrls()).filter(url => url.includes('/gone/')), ...await Promise.all(made.map(async one => await onDisk(one.url) ? one.what + ' is here' : ''))].join(' ').trim().slice(0, 200));
    }
  });

  // The keys: the browser's own commands, each on Ctrl+Shift and a function key (chromium-crash-fixture.mjs has the same table: the command, the Windows key code, the macOS key code).
  const KEYS = {pin: [35013, 'F11', 122, 103], closeWindow: [34012, 'F4', 115, 118]};
  const bindKeys = async () => {
    const state = await local();
    state.crescent.shortcut_overrides = {version: 2, bindings: Object.fromEntries(Object.values(KEYS).map(([id, , key]) => [String(id), {key, modifiers: 2 | 4, priority: 'browser'}]))};
    delete state.crescent.shortcut_overrides_moved;
    await writeFile(paths.local, JSON.stringify(state));
  };
  const press = async (command, url) => {
    const page = await until(async () => (await targets()).find(t => t.url === url), 'the page ' + url, 30000);
    const cdp = await connectCDP(page.webSocketDebuggerUrl);
    const [, key, windowsVirtualKeyCode, nativeVirtualKeyCode] = KEYS[command];
    await cdp.send('Page.bringToFront');
    for (const type of ['rawKeyDown', 'keyUp']) cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode, nativeVirtualKeyCode, key, code: key}).catch(() => {});
    await pause(700);
    cdp.close();
  };

  scenario(['pin-and-close'], async () => {
    // What a person does every day: a page is open, and shown on their other computers; they pin it with the key (Cmd+D's command) and close the window. The pin is on the Hub with no window, and stays there.
    await bindKeys();
    for (const how of ['the window', 'the browser']) {
      const url = todayOrigin + (how === 'the window' ? 'pinned-then-window' : 'pinned-then-quit');
      await rm(files.trace, {force: true});
      await start(second, [url]);
      const row = async () => [...(await hubTree()).values()].find(n => n.content?.url === url && n.parent !== 'trash');
      const shared = await waited(async () => (await row())?.type === 'tab', 90000);
      if (how === 'the window') { await edit([{op: 'open-window', profile: 'Default'}]); await pause(3000); }
      await press('pin', url);
      let seconds;
      if (how === 'the window') {
        await press('closeWindow', url).catch(() => {});
        seconds = await waited(async () => (await row())?.type === 'pin', 45000);
        record('[pin-and-close] a page that was shared as an open tab, pinned with the key, and its window closed at once: a pin on the Hub with no window of its Profile', shared !== null && seconds !== null, `shared ${took(shared)}, a pin ${took(seconds)}`);
        await pause(20000);
        await quit();
      } else {
        await quit();
        seconds = await runUntil('Default', async () => (await row())?.type === 'pin');
        record('[pin-and-close] and one whose browser was quit at once is a pin after the next start, with a window of another Profile', shared !== null && seconds !== null, `shared ${took(shared)}, a pin ${took(seconds)}`);
      }
      const now = await row();
      record('[pin-and-close] it is there once, in its Space, and on this computer\'s disk', now?.type === 'pin' && !String(now.parent).startsWith('today:') && (await hubUrls()).filter(one => one === url).length === 1 && await onDisk(url), JSON.stringify([now?.type, now?.parent]));
    }
  });

  scenario(['files-of-yesterday'], async () => {
    // The second Profile's Preferences, or published.json, are put back from yesterday: with no window nothing of a day is undone, and with one the Profile is as the day left it.
    await bindKeys();
    const spaceName = async () => (await prefs(second)).crescent.workspace_registry.spaces.map(one => one.name).join();
    const local = todayOrigin + 'made-today', far = `https://example.com/made-elsewhere-today`, moved = lib[1].pins[5];
    await runUntilSent(second, 20);
    const yesterday = {prefs: await readFile(paths.prefs(second), 'utf8'), record: await Promise.all((await syncFiles(/(^|\/)published[^/]*\.json/)).map(async file => [file, await readFile(file, 'utf8')]))};
    // The day: a page pinned here, and a rename, a move and a page elsewhere, all of it told to everybody.
    await rm(files.trace, {force: true});
    await start(second, [local]);
    await until(async () => (await targets()).some(t => t.url === local), 'the page');
    await pause(5000);
    await press('pin', local);
    command([{op: 'node.setMeta', id: lib[1].space, meta: {name: 'Home of today'}}, {op: 'node.move', id: moved, parent: phone.space, pos: 'q'}, create(`${H[1]}_${randomUUID()}`, 'pin', lib[1].space, 'x', {url: far, title: 'Made elsewhere'})]);
    const day = await waited(async () => (await hubUrls()).includes(local) && (await spaceName()).includes('Home of today') && await onDisk(far), 90000);
    await pause(15000);
    await quit();
    const today = {prefs: await readFile(paths.prefs(second), 'utf8'), record: await Promise.all((await syncFiles(/(^|\/)published[^/]*\.json/)).map(async file => [file, await readFile(file, 'utf8')]))};
    const was = await shape(), here = async () => (await spaceName()).includes('Home of today') && await onDisk(far) && await onDisk(local);
    record('[files-of-yesterday] a day passed: a page pinned here, a rename, a move and a page elsewhere', day !== null && await here(), took(day));
    const diffNow = async () => changes(was, await shape()).filter(d => !d.includes('Page 1-') && !d.includes('Page 0-'));
    for (const [what, back] of [['the Preferences', async () => writeFile(paths.prefs(second), yesterday.prefs)], ['published.json', async () => { for (const [file, text] of yesterday.record) await writeFile(file, text); }]]) {
      await writeFile(paths.prefs(second), today.prefs);
      for (const [file, text] of today.record) await writeFile(file, text);
      await back();
      await runUntilSent('Default', 30);
      let diff = await diffNow();
      record(`[files-of-yesterday] with ${what} of yesterday nothing of the day is undone, with no window`, diff.length === 0, diff.slice(0, 4).join(' | '));
      await runUntilSent(second, 40);
      diff = await diffNow();
      record(`[files-of-yesterday] nor with one, and here it is as the day left it`, diff.length === 0 && await here(), [...diff.slice(0, 4), await spaceName(), String(await onDisk(far)), String(await onDisk(local))].join(' | '));
      today.prefs = await readFile(paths.prefs(second), 'utf8');
      today.record = await Promise.all((await syncFiles(/(^|\/)published[^/]*\.json/)).map(async file => [file, await readFile(file, 'utf8')]));
    }
  });

  scenario(['ids-old'], async () => {
    // ids.json is a day old (both copies, put back from a backup): it does not know the Space, the folders and the pins of another device's making that came since. The second Profile has no window: read with its
    // pins, and only listed. Then a window opens. And what is really new in it is still sent with no window.
    const kept = await readFile(paths.prefs(second), 'utf8');
    for (const listed of [false, true]) {
      const what = listed ? 'a Profile that is only listed' : 'a Profile read with no window';
      const was = await shape();
      if (listed) await writePrefs(second, c => { delete c.kept_pins; });
      let forgotten = 0;
      for (const file of await syncFiles(/(^|\/)ids[^/]*\.json/)) {
        const text = JSON.parse(await readFile(file, 'utf8'));
        for (const [key, id] of Object.entries(text.ids)) if (key.startsWith(H[1]) && id.startsWith('phone-')) { delete text.ids[key]; forgotten++; }
        if (listed) text.n = 1;  // (what a copy of that day has: the record says that it is old. The first time it does not.)
        await writeFile(file, JSON.stringify(text));
      }
      const url = 'https://example.com/new-with-old-ids';
      if (!listed) await writePrefs(second, c => { c.kept_pins.push(pinOnDisk(url, {space: c.workspace_registry.spaces[0].id})); });
      await runUntilSent('Default');
      const others = async () => changes(was, await shape()).filter(d => !d.includes(url) && !d.includes('Page 0-'));  // (a page that a window shows gets its own title)
      let diff = await others();
      record(`[ids-old] with ids.json a day old, ${what} makes nothing twice and changes nothing: Spaces, folders and pins`, forgotten > 5 && diff.length === 0, `${forgotten} forgotten ${diff.slice(0, 4).join(' | ')}`);
      if (!listed) record('[ids-old] and what is new in it is sent', await hubHasUrl(url));
      if (listed) await writeFile(paths.prefs(second), kept);
      await runUntilSent(second, 35);
      diff = await others();
      record('[ids-old] and nor does the window that opens after', diff.length === 0, diff.slice(0, 4).join(' | '));
      if (listed) {
        const number = async (name, key) => Math.max(...(await Promise.all((await syncFiles(name)).map(async f => JSON.parse(await readFile(f, 'utf8'))[key] ?? 0))));
        const ids = await number(/(^|\/)ids\.json$/, 'n'), record_ = await number(/(^|\/)published\.json$/, 'in');
        record('[ids-old] and the ids are not taken for old any more', record_ > 1 && ids >= record_, `ids ${ids}, record ${record_}`);
      }
    }
  });

  scenario(['deleted-place'], async () => {
    // A page is put in a folder here, the last window closes, and the folder is deleted elsewhere: once with no mark (v0.1.5, a phone), once with one. What was added is sent with no window, to a live place, and
    // so is everything beside it.
    const folders = (await prefs(second)).crescent.sidebar_folders?.folders ?? [];
    for (const marked of [false, true]) {
      const i = marked ? 1 : 0, folder = folders.find(f => f.name === `Phone folder ${i}`), url = `https://example.com/added-in-a-deleted-folder/${i}`, beside = `https://example.com/added-beside/${i}`;
      const space = (await prefs(second)).crescent.workspace_registry.spaces[0].id;
      await writePrefs(second, c => { c.kept_pins.push(pinOnDisk(url, {space, folder: folder.id}), pinOnDisk(beside, {space})); });
      const mark = 'rmark' + Buffer.concat([Buffer.from(`elsewhere${i}`), Buffer.alloc(0)]).toString('hex') + createHash('sha256').update(H[1]).digest('hex').slice(0, 16) + 'z';
      command(marked ? [{op: 'node.trash', id: phone.folderPins[i], pos: mark}, {op: 'node.trash', id: phone.folders[i], pos: mark}] : [{op: 'node.trash', id: phone.folders[i]}]);
      await until(async () => (await hubTree()).get(phone.folders[i])?.parent === 'trash', 'the folder is deleted elsewhere');
      const live = async () => { const t = await hubTree(); const at = u => { let n = [...t.values()].find(x => x.content?.url === u); for (let s = 0; s < 50 && n; s++) { if (n.parent === 'trash') return false; if (n.type === 'profile') return true; n = t.get(String(n.parent).replace(/^fav:/, '')); } return false; }; return at(url) && at(beside); };
      const seconds = await runUntil('Default', live);
      record(`[deleted-place] a page put in a folder that was deleted elsewhere${marked ? '' : ' with no mark'} is live on the Hub with no window, and so is the one beside it`, seconds !== null, took(seconds));
      record('[deleted-place] and the folder stays deleted meanwhile', (await hubTree()).get(phone.folders[i])?.parent === 'trash');
      await runUntilSent(second, 30);
      record('[deleted-place] with a window both pages are still there', await live());
    }
  });

  scenario(['own-form'], async () => {
    // The Hub has a theme and an address in a form the browser keeps otherwise: what is changed here in them is sent with no window all the same.
    command([{op: 'node.setMeta', id: lib[1].space, meta: {name: 'Themed', theme: 'dusk'}}, {op: 'node.setContent', id: lib[1].pins[2], content: {url: 'https://own-form.example.com', title: 'No slash'}}]);
    await runUntil(second, async () => (await lastState())?.nodes.some(n => n.name === 'Themed'), 60000);
    await writePrefs(second, c => { c.workspace_registry.spaces[0].name = 'Themed and renamed'; c.kept_pins.find(p => p.url.startsWith('https://own-form.example.com')).name = 'Named here'; });
    const seconds = await runUntil('Default', async () => { const t = await hubTree(); return t.get(lib[1].space)?.meta?.name === 'Themed and renamed' && t.get(lib[1].pins[2])?.content?.title === 'Named here'; });
    record('[own-form] a themed Space and a page whose address the browser writes otherwise are renamed on the Hub with no window', seconds !== null, took(seconds));
    record('[own-form] and the theme stays', (await hubTree()).get(lib[1].space)?.meta?.theme === 'dusk');
  });

  scenario(['imported'], async () => {
    // A Profile that once imported a library keeps it in its preferences for good. All its pages are pins by now, so it is read with no window like any other.
    const url = 'https://example.com/after-an-import';
    await writePrefs(second, c => {
      const space = c.workspace_registry.spaces[0].id;
      c.imported_library = {version: 1, spaces: [{id: space, name: 'Imported'}], nodes: [{id: randomUUID(), kind: 'tab', category: 'saved', space_id: space, parent_id: '', source_key: 'k', url: 'https://example.com/imported', title: 'Imported', openable: true, materialized: true}]};
      c.kept_pins.push(pinOnDisk(url, {space}));
    });
    const seconds = await runUntil('Default', () => hubHasUrl(url));
    record('[imported] a Profile whose import is finished sends with no window', seconds !== null, took(seconds));
  });

  scenario(['marker'], async () => {
    // A pin of a phone's making is deleted in a window while the Hub does not answer, and the browser quits: the deletion is noted, and was never bound to the Hub's id of the pin. Then ids.json is lost, and the
    // Profile cannot be read with no window (its folder list names a Space it lacks). The deletion must not be bound to a guessed id and then taken for done: once a window opens the pin goes on the Hub, and it
    // never comes back here.
    const url = 'https://example.com/1/5';
    await rm(files.trace, {force: true});
    await start(second);
    await until(async () => (await lastState())?.nodes?.some(n => n.id === lib[1].pins[5]), 'the Profile is in step', 90000);
    hub.kill('SIGSTOP');
    await pause(3000);
    await edit([{op: 'remove', type: 'pin', id: lib[1].pins[5], profile: H[1]}]);
    await pause(5000);
    await quit();
    hub.kill('SIGCONT');
    const noted = ((await prefs(second)).crescent.removal_markers ?? []).filter(m => m.type === 'pin' && !m.hub), marker = noted[0]?.id;
    record('[marker] a pin deleted while the Hub does not answer is noted, with no id of the Hub\'s yet', noted.length === 1 && !JSON.stringify((await prefs(second)).crescent.kept_pins).includes(url), JSON.stringify((await prefs(second)).crescent.removal_markers));
    await writePrefs(second, c => {
      c.sidebar_folders ??= {version: 1, folders: []};
      c.sidebar_folders.folders.push({id: randomUUID(), name: 'Orphan', space_id: randomUUID(), parent_id: ''});
    });
    await lose(/(^|\/)ids[^/]*\.json/);
    await runUntilSent('Default');
    const removals = JSON.stringify(await Promise.all((await syncFiles(/(^|\/)removals\.json/)).map(f => readFile(f, 'utf8').catch(() => ''))));
    record('[marker] a deletion of a Profile whose ids are lost is not taken for done', !!marker && (!removals.includes(marker) || !JSON.parse(JSON.parse(removals)[0]).finished?.includes(marker)));
    await runUntil(second, async () => { const n = (await hubTree()).get(lib[1].pins[5]); return !n || n.parent === 'trash'; }, 90000);
    const gone = (await hubTree()).get(lib[1].pins[5]);
    record('[marker] once a window has opened the pin is deleted on the Hub, by its own id', !gone || gone.parent === 'trash');
    record('[marker] and it has not come back here', !JSON.stringify((await prefs(second)).crescent.kept_pins).includes(url));
  });

  scenario(['crash'], async () => {
    // A deletion of a Profile that is not loaded: what its marker was bound to is on disk before it is used. Killed the moment that is so, and ids.json lost besides: the next start still deletes that thing, once.
    const url = 'https://example.com/1/6', marker = 'qa' + randomUUID().slice(0, 8);
    await writePrefs(second, c => { const pin = c.kept_pins.find(p => p.url === url); c.kept_pins = c.kept_pins.filter(p => p !== pin); c.removal_markers = [...(c.removal_markers ?? []), {id: marker, thing: pin.id, type: 'pin'}]; });
    await start('Default');
    const bound = await (async () => { for (let i = 0; i < 4500; i++) { for (const file of await syncFiles(/(^|\/)removals\.json/)) { const f = await readFile(file, 'utf8').catch(() => ''); if (f.includes(marker)) return JSON.parse(f); } await pause(20); } return null; })();
    await browser.kill();
    const then = (await hubTree()).get(lib[1].pins[6]);
    record('[crash] the binding is on disk, by the pin\'s own id, and nothing was deleted before that', bound?.bound?.[marker] === lib[1].pins[6], `${JSON.stringify(bound?.bound ?? null)}, the pin is ${then?.parent === 'trash' ? 'deleted' : 'live'} at the kill`);
    await lose(/(^|\/)ids[^/]*\.json/);
    const was = await shape();
    const seconds = await runUntil('Default', async () => { const n = (await hubTree()).get(lib[1].pins[6]); return !n || n.parent === 'trash'; });
    record('[crash] after the kill, with ids.json lost too, the next start deletes that pin and nothing else', seconds !== null && changes(was, await shape()).every(d => d.startsWith(lib[1].pins[6].slice(-14))), took(seconds) + ' ' + changes(was, await shape()).slice(0, 3).join(' | '));
  });

  const session = folder => join(profileDir, folder, 'Crescent Cloud', 'session');
  // Signs a Profile in: another throwaway browser signs in at `service`, and its saved session is put in the Profile. Local State says it, as the browser records it.
  const signInOnDisk = async (folder, service) => {
    const file = await savedSession(binary, await mkdtemp(join(dir, 'other-')), service);
    await mkdir(join(profileDir, folder, 'Crescent Cloud'), {recursive: true});
    await cp(file, session(folder));
    const state = await local();
    state.crescent.profile_accounts = {...state.crescent.profile_accounts, [folder]: service.account.id};
    await writeFile(paths.local, JSON.stringify(state));
    return service.tokens.at(-1);
  };
  const OTHER = {email: 'other-qa@example.invalid', password: 'synthetic-other-password', token: 'sessionTokenOtherQa12345678901', id: 'acct-other-qa', name: 'Other QA'};
  const recorded = async (folder, id) => { const state = await local(); state.crescent.profile_accounts ??= {}; if (id) state.crescent.profile_accounts[folder] = id; else delete state.crescent.profile_accounts[folder]; await writeFile(paths.local, JSON.stringify(state)); };

  scenario(['crash-tabs'], async () => {
    // After a crash the open tabs come back by themselves (docs/implementation-status.md). Meanwhile the Hub must keep showing them; and the account's Profile, loaded with no window, is no part of that start.
    const onHub = async () => [...(await hubTree()).values()].filter(n => n.type === 'tab' && n.parent !== 'trash' && n.content?.url?.startsWith(todayOrigin)).length;
    const kill = async () => { await browser.kill(); await pause(800); };
    let least = Infinity;  // the fewest of the three pages the Hub showed at any look
    const watched = async (check, ms) => { const t0 = Date.now(); for (;;) { least = Math.min(least, await onHub()); if (await Promise.resolve().then(check).catch(() => false)) return Math.round((Date.now() - t0) / 100) / 10; if (Date.now() - t0 > ms) return null; await pause(700); } };
    const back = async () => await todayOpen() === '1,2,3';
    await rm(files.trace, {force: true});
    await start('Default');
    await waited(async () => await back() && await onHub() === 3, 90000);
    record('[crash-tabs] the three Today pages of the account\'s Profile are open, and on the Hub', await back() && await onHub() === 3, `${await todayOpen()}; ${await onHub()} on the Hub`);
    for (let stops = 0; stops < 3; stops++) {
      await kill();
      await start('Default');
      if (stops < 2) await watched(back, 60000);
    }
    // (The start after a quit, and two after a kill, each stopped soon: this one waits for its pages.)
    await watched(async () => false, 20000);
    record('[crash-tabs] a start after three that stopped soon waits with the pages', await todayOpen() === '', await todayOpen());
    const later = await watched(back, 240000);
    record('[crash-tabs] they open by themselves once it has lasted', later !== null, took(later));
    await watched(async () => false, 20000);
    record('[crash-tabs] the Hub showed all three at every look, through three kills and the wait', least === 3, `at least ${least}`);
    await quit();
    // The account's Profile has no window: killed four times with the other Profile's window open.
    const windowsOf = async () => { const version = await (await fetch(`http://127.0.0.1:${await port()}/json/version`)).json(), cdp = await connectCDP(version.webSocketDebuggerUrl); try { return new Set((await cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page').map(t => t.browserContextId)).size; } finally { cdp.close(); } };
    least = Infinity;
    for (let stops = 0; stops < 4; stops++) {
      await rm(files.trace, {force: true});
      await start(second);
      await watched(async () => (await lines()).some(e => e.event === 'account-launch' && e.folder === 'Default'), 60000);
      await watched(async () => false, 5000);
      await kill();
    }
    const url = 'https://example.com/pinned-while-closed-after-a-crash';
    await writePrefs('Default', c => { c.kept_pins.push(pinOnDisk(url, {space: c.workspace_registry.spaces[0].id})); });
    await rm(files.trace, {force: true});
    await start(second);
    const told = await watched(() => hubHasUrl(url), 120000);
    record('[crash-tabs] loaded with no window after a crash, the account\'s Profile is still sent for', told !== null, took(told));
    await watched(async () => false, 10000);
    record('[crash-tabs] it was given no window, and no page of it opened', await windowsOf() === 1 && await todayOpen() === '', `${await windowsOf()} Profiles with a window, ${await todayOpen()}`);
    record('[crash-tabs] nor did those starts count for it', !((await prefs('Default')).crescent.quick_stops > 0), String((await prefs('Default')).crescent.quick_stops));
    await edit([{op: 'open-window', profile: 'Default'}]);
    const opened = await watched(back, 60000);
    record('[crash-tabs] its Today pages are there when the person opens it', opened !== null, `${took(opened)} ${await todayOpen()}`);
    await watched(async () => false, 25000);
    record('[crash-tabs] and the Hub showed them all the time', least === 3, `at least ${least}`);
    await quit();
  });

  scenario(['takes-over'], async () => {
    // Two Profiles of one account; the one with the window, which carries the account, is signed out (its session ended). The other has no window: it is loaded, and sync goes on.
    const token = await signInOnDisk(second, accounts);
    record('[takes-over] two sessions of one account', token !== accounts.account.token);
    accounts.ended.add(accounts.account.token);
    const url = 'https://example.com/after-the-first-signed-out';
    await rm(files.trace, {force: true});
    await start('Default');
    await pause(25000);
    command([create(`${H[0]}_${randomUUID()}`, 'pin', lib[0].space, 'n', {url, title: 'from the Hub'})]);
    const here = await waited(async () => JSON.stringify((await lastState())?.nodes ?? []).includes(url), 60000);
    record('[takes-over] when the account\'s Profile signs out, the other one of the account carries on with no window', here !== null, took(here));
    await quit();
  });

  scenario(['stale-record'], async () => {
    // The browser quit while the first Profile was signing out: its saved session is gone and Local State still says it is signed in. The second Profile is signed in to the same account. Sync goes on with it, also
    // once the first Profile has been unloaded again; and a record that names another account stops nothing either.
    await signInOnDisk(second, accounts);
    const kept = await readFile(session('Default'));
    for (const id of [accounts.account.id, 'acct-long-gone']) {
      await rm(session('Default'), {force: true});
      await recorded('Default', id);
      const url = `https://example.com/after-a-stale-record/${id}`;
      await rm(files.trace, {force: true});
      await start(second);
      await pause(id === accounts.account.id ? 150000 : 20000);
      command([create(`${H[1]}_${randomUUID()}`, 'pin', lib[1].space, 'n', {url, title: 'from the Hub'})]);
      const here = await waited(async () => JSON.stringify((await lastState())?.nodes ?? []).includes(url), 60000);
      record(`[stale-record] sync goes on with the Profile that is signed in${id === accounts.account.id ? ', two and a half minutes later too' : ', though a stale record names another account'}`, here !== null, took(here));
      await quit();
      record('[stale-record] and the stale record is gone', !(await local()).crescent.profile_accounts?.Default);
    }
    // The record that named another account says that the first Profile was signed in to that one, so its link has ended: signed in to its own account again it still syncs only once the person says so.
    await writeFile(session('Default'), kept);
    await recorded('Default', accounts.account.id);
    const url = 'https://example.com/made-after-a-stale-record';
    await writePrefs('Default', c => { c.kept_pins.push(pinOnDisk(url, {space: c.workspace_registry.spaces[0].id})); });
    await rm(files.trace, {force: true});
    await start('Default');
    const offered = await waited(async () => (await settingsSays('Default')).add === true, 60000);
    await pause(30000);
    const says = await settingsSays('Default'), other = await settingsSays(second);
    record('[stale-record] the first Profile, signed in to its own account again, is only on this computer, with Add, and nothing of it is sent', offered !== null && says.summary === 'Only on this computer' && !await hubHasUrl(url), JSON.stringify(says));
    record('[stale-record] and that is no second account: the other Profile is not held up', says.differ === '' && !!other.summary && other.summary !== 'Only on this computer', JSON.stringify(other));
    await edit([{op: 'add-profile-back', profile: 'Default'}]);
    const joined = await waited(() => hubHasUrl(url), 90000);
    record('[stale-record] after Add it syncs again', joined !== null, took(joined));
    await quit();
  });

  scenario(['cache'], async () => {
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
  });

  scenario(['pack'], async () => {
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
  });

  scenario(['account', 'left-account'], async () => {
    // The second Profile (linked under this account) is signed in to another account now, and is not loaded. Nothing of it may be sent.
    const theirs = await startFakeAccounts({account: OTHER});
    // A page of it is open, and shown on the other computers. It is pinned later, when the link has ended: a pin keeps the id of its open tab.
    const page = todayOrigin + 'shown-then-pinned', rowOf = async () => [...(await hubTree()).values()].find(n => n.content?.url === page && n.parent !== 'trash');
    await bindKeys();
    await rm(files.trace, {force: true});
    await start(second, [page]);
    const shown = await waited(async () => (await rowOf())?.type === 'tab', 90000), row = (await rowOf())?.id;
    await quit();
    await signInOnDisk(second, theirs);
    const names = await Promise.all(['Default', second].map(async folder => (await local()).profile.info_cache[folder].name));
    const url = 'https://example.com/belongs-to-the-other-account', was = await shape();
    // (the browser sees the sign-in, as it does when the person signs in in a window of that Profile)
    await run(second, 20);
    await writePrefs(second, c => { c.kept_pins.push(pinOnDisk(url, {space: c.workspace_registry.spaces[0].id})); });
    await rm(files.trace, {force: true});
    await start('Default');
    await pause(60000);
    await look('two-accounts');
    await quit();
    const settings = await settingsSays(second);
    record('[account] nothing of a Profile that is signed in to another account is sent', !await hubHasUrl(url));
    record('[account] Settings says that sync is stopped, and names both Profiles', names.every(n => settings.differ.includes(n)) && settings.differ.includes('different accounts'), settings.differ);
    // With two accounts on this computer sync stops as a whole; when the other one is signed out, it goes on and nothing that waited is lost.
    const fromHub = 'https://example.com/added-on-the-hub-meanwhile', mine = 'https://example.com/pinned-here-meanwhile';
    command([create(`${H[0]}_${randomUUID()}`, 'pin', lib[0].space, 'n', {url: fromHub, title: 'from the Hub'})]);
    await writePrefs('Default', c => { c.kept_pins.push({id: randomUUID(), url: mine, space: c.workspace_registry.spaces[0].id, title: 'mine'}); });
    await run('Default', 45);
    record('[account] while two accounts are here nothing moves either way', !(await hubUrls()).includes(mine) && !JSON.stringify((await prefs('Default')).crescent.kept_pins).includes(fromHub));
    // The other account signs out. (Its record in Local State is left, as a quit in the middle of a sign-out leaves it; --record-gone: taken away, as a sign-out that went to its end does.)
    await rm(session(second), {force: true});
    if (process.argv.includes('--record-gone')) await recorded(second, null);
    const mineBefore = (await prefs(second)).crescent.kept_pins.map(p => p.url).sort().join();
    await rm(files.trace, {force: true});
    await start('Default');
    const arrived = await waited(async () => await hubHasUrl(mine) && JSON.stringify((await lastState())?.nodes ?? []).includes(fromHub), 90000);
    record('[account] with one account again, both changes arrive', arrived !== null, took(arrived));
    await pause(30000);
    // What was added while the Profile was the other account's stays on this computer: its link has ended. Nothing is removed on the Hub or here, and the person can add the Profile again.
    record('[left-account] what was added under the other account is not sent after it signed out', !await hubHasUrl(url));
    const diff = changes(was, await shape()).filter(d => !d.includes(mine) && !d.includes(fromHub));
    record('[left-account] and nothing of that Profile changed on the Hub', diff.length === 0, diff.slice(0, 4).join(' | '));
    const says = await settingsSays(second);
    record('[left-account] Settings shows the Profile as only on this computer, with Add', says.summary === 'Only on this computer' && says.add === true, JSON.stringify(says));
    await look('only-here');
    await quit();
    record('[left-account] and everything in it is still here', (await prefs(second)).crescent.kept_pins.map(p => p.url).sort().join() === mineBefore);
    // Another start does not bring the link back by itself.
    await runUntilSent('Default', 30);
    record('[left-account] nor is it sent by a later start', !await hubHasUrl(url));
    record('[left-account] a page of it that was open is not listed on the other computers any more', shown !== null && !await rowOf(), `shown ${took(shown)}`);
    await start(second, []);
    await press('pin', page);
    await pause(4000);
    await quit();
    const pinned = (await prefs(second)).crescent.kept_pins.find(p => p.url === page);
    record('[left-account] that page is pinned now, and keeps the id of its open tab', !!pinned && !!row && row.endsWith(pinned.id), `${pinned?.id} ${row}`);
    // Pages of it go elsewhere while the link is ended: they do not come back with Add.
    const went = [['marked', lib[1].pins[1]], ['unmarked', lib[1].pins[2]], ['purged', lib[1].pins[3]]].map(([what, id], i) => ({what, id, url: `https://example.com/1/${i + 1}`}));
    for (const one of went) await elsewhere(one.what, one.id, one.url);
    const notices = (await Promise.all((await syncFiles(/(^|\/)notices[^/]*\.json/)).map(file => readFile(file, 'utf8')))).join(' ');
    record('[left-account] the person is told that the Profile stopped syncing, and how to go on', /was signed in to a different account, so it no longer syncs/.test(notices) && /choose Add in Settings/.test(notices), notices.slice(0, 300));
    // Add: the person says so. The Profile's things and the library's come together, and nothing is lost on either side.
    await start('Default');
    await until(async () => (await settingsSays(second)).add === true, 'Add is offered', 60000);
    await edit([{op: 'add-profile-back', profile: second}]);
    await pause(3000);
    await edit([{op: 'open-window', profile: second}]);
    const joined = await waited(() => hubHasUrl(url), 90000);
    record('[left-account] after Add the Profile syncs again, with what was added meanwhile', joined !== null, took(joined));
    await pause(20000);
    record('[left-account] the page that was pinned meanwhile is a pin here and on the Hub', (await rowOf())?.type === 'pin' && await onDisk(page), JSON.stringify([(await rowOf())?.type, await onDisk(page)]));
    record('[left-account] what went elsewhere meanwhile does not come back, and goes here too', !(await hubUrls()).some(one => went.some(w => w.url === one)) && !(await Promise.all(went.map(w => onDisk(w.url)))).some(Boolean),
      [...(await hubUrls()).filter(one => went.some(w => w.url === one)), ...(await prefs(second)).crescent.kept_pins.map(p => p.url).filter(one => went.some(w => w.url === one))].join(' '));
    const lost = [...was].filter(([id, text]) => { const now = text; return !/"trash"/.test(now) && id.length && !went.some(w => w.id === id); }).map(([id]) => id);
    const after = await shape();
    record('[left-account] and nothing the library had is gone', lost.every(id => after.has(id) && !after.get(id).includes('"trash"')), lost.filter(id => !after.has(id) || after.get(id).includes('"trash"')).slice(0, 4).join(' '));
    record('[left-account] Settings shows it as synced again', (await waited(async () => /Synced|Syncing|Updates when you open it/.test((await settingsSays(second)).summary ?? ''), 30000)) !== null, JSON.stringify(await settingsSays(second)));
    await look('synced');
    await quit();
    await theirs.close();
  });
  // One more Profile, never signed in, with no tour to finish.
  const newProfile = async folder => { await start(folder); await pause(8000); await quit(); await writePrefs(folder, c => { c.onboarding = {...c.onboarding, completed: true}; }); };

  scenario(['all-ended'], async () => {
    // Every Profile was signed in to another account for a while, and the first is signed in to its own again: no link is left that an Add row could stand beside. Nothing is sent, the person is asked once
    // (Settings > Account: add what is here to the Hub, or keep it here), and with that answer and one Add all of it syncs again, with nothing lost on either side.
    const theirs = await startFakeAccounts({account: OTHER});
    const mine = await readFile(session('Default')), was = await shape();
    for (const folder of ['Default', second]) await signInOnDisk(folder, theirs);
    await run('Default', 20);
    await run(second, 20);
    for (const folder of ['Default', second]) { await rm(session(folder), {force: true}); await recorded(folder, null); }
    await writeFile(session('Default'), mine);
    await recorded('Default', accounts.account.id);
    const url = k => `https://example.com/made-while-ended/${k}`, folders = ['Default', second], fromHub = 'https://example.com/on-the-hub-while-ended';
    for (const [k, folder] of folders.entries()) await writePrefs(folder, c => { c.kept_pins.push(pinOnDisk(url(k), {space: c.workspace_registry.spaces[0].id})); });
    command([create(`${H[0]}_${randomUUID()}`, 'pin', lib[0].space, 'n', {url: fromHub, title: 'from the Hub'})]);
    await rm(files.trace, {force: true});
    await start('Default');
    const CHOOSE = 3;  // (mac_sync.h: View::Phase::kChoose)
    const asked = await waited(async () => (await settingsSays('Default')).phase === CHOOSE, 90000);
    await pause(20000);
    let diff = changes(was, await shape()).filter(d => !d.includes(fromHub));
    record('[all-ended] signed in to its own account again, the person is asked, and until then nothing is sent', asked !== null && diff.length === 0, `${took(asked)} ${diff.slice(0, 3).join(' | ')} ${JSON.stringify(await settingsSays('Default'))}`);
    await edit([{op: 'choose', choice: 'merge'}]);
    const first = await waited(async () => await hubHasUrl(url(0)) && JSON.stringify((await lastState())?.nodes ?? []).includes(fromHub), 90000);
    record('[all-ended] the answer puts the first Profile in the library again: both changes arrive', first !== null, took(first));
    const offered = await waited(async () => (await settingsSays(second)).add === true, 60000);
    record('[all-ended] and the other Profile has its Add, with nothing of it sent', offered !== null && !await hubHasUrl(url(1)), JSON.stringify(await settingsSays(second)));
    await edit([{op: 'add-profile-back', profile: second}]);
    await pause(3000);
    await edit([{op: 'open-window', profile: second}]);
    const both = await waited(() => hubHasUrl(url(1)), 90000);
    record('[all-ended] after Add it syncs too', both !== null, took(both));
    await pause(20000);
    diff = changes(was, await shape()).filter(d => !d.includes(fromHub) && !d.includes('/made-while-ended/') && !d.includes('Page 0-') && !d.includes('Page 1-'));  // (a page that a window shows gets its own title)
    record('[all-ended] and nothing the library had is changed, gone or there twice', diff.length === 0, diff.slice(0, 4).join(' | '));
    await quit();
    await theirs.close();
  });
  scenario(['other-account-ends'], async () => {
    // The second Profile, which has no window, is signed in to another account: sync stops here as a whole. It goes on in the same run when the Profile is opened and its session turns out to
    // have ended, and when the Profile is deleted: then with only a third Profile's window open, so that nothing but the deletion can have the account's Profile loaded.
    const third = 'Profile 8';
    await newProfile(third);
    const theirs = await startFakeAccounts({account: OTHER});
    for (const how of ['ended', 'deleted']) {
      await signInOnDisk(second, theirs);
      if (how === 'ended') accounts.ended.add(OTHER.token); else accounts.ended.clear();  // (the browser asks its own account service, whoever is signed in)
      const url = `https://example.com/while-two-accounts-are-here/${how}`;
      await writePrefs('Default', c => { c.kept_pins.push(pinOnDisk(url, {space: c.workspace_registry.spaces[0].id})); });
      await rm(files.trace, {force: true});
      await start(how === 'ended' ? 'Default' : third);
      if (how === 'ended') {
        const said = await waited(async () => (await settingsSays('Default')).differ.includes('different accounts'), 60000);
        record('[other-account-ends] the session has ended, which nobody has seen yet: Settings says that sync is stopped, and why', said !== null, took(said));
      }
      await pause(20000);
      record('[other-account-ends] nothing is sent', !await hubHasUrl(url));
      if (how === 'ended') { await quit(); await rm(files.trace, {force: true}); await start(second); }
      else await writeFile(files.deletions, JSON.stringify({folder: second, how: 'settings'}) + '\n');
      const sentNow = await waited(() => hubHasUrl(url), 90000);
      record(`[other-account-ends] ${how === 'ended' ? 'the Profile is opened and its session has ended' : 'the Profile is deleted'}: sync goes on`, sentNow !== null && (await settingsSays('Default')).differ === '', took(sentNow));
      await quit();
      const {profile_accounts: now, profile_accounts_since_link: since} = (await local()).crescent;
      record(`[other-account-ends] and no record of a sign-in is left${how === 'ended' ? '' : ', nor of which accounts it had'}`, !now?.[second] && (how === 'ended' ? since?.[second]?.includes(OTHER.id) : !since?.[second]), JSON.stringify([now, since]));
    }
    await theirs.close();
  });
  scenario(['dead-session'], async () => {
    // Local State says that a third Profile is signed in to another account, and its saved session cannot be opened any more (the Keychain was reset): it counts for nothing, and which account it was stays known.
    const dead = 'Profile 8';
    await newProfile(dead);
    await mkdir(join(profileDir, dead, 'Crescent Cloud'), {recursive: true, mode: 0o700});
    await writeFile(join(profileDir, dead, 'Crescent Cloud', 'session'), Buffer.from('v10' + 'not a session of this key'.repeat(8)), {mode: 0o600});
    const state = await local();
    state.crescent.profile_accounts = {...state.crescent.profile_accounts, [dead]: 'acct-somebody-else'};
    await writeFile(paths.local, JSON.stringify(state));
    const url = 'https://example.com/with-a-dead-session';
    await writePrefs(second, c => { c.kept_pins.push(pinOnDisk(url, {space: c.workspace_registry.spaces[0].id})); });
    await rm(files.trace, {force: true});
    await start(second);
    const goes = await waited(() => hubHasUrl(url), 90000);
    record('[dead-session] sync goes on beside a saved session that cannot be opened', goes !== null, `${took(goes)} ${(await settingsSays(second)).differ}`);
    await quit();
    const after = (await local()).crescent;
    record('[dead-session] its record is dropped, and the account it was is remembered', !after.profile_accounts[dead] && (after.profile_accounts_since_link?.[dead] ?? []).includes('acct-somebody-else'), JSON.stringify([after.profile_accounts, after.profile_accounts_since_link]));
  });
  scenario(['delete-account-profile'], async () => {
    // (Last: it deletes the account's Profile.) That Profile was loaded at the start with no window, and is held for sync: deleting it lets go of it at once, and its folder goes while the browser runs.
    await start(second);
    await until(async () => (await lines()).some(e => e.event === 'account-launch' && e.folder === 'Default'), 'the account\'s Profile is loaded with no window', 60000);
    await until(async () => await sent() > 0, 'sync runs', 90000);
    await edit([{op: 'delete-profile', profile: 'Default'}]);
    await look('deleting');
    const gone = await waited(() => stat(join(profileDir, 'Default', 'Preferences')).then(() => false, () => true), 180000);
    record('[delete-account-profile] deleted while it is held for sync with no window, it is let go of: its folder is gone while the browser runs', gone !== null, took(gone));
    record('[delete-account-profile] the browser goes on', (await targets()).length > 0);
    await quit();
  });

  // The computer and the Hub as the sign-in left them. Each scenario gets a copy: what one leaves behind (a page, a file, an account a Profile was signed in to) is no part of the next.
  const unknown = only?.filter(name => !scenarios.some(one => one.names.includes(name))) ?? [];
  if (unknown.length) throw Error('No scenario is called ' + unknown.join(', '));
  const order = only ? [...new Set(only.map(name => scenarios.find(one => one.names.includes(name))))] : scenarios;
  if (process.argv.includes('--backwards')) order.reverse();
  const clean = join(dir, 'clean'), copy = (from, to) => execFileSync('cp', ['-cRp', from, to]);
  await mkdir(join(dir, 'config'), {recursive: true});
  await stopHub();
  await mkdir(clean);
  const parts = ['profile', 'hub', 'config'];
  for (const name of parts) copy(join(dir, name), join(clean, name));
  for (const {names, run} of order) {
    for (const name of parts) { await rm(join(dir, name), {recursive: true, force: true, maxRetries: 5, retryDelay: 200}); copy(join(clean, name), join(dir, name)); }
    await rm(files.edits, {force: true});
    accounts.ended.clear();
    await startHub();
    await run().catch(error => record(`[${names[0]}] went to its end`, false, String(error.message ?? error).slice(0, 1500)));
    await browser.stop();
    await stopHub();
  }
} catch (error) {
  if (!error.done) record('the run went to its end', false, String(error.message ?? error).slice(0, 1500));
} finally {
  console.log(`\n${results.filter(Boolean).length} of ${results.length} checks passed; data in ${dir}`);
  try { await browser?.stop(); } catch {}
  hub?.kill('SIGKILL');
  await accounts.close();
  site.close();
  process.exit(results.every(Boolean) ? 0 : 1);
}
