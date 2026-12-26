// Copyright 2026 Crescent Authors. MIT License.
// Windows half of tools/chromium-hub-move-qa.mjs: the Hub moves between two test browsers of one PC, there and back, also while a browser of either side is ended in the middle and while another program
// holds a file in a folder the move renames. The fixture accounts service is the other script's. Run it through that script.
//
// A PC is not linked to its account's Hub by itself (cloud_account_policy.h: MayLinkThroughAccount), so the second computer is given the Hub's pairing code in Welcome, as a person does.
// The browsers listen on 127.0.0.1 only: a build that is not official, where --crescent-hub-move-qa in a data folder marked for tests keeps the Hub, the offer of the new Hub and the joined
// computer on this computer (sync_qa_run.h: SyncQaLoopbackMove). Every data folder is made for the run; nothing of a person's is read.
// A data folder that was kept (CRESCENT_QA_KEEP) has a Hub in it: started without these switches it listens on the network, and Windows Firewall asks about the browser.
//
// The cases, in order (CRESCENT_HUB_MOVE_CASES=name,name runs only those after the setup): cancel, move, back, crash-frozen-old, crash-frozen-new, crash-offered-old, crash-offered-new,
// crash-swap-new, crash-swap-old, crash-demote-old, held-client, held-staged, held-staged-crash, held-hub. Each move goes from whichever computer is the Hub then to the other one.
// The browser windows show on the screen, as in tools/windows-sync-qa.mjs: a headless browser opens no window of a second Profile, and a Profile with no window takes no change.
import assert from 'node:assert/strict';
import {execFile, spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {createWriteStream, existsSync, readFileSync, readdirSync} from 'node:fs';
import {access, mkdir, readFile, readdir, rename, rm, writeFile} from 'node:fs/promises';
import {hostname} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';

const run = promisify(execFile);
const welcome = 'chrome://crescent-welcome/';
const kChoose = 3, kUpToDate = 6;  // mac_sync.h: View::Phase, as the joined computer's trace numbers it
const lines = async file => (await readFile(file, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(line => { try { return JSON.parse(line); } catch { return {}; } });  // (the last line may be half written)
const gone = async file => access(file).then(() => false, () => true);
// The Profiles, Spaces, folders, pins and Favorites, one line each.
const rows = nodes => nodes.map(n => [n.type, n.id, n.parent, n.type === 'pin' ? n.url : n.name, n.type === 'pin' ? n.title : ''].join(' | ')).sort();
const only = (a, b) => a.filter(row => !b.includes(row));
// The order of each list's members, as the browser has them.
const orders = nodes => Object.fromEntries([...new Set(nodes.filter(n => n.type !== 'profile').map(n => n.parent))].sort().map(parent => [parent, nodes.filter(n => n.parent === parent && n.type !== 'profile').map(n => n.id)]));

export async function windowsHubMove({binary, dir, origin, account, password, row, owners, linkAsks, sha, failed}) {
  const at = (...parts) => join(dir, ...parts);
  const started = Date.now();
  const say = text => console.log(`[${((Date.now() - started) / 1000).toFixed(0).padStart(4)} s] ${text}`);

  const computer = name => {
    const data = at(name + '-data'), inside = file => join(data, 'Crescent Sync QA', file);
    return {name, data, downloads: at(name + '-downloads'), config: at(name + '-config'), since: 0,
      hubEdits: inside('hub-edits.json'), hubState: inside('hub-state.json'), secrets: inside('hub-secrets.jsonl'), hubTrace: inside('hub-trace.jsonl'),
      clientEdits: inside('client-edits.json'), clientTrace: inside('client-trace.jsonl'), command: inside('hub-move'), moveTrace: inside('hub-move.trace')};
  };
  const a = computer('a'), b = computer('b'), both = [a, b];
  const other = c => c === a ? b : a;
  let hub = a;  // the computer that is the Hub now

  const switches = c => [
    '--user-data-dir=' + c.data, '--use-mock-keychain', '--no-default-browser-check', '--disable-background-networking', '--disable-component-update',
    '--media-router=0', '--disable-features=MediaRouter,DialMediaRouteProvider',  // (looking for cast devices opens a listener, which the firewall asks about)
    '--no-proxy-server', '--crescent-safe-browsing-proxy=off', '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost',
    '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--enable-logging=stderr', '--crescent-import-source-root=' + at('no-other-browsers'),
    '--crescent-accounts-origin=' + origin, '--crescent-phone-sync-qa', '--crescent-phone-sync-qa-secrets', '--crescent-phone-sync-qa-edits', '--crescent-phone-sync-qa-state',
    '--crescent-mac-sync-qa', '--crescent-mac-sync-qa-edits', '--crescent-hub-move-qa=' + c.command, '--crescent-join-prompt-qa=allow',
  ];

  // ---- the browsers ----
  const running = c => c.child && c.child.exitCode === null && c.child.signalCode === null;
  async function start(c, {firstRun = false} = {}) {
    await rm(join(c.data, 'DevToolsActivePort'), {force: true});
    await rm(c.hubState, {force: true});
    c.since = (await lines(c.clientTrace)).length;  // (what the last run traced is not what this one has)
    const log = createWriteStream(at(c.name + '-output.txt'), {flags: 'a'});
    const child = spawn(binary, [...switches(c), firstRun ? '--force-first-run' : '--no-first-run', 'about:blank'], {stdio: ['ignore', 'pipe', 'pipe'], env: {...process.env, CRESCENT_CONFIG_DIR: c.config}});
    child.stdout.pipe(log, {end: false});
    child.stderr.pipe(log, {end: false});
    c.child = child;
    c.page = undefined;
    c.exited = new Promise(done => { child.once('exit', done); child.once('error', done); });
    const [port, path] = (await until(async () => { const text = await readFile(join(c.data, 'DevToolsActivePort'), 'utf8').catch(() => ''); return text.includes('\n') && text; }, `no DevTools of ${c.name}`, 60000)).trim().split('\n');
    c.cdp = await connectCDP(`ws://127.0.0.1:${Number(port)}${path.trim()}`);
  }
  // The processes of this run's browser on `c`: its data folder is made for the run, so nothing else has it on its command line. (A browser quotes it for its own processes.)
  async function processesOf(c) {
    const {stdout} = await run('powershell', ['-NoProfile', '-NonInteractive', '-Command',
      "Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -and $_.CommandLine.Contains($env:QA_DATA) } | ForEach-Object { $_.ProcessId }"], {env: {...process.env, QA_DATA: c.data}, windowsHide: true});
    return stdout.split(/\s+/).filter(Boolean).map(Number);
  }
  // Ends the browser at once, as a crash does: the main process first (at this very moment), then whatever it had started.
  async function crash(c) {
    const child = c.child;
    c.child = undefined;
    try { process.kill(child.pid, 'SIGKILL'); } catch {}
    await run('taskkill', ['/PID', String(child.pid), '/T', '/F'], {windowsHide: true}).catch(() => {});
    await Promise.race([c.exited, pause(10000)]);
    c.cdp?.close();
    for (let i = 0; i < 20; i++) {
      const left = await processesOf(c);
      if (!left.length) break;
      if (i > 6) for (const pid of left) await run('taskkill', ['/PID', String(pid), '/T', '/F'], {windowsHide: true}).catch(() => {});
      await pause(500);
    }
  }
  async function stop(c) {
    if (!c.child) return true;
    let quit = false;
    if (running(c)) {
      c.cdp?.send('Browser.close').catch(() => {});
      await Promise.race([c.exited, pause(20000)]);
      quit = !running(c);
    }
    await crash(c);
    return quit;
  }

  async function until(look, why, ms = 120000) {
    const deadline = Date.now() + ms;
    for (;;) {
      if (failed()) throw failed();
      for (const c of both) if (c.child && !running(c)) throw Error(`the browser of ${c.name} is gone (see ${at(c.name + '-output.txt')})`);
      const found = await look();
      if (found) return found;
      if (Date.now() > deadline) throw Error('Timed out: ' + (typeof why === 'function' ? await why() : why));
      await pause(300);
    }
  }

  // ---- Welcome ----
  async function page(c, expression) {
    if (!c.page) {
      const target = await until(async () => (await c.cdp.send('Target.getTargets')).targetInfos.find(t => t.url === welcome), `${c.name} shows no Welcome window`);
      c.page = (await c.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
    }
    const answer = await c.cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true, awaitPromise: true}, c.page);
    assert.ok(!answer.exceptionDetails, `Welcome of ${c.name} could not be driven: ${expression}: ${answer.exceptionDetails?.exception?.description}`);
    return answer.result.value;
  }
  const welcomeSays = c => page(c, "JSON.stringify({step: window.crescentWelcome?.step, setup: document.getElementById('setup-message').textContent, hub: document.getElementById('hub-status')?.textContent, client: document.getElementById('client-message').textContent})").catch(e => e.message);
  const onWelcome = (c, expression, why, ms) => until(() => page(c, expression), async () => `${why}; Welcome of ${c.name}: ${await welcomeSays(c)}`, ms);
  const signIn = c => onWelcome(c, `(() => {
    const fields = document.getElementById('setup-email-fields');
    if (window.crescentWelcome?.step !== 1 || document.getElementById('setup-signin').closest('[hidden]') || fields.disabled) return false;
    document.getElementById('setup-email-address').value = ${JSON.stringify(account.email)};
    document.getElementById('setup-password').value = ${JSON.stringify(password)};
    document.getElementById('setup-email').requestSubmit();
    return true;
  })()`, 'no sign-in form');
  const openWindow = c => c.cdp.send('Target.createTarget', {url: 'about:blank', newWindow: true});

  // ---- what a computer has ----
  const localState = async c => { for (let i = 0; ; i++) { try { return JSON.parse(await readFile(join(c.data, 'Local State'), 'utf8')); } catch (e) { if (i > 20) throw e; await pause(100); } } };
  const installation = async c => sha((await localState(c)).crescent?.hub_installation ?? '');
  const folders = c => !existsSync(c.data) ? [] : readdirSync(c.data).filter(name => name.startsWith('Crescent ') && name !== 'Crescent Sync QA').sort();
  const has = (c, ...parts) => existsSync(join(c.data, ...parts));
  const hubStores = c => has(c, 'Crescent Sync', 'hub.sqlite') || has(c, 'Crescent Sync', 'device.sqlite');
  const moveRecord = async c => { const record = (await localState(c)).crescent?.hub_move; return record && Object.keys(record).length ? record : null; };
  async function nodesOf(c) {
    if (c === hub) { try { return JSON.parse(await readFile(c.hubState, 'utf8')).nodes; } catch { return undefined; } }
    return (await lines(c.clientTrace)).slice(c.since).filter(e => e.event === 'state').at(-1)?.nodes;
  }
  const sees = (c, test, why, ms) => until(async () => { const nodes = await nodesOf(c); return nodes && test(new Map(nodes.map(n => [n.id, n])), nodes) && nodes; }, why, ms);
  // Both have the same Spaces, folders, pins and Favorites. What is returned is the Hub's, with its Profiles.
  async function inStep(why) {
    let last;
    const library = nodes => rows(nodes.filter(n => n.type !== 'profile'));
    return until(async () => {
      const here = await nodesOf(hub), there = await nodesOf(other(hub));
      if (!here || !there) { last = {missing: !here ? 'no library of the Hub ' + hub.name : 'no library of the joined computer ' + other(hub).name}; return false; }
      last = {hub: library(here), other: library(there)};
      return JSON.stringify(last.hub) === JSON.stringify(last.other) && {rows: rows(here), orders: orders(here), nodes: here};
    }, () => last?.missing ? `${why}: ${last.missing}` : `${why}\n    only on the Hub (${hub.name}): ${JSON.stringify(only(last.hub, last.other))}\n    only on ${other(hub).name}: ${JSON.stringify(only(last.other, last.hub))}`, 180000);
  }
  async function ask(c, edits) {
    const file = c === hub ? c.hubEdits : c.clientEdits;
    await until(() => gone(file), `${c.name} did not take the last changes`);
    await writeFile(file + '.tmp', JSON.stringify(edits));
    await rename(file + '.tmp', file);
  }
  let profile = '', home = '';
  const id = (of = profile) => `${of}_${randomUUID()}`;
  const space = (at, name) => ({op: 'create', type: 'space', id: at, parent: profile, profile, name});
  const folder = (at, parent, name) => ({op: 'create', type: 'folder', id: at, parent, profile, name});
  const pin = (at, parent, path, title, of = profile) => ({op: 'create', type: 'pin', id: at, parent, profile: of, url: 'https://example.com/' + path, title});
  // A pin made on each side reaches the other.
  async function syncBothWays(label) {
    const made = [];
    for (const c of [hub, other(hub)]) {
      const at = id();
      await ask(c, [pin(at, home, `${label}-${c.name}`, `${label}, made on ${c.name}`)]);
      await sees(other(c), m => m.has(at), `${label}: a pin made on ${c.name} (${c === hub ? 'the Hub' : 'joined'}) did not reach ${other(c).name}`, 180000);
      await sees(c, m => m.has(at), `${label}: ${c.name} does not have its own new pin`);
      made.push(at);
    }
    return made;
  }

  // ---- the move ----
  const moveEvents = async (c, from = 0) => (await lines(c.moveTrace)).slice(from);
  const command = (c, text) => writeFile(c.command, text);
  // "check" until the computer says the Hub can be moved. A refusal right after a start is what a person sees too: it is printed, and asked again.
  async function askPlan(c) {
    const refused = [];
    const plan = await until(async () => {
      const from = (await moveEvents(c)).length;
      await command(c, 'check');
      const answer = await until(async () => (await moveEvents(c, from)).find(e => e.event === 'plan'), `${c.name} never answered whether the Hub can be moved`, 60000);
      if (answer.ok) return answer;
      refused.push(answer.error);
      await pause(3000);
      return false;
    }, () => `the Hub cannot be moved to ${c.name}: ${refused.join(', ')}`, 180000);
    if (refused.length) say(`     (${c.name} was first refused: ${refused.join(', ')})`);
    return plan;
  }
  const disk = async c => ({folders: folders(c), hubStores: hubStores(c), enabled: has(c, 'Crescent Sync', 'enabled'), owner: !!(await localState(c)).crescent?.hub_owner,
    record: await moveRecord(c).then(r => r && `${r.role}/${r.state}`)});
  // What is wrong with the two computers as they are now: an empty list when there is exactly one Hub, the account's, and nothing of a move is left.
  async function wrong() {
    const problems = [];
    const hashes = await Promise.all(both.map(installation));
    const owner = both[hashes.indexOf(row.ownerHash)];
    if (!owner) return ['the account names neither computer'];
    const client = other(owner);
    if (row.pendingHash) problems.push('a move is still pending at the account');
    for (const c of both) {
      const record = await moveRecord(c);
      if (record) problems.push(`${c.name} still has a move (${record.role}/${record.state})`);
      for (const name of folders(c)) if (/^Crescent (Sync\.staged-|Move Staging )/.test(name)) problems.push(`${c.name} still has "${name}"`);
    }
    for (const name of ['hub.sqlite', 'device.sqlite', 'enabled']) if (!has(owner, 'Crescent Sync', name)) problems.push(`${owner.name} is the account's Hub and has no Crescent Sync/${name}`);
    if (folders(owner).some(name => name.startsWith('Crescent Sync Client'))) problems.push(`${owner.name} is the Hub and still has a client folder`);
    if (hubStores(client)) problems.push(`${client.name} is not the Hub and still has a Hub's stores`);
    if (!folders(client).some(name => name.startsWith('Crescent Sync Client') && has(client, name, 'replica.sqlite'))) problems.push(`${client.name} has no client folder with replica.sqlite`);
    const ownerState = (await localState(owner)).crescent ?? {}, clientState = (await localState(client)).crescent ?? {};
    if (ownerState.hub_owner !== account.id) problems.push(`${owner.name} is the Hub and crescent.hub_owner is ${JSON.stringify(ownerState.hub_owner)}`);
    if (clientState.hub_owner) problems.push(`${client.name} is not the Hub and has crescent.hub_owner`);
    const slot = Object.values(clientState.account_replicas ?? {})[0];
    if (!slot || slot.relationship !== row.relationship || slot.joined !== row.relationship) problems.push(`${client.name}'s saved pairing is not a joined one of the account's Hub: ${JSON.stringify(slot)}`);
    return problems;
  }
  // Waits until there is exactly one Hub and it has stayed so for ten seconds. A move whose other side was lost ends after A's five minutes of waiting.
  async function settled(ms = 600000) {
    let since = 0, last = [];
    await until(async () => {
      last = await wrong();
      if (last.length) { since = 0; return false; }
      since ||= Date.now();
      return Date.now() - since > 10000;
    }, async () => `the two computers did not come to rest with one Hub: ${last.join('; ')}\n    ${a.name}: ${JSON.stringify(await disk(a))}\n    ${b.name}: ${JSON.stringify(await disk(b))}`, ms);
  }
  // The new Hub's list of devices: the other computer, a PC, by its name, and not itself.
  async function deviceList(when) {
    const file = JSON.parse(await readFile(join(hub.data, 'Crescent Sync', 'devices.json'), 'utf8'));
    const listed = Object.values(file);
    assert.ok(listed.length === 1 && listed[0].platform === 'windows' && listed[0].name === hostname(),
      `${when}: devices.json of the Hub ${hub.name} should list one PC called "${hostname()}", it lists ${JSON.stringify(file)}`);
    await until(async () => {
      let state;
      try { state = JSON.parse(await readFile(hub.hubState, 'utf8')); } catch { return false; }
      return state.devices.length === 1 && state.devices[0].platform === 'windows' && state.devices[0].name === hostname();
    }, async () => `${when}: the Hub ${hub.name} shows as its devices ${await readFile(hub.hubState, 'utf8').then(t => JSON.stringify(JSON.parse(t).devices), e => e.message)}`);
  }
  // Moves the Hub from whichever computer has it to the other. `before` runs before "confirm", `during` after it (end a browser, let go of a file). Whatever happens, the end has
  // one Hub, both in step, and the library as it was.
  async function moveHub(label, {before, during, mayStay = false} = {}) {
    const from = hub, to = other(hub);
    const had = await inStep(`${label}: the two libraries differ before the move`);
    const ownersBefore = owners.length;
    const marks = {from: (await moveEvents(from)).length, to: (await moveEvents(to)).length};
    const retired = () => ({from: folders(from).filter(n => n.startsWith('Crescent Retired Hub ')).length, to: folders(to).filter(n => n.startsWith('Crescent Retired Client ')).length});
    const retiredBefore = retired();
    const clientSince = (await lines(from.clientTrace)).length;  // (what `from` traces from here on is what it has as a joined computer)
    await askPlan(to);
    const context = {from, to, marks};
    await before?.(context);
    await command(to, 'confirm');
    const confirmed = Date.now();
    const times = waits(confirmed, [[from, marks.from], [to, marks.to]]);
    await during?.(context);
    if (!during) {
      const newHash = await installation(to);
      await until(() => row.ownerHash === newHash, async () => `${label}: the account never named ${to.name} the owner\n    ${from.name}: ${JSON.stringify(await disk(from))}\n    ${to.name}: ${JSON.stringify(await disk(to))}`, 240000);
    }
    await until(async () => (await moveEvents(from, marks.from)).some(e => e.event === 'state') || (await moveEvents(to, marks.to)).some(e => e.event === 'state' && e.state === 'abandoned'),
      `${label}: nothing happened on either computer after "confirm"`);
    await settled();
    times.stop(`at rest ${Math.round((Date.now() - confirmed) / 1000) - 10} s`);
    const moved = row.ownerHash === await installation(to);
    if (!mayStay) assert.ok(moved, `${label}: the Hub did not move: it is still ${from.name}`);
    assert.deepEqual(owners.length, ownersBefore + (moved ? 1 : 0), `${label}: the account row changed its owner ${owners.length - ownersBefore} times`);
    if (moved) {
      hub = to;
      await rm(from.hubState, {force: true});  // (the old Hub's last word, not to be read when it is the Hub again)
      if (from.child && from.since < clientSince) from.since = clientSince;
    }
    assert.deepEqual(retired(), moved ? {from: retiredBefore.from + 1, to: retiredBefore.to + 1} : retiredBefore, `${label}: folders set aside (${folders(from).join(', ')} | ${folders(to).join(', ')})`);
    // A change on each side first: what is read after it is what each has now.
    const made = await syncBothWays(label);
    const now = await inStep(`${label}: the two libraries differ after the move`);
    const lost = only(had.rows, now.rows), added = only(now.rows, had.rows).filter(r => !made.some(at => r.includes(at)));
    assert.ok(!lost.length && !added.length, `${label}: the library changed across the move\n    gone: ${JSON.stringify(lost)}\n    new: ${JSON.stringify(added)}`);
    const keep = list => Object.fromEntries(Object.entries(list).map(([parent, ids]) => [parent, ids.filter(i => !made.includes(i))]));
    assert.deepEqual(keep(now.orders), keep(had.orders), `${label}: the order of a list changed across the move`);
    if (moved) await deviceList(label);
    // The old Hub froze before it offered, and offered before it said it moved.
    const states = (await moveEvents(from, marks.from)).filter(e => e.event === 'state' && e.role === 'from').map(e => e.state);
    if (moved) {
      const [frozen, offered, done] = ['frozen', 'offered', 'moved'].map(s => states.indexOf(s));
      const order = states.join(',');
      // (A crash can lose the line of a state that was passed; what is there is in order.)
      assert.ok((during || (frozen >= 0 && offered >= 0 && done >= 0)) && (frozen < 0 || offered < 0 || frozen < offered) && (offered < 0 || done < 0 || offered < done), `${label}: the old Hub's states were ${order}`);
    }
    say(`     ${label}: ${moved ? `the Hub is ${to.name}` : `the Hub stayed on ${from.name}`} after ${((Date.now() - confirmed) / 1000).toFixed(0)} s; old Hub: ${states.join(' > ') || '-'}; new: ${(await moveEvents(to, marks.to)).filter(e => e.event === 'state' && e.role === 'to').map(e => e.state).join(' > ') || '-'}`);
    say(`     first seen, seconds after "confirm": ${times.list.join(', ')}`);
  }

  // When each state of a move, and each change at the account service, was first seen (the traces carry no times).
  function waits(from, sides) {
    const list = [], seen = new Set();
    let owner = row.ownerHash, pending = row.pendingHash;
    const note = what => list.push(`${what} ${((Date.now() - from) / 1000).toFixed(1)} s`);
    const look = () => {
      for (const [c, mark] of sides) {
        let text = '';
        try { text = readFileSync(c.moveTrace, 'utf8'); } catch {}
        for (const line of text.split('\n').slice(mark)) {
          const role = /"role":"(\w+)"/.exec(line)?.[1], state = /"state":"(\w+)"/.exec(line)?.[1];
          if (role && state && !seen.has(c.name + state)) { seen.add(c.name + state); note(`${c.name}/${state}`); }
        }
      }
      if (row.pendingHash && !pending) note('account: offered');
      if (row.ownerHash !== owner) note('account: new owner');
      else if (pending && !row.pendingHash) note('account: offer taken back');
      owner = row.ownerHash;
      pending = row.pendingHash;
    };
    const timer = setInterval(look, 100);
    timer.unref();
    return {list, stop(last) { clearInterval(timer); look(); list.push(last); }};
  }

  // Looks without a break until `test` answers true, then ends the browser at that moment.
  async function crashWhen(victim, test, what, ms = 120000) {
    const deadline = Date.now() + ms;
    while (!test()) {
      if (Date.now() > deadline) throw Error(`never saw ${what}`);
      await new Promise(done => setImmediate(done));
      if (failed()) throw failed();
    }
    await crash(victim);
    say(`     ended the browser of ${victim.name} when ${what}; on disk: ${a.name} ${JSON.stringify(await disk(a))}, ${b.name} ${JSON.stringify(await disk(b))}`);
  }
  const traced = (c, from, role, state) => () => {
    let text;
    try { text = readFileSync(c.moveTrace, 'utf8'); } catch { return false; }
    return text.split('\n').slice(from).some(line => line.includes(`"role":"${role}"`) && line.includes(`"state":"${state}"`));
  };
  const again = async c => { await pause(3000); await start(c); };
  const crashAt = (side, state) => ({mayStay: true, during: async ({from, to, marks}) => {
    const victim = side === 'old' ? from : to;
    await crashWhen(victim, traced(from, marks.from, 'from', state), `the old Hub was ${state}`);
    await again(victim);
  }});

  // A file of `c` held open by another program with no sharing at all, until release().
  async function hold(c, ...parts) {
    const file = join(c.data, ...parts, 'qa-held.txt');
    await writeFile(file, 'held by the test\n');
    const child = spawn('powershell', ['-NoProfile', '-NonInteractive', '-Command',
      "$f = [IO.File]::Open($env:QA_HELD, 'Open', 'Read', 'None'); [Console]::Out.WriteLine('held'); [Console]::In.ReadLine() | Out-Null; $f.Close()"], {env: {...process.env, QA_HELD: file}, stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true});
    const exited = new Promise(done => child.once('exit', done));
    await new Promise((done, fail) => { child.stdout.on('data', data => { if (String(data).includes('held')) done(); }); child.once('exit', () => fail(Error('could not hold ' + file))); });
    let released = false;
    const release = async () => { if (released) return; released = true; child.stdin.end('\n'); await exited; };
    held.push(release);
    return release;
  }
  const held = [];
  const listing = (c, name) => has(c, name) ? readdirSync(join(c.data, name)).filter(n => !/-(wal|shm|journal)$|\.tmp$/.test(n)).sort() : null;
  // A folder the move is to rename, with a file held in it: the step waits, the folder stays whole under its old name, and the move goes on when the file is let go.
  async function heldStaysWhole(c, name, target, contents) {
    const now = listing(c, name);
    assert.ok(now, `${c.name}: "${name}" was renamed although a file in it is held open (now: ${folders(c).join(', ')})`);
    const missing = only(contents, now);
    assert.deepEqual(missing, [], `${c.name}: "${name}" lost these while a file in it was held: ${missing.join(', ')}`);
    assert.ok(!target(c), `${c.name}: part of "${name}" is under its new name too (${folders(c).join(', ')})`);
  }

  const cases = {
    cancel: async () => {
      const from = hub, to = other(hub), ownerHash = row.ownerHash, seq = row.moveSeq;
      const marks = (await moveEvents(from)).length;
      await askPlan(to);
      await until(async () => (await moveEvents(from, marks)).some(e => e.event === 'state' && e.state === 'prepared'), `${from.name} never had a prepared move`);
      assert.equal(row.ownerHash, ownerHash, 'nothing changed at the account service for a prepared move');
      await command(to, 'cancel');
      await until(async () => !(await moveRecord(from)) && !(await moveRecord(to)), async () => `the prepared move is not gone: ${JSON.stringify([await moveRecord(from), await moveRecord(to)])}`);
      assert.equal(row.ownerHash, ownerHash);
      assert.equal(row.moveSeq, seq, 'a cancelled preparation reached the account service');
      assert.ok(!(await moveEvents(from, marks)).some(e => e.state === 'frozen'), 'the Hub froze for a move that was only prepared');
      await syncBothWays('after the cancel');
    },
    move: () => moveHub('move'),
    back: () => moveHub('back'),
    'crash-frozen-old': () => moveHub('old Hub ended when frozen', crashAt('old', 'frozen')),
    'crash-frozen-new': () => moveHub('new Hub ended when the old one froze', crashAt('new', 'frozen')),
    'crash-offered-old': () => moveHub('old Hub ended when it had offered', crashAt('old', 'offered')),
    'crash-offered-new': () => moveHub('new Hub ended when the old one had offered', crashAt('new', 'offered')),
    'crash-swap-new': () => moveHub('new Hub ended during its swap', {during: async ({to}) => {
      const before = new Set(folders(to));
      await crashWhen(to, () => folders(to).some(n => n.startsWith('Crescent Retired Client ') && !before.has(n)), 'its client folder had just been set aside');
      await again(to);
    }}),
    'crash-swap-old': () => moveHub('old Hub ended during the new one\'s swap', {during: async ({from, to}) => {
      const before = new Set(folders(to));
      await crashWhen(from, () => folders(to).some(n => n.startsWith('Crescent Retired Client ') && !before.has(n)), 'the new Hub was swapping');
      await again(from);
    }}),
    'crash-demote-old': () => moveHub('old Hub ended while becoming a joined computer', {during: async ({from}) => {
      await crashWhen(from, () => folders(from).some(n => n.startsWith('Crescent Move Staging ') || n.startsWith('Crescent Sync Client')), 'its client folder was being made', 240000);
      await again(from);
    }}),
    'held-client': () => {
      let release, name, contents, retired;
      return moveHub('a file held in the new Hub\'s client folder', {
        before: async ({to}) => {
          name = folders(to).find(n => n.startsWith('Crescent Sync Client'));
          release = await hold(to, name);
          contents = listing(to, name);
          retired = folders(to).filter(n => n.startsWith('Crescent Retired Client ')).length;
        },
        during: async ({to}) => {
          const hash = await installation(to);
          await until(() => row.ownerHash === hash, 'the account never named the new Hub', 240000);
          await pause(30000);
          await heldStaysWhole(to, name, c => folders(c).filter(n => n.startsWith('Crescent Retired Client ')).length > retired || hubStores(c), contents);
          say(`     held for 30 s: ${JSON.stringify(await disk(to))}`);
          await release();
        },
      });
    },
    'held-staged': () => heldStaged(false),
    'held-staged-crash': () => heldStaged(true),
    'held-hub': () => {
      let release, contents;
      return moveHub('a file held in the old Hub\'s folder', {
        before: async ({from}) => {
          release = await hold(from, 'Crescent Sync');
          contents = listing(from, 'Crescent Sync');
        },
        during: async ({from, to}) => {
          const hash = await installation(to);
          await until(() => row.ownerHash === hash, 'the account never named the new Hub', 240000);
          await until(() => hubStores(to) && has(to, 'Crescent Sync', 'enabled'), 'the new Hub never finished its swap', 180000);
          await pause(30000);
          const before = contents.filter(n => n !== 'enabled');  // (the demote's first step turns the Hub off, which takes this mark: design 13.1, 9)
          await heldStaysWhole(from, 'Crescent Sync', c => folders(c).filter(n => n.startsWith('Crescent Retired Hub ')).some(n => !retiredHubs.has(n)), before);
          say(`     held for 30 s: ${JSON.stringify(await disk(from))}`);
          await release();
        },
      });
    },
  };
  let retiredHubs = new Set();
  function heldStaged(end) {
    let release, name, contents;
    return moveHub(`a file held in the staged Hub folder${end ? ', and the new Hub ended meanwhile' : ''}`, {
      during: async ({to}) => {
        await until(() => { name = folders(to).find(n => n.startsWith('Crescent Sync.staged-')); return name && has(to, name, 'staged.complete'); }, 'no staged Hub folder was finished');
        release = await hold(to, name);
        contents = listing(to, name);
        const hash = await installation(to);
        await until(() => row.ownerHash === hash, 'the account never named the new Hub', 240000);
        await pause(20000);
        await heldStaysWhole(to, name, hubStores, contents);
        say(`     held for 20 s: ${JSON.stringify(await disk(to))}`);
        if (end) {
          await crash(to);
          say(`     ended the browser of ${to.name} in the middle of its swap`);
          await again(to);
          await pause(20000);
          await heldStaysWhole(to, name, hubStores, contents);
        }
        await release();
      },
    });
  }

  // ---- the run ----
  async function check(name, body) {
    const from = Date.now();
    say(`---- ${name}`);
    retiredHubs = new Set(folders(hub).filter(n => n.startsWith('Crescent Retired Hub ')));
    await body();
    say(`PASS ${name} (${Math.round((Date.now() - from) / 1000)} s)`);
  }

  async function setUp() {
    await mkdir(at('no-other-browsers'), {recursive: true});
    for (const c of both) {
      await mkdir(c.data, {recursive: true});
      await mkdir(c.downloads, {recursive: true});
      // The first start of a data folder, on nothing: the browser marks it. Without the mark no QA switch is honoured.
      await start(c);
      await until(() => existsSync(join(c.data, 'Crescent Sync QA', 'mark')),`${c.name} did not mark its data folder`, 60000);
      await stop(c);
      for (const file of [c.clientTrace, c.secrets, c.hubState, c.hubTrace, c.moveTrace]) await rm(file, {force: true});
      await mkdir(join(c.data, 'Default'), {recursive: true});
      await writeFile(join(c.data, 'Default', 'Preferences'), JSON.stringify({download: {default_directory: c.downloads, prompt_for_download: false},
        ...(c === a ? {crescent: {workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Desk'}]}}} : {})}));
    }

    await start(a, {firstRun: true});
    await signIn(a);
    await onWelcome(a, 'window.crescentWelcome?.step === 9', 'A: no Hub choices');
    await onWelcome(a, "!!document.getElementById('plan-go-free') && !document.getElementById('plan-go-free').disabled", 'A: no Continue free button');
    await page(a, "document.getElementById('devices-panel').hidden && document.getElementById('use-devices').click()");
    await page(a, "document.getElementById('plan-go-free').click()");
    await onWelcome(a, 'window.crescentWelcome?.step === 10', 'A: no Recovery Kit step');
    await onWelcome(a, "!document.getElementById('kit-save').disabled && !document.getElementById('kit-continue').disabled", 'A: no Recovery Kit');
    await page(a, "document.getElementById('kit-continue').click()");
    await onWelcome(a, 'window.crescentWelcome?.step === 2', 'A: Continue did not download and confirm the Kit');
    assert.deepEqual((await readdir(a.downloads)).filter(n => /^Crescent Recovery Kit.*\.txt$/.test(n)), ['Crescent Recovery Kit.txt'], 'A: the Recovery Kit is in the download folder, once');
    await until(() => row.ready, 'the account service never heard that the Hub is ready');
    row.initialized = true;  // (the onboarding's last step, which this test does not walk)
    assert.equal(row.ownerHash, await installation(a), 'A owns the row');
    await openWindow(a);

    await sees(a, (_, all) => all.some(n => n.type === 'space'), 'A: the Hub never showed its Profile and Space');

    // B signs in and is asked for the Hub's pairing code.
    await start(b, {firstRun: true});
    await signIn(b);
    await onWelcome(b, "(() => { const f = document.getElementById('pair-code'); return !f.hidden && !f.closest('[hidden]'); })()", 'B: Welcome never asked for the pairing code');
    const secrets = (await lines(a.secrets)).length;
    await ask(a, [{op: 'pair'}]);
    const code = await until(async () => (await lines(a.secrets)).slice(secrets).find(e => e.event === 'pairing-url')?.url, 'A made no pairing code');
    await page(b, `(() => { document.getElementById('pair-code-text').value = ${JSON.stringify(code)}; document.getElementById('pair-code').requestSubmit(); })()`);
    await until(async () => (await lines(a.hubTrace)).some(e => e.event === 'join-prompt'), async () => 'A was never asked about B; Welcome of B: ' + await welcomeSays(b));
    await until(async () => Object.keys((await localState(b)).crescent?.account_replicas ?? {}).length, async () => 'B saved no pairing; Welcome of B: ' + await welcomeSays(b));
    await openWindow(b);
    let chose = false;
    await until(async () => {
      const events = (await lines(b.clientTrace)).slice(b.since);
      if (!chose && events.some(e => e.phase === kChoose)) { chose = true; await ask(b, [{op: 'choose', choice: 'merge'}]); say('     B was asked whether to merge: merged'); }
      return events.some(e => e.phase === kUpToDate);
    }, async () => 'B never was up to date with the Hub; its last events: ' + JSON.stringify((await lines(b.clientTrace)).slice(-5).map(e => ({...e, nodes: undefined}))), 240000);
    await inStep('B does not have the Hub\'s library after joining');
    assert.deepEqual(linkAsks, [], 'a PC asked the account to link it to the Hub');

    // Welcome is finished on both: from here on each starts as a browser in daily use does.
    for (const c of both) {
      assert.ok(await stop(c), `${c.name} did not quit when asked`);
      const file = join(c.data, 'Default', 'Preferences');
      const prefs = JSON.parse(await readFile(file, 'utf8'));
      (prefs.crescent ??= {}).onboarding = {...prefs.crescent.onboarding, completed: true};
      await writeFile(file, JSON.stringify(prefs));
    }
    await start(a);
    await start(b);

    // A library with two Profiles, Spaces, a folder, pins and a Favorite. (Made now: a browser whose Welcome is not finished makes no Space for a new Profile.)
    const first = await sees(a, (_, all) => all.some(n => n.type === 'space'), 'A: the Hub never showed its Space after it started again');
    const desk = first.find(n => n.type === 'space');
    profile = desk.parent;
    home = desk.id;
    const reading = id(), box = id(), pins = [id(), id(), id(), id()];
    await ask(a, [space(reading, 'Reading'), folder(box, home, 'Recipes'), pin(pins[0], home, 'home', 'Home pin'), pin(pins[1], box, 'recipe', 'A recipe'), pin(pins[2], reading, 'article', 'An article'),
      pin(pins[3], 'fav:' + profile, 'favorite', 'A Favorite'), {op: 'new-profile'}]);
    const two = await sees(a, (_, all) => all.filter(n => n.type === 'profile').length === 2 && all.some(n => n.type === 'space' && n.parent !== profile), 'A: no second Profile with a Space');
    const second = two.find(n => n.type === 'profile' && n.id !== profile).id;
    const secondHome = two.find(n => n.type === 'space' && n.parent === second).id;
    const secondPin = id(second);
    await ask(a, [pin(secondPin, secondHome, 'second-profile', 'In the second Profile', second)]);
    await sees(a, m => m.has(secondPin) && pins.every(p => m.has(p)), 'A: the library was not made');
    await sees(b, m => m.has(secondPin) && pins.every(p => m.has(p)), 'B: the library did not arrive', 240000);
    await syncBothWays('after both started again');
    const state = await inStep('the libraries differ after both started again');
    say(`A has ${state.nodes.length} nodes in two Profiles`);
    say(`set up: B joined by the pairing code; B has ${(await nodesOf(b)).filter(n => n.type === 'profile').length} of the Hub's ${state.nodes.filter(n => n.type === 'profile').length} Profiles`);
  }

  const wanted = process.env.CRESCENT_HUB_MOVE_CASES?.split(',').map(s => s.trim()).filter(Boolean) ?? Object.keys(cases);
  for (const name of wanted) assert.ok(cases[name], `no case "${name}": ${Object.keys(cases).join(', ')}`);
  let failure;
  try {
    await check('set up: A is the Hub, B joins it with its pairing code', setUp);
    for (const name of wanted) await check(name, cases[name]);
  } catch (error) {
    failure = error;
    for (const c of both) {
      const events = (await lines(c.moveTrace)).slice(-25).map(e => e.event === 'state' ? `${e.role}/${e.state}` : JSON.stringify(e));
      const sync = (await lines(c.clientTrace)).slice(-200).filter(e => !['state', 'look'].includes(e.event)).slice(-12).map(e => JSON.stringify({...e, nodes: undefined}));
      const hubSide = (await lines(c.hubTrace)).slice(-12).map(e => JSON.stringify(e));
      console.log(`     ${c.name}: ${await disk(c).then(JSON.stringify, e => e.message)}\n       move: ${events.join(' ')}\n       joined: ${sync.join('\n         ')}\n       hub: ${hubSide.join('\n         ')}`);
    }
    console.log('     account row: ' + JSON.stringify({...row, ownerHash: row.ownerHash?.slice(0, 8), pendingHash: row.pendingHash?.slice(0, 8)}));
  } finally {
    for (const release of held) await release().catch(() => {});
    for (const c of both) await stop(c).catch(() => {});
  }
  if (failure) throw failure;
  console.log('HUB_MOVE_QA_PASS set up, ' + wanted.join(', '));
}
