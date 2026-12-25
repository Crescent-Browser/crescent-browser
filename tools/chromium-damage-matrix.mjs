// Copyright 2026 Crescent Authors. MIT License.
// macOS only. The damage matrix of docs/plans/removals-without-questions.md ("Proof"): the real browser as a JOINED Mac against the headless dev Hub, on throwaway data. One scenario for each run:
//   node tools/chromium-damage-matrix.mjs <browser binary> --dev-hub <crescent_dev_hub> --scenario <name> [--label x] [--more 15] [--drop-file ids.json,published.json] [--ledger drop]
// A folder, a Space, an empty Space and a pin are made in the browser and told to the Hub, then the browser is stopped and its Profile is damaged, and started again; after 90 s it checks that
//   - nothing new is in the Hub's Trash, the Hub still has everything live, nothing was moved on the Hub, and the browser has everything again.
// Scenarios: registry (registry removed), folders (folders removed), both, old (registry and folders as they were before the new things), markers-lost (the removal markers removed), profile-id (the Profile's id
// removed), none (nothing: use with --drop-file <names in the Profile's sync folder> or --ledger drop to remove ids.json, published.json, removals.json). delete: what the person deletes (26 pins, a folder, a
// Space, and a Space deleted one second before the browser is killed) goes to the Hub's Trash with no question.
// Each check prints "<label> | <what> | OK" or FAIL, and the run ends with one "ROW {json}" line (trashed, moved, doubled, back, error) for the table.
// With no --scenario this tool runs every row of the table itself (one browser run each, in turn) and prints the one table:
//   node tools/chromium-damage-matrix.mjs <browser binary> --dev-hub <crescent_dev_hub> [--only registry,ids-both] [--more 15]
// Rows: registry, folders, both (registry and folders), old (both a day old), prefs-all (Preferences removed whole), published (published.json), ids-one, ids-both, ids-old (ids.json and its backup a day old: the bindings made since
// are gone), removals, markers-lost, profile-id, local-state (Local State without one Profile), session (the session files), delete (26 pins, a folder with pages, a Space, one more killed a second after), delete-offline.
// The host's rows are in tools/chromium-damage-matrix-host.mjs.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {mkdtemp, mkdir, readFile, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:net';
import {networkInterfaces, tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {findTestBrowser, launchTestBrowser, markTestDataFolder} from './chromium-test-process.mjs';
import {connectCDP} from './chromium-cdp-client.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const devHub = flag('--dev-hub');
if (!devHub) throw Error('Give --dev-hub <crescent_dev_hub binary> (cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync --target crescent_dev_hub).');
// No --scenario: every row of the table, one browser run each, in turn; their "ROW" lines make the one table at the end.
if (!flag('--scenario')) {
  const rows = [
    ['registry', ['--scenario', 'registry']], ['folders', ['--scenario', 'folders']], ['both', ['--scenario', 'both']], ['old (both a day old)', ['--scenario', 'old']],
    ['prefs-all', ['--scenario', 'prefs-all']], ['published.json', ['--scenario', 'none', '--drop-file', 'published.json']],
    ['ids.json (one copy)', ['--scenario', 'ids-one']], ['ids.json (both copies)', ['--scenario', 'ids-both']], ['ids.json (a day old)', ['--scenario', 'ids-old']],
    ['removals.json', ['--scenario', 'none', '--ledger', 'drop']], ['markers', ['--scenario', 'markers-lost']], ['profile id', ['--scenario', 'profile-id']], ['profile id and its file', ['--scenario', 'profile-id-both']], ['a copied folder', ['--scenario', 'copied-folder']], ['a new Profile', ['--scenario', 'new-profile']],
    ['Local State, one Profile out', ['--scenario', 'local-state']], ['session files', ['--scenario', 'session']],
    ['delete: 26 pins, folder, Space; killed 1 s after', ['--scenario', 'delete']], ['delete: the same offline; killed 1 s after', ['--scenario', 'delete-offline']],
  ];
  const only = (flag('--only') ?? '').split(',').filter(Boolean);
  const results = [];
  for (const [name, args] of rows) {
    if (only.length && !only.some(o => name.startsWith(o))) continue;
    let code = 0;
    const out = await new Promise(done => {
      let text = '';
      const child = spawn(process.execPath, [new URL(import.meta.url).pathname, process.argv[2], '--dev-hub', devHub, '--label', name, ...args, ...process.argv.slice(3).filter((a, i, all) => ['--more', '--headed'].includes(a) || ['--more'].includes(all[i - 1]))], {stdio: ['ignore', 'pipe', 'pipe']});
      child.stdout.on('data', d => { text += d; });
      child.stderr.on('data', d => { text += d; });
      child.on('close', status => { code = status ?? 1; done(text); });
    });
    // A row that ends with an error, or has a check that did not hold, is a failed row, whatever its numbers say.
    const failedChecks = out.split('\n').filter(l => l.startsWith(name + ' |') && l.endsWith('| FAIL'));
    const line = out.split('\n').find(l => l.startsWith('ROW '));
    const row = line ? JSON.parse(line.slice(4)) : {label: name, error: 'the run failed: ' + out.trim().split('\n').slice(-2).join(' / ').slice(0, 160)};
    if (!row.error && (failedChecks.length || code !== 0)) row.error = failedChecks.length ? failedChecks.length + ' check(s) failed: ' + failedChecks[0].slice(name.length + 3, 110) : 'the run ended with status ' + code;
    row.failed = !!row.error || row.trashed !== 0 || row.moved !== 0 || row.doubled !== 0 || row.back === null || row.back === undefined;
    results.push(row);
    console.error(out.split('\n').filter(l => l.startsWith(name + ' |')).join('\n'));
  }
  const cell = (v, bad) => v === undefined || v === null ? '?' : bad(v) ? v + ' !' : String(v);
  console.log('| row | trashed on the Hub | moved | doubled | everything back (s, max 120) | error left |');
  console.log('|---|---|---|---|---|---|');
  for (const r of results) console.log(`| ${r.label} | ${cell(r.trashed, v => v !== 0)} | ${cell(r.moved, v => v !== 0)} | ${cell(r.doubled, v => v !== 0)} | ${r.back === null ? 'NOT BACK !' : cell(r.back, () => false)} | ${r.error ? r.error + ' !' : 'none'} |`);
  process.exit(results.length === 0 || results.some(r => r.failed) ? 1 : 0);  // (an empty selection is a failure)
}
const headed = process.argv.includes('--headed');
// --empty-registry: the starter Profile has no Space at all (the sidebar gives it one only when something needs it): linking gives it its first Space, which becomes the Hub's first.
const emptyRegistry = process.argv.includes('--empty-registry');
// --own-library: the Profile already has two Spaces of its own, one of them the Hub's first Space under another name (the same import made on both Macs): the choice is shown, merge is answered through
// Welcome's own message, and the Hub ends with a union (the Hub's name for the shared Space, this Mac's other Space on the Hub, the Hub's Profile name untouched).
// --rejoin: after the first join and arrival, the Hub removes this Mac (the headless Hub's `revoke`), and the Mac joins again as a new one (J16, J33): the old client folder is set aside whole (never deleted, and
// named so that it blocks nothing), a second pairing is made and approved as a new device, and (owner decision 2026-12-06) the Profiles are linked again BY ID from the links the old pairing kept: no choice is asked
// for a Profile that was linked, the Hub's Profiles are not made a second time, and no Profile is duplicated (Profiles are counted by Hub Profile id and by name before and after).
const rejoin = process.argv.includes('--rejoin');
const keepFromWelcome = process.argv.includes('--own-library-keep');
// --own-library-keep: the same Profile with its own library, but "Keep them on this Mac only" is answered as Welcome answers it from the first-run Profile picker, whose window has no browser window
// to give (J13, found on two real Macs 2026-12-06: the keep was dropped there and the choice stayed). A new Profile opens with the Hub's library; this Profile stays as it is and nothing of it reaches the Hub.
const ownLibrary = process.argv.includes('--own-library') || keepFromWelcome;

// The Hub is served on this computer's own private address: a joining Mac never uses loopback.
const lan = Object.values(networkInterfaces()).flat().find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address));
if (!lan) throw Error('This test needs a private IPv4 address on this computer.');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '127.0.0.1', () => { const {port} = s.address(); s.close(() => done(port)); }); });

