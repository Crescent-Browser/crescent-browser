// Copyright 2026 Crescent Authors. MIT License.
// macOS only. Two computers, on throwaway data: the real browser as a JOINED computer, and the headless dev Hub acting as the other computer (its commands carry the marks a computer that follows
// docs/plans/removals-without-questions.md makes: node.trash with the position of removals.h MakeRemovalPos). One run, in this order:
//   (b) a folder with 60 pins is deleted on the other computer: it is gone here within a minute, and no question is asked;
//   (a) a Space is deleted on the other computer while this one, with the Hub out of reach, adds a page to it: the Space goes, the page is in the first Space of the same Profile, on both, no question;
//   (c) the Profile's last Space is deleted while this one adds a page to it: the page is in a Space called Home of that Profile, on both;
//   (d) everything stopped and started again: what was deleted stays deleted, and what was rescued stays where it was put.
// The page and the "split" of (a) are two pages added in the Space (this tool cannot make a split).
// Usage: node tools/chromium-removals-two-computers-qa.mjs <browser binary> --dev-hub <crescent_dev_hub>
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
import {mkdtemp, mkdir, readFile, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:net';
import {networkInterfaces, tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {findTestBrowser, launchTestBrowser, markTestDataFolder} from './chromium-test-process.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const devHub = flag('--dev-hub');
if (!devHub) throw Error('Give --dev-hub <crescent_dev_hub binary>.');
const lan = Object.values(networkInterfaces()).flat().find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address));
if (!lan) throw Error('This test needs a private IPv4 address on this computer.');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '127.0.0.1', () => { const {port} = s.address(); s.close(() => done(port)); }); });
const dir = await mkdtemp(join(tmpdir(), 'crescent-two-computers-'));
const files = {code: join(dir, 'code.txt'), trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json'), tree: join(dir, 'hub-tree.json')};
const profile = join(dir, 'profile');
let hub, browser, port;
const results = [];
const check = (what, ok, more = '') => { results.push([what, !!ok]); console.log(`${ok ? 'OK  ' : 'FAIL'} ${what}${more ? ' (' + more + ')' : ''}`); };
async function until(check, why, ms = 90000) {
  const deadline = Date.now() + ms;
  for (;;) { const value = await check(); if (value) return value; if (Date.now() > deadline) throw Error('Timed out: ' + why); await pause(500); }
}
const waited = async (f, ms) => { const t0 = Date.now(); for (;;) { if (await Promise.resolve().then(f).catch(() => false)) return Math.round((Date.now() - t0) / 1000); if (Date.now() - t0 > ms) return null; await pause(1500); } };
const trace = async () => (await readFile(files.trace, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(l => JSON.parse(l));
const lastState = async () => (await trace()).filter(e => e.event === 'state').at(-1);
const hubSay = line => hub.stdin.write(line + '\n');
async function hubTree() {
  await rm(files.tree, {force: true});
  hubSay('dump ' + files.tree);
  const {state: {nodes}} = await until(async () => { try { return JSON.parse(await readFile(files.tree, 'utf8')); } catch { return null; } }, 'the Hub dumped its tree', 10000);
  return new Map(nodes.map(n => [n.id, n]));
}
const inTrash = (tree, n) => { for (let i = 0; n && i < 100; i++) { if (n.parent === 'trash') return true; if (n.parent === 'root') return false; n = tree.get(n.parent.replace(/^fav:/, '')); } return false; };
const liveNode = (tree, id) => tree.has(id) && !inTrash(tree, tree.get(id));
const command = ops => hubSay('command ' + JSON.stringify({actor: {type: 'user', name: 'hub-mac'}, ops}));
const create = (id, type, parent, pos, group) => ({op: 'node.create', id, type, parent, pos, [type === 'pin' ? 'content' : 'meta']: group});
// The mark of a deletion (removals.h: MakeRemovalPos): "rmark", the id's bytes in hex (at least 10 bytes, NUL padded), 16 hex digits of the SHA-256 of the Profile's Hub id, "z".
const markPos = (deletion, profileId) => 'rmark' + Buffer.concat([Buffer.from(deletion), Buffer.alloc(Math.max(0, 10 - deletion.length))]).toString('hex') + createHash('sha256').update(profileId).digest('hex').slice(0, 16) + 'z';
const trashOps = (ids, profileId) => ids.map((id, i) => ({op: 'node.trash', id, pos: markPos('d' + i + randomUUID().slice(0, 6), profileId)}));
const P = randomUUID(), Q = randomUUID();
const id = (profileId = P) => `${profileId}_${randomUUID()}`;
const startHub = () => { hub = spawn(devHub, ['--state', join(dir, 'hub'), '--host', lan.address, '--port', String(port), '--auto-approve', '--no-bonjour', '--hub-mac-profile', P, '--hub-mac-name', 'Hub Mini', '--code-file', files.code], {stdio: ['pipe', 'pipe', 'pipe']}); hub.stdout.on('data', () => {}); hub.stderr.on('data', () => {}); };
const stopHub = async () => { hubSay('quit'); await pause(500); hub.kill('SIGTERM'); await pause(1500); };
const startBrowser = async () => {
  await rm(join(profile, 'DevToolsActivePort'), {force: true});
  browser = launchTestBrowser(binary, profile, null, 'Default', ['--crescent-join-hub-qa', '--crescent-check-removals', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits, '--headless=new', '--disable-features=SystemNotifications,MacAppCodeSignClone']);
};
const editDone = async edits => { const seen = (await trace()).filter(e => e.event === 'qa-edits').length; await writeFile(files.edits, JSON.stringify(edits)); await until(async () => (await trace()).filter(e => e.event === 'qa-edits').length > seen, 'the browser made the edit', 60000); };
const stateHas = async (...ids) => { const st = await lastState(); return !!st && ids.every(i => st.nodes.some(n => n.id === i)); };
const stateLacks = async (...ids) => { const st = await lastState(); return !!st && ids.every(i => !st.nodes.some(n => n.id === i)); };
const parentInState = async i => (await lastState())?.nodes.find(n => n.id === i)?.parent;
const asked = async () => (await trace()).some(e => e.held);

const withC = process.argv.includes('--last-space');
let QS, QP, QXhub, homeId;
try {
  await mkdir(join(profile, 'Default'), {recursive: true, mode: 0o700});
  await markTestDataFolder(profile);
  await writeFile(join(profile, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Home'}]}}}));
  port = await freePort();
  startHub();
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub made a pairing code', 20000);
  const S1 = id(), S2 = id();
  command([create(P, 'profile', 'root', 'i', {name: 'Work'}), create(Q, 'profile', 'root', 'r', {name: 'Side project'}), create(S1, 'space', P, 'i', {name: 'Home'}), create(S2, 'space', P, 'r', {name: 'Reading'}),
    create(id(), 'pin', S1, 'i', {url: 'https://example.com/a', title: 'A'})]);
  await until(async () => (await hubTree()).has(S2), 'the Hub holds its library');
  await startBrowser();
  await until(() => stateHas(S1, S2), 'the library arrived', 120000);

  // ---- (b) a folder with 60 pins, deleted elsewhere ----
  // (a position may not end in "0": the core refuses the whole command if one does, so the 60 positions are letters)
  const F = id(), pins60 = Array.from({length: 60}, () => id());
  command([create(F, 'folder', S1, 'm', {name: 'Sixty'}), ...pins60.map((p, i) => create(p, 'pin', F, 'b' + String.fromCharCode(97 + Math.floor(i / 26)) + String.fromCharCode(97 + i % 26), {url: 'https://example.com/sixty' + i, title: 'Sixty ' + i}))]);
  await until(() => stateHas(F, ...pins60), 'the folder with 60 pins arrived', 150000);
  await pause(5000);
  const markB = (await trace()).length;
  command([...trashOps(pins60, P), ...trashOps([F], P)]);
  const goneAfter = await waited(() => stateLacks(F, ...pins60), 90000);
  check('(b) a folder with 60 pins deleted elsewhere is gone here', goneAfter !== null, goneAfter === null ? 'not within 90 s' : goneAfter + ' s');
  check('(b) and no question was asked', !(await trace()).slice(markB).some(e => e.held));

  // ---- (a) a Space deleted elsewhere while this computer, out of reach, adds pages to it ----
  const T = id(), T1 = id();
  command([create(T, 'space', P, 's', {name: 'Doomed'}), create(T1, 'pin', T, 'i', {url: 'https://example.com/t1', title: 'T1'})]);
  await until(() => stateHas(T, T1), 'the Space arrived', 120000);
  await pause(5000);
  await stopHub();  // out of reach
  const PX = randomUUID(), PY = randomUUID();
  await editDone([{op: 'create', type: 'pin', id: PX, parent: T, url: 'https://example.com/px', title: 'Added offline'}, {op: 'create', type: 'pin', id: PY, parent: T, url: 'https://example.com/py', title: 'Added offline too'}]);
  await pause(2000);
  await browser.stop(); await pause(1500);
  startHub();  // the other computer deletes the Space, with what was in it, each on its own
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub is back', 20000);
  await pause(1500);
  command([...trashOps([T1], P), ...trashOps([T], P)]);
  await pause(1500);
  const markA = (await trace()).length;
  await startBrowser();
  // (a page the browser makes from an edit that names a UUID is adopted under that id: the Hub's id of it is the UUID itself, not "<profile>_<uuid>")
  const PXhub = PX, PYhub = PY;
  const rescued = await waited(async () => { const t = await hubTree(); return liveNode(t, PXhub) && t.get(PXhub).parent === S1 && liveNode(t, PYhub) && t.get(PYhub).parent === S1; }, 240000);
  check('(a) the pages added to the deleted Space are in the first Space of the Profile on the Hub', rescued !== null, rescued === null ? 'not within 240 s' : rescued + ' s');
  const treeA = await hubTree();
  check('(a) the Space itself is in the Trash', inTrash(treeA, treeA.get(T)));
  check('(a) here too: the Space is gone and the pages are in the first Space', await waited(async () => (await stateLacks(T)) && (await parentInState(PXhub)) === S1 && (await parentInState(PYhub)) === S1, 120000) !== null);
  check('(a) and no question was asked', !(await trace()).slice(markA).some(e => e.held));

  // ---- (c) the Profile's last Space deleted while a page is added to it: only with --last-space. The other Profile needs a window of its own here for the edit that adds the page; this tool cannot open one, so the case has never run ----
  if (withC) {
    QS = id(Q); QP = id(Q);
    command([create(QS, 'space', Q, 'i', {name: 'Only space'}), create(QP, 'pin', QS, 'i', {url: 'https://example.com/qp', title: 'QP'})]);
    // (The other Profile has no window here, so the browser's trace does not list it: the Hub is what is read for it, and the page the browser adds is told by the edit, which names the Profile.)
    await until(async () => (await hubTree()).has(QP), 'the last Space of the other Profile is on the Hub', 60000);
    await pause(5000);
    await stopHub();
    const QX = randomUUID();
    QXhub = QX;
    await editDone([{op: 'create', type: 'pin', id: QX, parent: QS, profile: Q, url: 'https://example.com/qx', title: 'Added offline to the last Space'}]);
    await pause(2000);
    await browser.stop(); await pause(1500);
    startHub();
    await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub is back', 20000);
    await pause(1500);
    command([...trashOps([QP], Q), ...trashOps([QS], Q)]);
    await pause(1500);
    await startBrowser();
    const homeOf = t => { const n = t.get(QXhub); const space = n && t.get(n.parent); return space && space.type === 'space' && space.parent === Q && space.meta?.name === 'Home' && !inTrash(t, space) ? space : null; };
    const madeHome = await waited(async () => homeOf(await hubTree()) !== null, 240000);
    check('(c) the page is in a Space called Home of that Profile on the Hub', madeHome !== null, madeHome === null ? 'not within 240 s' : madeHome + ' s');
    homeId = homeOf(await hubTree())?.id;
    // ("here too" needs the other Profile opened in a window here: the trace does not list it, so this is read on the Hub only.)


  }

  // ---- (d) both restarted ----
  await browser.stop(); await pause(1500);
  await stopHub();
  startHub();
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'the Hub is back', 20000);
  await pause(1500);
  await startBrowser();
  await until(async () => (await lastState()), 'the browser read its Profile again', 120000);
  await pause(60000);
  const treeD = await hubTree();
  const deleted = [F, ...pins60, T, T1, ...(withC ? [QS, QP] : [])];
  check('(d) after both restarted, what was deleted is still deleted on the Hub', deleted.every(d => !liveNode(treeD, d)));
  check('(d) and is not in the browser', await stateLacks(...deleted));
  check('(d) what was rescued is where it was put', liveNode(treeD, PXhub) && treeD.get(PXhub).parent === S1 && liveNode(treeD, PYhub) && treeD.get(PYhub).parent === S1 && (!withC || (liveNode(treeD, QXhub) && treeD.get(QXhub).parent === homeId)));
  check('(d) nothing was asked', !(await trace()).some(e => e.held));
} catch (error) {
  console.error(String(error.stack ?? error));
  console.error((await readFile(files.trace, 'utf8').catch(() => '')).split('\n').filter(l => !l.includes('"event":"state"') && !l.includes('"event":"look"')).slice(-40).join('\n'));
  results.push(['the run', false]);
} finally {
  await browser?.stop().catch(() => {});
  try { hubSay('quit'); } catch {}
  await pause(500);
  hub?.kill('SIGTERM');
  if (process.env.CRESCENT_QA_KEEP) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true});
}
console.log(results.every(([, ok]) => ok) ? 'REMOVALS_TWO_COMPUTERS_PASS' : 'REMOVALS_TWO_COMPUTERS_FAIL');
process.exit(results.every(([, ok]) => ok) ? 0 : 1);
