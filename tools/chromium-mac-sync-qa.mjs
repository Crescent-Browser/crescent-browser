// Copyright 2026 Crescent Authors. MIT License.
// macOS only. The real browser as a JOINED Mac against a headless Hub (native/core/sync/tools/dev_hub.cc) on this computer's private address; no account, no real Hub of anyone's.
// Docs: docs/design/mac-to-mac-sync.md, Phase A. What it checks, in a disposable user data folder:
//   - the browser pairs with the Hub (the manual QA enrollment, --crescent-join-hub-qa-pair), links its starter Profile to the Hub Mac's Profile (the `hub.mac` record) with no question, and
//     brings the Hub's Spaces, folder, pins and Favorite into its own Profile with the Hub's ids: the starter Space becomes the Hub's first Space (no extra Space is made, none is sent);
//   - the first send after that sends nothing the Hub does not already have;
//   - changes made in the browser (a pin, a folder, a Space's name: the browser's own executor, --crescent-mac-sync-qa-edits) arrive in the Hub, once;
//   - changes made in the Hub (a pin, a folder's name, a deleted pin) arrive in the browser;
//   - quitting and reopening the browser changes nothing: the same nodes, none doubled, nothing sent again;
//   - the Hub has the record of what it was told only for the linked Profile, and cookies and site data are never in anything the Hub holds.
// Usage: node tools/chromium-mac-sync-qa.mjs <browser binary> --dev-hub <crescent_dev_hub binary> [--headed] [--empty-registry | --own-library | --own-library-keep | --rejoin]
import assert from 'node:assert/strict';
import {execFileSync, spawn} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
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
// What the devices call themselves in the vault (the `devices` collection).
async function hubDeviceNames() {
  await hubTree();
  const {state} = JSON.parse(await readFile(files.tree, 'utf8'));
  return Object.values(state.collections?.devices ?? {}).map(row => row.value?.name);
}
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