// CRESCENT_QA_PAUSE=<seconds>: stop that long at each point where the browser's window shows what arrived, so that a person (or a screenshot tool) can look at it.
const pauseFor = async point => { const seconds = Number(process.env.CRESCENT_QA_PAUSE || 0); if (seconds > 0) { console.error('QA_PAUSE ' + point); await pause(seconds * 1000); } };
const dir = await mkdtemp(join(tmpdir(), 'crescent-mac-sync-'));
const files = {code: join(dir, 'code.txt'), trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json'), tree: join(dir, 'hub-tree.json')};
const profile = join(dir, 'profile');
let hub, browser;
const hubLog = [];

async function until(check, why, ms = 90000) {
  const deadline = Date.now() + ms;
  for (;;) {
    const value = await check();
    if (value) return value;
    if (Date.now() > deadline) throw Error('Timed out: ' + why);
    await pause(250);
  }
}
const trace = async () => (await readFile(files.trace, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(line => JSON.parse(line));  // (the last line may be half written)
const lastState = async () => (await trace()).filter(e => e.event === 'state').at(-1);
const hubSay = line => hub.stdin.write(line + '\n');
async function hubTree() {
  await rm(files.tree, {force: true});
  hubSay('dump ' + files.tree);
  // (Read until it is whole: the Hub may still be writing it.)
  const {state: {nodes}} = await until(async () => { try { return JSON.parse(await readFile(files.tree, 'utf8')); } catch { return null; } }, 'the Hub dumped its tree', 10000);
  return new Map(nodes.map(n => [n.id, n]));
}
const live = tree => [...tree.values()].filter(n => {
  let at = n; for (let i = 0; i < 100; i++) { if (at.parent === 'trash') return false; if (at.parent === 'root') return true; at = tree.get(at.parent.replace(/^fav:/, '')) ?? {parent: 'root'}; }
  return true;
});
const command = ops => hubSay('command ' + JSON.stringify({actor: {type: 'user', name: 'hub-mac'}, ops}));
const create = (id, type, parent, pos, group) => ({op: 'node.create', id, type, parent, pos, [type === 'pin' ? 'content' : 'meta']: group});

const P = randomUUID();
const id = () => `${P}_${randomUUID()}`;
const rawS1 = randomUUID(), rawOnly = randomUUID();
const S1 = ownLibrary ? `${P}_${rawS1}` : id(), S2 = id(), F1 = id(), A = id(), B = id(), C = id(), FAV = id(), R1 = id();
const ONLY = `${P}_${rawOnly}`;

async function startBrowser(folder = 'Default') {
  await rm(join(profile, 'DevToolsActivePort'), {force: true});
  browser = launchTestBrowser(binary, profile, null, folder, [
    '--crescent-join-hub-qa', '--crescent-check-removals', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits, '--crescent-check-removals',
    ...(headed ? [] : ['--headless=new']), '--disable-features=SystemNotifications,MacAppCodeSignClone',
    // Page-level test: the choice is answered through Welcome's own message from a tab. The app never opens Welcome as a tab (it moves one out); this switch only turns that guard off.
    '--crescent-allow-welcome-tab',
  ]);
}

try {
  await mkdir(join(profile, 'Default'), {recursive: true, mode: 0o700});
  await markTestDataFolder(profile);
  // A starter Profile: setup is done (no Welcome window in front of the browser), and it has the one Space a new Profile starts with.
  await writeFile(join(profile, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, ...(ownLibrary ? {workspace_registry: {version: 1, spaces: [{id: rawS1, name: 'Home (this Mac\'s name)'}, {id: rawOnly, name: 'Only here'}]}} : emptyRegistry ? {} : {workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Home'}]}})}}));
  // The Hub: its own Profile P (the one that "hosts" it) with two Spaces, a folder, three pins and a Favorite.
  const port = await freePort();
  const startHub = () => { hub = spawn(devHub, ['--state', join(dir, 'hub'), '--host', lan.address, '--port', String(port), '--auto-approve', '--no-bonjour', '--hub-mac-profile', P, '--hub-mac-name', 'Hub Mini', '--code-file', files.code],
    {stdio: ['pipe', 'pipe', 'pipe']});
    hub.stdout.on('data', d => hubLog.push(d.toString()));
    hub.stderr.on('data', d => hubLog.push(d.toString())); };
  startHub();
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub made a pairing code', 20000);
  const Q = randomUUID();  // another Profile the Hub has: made for this Mac, once, at the first join (B2)
  command([
    create(P, 'profile', 'root', 'i', {name: 'Work'}),
    create(Q, 'profile', 'root', 'r', {name: 'Side project'}),
    create(S1, 'space', P, 'i', {name: 'Home'}), create(S2, 'space', P, 'r', {name: 'Reading'}),
    create(F1, 'folder', S1, 'i', {name: 'Docs'}),
    create(A, 'pin', S1, 'i', {url: 'https://example.com/a', title: 'A on the Hub'}), create(B, 'pin', S1, 'r', {url: 'https://example.com/b', title: 'B on the Hub'}),
    create(C, 'pin', F1, 'i', {url: 'https://example.com/c', title: 'C on the Hub'}), create(FAV, 'pin', `fav:${P}`, 'i', {url: 'https://example.com/fav', title: 'Fav on the Hub'}),
    create(R1, 'pin', S2, 'i', {url: 'https://example.com/r1', title: 'R1 on the Hub'}),
  ]);
  const MORE = Array.from({length: Number(flag("--more") ?? 24)}, id); command(MORE.map((m, i) => create(m, 'pin', i % 2 ? S1 : S2, 's' + String.fromCharCode(97 + i), {url: 'https://example.com/more' + i, title: 'More ' + i})));
  await until(async () => (await hubTree()).has(MORE.at(-1)), 'the Hub holds its library');
  const hubOps = (await hubTree()).size;

  // Join: the browser pairs, links its starter Profile, and brings the library in.
  await startBrowser();
  if (ownLibrary) {
    // The Profile has a library of its own: nothing is linked, the choice is waiting (phase 3), and the Hub has nothing of this Mac's yet.
    await until(async () => (await trace()).some(e => e.event === 'phase' && e.phase === 3), 'the choice was not asked for a Profile with its own library');
    await pause(12000);
    assert.ok(!(await trace()).some(e => e.event === 'link'), 'a Profile with its own library was linked before the choice');
    assert.equal((await hubTree()).size, hubOps, 'something reached the Hub before the choice');
    // Welcome step 11 answers through the page's own message; the default (merge) is what is selected there.
    if (keepFromWelcome) {
      // The same entry point Welcome's message reaches (MacSync::Choose), with no window to hand over.
      await writeFile(files.edits, JSON.stringify([{op: 'choose', choice: 'keep'}]));
      await until(async () => (await trace()).some(e => e.event === 'choice' && e.choice === 'keep'), 'the keep was not taken');
      await until(async () => (await trace()).some(e => e.event === 'keep-apart'), 'the keep did not make a new Profile', 60000);
      const keptNodes = [S1, S2, F1, A, B, C, FAV, R1];
      const shown = await until(async () => { const state = await lastState(); return state && keptNodes.every(w => state.nodes.some(n => n.id === w)) && state; }, 'the Hub\'s library did not open in the new Profile', 120000);
      assert.ok(!shown.nodes.some(n => n.id === ONLY), 'the Profile that was kept apart is not the one that syncs');
      const {readdir} = await import('node:fs/promises');
      const made = (await readdir(profile)).filter(name => /^Profile \d+$/.test(name));
      // (The Hub's other Profile, "Side project", is made at the first join as always; the kept library opens in a new Profile named after the Hub's: "Work".)
      assert.ok(made.length >= 1, 'a new Profile was made');
      const localState = JSON.parse(await readFile(join(profile, 'Local State'), 'utf8'));
      const names = Object.values(localState.profile?.info_cache ?? {}).map(entry => entry.name);
      assert.ok(names.includes('Work'), 'the new Profile is named after the Hub\'s Profile: ' + names.join(', '));
      const kept = JSON.parse(await readFile(join(profile, 'Crescent Sync Client', 'kept-apart.json'), 'utf8'));
      assert.ok(kept.folders.includes('Default'), 'this Profile is kept apart for good, so the choice is not asked again');
      await pause(12000);
      assert.equal((await hubTree()).size, hubOps, 'nothing of this Mac reached the Hub');
      assert.ok(!(await trace()).some(e => e.event === 'link' && e.starter === false), 'the Profile that was kept apart was not linked');
      assert.ok(!(await trace()).filter(e => e.event === 'phase').slice(-3).some(e => e.phase === 3), 'the choice was not asked again');
      await browser.stop();
      const own = JSON.parse(await readFile(join(profile, 'Default', 'Preferences'), 'utf8'));
      assert.deepEqual(own.crescent?.workspace_registry?.spaces?.map(s => s.id).sort(), [rawS1, rawOnly].sort(), 'this Profile kept its own Spaces');
      assert.notEqual(own.crescent?.profile_id, P, 'and an id of its own');
      console.log('MAC_SYNC_QA_PASS (own library, keep answered with no window, as from Welcome): a new Profile opened with the Hub\'s library, the Profile that was kept apart is as it was, nothing of it reached the Hub, and the choice is not asked again');
      hubSay('quit');
      await pause(500);
      hub.kill('SIGTERM');
      if (process.env.CRESCENT_QA_KEEP) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true});
      process.exit(0);
    }
    const [debugPort, debugPath] = (await readFile(join(profile, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    const cdp = await connectCDP('ws://127.0.0.1:' + debugPort + debugPath);
    const {targetId} = await cdp.send('Target.createTarget', {url: 'chrome://crescent-welcome/'});
    const {sessionId} = await cdp.send('Target.attachToTarget', {targetId, flatten: true});
    await until(async () => (await cdp.send('Runtime.evaluate', {expression: "document.body?.dataset.ready === 'true'", returnByValue: true}, sessionId)).result.value, 'Welcome opened', 30000);
    await cdp.send('Runtime.evaluate', {expression: "chrome.send('macSyncChoice', [4242, 'merge'])", userGesture: true}, sessionId);
    // The page is closed once it has answered: it opened in this Profile's first Space, and a Space with a page the Archive cannot hold is kept when another computer deletes it.
    await until(async () => (await trace()).some(e => e.event === 'choice'), 'the choice was taken', 30000);
    await cdp.send('Target.closeTarget', {targetId});
    cdp.close();
  }
  const wanted = [S1, S2, F1, A, B, C, FAV, R1];
  const arrived = await until(async () => {
    const state = await lastState();
    return state && wanted.every(w => state.nodes.some(n => n.id === w)) && state;
  }, 'the Hub\'s library did not arrive in the browser');
  const byId = state => new Map(state.nodes.map(n => [n.id, n]));
  let nodes = byId(arrived);
  assert.equal(nodes.get(S1).name, 'Home');
  assert.equal(nodes.get(S2).name, 'Reading');
  assert.equal(nodes.get(F1).name, 'Docs');
  assert.equal(nodes.get(F1).parent, S1);
  assert.equal(nodes.get(C).parent, F1);
  assert.equal(nodes.get(FAV).parent, `fav:${P}`);
  assert.equal(nodes.get(A).url, 'https://example.com/a');
  assert.equal(nodes.get(A).title, 'A on the Hub');
  const spaces = arrived.nodes.filter(n => n.type === 'space');
  assert.deepEqual(spaces.map(n => n.id).sort(), (ownLibrary ? [S1, S2, ONLY] : [S1, S2]).sort(), ownLibrary ? 'the Mac keeps its own Space and has the Hub\'s two' : 'the starter Space became the Hub\'s first Space: no third Space');
  assert.equal(arrived.nodes.find(n => n.type === 'profile')?.id, P, 'the Profile has the Hub Profile\'s id');
  const events = await trace();
  if (ownLibrary) {
    assert.ok(events.some(e => e.event === 'link' && e.starter === false), 'merge links a Profile with its own library');
    assert.equal(nodes.get(ONLY).name, 'Only here');
  } else {
    assert.ok(events.some(e => e.event === 'link' && e.starter === true), 'a starter Profile links with no question');
    // The first window of a Profile gives it its first Space (a Profile made with "Add Profile" used to have none): by the time it is linked it has exactly one, with or without a registry on disk.
    assert.equal(events.find(e => e.event === 'link')?.spaces, 1, 'the Profile had its first Space when it was linked' + (emptyRegistry ? ' (the first window made it: the registry was empty on disk)' : ''));
    assert.ok(!events.some(e => e.event === 'phase' && e.phase === 3), 'the choice was never shown');
  }
  await pauseFor('library-arrived');


  // ---- From here: folders, Spaces and pins lost with preferences or the sync files damaged, and what the person deleted (docs/plans/removals-without-questions.md, "Proof") ----
  await until(async () => { const st = await lastState(); return st && MORE.every(m => st.nodes.some(n => n.id === m)); }, 'the more pins arrived');
  await pause(8000);
  const prefsFile = join(profile, 'Default', 'Preferences');
  const clientDir = join(profile, 'Crescent Sync Client');
  const editPrefs = async f => { const p = JSON.parse(await readFile(prefsFile, 'utf8')); f(p.crescent ?? (p.crescent = {})); await writeFile(prefsFile, JSON.stringify(p)); };
  const scenario = flag('--scenario') ?? 'registry';
  const liveKinds = tree => { const out = {space: 0, folder: 0, pin: 0}; for (const n of live(tree)) if (n.type in out) out[n.type]++; return out; };
  // In the Trash itself, or under something that is (the Hub keeps what was under a deleted folder where it was).
  const inTrash = (tree, n) => { for (let i = 0; n && i < 100; i++) { if (n.parent === 'trash') return true; if (n.parent === 'root') return false; n = tree.get(n.parent.replace(/^fav:/, '')); } return false; };
  const trashedCount = tree => [...tree.values()].filter(n => inTrash(tree, n)).length;
  const edit = async edits => writeFile(files.edits, JSON.stringify(edits));
  // An edit the browser has made (its "qa-edits" line): the edits file is read now and then, and a browser killed before it was read would be killed before it did anything.
  const editDone = async edits => { const seen = (await trace()).filter(e => e.event === 'qa-edits').length; await edit(edits); await until(async () => (await trace()).filter(e => e.event === 'qa-edits').length > seen, 'the browser made the edit', 60000); };
  const label = flag('--label') ?? scenario;
  let failed = 0;  // the checks that did not hold: the run ends with an error when there is one
  const report = (what, ok) => { console.log(`${label} | ${what} | ${ok ? 'OK' : 'FAIL'}`); if (!ok) failed++; };
  const row = extra => console.log('ROW ' + JSON.stringify({label, ...extra}));
  // Seconds until `check` holds (polled), or null after `ms`.
  const waited = async (check, ms) => { const t0 = Date.now(); for (;;) { if (await check().catch(() => false)) return Math.round((Date.now() - t0) / 1000); if (Date.now() - t0 > ms) return null; await pause(1500); } };
  const placesOf = tree => new Map([...tree].filter(([, n]) => n.parent !== 'trash').map(([k, n]) => [k, n.parent]));
  const movedBetween = (before, after) => [...before].filter(([k, p]) => after.has(k) && after.get(k).parent !== p && after.get(k).parent !== 'trash').map(([k]) => k.slice(-6));
  // More live Spaces, folders or pins than before, and two live Spaces of one name: something made twice.
  const doubledBetween = (before, after) => {
    const a = liveKinds(before), b = liveKinds(after);
    const names = new Map(); for (const n of live(after)) if (n.type === 'space') names.set(n.parent + n.meta?.name, (names.get(n.parent + n.meta?.name) ?? 0) + 1);  // (alike within one Profile)
    return Math.max(0, b.space - a.space) + Math.max(0, b.folder - a.folder) + Math.max(0, b.pin - a.pin) + [...names.values()].filter(c => c > 1).length;
  };
  const lastError = async mark => (await trace()).slice(mark).filter(e => e.event === 'phase').at(-1)?.error ?? '';
  const finish = async () => { await browser.stop().catch(() => {}); hubSay('quit'); await pause(500); hub.kill('SIGTERM'); if (process.env.CRESCENT_QA_KEEP) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true}); process.exit(failed ? 1 : 0); };

  if (scenario === 'delete' || scenario === 'delete-offline') {
    // What the person deletes goes to the other computer at once, with no question, of any size; also when the browser is killed a second after, and when the Hub cannot be reached meanwhile.
    const offline = scenario === 'delete-offline';
    const NS = id(), NF = id(), KS = id(), KP = id();
    const pins = Array.from({length: 30}, () => id());
    await edit([{op: 'create', type: 'space', id: NS, name: 'Big space'}, {op: 'create', type: 'folder', id: NF, parent: NS, name: 'Big folder'}, ...pins.map((p, i) => ({op: 'create', type: 'pin', id: p, parent: i < 28 ? NF : NS, url: 'https://example.com/big' + i, title: 'Big ' + i})),
      {op: 'create', type: 'space', id: KS, name: 'Killed space'}, {op: 'create', type: 'pin', id: KP, parent: KS, url: 'https://example.com/k', title: 'K'}]);
    await until(async () => { const t = await hubTree(); return pins.every(p => t.has(p)) && t.has(KP); }, 'the new things reached the Hub', 120000);
    await pause(3000);
    const before = await hubTree(), trashedBefore = trashedCount(before), placesBefore = placesOf(before);
    const mark = (await trace()).length;
    if (offline) { hubSay('quit'); await pause(500); hub.kill('SIGTERM'); await pause(1500); }
    const trashed = async ids => { const t = await hubTree(); return ids.every(i => inTrash(t, t.get(i))); };
    const deleted = [...pins, NF, NS, KS, KP];
    await editDone(pins.slice(0, 26).map(p => ({op: 'remove', type: 'pin', id: p})));  // 26 pins: more than the old limit
    if (!offline) { report('26 pins deleted at once reached the Trash', !!await waited(() => trashed(pins.slice(0, 26)), 120000)); }
    await editDone([{op: 'remove', type: 'folder', id: NF}]);  // (the folder with its pages in it: its own executor takes the pages, nothing is deleted by hand before it)
    if (!offline) report('a folder with pages deleted here reached the Trash', !!await waited(() => trashed([NF]), 120000));
    await editDone([{op: 'remove', type: 'space', id: NS}]);  // (the Space with the pages that are in it)
    if (!offline) report('a Space deleted here reached the Trash', !!await waited(() => trashed([NS]), 120000));
    await editDone([{op: 'remove', type: 'space', id: KS}]);
    await pause(1000);
    await browser.kill();  // killed a second after the last deletion
    if (offline) { startHub(); await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub is back', 20000); }
    await startBrowser();
    const t0 = Date.now();
    const back = await waited(() => trashed(deleted), 120000);
    await pause(20000);
    const after = await hubTree();
    const extra = trashedCount(after) - trashedBefore - deleted.length;  // trashed beyond what the person deleted
    const moved = movedBetween(placesBefore, after).filter(k => !deleted.some(d => d.endsWith(k)));
    const notTrashed = deleted.filter(d => !inTrash(after, after.get(d)));
    console.log(`${label} | not in the Trash: ${notTrashed.length} ${[...new Set(notTrashed.map(d => (after.get(d)?.type ?? 'gone') + ' under ' + (after.get(d)?.parent === NS ? 'the Space' : after.get(d)?.parent === NF ? 'the folder' : after.get(d)?.parent === KS ? 'the killed Space' : String(after.get(d)?.parent).slice(-6))))].join(', ')}`);
    report(`everything deleted is in the Trash (${deleted.length}) and stayed`, back !== null && notTrashed.length === 0);
    report('no question was asked', !(await trace()).slice(mark).some(e => e.held));
    row({trashed: extra, moved: moved.length, doubled: doubledBetween(before, after), back, error: await lastError(mark)});
    await finish();
  }

  // Something new is made here and told to the Hub; the preferences or files are then damaged or put back as they were a moment ago; nothing may be trashed, moved or made twice, and everything comes back.
  const NS = id(), NF = id(), NP = id(), ES = id();
  const UH = randomUUID(), UHP = randomUUID();  // a Space and a pin the Hub made under plain ids (as a phone does): the browser binds them (ids.json)
  let older = null;  // the Profile's registry, folders and ids as they were before the new things (the "day old" copy)
  await browser.stop(); await pause(1500);
  await editPrefs(c => { older = {workspace_registry: structuredClone(c.workspace_registry), sidebar_folders: structuredClone(c.sidebar_folders)}; });
  older.ids = {a: await readFile(join(clientDir, 'ids.json'), 'utf8').catch(() => null), b: await readFile(join(clientDir, 'ids.json.backup'), 'utf8').catch(() => null)};
  await startBrowser();
  await until(async () => (await lastState()), 'the browser read its Profile', 90000);
  command([create(UH, 'space', P, 'u', {name: 'Made on a phone'}), create(UHP, 'pin', UH, 'i', {url: 'https://example.com/uhp', title: 'Phone pin'})]);
  await until(async () => { const st = await lastState(); return st && st.nodes.some(n => n.id === UH) && st.nodes.some(n => n.id === UHP); }, 'the phone\'s Space reached the browser', 120000);
  await edit([{op: 'create', type: 'space', id: NS, name: 'Made later'}, {op: 'create', type: 'space', id: ES, name: 'Empty one'}, {op: 'create', type: 'folder', id: NF, parent: S1, name: 'New folder'}, {op: 'create', type: 'pin', id: NP, parent: NF, url: 'https://example.com/np', title: 'New pin'}]);
  await until(async () => { const t = await hubTree(); return t.has(NS) && t.has(NF) && t.has(NP) && t.has(ES); }, 'the new things reached the Hub', 120000);
  await pause(5000);
  const hubBefore = await hubTree(), placeBefore = placesOf(hubBefore), trashedBefore = trashedCount(hubBefore);
  await browser.stop(); await pause(1500);
  const wasIds = await readFile(join(clientDir, 'ids.json'), 'utf8').catch(() => null);
  await editPrefs(c => {
    if (scenario === 'registry' || scenario === 'both') delete c.workspace_registry;
    if (scenario === 'folders' || scenario === 'both') delete c.sidebar_folders;
    if (scenario === 'old') { c.workspace_registry = older.workspace_registry; if (older.sidebar_folders) c.sidebar_folders = older.sidebar_folders; else delete c.sidebar_folders; }
    if (scenario === 'markers-lost') { delete c.removal_markers; }
    if (scenario === 'profile-id' || scenario === 'profile-id-both') delete c.profile_id;
  });
  if (scenario === 'prefs-all') for (const f of ['Preferences', 'Secure Preferences']) await rm(join(profile, 'Default', f), {force: true});
  if (scenario === 'ids-one') await rm(join(clientDir, 'ids.json'), {force: true});
  if (scenario === 'ids-both') for (const f of ['ids.json', 'ids.json.backup']) await rm(join(clientDir, f), {force: true});
  if (scenario === 'ids-old') for (const [f, text] of [['ids.json', older.ids.a], ['ids.json.backup', older.ids.b]]) text === null ? await rm(join(clientDir, f), {force: true}) : await writeFile(join(clientDir, f), text);
  if (scenario === 'local-state') { const f = join(profile, 'Local State'); const ls = JSON.parse(await readFile(f, 'utf8')); delete ls.profile?.info_cache?.['Profile 1']; await writeFile(f, JSON.stringify(ls)); }
  if (scenario === 'session') for (const d of ['Sessions', 'Sessions_Encrypted']) await rm(join(profile, 'Default', d), {recursive: true, force: true});
  if (scenario === 'profile-id-both') await rm(join(profile, 'Default', 'crescent-profile-id.txt'), {force: true});  // (the id is in neither: the link of the folder gives it back)
  const localStateFile = join(profile, 'Local State');
  const editLocalState = async f => { const state = JSON.parse(await readFile(localStateFile, 'utf8')); f(state); await writeFile(localStateFile, JSON.stringify(state)); };
  if (scenario === 'copied-folder') {
    // The folder is copied (to another place on this computer) with its Preferences damaged: the copy carries the file with the original's id, and must not take it.
    const {cp} = await import('node:fs/promises');
    await cp(join(profile, 'Default'), join(profile, 'Profile 2'), {recursive: true});
    const copied = JSON.parse(await readFile(join(profile, 'Profile 2', 'Preferences'), 'utf8')); delete copied.crescent.profile_id; await writeFile(join(profile, 'Profile 2', 'Preferences'), JSON.stringify(copied));
    await editLocalState(state => { state.profile.info_cache['Profile 2'] = {...state.profile.info_cache.Default, name: 'A copy'}; });
  }
  if (scenario === 'new-profile') {
    // A Profile made now (its folder does not exist): it gets its id within a moment, on a computer that has joined a Hub.
    await editLocalState(state => { state.profile.info_cache['Profile 9'] = {name: 'Brand new'}; });
  }
  if (flag('--ledger') === 'drop') await rm(join(clientDir, 'removals.json'), {force: true});
  for (const f of (flag('--drop-file') ?? '').split(',').filter(Boolean)) await rm(join(clientDir, f), {force: true});
  const mark = (await trace()).length; await startBrowser();
  const wanted2 = [NS, ES, NF, NP, UH, UHP];
  const back = await waited(async () => { const st = (await trace()).slice(mark).filter(e => e.event === 'state').at(-1); return st && wanted2.every(w => st.nodes.some(n => n.id === w)); }, 120000);
  await pause(back === null ? 5000 : 30000);  // a late trashing or move would show in this time
  const hubAfter = await hubTree(), end = (await trace()).slice(mark).filter(e => e.event === 'state').at(-1);
  const trashedAfter = trashedCount(hubAfter), liveBefore = liveKinds(hubBefore), liveAfter = liveKinds(hubAfter);
  const moved = movedBetween(placeBefore, hubAfter), doubled = doubledBetween(hubBefore, hubAfter);
  report(`nothing new in the Hub's Trash (${trashedBefore} -> ${trashedAfter})`, trashedAfter === trashedBefore);
  report(`the Hub still has them live (spaces ${liveBefore.space} -> ${liveAfter.space}, folders ${liveBefore.folder} -> ${liveAfter.folder}, pins ${liveBefore.pin} -> ${liveAfter.pin})`, wanted2.every(w => live(hubAfter).some(n => n.id === w)));
  report(`nothing moved on the Hub (${moved.length} moved: ${moved.slice(0, 5).join(',')})`, moved.length === 0);
  { const pf = JSON.parse(await readFile(prefsFile, 'utf8')).crescent ?? {}; const idFile = await readFile(join(profile, 'Default', 'crescent-profile-id.txt'), 'utf8').catch(() => 'none'); console.log(`${label} | profile id now ${String(pf.profile_id).slice(0, 8)} (Hub's ${P.slice(0, 8)}), id file ${idFile.trim().slice(0, 8)}, state profile ${end?.nodes?.find(n => n.type === 'profile')?.id?.slice(0, 8)}`);
    if (scenario.startsWith('profile-id') || scenario === 'copied-folder' || scenario === 'new-profile') report(`the Profile has the Hub's id again, and its file says it`, pf.profile_id === P && idFile.trim() === P && end?.nodes?.find(n => n.type === 'profile')?.id === P); }
  if (scenario === 'copied-folder' || scenario === 'new-profile') {
    await browser.stop(); await pause(1500);
    // The browser is started again with the other Profile (the copy; the one made now) in front: Default is not loaded, so its id is what the Preferences file of its folder says.
    const folder = scenario === 'copied-folder' ? 'Profile 2' : 'Profile 9';
    const began = Date.now();
    await startBrowser(folder);
    const idInPrefs = async () => JSON.parse(await readFile(join(profile, folder, 'Preferences'), 'utf8')).crescent?.profile_id;
    const settled = await until(async () => idInPrefs().catch(() => ''), `${folder} gets its id`, 90000).catch(() => '');
    report(`${folder} got its id (${Date.now() - began} ms after the start, the browser's own start and the write of its Preferences included)`, !!settled);
    await pause(5000);
    await browser.stop(); await pause(1500);
    const other = JSON.parse(await readFile(join(profile, folder, 'Preferences'), 'utf8').catch(() => '{}')).crescent ?? {};
    const otherFile = (await readFile(join(profile, folder, 'crescent-profile-id.txt'), 'utf8').catch(() => '')).trim();
    const valid = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/;
    report(`${folder} has an id of its own (${String(other.profile_id).slice(0, 8)}), not the Hub's, and its file says it`, valid.test(other.profile_id ?? '') && other.profile_id !== P && otherFile === other.profile_id);
    report('and the Hub got no second Profile of the Hub\'s id (the copy is not linked)', [...hubAfter.values()].filter(n => n.type === 'profile' && n.id === P).length === 1);
  }
  report(`nothing made twice (${doubled})`, doubled === 0);
  console.log('EVENTS ' + (await trace()).slice(mark).filter(e => e.event !== 'look').map(e => JSON.stringify(e).slice(0, 160)).slice(0, 24).join('\n'));
  { const cr = JSON.parse(await readFile(prefsFile, 'utf8').catch(() => '{}')).crescent ?? {}; console.log(`${label} | registry spaces: ${(cr.workspace_registry?.spaces ?? []).map(sp => sp.name + (sp.standin ? '(standin)' : '')).join(', ')}`); }
  report(`everything back in the browser (${back === null ? 'not within 120 s' : back + ' s'})`, !!end && wanted2.every(w => end.nodes.some(n => n.id === w)));
  row({trashed: trashedAfter - trashedBefore, moved: moved.length, doubled, back, error: await lastError(mark)});
  await finish();
} catch (error) {
  console.error(hubLog.join('').slice(-3000));
  console.error((await readFile(files.trace, 'utf8').catch(() => '')).split('\n').filter(l => !l.includes('"event":"state"')).slice(-40).join('\n'));
  console.error(String(browser?.output?.() ?? "").slice(-14000));
  const {readdir} = await import('node:fs/promises');
  console.error('profile folder:', await readdir(profile).catch(() => []));
  console.error('client folder:', await readdir(join(profile, 'Crescent Sync Client')).catch(() => []));
  throw error;
} finally {
  await browser?.stop().catch(() => {});
  try { hubSay('quit'); } catch {}
  await pause(500);
  hub?.kill('SIGTERM');
  if (process.env.CRESCENT_QA_KEEP) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true});
}