async function startBrowser() {
  await rm(join(profile, 'DevToolsActivePort'), {force: true});
  browser = launchTestBrowser(binary, profile, null, 'Default', [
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
  hub = spawn(devHub, ['--state', join(dir, 'hub'), '--host', lan.address, '--port', String(port), '--auto-approve', '--no-bonjour', '--hub-mac-profile', P, '--hub-mac-name', 'Hub Mini', '--code-file', files.code],
    {stdio: ['pipe', 'pipe', 'pipe']});
  hub.stdout.on('data', d => hubLog.push(d.toString()));
  hub.stderr.on('data', d => hubLog.push(d.toString()));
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
  await until(async () => (await hubTree()).has(R1), 'the Hub holds its library');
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
  // With no name typed in Settings the computer is called what its system calls it (cut as the protocol does), never "Computer".
  const computerName = execFileSync('/usr/sbin/scutil', ['--get', 'ComputerName'], {encoding: 'utf8'}).trim();
  if (Buffer.byteLength(computerName) <= 64) await until(async () => (await hubDeviceNames()).includes(computerName), 'the Hub was not told the computer\'s own name');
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
    // The Profile has one real Space when it is linked, or, with the registry empty on disk, none: the link then gives it a stand-in Home (a Space only to open pages in, never sent: workspace_registry.h kSpaceStandInKey) that is bound to the
    // Hub's first Space (BindStandIns). What matters is the end state, asserted above (exactly the Hub's two Spaces, no third) and below (nothing sent, nothing doubled).
    assert.equal(events.find(e => e.event === 'link')?.spaces, emptyRegistry ? 0 : 1, emptyRegistry ? 'with the registry empty on disk the Profile had no real Space when it was linked (its stand-in Home is made by the link)' : 'the Profile had its first Space when it was linked');
    assert.ok(!events.some(e => e.event === 'phase' && e.phase === 3), 'the choice was never shown');
  }
  await pauseFor('library-arrived');
  // What the browser sent for the link: nothing the Hub did not have (a starter Profile has nothing of its own).
  await pause(12000);
  const afterLink = await hubTree();
  if (ownLibrary) {
    assert.equal(live(afterLink).filter(n => n.type === 'space').length, 3, 'the Hub has its two Spaces and this Mac\'s own');
    assert.equal(afterLink.get(ONLY)?.meta?.name, 'Only here', 'this Mac\'s own Space went up to the Hub');
    assert.equal(afterLink.get(S1).meta.name, 'Home', 'the Hub\'s name for the shared Space stands on the Hub');
    assert.equal(afterLink.get(P).meta.name, 'Work', 'the Hub\'s Profile name is untouched');
    assert.equal(afterLink.size, hubOps + 1, 'only this Mac\'s own Space was added to the Hub');
  } else {
    assert.equal(live(afterLink).filter(n => n.type === 'space').length, 2, 'the Hub has exactly its two Spaces');
    assert.equal(afterLink.size, hubOps, 'the Hub got no node from the starter Profile');
  }

  if (rejoin) {
    const {readdir} = await import('node:fs/promises');
    const members = async () => { const mark = hubLog.join('').length; hubSay('status'); await pause(600); return [...hubLog.join('').slice(mark).matchAll(/ {2}member (\S+) \((\w+)\)/g)].map(m => [m[1], m[2]]); };
    const pairingRequests = () => (hubLog.join('').match(/PAIRING REQUEST from/g) || []).length;
    assert.equal(pairingRequests(), 1, 'one pairing so far');
    const joined = (await members()).filter(([, role]) => role === 'member');
    assert.equal(joined.length, 1, 'this Mac is the one joined device');
    const oldDevice = joined[0][0];
    // What the Mac's Profiles are before: their folder, the Hub Profile id each took when it was linked, and their names.
    const profilesOf = async () => {
      const names = await readdir(profile);
      const state = JSON.parse(await readFile(join(profile, 'Local State'), 'utf8'));
      const rows = [];
      for (const folder of names.filter(name => name === 'Default' || /^Profile \d+$/.test(name))) {
        const prefs = JSON.parse(await readFile(join(profile, folder, 'Preferences'), 'utf8').catch(() => '{}'));
        rows.push({folder, id: prefs.crescent?.profile_id ?? '', name: state.profile?.info_cache?.[folder]?.name ?? ''});
      }
      return rows.sort((a, b) => a.folder.localeCompare(b.folder));
    };
    const countBy = (rows, key) => { const m = new Map(); for (const r of rows) if (r[key]) m.set(r[key], (m.get(r[key]) ?? 0) + 1); return m; };
    const profilesBefore = await profilesOf();
    assert.equal(countBy(profilesBefore, 'id').get(P), 1, 'one local Profile holds the Hub Profile\'s id before the rejoin');
    // The Hub Mac removes it.
    hubSay('revoke ' + oldDevice.slice(0, 12));
    await until(() => hubLog.join('').includes('revoke ' + oldDevice) && hubLog.join('').includes('done; the vault key was rotated'), 'the Hub removed the Mac', 20000);
    // Its next pull learns it (the join's phase becomes "revoked"); the Hub makes the next code, and the Mac is asked to join again until it can.
    const oldCode = (await readFile(files.code, 'utf8')).trim();
    hubSay('pair');
    await until(async () => (await readFile(files.code, 'utf8')).trim() !== oldCode, 'the Hub made a new pairing code', 20000);
    const before = (await trace()).length;
    await until(async () => {
      await writeFile(files.edits, JSON.stringify([{op: 'rejoin'}]));
      await pause(3000);
      return (await trace()).slice(before).some(e => e.event === 'rejoin' && e.retired === true);
    }, 'the removed Mac was not let join again', 120000);
    const afterRetire = (await trace()).length;
    const names = await readdir(profile);
    const aside = names.filter(name => name.startsWith('Crescent Retired Client '));
    assert.equal(aside.length, 1, 'the old client folder is set aside, once: ' + names.join(', '));
    assert.ok((await readdir(join(profile, aside[0]))).includes('replica.sqlite'), 'what was set aside is the whole old replica, not deleted');
    // A second pairing, approved as a new device (a new id), while the removed one stays removed.
    await until(() => pairingRequests() === 2 && hubLog.join('').split('approved a device').length === 3, 'the Hub saw a second, new device', 60000);
    const nowJoined = (await members()).filter(([, role]) => role === 'member');
    assert.equal(nowJoined.length, 1, 'one joined device again: the new one');
    assert.notEqual(nowJoined[0][0], oldDevice, 'a new device, not the removed one');
    // The old links were kept for this account's next pairing and are made again by ID (before any question): the link is made with no choice, and nothing is asked.
    await until(async () => (await trace()).slice(afterRetire).some(e => e.event === 'relink' && e.due >= 1), 'the old links were not found again after the rejoin', 120000);
    await until(async () => (await trace()).slice(afterRetire).some(e => e.event === 'link'), 'the old Profile was not linked again', 120000);
    assert.ok(!(await trace()).slice(afterRetire).some(e => e.event === 'phase' && e.phase === 3), 'a Profile that was linked before was asked the choice again');
    await pause(12000);
    // No Profile is duplicated: by Hub Profile id and by name, the Profiles are what they were, and the same Profile holds the same Hub Profile's id.
    const profilesAfter = await profilesOf();
    assert.equal(profilesAfter.length, profilesBefore.length, 'a Profile was made by the rejoin: ' + JSON.stringify(profilesAfter));
    assert.deepEqual([...countBy(profilesAfter, 'id')].sort(), [...countBy(profilesBefore, 'id')].sort(), 'Hub Profile ids are held once each, as before');
    assert.deepEqual([...countBy(profilesAfter, 'name')].sort(), [...countBy(profilesBefore, 'name')].sort(), 'no Profile name is there twice');
    assert.equal(profilesAfter.find(row => row.id === P)?.folder, profilesBefore.find(row => row.id === P)?.folder, 'the same Profile holds the Hub Profile again');
    assert.ok(![...countBy(profilesAfter, 'id').values()].some(count => count > 1), 'two Profiles hold the same Hub Profile');
    const hubProfiles = live(await hubTree()).filter(n => n.type === 'profile');
    assert.equal(hubProfiles.length, 2, 'the Hub still has its two Profiles, and no "Your Crescent" was sent up beside them: ' + hubProfiles.map(n => n.meta?.name).join(', '));
    assert.ok(!(await readdir(join(profile, 'Crescent Sync Client'))).includes('relink-profiles.json'), 'the kept links were used once and removed');
    const localState = JSON.parse(await readFile(join(profile, 'Local State'), 'utf8'));
    const sideProjects = Object.values(localState.profile?.info_cache ?? {}).filter(entry => entry.name === 'Side project').length;
    assert.equal(sideProjects, 1, 'the Hub\'s other Profile was not made a second time');
    const own = JSON.parse(await readFile(join(profile, 'Default', 'Preferences'), 'utf8'));
    assert.ok((own.crescent?.workspace_registry?.spaces?.length ?? 0) >= 1, 'the Profile kept its Spaces');
    await browser.stop();
    console.log('MAC_SYNC_QA_PASS (rejoin after the Hub removed this Mac): the old pairing was set aside whole, the Mac joined as a new device, the old Profiles were linked again by ID with no question, no Profile was made twice');
    hubSay('quit');
    await pause(500);
    hub.kill('SIGTERM');
    if (process.env.CRESCENT_QA_KEEP) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true});
    process.exit(0);
  }
  // The browser's own changes arrive in the Hub.
  const made = id(), madeFolder = id();
  await writeFile(files.edits, JSON.stringify([
    {op: 'create', type: 'pin', id: made, parent: S1, url: 'https://local.example.com/', title: 'Made on the joined Mac'},
    {op: 'create', type: 'folder', id: madeFolder, parent: S2, name: 'Local folder'},
    {op: 'rename', type: 'space', id: S2, name: 'Reading (renamed here)'},
  ]));
  const inHub = await until(async () => { const t = await hubTree(); return t.has(made) && t.has(madeFolder) && t.get(S2)?.meta?.name === 'Reading (renamed here)' && t; }, 'the browser\'s changes arrived in the Hub');
  assert.equal(inHub.get(made).parent, S1);
  assert.equal(inHub.get(made).content.url, 'https://local.example.com/');
  assert.equal(inHub.get(madeFolder).parent, S2);
  assert.equal(inHub.get(madeFolder).meta.name, 'Local folder');

  // The Hub's changes arrive in the browser.
  const fromHub = id();
  command([
    create(fromHub, 'pin', S2, 'z', {url: 'https://example.com/from-hub', title: 'Pinned on the Hub Mac'}),
    {op: 'node.setMeta', id: F1, meta: {name: 'Docs (renamed on the Hub)'}},
    {op: 'node.trash', id: B},
  ]);
  const after = await until(async () => {
    const state = await lastState();
    const n = state && byId(state);
    return n && n.has(fromHub) && n.get(F1)?.name === 'Docs (renamed on the Hub)' && !n.has(B) && state;
  }, 'the Hub\'s changes arrived in the browser');
  nodes = byId(after);
  assert.equal(nodes.get(fromHub).parent, S2);
  assert.ok(nodes.has(made) && nodes.has(madeFolder) && nodes.get(S2).name === 'Reading (renamed here)', 'the browser kept its own changes');
  await pauseFor('hub-changes-arrived');
  const inState = async pred => { const st = await lastState(); return st && pred(byId(st), st) && st; };
  await until(() => inState((n, state) => state.nodes.filter(node => node.type === 'profile' && node.id === Q).length === 1), 'a Profile was made for the Hub\'s other Profile at the first join, and linked', 60000);
  // A Profile's LAST Space deleted on another computer goes here too and is not sent back (implementation-status.md, 2026-12-14). Nobody ever opened this Profile here, so no window may come forward for it:
  // the Profile in front stays the one in front.
  {
    const QS = `${Q}_${randomUUID()}`, QP = `${Q}_${randomUUID()}`;
    command([create(QS, 'space', Q, 'i', {name: 'Side'}), create(QP, 'pin', QS, 'i', {url: 'https://example.com/side', title: 'Side page'})]);
    await until(() => inState(n => n.has(QS) && n.has(QP)), 'a Space and its page reached a Profile nobody opened here', 60000);
    const front = () => readFile(join(profile, 'Crescent Front Profile'), 'utf8');
    const inFront = await front();
    const hubSpaces = async () => live(await hubTree()).filter(n => n.type === 'space').map(n => n.id).sort();
    command([{op: 'node.trash', id: QS}]);
    await until(() => inState(n => !n.has(QS) && !n.has(QP)), 'the last Space of that Profile went too', 60000);
    const left = await hubSpaces();
    await pause(15000);
    assert.equal((await hubTree()).get(QS).parent, 'trash', 'it was not sent back to the Hub');
    assert.deepEqual(await hubSpaces(), left, 'and no Space was made in its place');
    assert.equal(await front(), inFront, 'the Profile in front is still the one in front');
    assert.ok(await inState(n => n.has(S1) && n.has(fromHub)), 'the other Profile is untouched');
  }
  await pause(12000);
  const settled = await hubTree();
  const sentBack = [...settled.values()].filter(n => n.id === B ? n.parent !== 'trash' : false);
  assert.equal(sentBack.length, 0, 'the pin the Hub deleted was not sent back');

  // Quit and reopen: the same nodes, none doubled, nothing made again.
  // (The test starts this one Profile by name, so the Hub's other Profile has no window this time and is not read; a person's start brings every Profile back.)
  const ofThisProfile = state => state.nodes.filter(n => n.id !== Q && !n.id.startsWith(Q + '_'));
  const before = JSON.stringify(ofThisProfile(after).map(n => [n.id, n.type, n.parent, n.name, n.url]).sort());
  const hubBefore = settled.size;
  await browser.stop();
  await startBrowser();
  const reopened = await until(async () => {
    const state = await lastState();
    return state && ofThisProfile(state).length >= ofThisProfile(after).length && (await trace()).filter(e => e.event === 'state').length > 0 && state;
  }, 'the reopened browser did not report its state');
  await pause(15000);
  const again = await lastState();
  assert.equal(JSON.stringify(ofThisProfile(again).map(n => [n.id, n.type, n.parent, n.name, n.url]).sort()), before, 'quitting and reopening changed what the browser has');
  const settledAgain = await hubTree();
  assert.equal(settledAgain.size, hubBefore, 'quitting and reopening sent something to the Hub');
  void reopened;

  // ================= Phase B (docs/design/mac-to-mac-sync.md): Spaces follow the Trash, mass removals wait, a Profile that is gone is let go of, Add rows, wake sources, the look's cost =================
  const clientDir = join(profile, 'Crescent Sync Client');
  const readJson = async file => JSON.parse(await readFile(file, 'utf8'));
  const edit = async list => { await writeFile(files.edits, JSON.stringify(list)); await until(async () => !(await readFile(files.edits, 'utf8').catch(() => '')), 'the browser read the edits', 20000); };
  const bulkPins = (parent, count, tag) => Array.from({length: count}, (_, i) => ({id: id(), op: create(null, 'pin', parent, 'q' + String.fromCharCode(97 + Math.floor(i / 26)) + String.fromCharCode(97 + i % 26), {url: `https://bulk.example.com/${tag}/${i}`, title: `Bulk ${tag} ${i}`})}));

  // B2, at the first join: the Hub's other Profile was made here as a new Profile of its own, once, and linked by itself (through a window that is never shown), so nothing waits.
  await until(async () => readFile(join(clientDir, 'first-join.json'), 'utf8').catch(() => ''), 'the Hub\'s other Profiles were made at the first join', 20000);
  const pendingLinks = await readJson(join(clientDir, 'pending-links.json'));
  assert.equal(pendingLinks.links.length, 0, 'nothing waits to be linked: ' + JSON.stringify(pendingLinks.links));
  if (ownLibrary) {
    // B5: a Profile with a library of its own was saved to a file before it was merged.
    const {readdir} = await import('node:fs/promises');
    const exported = (await readdir(join(profile, 'Default'))).filter(f => /^Crescent Data before joining your Hub .*\.json$/.test(f));
    assert.equal(exported.length, 1, 'the library was saved to a file before it was merged into the Hub\'s');
    const exportedJson = await readJson(join(profile, 'Default', exported[0]));
    assert.equal(exportedJson.schema, 'crescent-local-export/v2');
    assert.ok(JSON.stringify(exportedJson).includes('Only here'), 'the file holds this Mac\'s own Space');
    assert.ok(!JSON.stringify(exportedJson).includes('Reading'), 'and not what came from the Hub afterwards');
    const notices = await readJson(join(clientDir, 'notices.json'));
    assert.ok(notices.notices.some(n => n.id.startsWith('export-before-merge:') && n.text.includes('Crescent Data before joining')), 'Settings is told where the file is');
  }

  // B6: a change on the Hub reaches the browser by the long poll, well inside the 10 s interval it used to wait for.
  const quick = id();
  const t0 = Date.now();
  command([create(quick, 'pin', S1, 'zz', {url: 'https://example.com/quick', title: 'Quick'})]);
  await until(() => inState(n => n.has(quick)), 'a pin made on the Hub reached the browser', 30000);
  const latency = Date.now() - t0;
  assert.ok(latency < 8000, `the Hub's change took ${latency} ms: the long poll does not wake the browser`);
  assert.ok((await trace()).some(e => e.event === 'wake' && e.why === 'long-poll'), 'the long poll woke a round');

  // A Hub Profile made later is made here by itself, as a new local Profile of its name, and gets a window that is never shown. (The edit presses Add, which is a no-op once it is under way.)
  const Z = randomUUID();
  const zMark = (await trace()).length;
  command([create(Z, 'profile', 'root', 'w', {name: 'Created later'})]);
  await until(async () => (await trace()).slice(zMark).some(e => e.event === 'library-bring' && e.profile === Z), 'a Hub Profile made later is brought in by itself', 60000);
  await pauseFor('add-row');
  await until(async () => (await trace()).slice(zMark).some(e => e.event === 'library-window'), 'the Profile made for it got a window that is never shown', 60000);
  await until(async () => (await trace()).filter(e => e.event === 'pull').at(-1)?.addable === 0, 'the Add row went once the Profile was made', 30000);

  // B2, as the person presses Add (real two-Mac run, 2026-12-06): the Hub Mac made a Profile, named it later, and its first Space has the name; Add gives the new Profile a window. It must be linked
  // to the Hub Profile before anything is sent, take the Hub's Space as its first (no starter "Home" next to it), and send no Profile-level command; the first Profile's sync goes on.
  {
    const Y = randomUUID(), SY = `${Y}_${randomUUID()}`, PY = `${Y}_${randomUUID()}`, mine = `${Y}_${randomUUID()}`;
    const mark = (await trace()).length;
    command([create(Y, 'profile', 'root', 'x', {name: 'Profile'}), create(SY, 'space', Y, 'i', {name: 'Created later'}), create(PY, 'pin', SY, 'i', {url: 'https://example.com/y', title: 'Y on the Hub'})]);
    command([{op: 'node.setMeta', id: Y, meta: {name: 'Added later'}}]);
    await until(async () => (await trace()).slice(mark).some(e => e.event === 'pull' && e.addable === 1), 'the Hub Profile made later is seen', 30000);
    await edit([{op: 'add-profile-window', remote: Y}]);
    const arrivedY = await until(() => inState(n => n.has(SY) && n.has(PY)), 'the Hub Profile\'s Space and page arrived in the Profile Add made', 90000);
    const ys = byId(arrivedY);
    assert.deepEqual(arrivedY.nodes.filter(n => n.type === 'space' && n.parent === Y).map(n => n.id), [SY], 'the new Profile has the Hub\'s Space and no starter Space of its own');
    assert.equal(ys.get(SY).name, 'Created later');
    assert.equal(ys.get(Y)?.type, 'profile', 'the new Profile has the Hub Profile\'s id (it is linked)');
    await pauseFor('add-linked');
    await pause(25000);
    const events = (await trace()).slice(mark);
    assert.ok(!events.some(e => e.event === 'phase' && e.error), 'no error: ' + JSON.stringify(events.filter(e => e.event === 'phase' && e.error)));
    assert.ok(!events.some(e => e.event === 'published' && e.error), 'no send was refused or failed: ' + JSON.stringify(events.filter(e => e.event === 'published' && e.error)));
    assert.ok(events.every(e => e.event !== 'published' || !e.refused), 'no Profile was refused');
    // A page made in the new Profile reaches the Hub, and the Hub's text and place for both Profiles are untouched.
    await edit([{op: 'create', type: 'pin', id: mine, parent: SY, profile: Y, url: 'https://local.example.com/y', title: 'Made in the added Profile'}]);
    const inHubY = await until(async () => { const t = await hubTree(); return t.has(mine) && t; }, 'a page made in the added Profile reached the Hub', 60000);
    assert.equal(inHubY.get(mine).parent, SY);
    assert.equal(inHubY.get(Y).meta.name, 'Added later', 'the Hub kept its name for the Profile');
    assert.equal(inHubY.get(P).meta.name, 'Work');
    assert.equal(live(inHubY).filter(n => n.type === 'space' && n.parent === Y).length, 1, 'the Hub has no extra Space under the added Profile');
    assert.ok(!(await trace()).slice(mark).some(e => e.event === 'phase' && e.error), 'no error after the page was sent either');
  }

  // The real new-Profile path (second two-Mac run, 2026-12-06): "Add Profile…" makes a Profile whose first window gives it its first Space, named Home, so that it has a Space title row, an inline Create
  // Space form, and a Space of its own for sync to put pages in.
  {
    const mark = (await trace()).length;
    await edit([{op: 'new-profile-window'}]);
    const made = await until(async () => (await trace()).slice(mark).find(e => e.event === 'new-profile'), 'a Profile made as Add Profile makes it reported its Spaces', 30000);
    assert.deepEqual(made.spaces, ['Home'], 'a new Profile has its first Space, Home, and no other: ' + JSON.stringify(made.spaces));
  }

  // The Hub Mac's Profile made with Add Profile on the build of that day had NO Space, so what the Hub holds for it is the Space the Hub Mac made up ("home-<profile>") with the pinned page under it.
  // Add on this Mac gives the new Profile a starter Space that is bound to that one; the page must arrive in it, a page made here must go up under it, nothing is skipped without Settings saying so, and
  // when the Hub Mac then makes a real first Space (the update) the Profile ends with that one Space, the page in it and no extra "Home".
  {
    const Y2 = randomUUID(), HOME = `home-${Y2}`, PY2 = `${Y2}_${randomUUID()}`, mine2 = `${Y2}_${randomUUID()}`;
    const mark = (await trace()).length;
    command([create(Y2, 'profile', 'root', 'y', {name: 'Added Fresh'}), create(HOME, 'space', Y2, 'i', {name: 'Home'}), create(PY2, 'pin', HOME, 'i', {url: 'https://example.org/?fresh=hub', title: 'Example Domain'})]);
    await until(async () => (await trace()).slice(mark).some(e => e.event === 'pull' && e.addable === 1), 'the Profile the Hub Mac added is seen', 30000);
    await edit([{op: 'add-profile-window', remote: Y2}]);
    const got = await until(() => inState(n => n.has(PY2)), 'the Hub Mac\'s page arrived in the Profile Add made (its Space is the Hub Mac\'s made-up Home)', 90000);
    const gs = byId(got);
    assert.equal(gs.get(PY2).parent, HOME, 'the page is in the Space that is bound to the made-up Home');
    assert.deepEqual(got.nodes.filter(n => n.type === 'space' && n.parent === Y2).map(n => n.id), [HOME], 'one Space, no starter Home beside it');
    await edit([{op: 'create', type: 'pin', id: mine2, parent: HOME, profile: Y2, url: 'https://local.example.com/y2', title: 'Made in the copy'}]);
    const up = await until(async () => { const t = await hubTree(); return t.has(mine2) && t; }, 'a page made in the added Profile reached the Hub under the Hub Mac\'s first Space', 60000);
    assert.equal(up.get(mine2).parent, HOME);
    assert.equal(live(up).filter(n => n.type === 'space' && n.parent === Y2).length, 1, 'the Hub has no extra Space');
    assert.ok(!(await trace()).slice(mark).some(e => e.event === 'phase' && e.error), 'no error');
    assert.ok(!(await trace()).slice(mark).some(e => e.event === 'unplaced'), 'nothing was left unplaced: every page found its Space');
    // The Hub Mac makes its first real Space: the made-up Home goes, the page moves, and this Mac ends with one Space.
    const REAL = `${Y2}_${randomUUID()}`;
    command([create(REAL, 'space', Y2, 'a', {name: 'Home'}), {op: 'node.move', id: PY2, parent: REAL, pos: 'i'}, {op: 'node.trash', id: HOME}]);
    const healed = await until(() => inState(n => n.has(REAL) && n.get(PY2)?.parent === REAL && !n.has(HOME)), 'the Profile has the Hub Mac\'s real first Space and the made-up one is gone', 90000);
    assert.deepEqual(healed.nodes.filter(n => n.type === 'space' && n.parent === Y2).map(n => n.id), [REAL], 'one Space after the Hub Mac made its own');
    assert.equal(live(await hubTree()).filter(n => n.type === 'space' && n.parent === Y2).length, 1, 'and one on the Hub');
  }

  // A Profile that syncs but is not getting everything says so in Settings: a Hub page under a folder this browser cannot make (a blank name) is skipped round after round (NO_PARENT), and that is
  // "unplaced", never "Up to date". When the folder is gone the line goes.
  {
    const BADF = id(), UNDER = id();
    const mark = (await trace()).length;
    command([create(BADF, 'folder', S1, 'zzx', {name: '  '}), create(UNDER, 'pin', BADF, 'i', {url: 'https://example.com/under-a-bad-folder', title: 'Under a folder this Mac cannot make'})]);
    const said = await until(async () => (await trace()).slice(mark).find(e => e.event === 'unplaced' && e.profiles >= 1), 'a page this Mac could not place was said, not left silent', 60000);
    assert.ok(said.count >= 1, 'with its count');
    assert.ok(!(await inState(n => n.has(UNDER))), 'and it is not in the browser');
    command([{op: 'node.trash', id: BADF}]);
    await until(async () => (await trace()).slice(mark).filter(e => e.event === 'unplaced').at(-1)?.profiles === 0, 'the line went when the folder did', 60000);
  }

  // Stop syncing this Mac: a round that is under way is ended at once, nothing moves either way while it is stopped, and Connect starts it again (second two-Mac run: a first press did not stick).
  {
    const stopped = id(), whileStopped = id();
    const mark = (await trace()).length;
    // A change on the Hub, and the press right behind it, so that a round is under way or about to start.
    command([create(stopped, 'pin', S1, 'zzy', {url: 'https://example.com/before-stop', title: 'Before the stop'})]);
    await edit([{op: 'stop'}]);
    await until(async () => (await trace()).slice(mark).some(e => e.event === 'stop' && e.stopped === true), 'Stop syncing this Mac took effect', 20000);
    await until(async () => (await trace()).filter(e => e.event === 'phase').at(-1)?.phase === 0, 'the phase is Off', 20000);
    const stoppedAt = (await trace()).length;
    command([create(whileStopped, 'pin', S1, 'zzz', {url: 'https://example.com/while-stopped', title: 'While stopped'})]);
    await edit([{op: 'create', type: 'pin', id: `${P}_${randomUUID()}`, parent: S1, url: 'https://local.example.com/while-stopped', title: 'Made here while stopped'}]).catch(() => {});
    await pause(25000);
    const during = (await trace()).slice(stoppedAt);
    assert.ok(!during.some(e => e.event === 'pull' || e.event === 'applied' || e.event === 'published'), 'nothing was pulled, applied or sent while stopped: ' + JSON.stringify(during.filter(e => ['pull', 'applied', 'published'].includes(e.event)).slice(0, 3)));
    assert.ok(!(await inState(n => n.has(whileStopped))), 'the Hub\'s page did not arrive while stopped');
    assert.ok(!during.some(e => e.event === 'phase' && e.phase !== 0), 'and the phase never went back to Up to date by itself');
    await pauseFor('stopped');
    await edit([{op: 'connect'}]);
    await until(() => inState(n => n.has(whileStopped)), 'Connect started it again and the Hub\'s page arrived', 60000);
  }

  // B1: a Space another device deleted goes from the browser, and is not sent back.
  command([{op: 'node.trash', id: S2}]);
  await until(() => inState(n => !n.has(S2) && !n.has(R1) && !n.has(madeFolder)), 'the Space the Hub deleted went from the browser, with what it held', 45000);
  await pause(12000);
  assert.equal((await hubTree()).get(S2).parent, 'trash', 'the deleted Space was not sent back to the Hub');
  await pauseFor('space-deleted-notice');
  assert.ok(await inState(n => n.has(S1) && n.has(A) && n.has(C)), 'the other Space and its pages are untouched');
  // The browser deletes a Space (Delete Space): the Hub gets it in the Trash, and it does not come back.
  const S3 = id(), pin3 = id();
  command([create(S3, 'space', P, 'u', {name: 'Made on the Hub'}), create(pin3, 'pin', S3, 'i', {url: 'https://example.com/s3', title: 'In S3'})]);
  await until(() => inState(n => n.has(S3) && n.has(pin3)), 'a Space made on the Hub reached the browser', 45000);
  await edit([{op: 'remove', type: 'space', id: S3}]);
  await until(async () => (await hubTree()).get(S3)?.parent === 'trash', 'the Space deleted in the browser went to the Hub\'s Trash', 90000);
  await pause(12000);
  assert.equal((await hubTree()).get(S3).parent, 'trash', 'and did not come back');
  assert.ok(await inState(n => !n.has(S3) && !n.has(pin3)), 'it is gone from the browser too');
  // The Profile's first Space goes while it has another (this Mac's own, or one the Hub just made): with its pages, and it stays in the Trash.
  let home = ONLY;  // the Space the rest of the run puts pages in
  if (!ownLibrary) {
    home = id();
    command([create(home, 'space', P, 'v', {name: 'Second home'})]);
    await until(() => inState(n => n.has(home)), 'the Hub\'s new Space reached the browser', 45000);
  }
  command([{op: 'node.trash', id: S1}]);
  await until(() => inState(n => !n.has(S1) && !n.has(A) && !n.has(C) && n.has(home)), 'a Space the Hub deleted went while the Profile has another', 60000);

  // B3, what the Hub brings in: a Hub that removes most of a Profile waits for the person.
  const wave1 = bulkPins(home, 70, 'one');
  command(wave1.map(w => ({...w.op, id: w.id})));
  await until(() => inState(n => wave1.every(w => n.has(w.id))), 'the Hub\'s 70 pages reached the browser', 90000);
  command(wave1.slice(0, 50).map(w => ({op: 'node.trash', id: w.id})));
  await until(async () => (await trace()).some(e => e.event === 'applied' && e.held >= 1 && e.heldRemoved === 50), 'the removal of 50 pages was held', 60000);
  await pause(12000);
  assert.ok(await inState(n => wave1.every(w => n.has(w.id))), 'nothing was removed while the question waits');
  await pauseFor('held-apply');
  assert.equal((await hubTree()).get(wave1[0].id).parent, 'trash', 'and nothing was sent back for them');
  await edit([{op: 'answer', direction: 'apply', profile: P, remove: true}]);
  await until(() => inState(n => wave1.slice(0, 50).every(w => !n.has(w.id)) && wave1.slice(50).every(w => n.has(w.id))), '"Remove them here" removed the 50', 60000);
  await pause(10000);
  assert.equal((await hubTree()).get(wave1[0].id).parent, 'trash', 'confirmed removals stay removed');
  // "Keep them": the browser keeps them and the Hub gets them back.
  const wave2 = bulkPins(home, 70, 'two');
  command(wave2.map(w => ({...w.op, id: w.id})));
  await until(() => inState(n => wave2.every(w => n.has(w.id))), 'the next 70 pages reached the browser', 90000);
  // (The first question is asked by every round until it is answered: only a round after this removal is about the second.)
  const asked = (await trace()).length;
  command(wave2.slice(0, 50).map(w => ({op: 'node.trash', id: w.id})));
  await until(async () => (await trace()).slice(asked).some(e => e.event === 'applied' && e.held >= 1 && e.heldRemoved === 50), 'the second removal of 50 pages was held', 60000);
  await edit([{op: 'answer', direction: 'apply', profile: P, remove: false}]);
  await until(async () => { const t = await hubTree(); return wave2.slice(0, 50).every(w => t.get(w.id)?.parent === home); }, '"Keep them" put the 50 pages back on the Hub', 90000);
  assert.ok(await inState(n => wave2.every(w => n.has(w.id))), 'and the browser still has them');

  // B3, what this Mac would send: its own large deletion goes at once, with no question (docs/plans/removals-without-questions.md, 7.1 and 7.10): the edit stands for the person's, so each page has a marker.
  const sentBefore = (await trace()).length;
  await edit(wave2.slice(0, 49).map(w => ({op: 'remove', type: 'pin', id: w.id})));
  await until(async () => { const t = await hubTree(); return wave2.slice(0, 49).every(w => t.get(w.id)?.parent === 'trash'); }, 'the 49 pages this Mac deleted went to the Hub\'s Trash at once, with no question', 90000);
  // (The trace of a send says ops, error, refused and undeclared; "held" is no field of it any more, so nothing is asked of that. What must hold: no send of these was refused, none failed, and no marker left a list unexplained.)
  { const all = await trace(), undeclaredBefore = Math.max(0, ...all.slice(0, sentBefore).filter(e => e.event === 'published').map(e => e.undeclared ?? 0));
    const sends = all.slice(sentBefore).filter(e => e.event === 'published');
    assert.ok(sends.some(e => e.ops > 0), 'the deletion was sent');
    assert.ok(!sends.some(e => e.error || e.refused > 0 || (e.undeclared ?? 0) > undeclaredBefore), 'and no send was refused or failed, and nothing left a list without a marker saying why: ' + JSON.stringify(sends.filter(e => e.error || e.refused > 0 || (e.undeclared ?? 0) > undeclaredBefore))); }
  assert.ok((await hubTree()).get(wave2[49].id)?.parent === home, 'the page that was not deleted is still on the Hub');
  // What the Hub brings in with the mark of a deletion a person made (removals.h: MakeRemovalPos) goes at once too, of any size; the same removal with no mark waited above.
  // The mark of a deletion (native/core/sync/removals.cc: MakeRemovalPos): "rmark", the deletion's id as hex digits (padded with NULs to 10 bytes), the first 16 hex digits of the SHA-256 of the Profile's Hub id, "z".
  const markPos = deletion => 'rmark' + Buffer.from(deletion.padEnd(10, '\0'), 'latin1').toString('hex') + createHash('sha256').update(P).digest('hex').slice(0, 16) + 'z';
  // The same reading the core makes (IsRemovalPos / ReadRemovalPos / RemovalPosProfileTag): asserted before the mark's effect is tested, so that an unmarked removal can never stand in for a marked one.
  const readsAsMark = pos => /^rmark((?:[0-9a-f]{2}){10,40})([0-9a-f]{16})z$/.test(pos) && RegExp.$2 === createHash('sha256').update(P).digest('hex').slice(0, 16);
  const wave4 = bulkPins(home, 70, 'four');
  command(wave4.map(w => ({...w.op, id: w.id})));
  await until(() => inState(n => wave4.every(w => n.has(w.id))), 'the next 70 pages reached the browser', 90000);
  const markedAt = (await trace()).length;
  const marks = wave4.slice(0, 50).map((w, i) => markPos('qa-marked-' + i));  // (a distinct deletion for each page)
  assert.ok(marks.every(readsAsMark) && new Set(marks).size === 50, 'the marks the test makes are marks the core reads, for this Profile, one for each page');
  command(wave4.slice(0, 50).map((w, i) => ({op: 'node.trash', id: w.id, pos: marks[i]})));
  await until(() => inState(n => wave4.slice(0, 50).every(w => !n.has(w.id)) && wave4.slice(50).every(w => n.has(w.id))), 'a removal of 50 pages that carries the mark of a deletion went at once', 90000);
  assert.ok(!(await trace()).slice(markedAt).some(e => e.event === 'applied' && e.held >= 1), 'with no question');

  // A big library arrives in rounds of 150 actions (kActionsAtOnce), and a look at it is measured (reviewer note b).
  const wave3 = bulkPins(home, 400, 'three');
  for (let i = 0; i < wave3.length; i += 100) command(wave3.slice(i, i + 100).map(w => ({...w.op, id: w.id})));  // (a command holds at most 256 ops)
  await until(() => inState(n => wave3.every(w => n.has(w.id))), 'the Hub\'s 400 pages reached the browser in rounds', 240000);
  assert.ok((await trace()).filter(e => e.event === 'applied' && e.actions >= 100 && e.made === 150).length >= 2, 'a big first apply was made 150 actions at a time');
  await pause(12000);
  // The cost of a look (reviewer note b): measured on a Profile of about 500 nodes, and the next look is spaced by it.
  const looks = (await trace()).filter(e => e.event === 'look');
  const biggest = looks.reduce((m, e) => Math.max(m, e.lookMicros), 0);
  const widest = looks.reduce((m, e) => Math.max(m, e.nodes), 0);
  console.error(`LOOK_COST: ${looks.length} looks, at most ${biggest} microseconds for ${widest} nodes`);
  assert.ok(looks.length > 5 && widest > 400, 'the looks were measured on a big Profile');
  assert.ok(biggest < 250000, `a look took ${biggest} microseconds`);
  const dearest = looks.filter(e => e.nodes > 400).reduce((m, e) => Math.max(m, e.nextLookMs), 0);
  console.error(`LOOK_GAP: at ${widest} nodes the next look waits ${dearest} ms`);
  assert.ok(looks.every(e => e.nextLookMs >= 5000), 'looks are never closer than 5 s');

  // B2: the Hub deletes the Profile this Mac linked: this Mac lets go, keeps everything, and says so; nothing is sent for it.
  const hubSizeBefore = (await hubTree()).size;
  command([{op: 'node.trash', id: P}]);
  await until(async () => (await trace()).some(e => e.event === 'released' && e.hubDeleted === true), 'the Profile the Hub deleted was let go of', 90000);
  const notices = await readJson(join(clientDir, 'notices.json'));
  assert.ok(notices.notices.some(n => n.id === 'profile-deleted-on-hub:' + P && n.text.includes('stays on this Mac')), 'Settings says the Profile stays on this Mac');
  await pause(15000);
  const afterGone = await hubTree();
  assert.equal(afterGone.size, hubSizeBefore, 'nothing was sent for a Profile that is gone');
  assert.equal(afterGone.get(P).parent, 'trash', 'the Hub\'s Trash was left as it is');
  const kept = await readJson(join(clientDir, 'kept-apart.json'));
  assert.ok(kept.folders.includes('Default'), 'a Profile the Hub deleted is kept apart for good');
  assert.ok(!(await trace()).filter(e => e.event === 'phase').slice(-6).some(e => e.phase === 3), 'it is not asked to merge into a Hub Profile that is gone');
  await pauseFor('profile-released');
  await browser.stop();
  const prefsAfter = await readJson(join(profile, 'Default', 'Preferences'));
  assert.ok(prefsAfter.crescent?.workspace_registry?.spaces?.length >= 1, 'the Profile still has its Spaces');
  assert.notEqual(prefsAfter.crescent?.profile_id, P, 'and an id of its own, never the Hub\'s again');
  assert.deepEqual((await readJson(join(clientDir, 'pending-links.json'))).links, [], 'no Profile made for the Hub\'s Profiles waits to be linked');
  await startBrowser();
  await pause(15000);
  assert.equal((await hubTree()).size, hubSizeBefore, 'reopening sent nothing');
  console.error('MAC_SYNC_QA_PHASE_B_PASS: Spaces follow the Trash both ways, a Profile\'s last one too and with no window brought forward, what the Hub removes with no mark waits (both answers), what it removes with a mark and what this Mac deletes goes at once, the Hub\'s other Profiles were made at the first join, Add, a Profile that is gone was let go of, long poll latency ' + latency + ' ms');
  // The check of 7.1 runs in this run (--crescent-check-removals): no id left a list of the browser without a marker or a named reason, in the whole run.
  { const undeclared = Math.max(0, ...(await trace()).filter(e => e.event === 'published').map(e => e.undeclared ?? 0)); assert.equal(undeclared, 0, `${undeclared} id(s) left a list with no marker and no named reason`); }
  console.log('MAC_SYNC_QA_PASS' + (ownLibrary ? ' (own library, merge)' : emptyRegistry ? ' (empty registry)' : '') + ': paired, a Profile linked to the Hub Mac\'s Profile (a starter Profile with no question), the Hub\'s library arrived (the starter Space is the Hub\'s first), the browser\'s own pin, folder and rename arrived in the Hub, the Hub\'s pin, rename and deletion arrived in the browser, reopened with nothing doubled or sent again');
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
