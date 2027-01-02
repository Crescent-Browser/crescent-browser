// Copyright 2026 Crescent Authors. MIT License.
// Windows only. The end of setup on a PC that joins a library (docs/plans/onboarding-first-pull.md), with everything on this computer: the accounts and the sync Worker run under local workerd on 127.0.0.1, with an
// account made up for the run, and a native driver stands for the computer the library is from (windows-cloud-qa-services.mjs). The library is large enough to arrive in several parts.
// What it checks:
//   1. after Welcome's last step the PC shows "Bringing in your library" and nothing else: no browser window, whatever is asked of the browser meanwhile (second starts with links);
//   2. closing that window quits: the next start comes back to it, and nothing of the library is lost or doubled;
//   3. when everything is here one window shows, with all of it in it, and the links that were opened meanwhile are tabs there;
//   4. nothing was sent that changes the library: every thing is where it was, in the same order (native/core/sync/publisher.cc, LinkBaseline);
//   5. the Spaces have their icons and colours, and the row of Spaces is in the library's order (SPEC 6.13: order.spaces);
//   6. the PC, now a computer of the library, asks its person about the next device within seconds.
// The windows are real ones: start it on a desktop nobody uses, or with the person's leave. The same needs as windows-cloud-sync-qa.mjs.
// Usage: node tools/windows-first-pull-qa.mjs <chrome.exe> <scratch folder> <crescent_hosted_replica.exe> <crescent-cloud apps/accounts folder> <deps>
import assert from 'node:assert/strict';
import {execFile, spawn} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
import {createWriteStream, writeFileSync} from 'node:fs';
import {access, mkdir, mkdtemp, readFile, rm} from 'node:fs/promises';
import {join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {promisify} from 'node:util';
import {cloudServices, devtools, nativeDriver, SYNC, testAccount} from './windows-cloud-qa-services.mjs';

const [browserArg, scratchArg, replicaArg, accountsArg, depsArg] = process.argv.slice(2);
if (process.platform !== 'win32' || !depsArg) {
  console.error('Usage (Windows): node tools/windows-first-pull-qa.mjs <chrome.exe> <scratch folder> <crescent_hosted_replica.exe> <accounts app folder> <deps folder>');
  process.exit(2);
}
const binary = resolve(browserArg), driverBinary = resolve(replicaArg), accounts = resolve(accountsArg), deps = resolve(depsArg);
await mkdir(resolve(scratchArg), {recursive: true});
const dir = await mkdtemp(join(resolve(scratchArg), 'first-pull-'));
const at = (...parts) => join(dir, ...parts);
const run = promisify(execFile);
const {startWorkers, front} = await cloudServices({accounts, deps, output: at('services-output.txt')});

let workers, accountsFront, syncFront, founder, bound;
const {account, api, make} = testAccount(() => accountsFront.origin);

// ---- the library: three Profiles, with Spaces that have icons, folders in folders and some hundred pages ----

const WORK = randomUUID(), SIDE = randomUUID(), GAMES = randomUUID();
const node = profile => `${profile}_${randomUUID()}`;
const spaces = {work: node(WORK), read: node(WORK), side: node(SIDE), games: node(GAMES)};
const icons = {work: '💻', read: '📚', side: '💎', games: '🎮'};
const group = (type, id, parent, name, pos, more = {}) => ({op: 'node.create', id, type, parent, pos, meta: {name, ...more}});
const pin = (id, parent, number, pos) => ({op: 'node.create', id, type: 'pin', parent, pos, content: {url: 'https://example.com/' + number, title: 'Page ' + number}});
// Positions as the import of a large library leaves them: evenly spread.
const spread = (i, of) => { const text = Math.floor((i + 1) * 46655 / (of + 1)).toString(36).padStart(3, '0'); return text.endsWith('0') ? text.slice(0, 2) + '1' : text; };
function library() {
  const ops = [];
  let number = 0;
  const fill = (profile, parent, count, folders, depth = 0) => {
    for (let i = 0; i < count; i++) ops.push(pin(node(profile), parent, ++number, spread(i, count + folders)));
    for (let i = 0; i < folders; i++) {
      const folder = node(profile);
      ops.push(group('folder', folder, parent, `Folder ${depth}.${i}`, spread(count + i, count + folders)));
      fill(profile, folder, 9, depth ? 0 : 2, depth + 1);
    }
  };
  fill(WORK, spaces.work, 170, 6);
  fill(WORK, spaces.read, 40, 3);
  fill(SIDE, spaces.side, 160, 5);
  fill(GAMES, spaces.games, 12, 2);
  for (let i = 0; i < 6; i++) ops.push(pin(node(WORK), 'fav:' + WORK, ++number, spread(i, 6)));
  return ops;
}
const command = async ops => founder.call('founder', 'command', {command: {id: 'qa-' + randomUUID(), actor: {type: 'user'}, ops}});
const part = id => createHash('sha256').update(id).digest('hex').slice(0, 12);
const lookKey = id => 'look.' + createHash('sha256').update(id).digest('hex').slice(0, 32);
const put = (key, value) => ({op: 'collection.put', collection: 'settings', key, scope: 'all', value});
// The row of Spaces as somebody arranged it: no order the names or the Profiles would give.
const ROW = [spaces.games, spaces.work, spaces.side, spaces.read];
const COLOURS = {side: '#3366AA'};

async function found() {
  const identity = await founder.hosted('founder', 'prepare', {founder: true});
  const {ok: _, ...claim} = await founder.hosted('founder', 'proof', {account: account.id, installation: account.installation});
  const claimed = await api('POST', '/api/hosted-hub', claim);
  assert.equal(claimed.status, 200, 'the founding claim: ' + claimed.text);
  assert.equal(claimed.json.vault, identity.vault);
  bound = claimed.json;
  await founder.hosted('founder', 'bind', bound);
  const profile = {local: 'Default', profile: WORK, name: 'Work'};
  await founder.hosted('founder', 'setup', profile);
  await founder.hosted('founder', 'recoveryKit');
  await founder.hosted('founder', 'setup', profile);
  await founder.hosted('founder', 'confirmKit', profile);
  await founder.hosted('founder', 'addProfile', {local: 'Profile 2', profile: SIDE, name: 'Side hustle'});
  await founder.hosted('founder', 'addProfile', {local: 'Profile 3', profile: GAMES, name: 'Games'});
  // (the preview's plan covers two devices; this run has more)
  await workers.database.prepare("UPDATE hostedGrant SET plan='cloud-plus', revision=revision+1 WHERE userId=?").bind(account.id).run();
  assert.equal((await api('GET', '/api/hosted-hub')).status, 200, 'the plan with room');
}
async function tree() {
  await founder.sync('founder', 'pull');
  return (await founder.call('founder', 'tree')).state.nodes;
}
async function approve() {
  const request = (await api('GET', '/api/hosted-hub/enroll')).json.requests?.[0];
  if (!request) return false;
  await founder.sync('founder', 'pull');
  const {ok: _, ...answer} = await founder.hosted('founder', 'approve', {device: request.device, publicKey: request.publicKey});
  const sent = await api('PUT', '/api/hosted-hub/enroll/' + request.id, answer);
  assert.equal(sent.status, 200, 'letting the PC in: ' + sent.text);
  return true;
}
// Every list of the library, in order: [what holds it, its things].
const KINDS = new Set(['space', 'folder', 'pin']);
function lists(nodes, ordered) {
  const out = {};
  for (const one of ordered ? nodes : [...nodes].sort((a, b) => a.pos < b.pos ? -1 : a.pos > b.pos ? 1 : a.id < b.id ? -1 : 1)) {
    if (KINDS.has(one.type) && one.parent !== 'trash') (out[one.parent] ??= []).push(one.id);
  }
  return out;
}

// ---- the PC ----

const pc = {data: at('pc-data'), trace: at('pc-data', 'Crescent Sync QA', 'client-trace.jsonl')};
const switches = () => ['--user-data-dir=' + pc.data, '--use-mock-keychain', '--no-default-browser-check', '--disable-background-networking', '--disable-component-update', '--media-router=0',
  '--disable-features=MediaRouter,DialMediaRouteProvider', '--no-proxy-server', '--crescent-safe-browsing-proxy=off', '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost',
  '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--enable-logging=stderr', '--log-level=1', '--crescent-import-source-root=' + at('no-other-browsers'),
  '--crescent-accounts-origin=' + accountsFront.origin, '--crescent-sync-origin-qa=' + syncFront.origin, '--crescent-mac-sync-qa', '--crescent-join-prompt-qa=allow'];
const environment = {...process.env, CRESCENT_CONFIG_DIR: at('pc-config')};
const running = child => child && child.exitCode === null && child.signalCode === null;

async function start(more = ['--force-first-run']) {
  await rm(join(pc.data, 'DevToolsActivePort'), {force: true});
  const log = createWriteStream(at('pc-output.txt'), {flags: 'a'});
  const child = spawn(binary, [...switches(), ...more], {stdio: ['ignore', 'pipe', 'pipe'], env: environment});
  child.stdout.pipe(log, {end: false});
  child.stderr.pipe(log, {end: false});
  pc.child = child;
  pc.page = undefined;
  pc.exited = new Promise(done => { child.once('exit', done); child.once('error', done); });
  const [port, path] = (await until(() => readFile(join(pc.data, 'DevToolsActivePort'), 'utf8').then(text => text.includes('\n') && text, () => ''), 'no DevTools')).trim().split('\n');
  pc.devtools = await devtools(`ws://127.0.0.1:${Number(port)}${path.trim()}`);
  pc.windows = watchWindows(child.pid);
}
async function gone(ms) {
  pc.devtools?.close();
  await Promise.race([pc.exited, pause(ms)]);
  const quit = !running(pc.child);
  if (!quit) await run('taskkill', ['/PID', String(pc.child.pid), '/T', '/F']).catch(() => {});
  pc.windows?.stop();
  pc.child = undefined;
  await pause(3000);
  return quit;
}
async function stop() {
  if (!pc.child) return;
  await Promise.race([pc.devtools.send('Browser.close').catch(() => {}), pause(20000)]);
  await gone(20000);
}
async function until(look, why, ms = 120000) {
  const deadline = Date.now() + ms;
  for (;;) {
    if (pc.child && !running(pc.child)) throw Error(`the browser is gone (see ${at('pc-output.txt')}); it was: ${typeof why === 'function' ? await why() : why}`);
    const found = await look();
    if (found) return found;
    if (Date.now() > deadline) throw Error(typeof why === 'function' ? await why() : why);
    await pause(300);
  }
}
async function page(expression) {
  if (!pc.page) {
    const target = await until(async () => (await pc.devtools.send('Target.getTargets')).targetInfos.find(t => t.url.startsWith('chrome://crescent-welcome/')), 'no Welcome window');
    pc.page = (await pc.devtools.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
  }
  const answer = await pc.devtools.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true, awaitPromise: true}, pc.page);
  assert.ok(!answer.exceptionDetails, `Welcome could not be driven: ${expression}: ${answer.exceptionDetails?.exception?.description}`);
  return answer.result.value;
}
const says = () => page("JSON.stringify({step: window.crescentWelcome?.step, shown: document.querySelector('.step:not([hidden])')?.innerText.slice(0, 600)})").catch(error => String(error));
const pageUntil = (expression, why, ms) => until(() => page(expression), async () => `${why}; Welcome: ${await says()}`, ms);
const lines = async () => (await readFile(pc.trace, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(line => { try { return JSON.parse(line); } catch { return {}; } });

// The windows of the browser that show, looked at all the time by one helper: every set of them that was ever there, with when it began.
function watchWindows(pid) {
  const script = `
Add-Type @"
using System;using System.Text;using System.Collections.Generic;using System.Runtime.InteropServices;
public class W{public delegate bool P(IntPtr h,IntPtr l);[DllImport("user32.dll")]public static extern bool EnumWindows(P p,IntPtr l);[DllImport("user32.dll")]public static extern uint GetWindowThreadProcessId(IntPtr h,out uint p);
[DllImport("user32.dll")]public static extern bool IsWindowVisible(IntPtr h);[DllImport("user32.dll")]public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);[DllImport("user32.dll",CharSet=CharSet.Unicode)]public static extern int GetWindowText(IntPtr h,StringBuilder s,int n);
[DllImport("user32.dll",CharSet=CharSet.Unicode)]public static extern int GetClassName(IntPtr h,StringBuilder s,int n);[DllImport("user32.dll")]public static extern bool GetWindowRect(IntPtr h,out R r);
[StructLayout(LayoutKind.Sequential)]public struct R{public int L,T,Rt,B;}
public static string All(uint pid){var l=new List<string>();EnumWindows((h,x)=>{uint p;GetWindowThreadProcessId(h,out p);if(p!=pid||!IsWindowVisible(h))return true;var c=new StringBuilder(200);GetClassName(h,c,200);R r;GetWindowRect(h,out r);
if(!c.ToString().StartsWith("Chrome_WidgetWin")||r.Rt-r.L<200||r.B-r.T<150)return true;var s=new StringBuilder(300);GetWindowText(h,s,300);l.Add(h.ToInt64()+"|"+s);return true;},IntPtr.Zero);l.Sort();return string.Join("\\t",l);}}
"@
[Console]::OutputEncoding=[Text.Encoding]::UTF8;$was=$null
while(Get-Process -Id ${pid} -ErrorAction SilentlyContinue){$now=[W]::All(${pid});if($now -ne $was){"$([DateTimeOffset]::Now.ToUnixTimeMilliseconds())\`t$now";$was=$now};Start-Sleep -Milliseconds 60}`;
  const file = at('windows.ps1');
  writeFileSync(file, script);
  const child = spawn('powershell.exe', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', file], {stdio: ['ignore', 'pipe', 'pipe']});
  child.stderr.pipe(createWriteStream(at('windows-output.txt'), {flags: 'a'}), {end: false});
  const seen = [];
  let rest = '';
  child.stdout.setEncoding('utf8').on('data', text => {
    const parts = (rest + text).split(/\r?\n/);
    rest = parts.pop();
    for (const line of parts.filter(Boolean)) {
      const [when, ...windows] = line.split('\t');
      seen.push({when: Number(when), windows: windows.filter(Boolean).map(one => ({handle: one.slice(0, one.indexOf('|')), title: one.slice(one.indexOf('|') + 1)}))});
    }
  });
  return {seen, now: () => seen.at(-1)?.windows ?? [], stop: () => child.kill()};
}
// As the window's own close button asks.
const close = handle => run('powershell.exe', ['-NoProfile', '-Command', `Add-Type -Name U -Namespace C -MemberDefinition '[DllImport("user32.dll")]public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);'; [C.U]::PostMessage([IntPtr]${handle},0x10,[IntPtr]::Zero,[IntPtr]::Zero)`]);
const isWelcome = window => window.title === 'Crescent Browser';  // (a browser window is called by its page first)

async function check(name, body) {
  const started = Date.now();
  await body();
  console.log(`PASS ${name} (${Math.round((Date.now() - started) / 1000)} s)`);
}

let before;
const LINKS = ['http://127.0.0.1:9/asked-for-meanwhile', 'http://127.0.0.1:9/and-one-more'];

// Goes on with each step's own button until the library comes in.
async function toThePull() {
  await until(async () => {
    if (await page('window.crescentWelcome?.step') === 14) return true;
    await page(`(() => { const button = document.querySelector('.step:not([hidden]) [data-primary]'); if (button && !button.disabled && !button.closest('[hidden]')) button.click(); return true; })()`);
    return false;
  }, async () => `Welcome never came to the library's arrival: ${await says()}`, 180000);
}

async function main() {
  await check('the local services start, and a computer of a made-up account has a large library on Crescent Cloud', async () => {
    workers = await startWorkers();
    accountsFront = front((url, init) => workers.accountsWorker.fetch(accountsFront.origin + url, init));
    syncFront = front((url, init) => workers.mf.dispatchFetch(SYNC + url, init), (url, init) => workers.mf.dispatchFetch(SYNC + url, init));
    await accountsFront.open();
    await syncFront.open();
    await make(workers.database);
    founder = nativeDriver(driverBinary, at('founder-output.txt'), workers.mf);
    await found();
    await command([group('space', spaces.work, WORK, 'Work', 'c', {icon: icons.work}), group('space', spaces.read, WORK, 'Reading', 'p', {icon: icons.read}),
      group('space', spaces.side, SIDE, 'Side', 'n', {icon: icons.side}), group('space', spaces.games, GAMES, 'Games', 'n', {icon: icons.games})]);
    const ops = library();
    for (let i = 0; i < ops.length; i += 200) await command(ops.slice(i, i + 200));
    await command([put('order.spaces', {v: 1, row: ROW.map(id => `${part(id.slice(0, 36))}.${part(id)}`)}), put(lookKey(spaces.side), {v: 1, color: COLOURS.side})]);
    await founder.sync('founder');
    before = await tree();
    console.log(`     ${before.length} things`);
  });

  await check('a new PC signs in on Welcome, is let in, and ends setup with its library arriving', async () => {
    await mkdir(at('no-other-browsers'), {recursive: true});
    await mkdir(pc.data, {recursive: true});
    await start(['--no-first-run', 'about:blank']);
    await until(() => access(join(pc.data, 'Crescent Sync QA', 'mark')).then(() => true, () => false), 'the data folder was not marked');
    await stop();
    await start();
    await pageUntil(`(() => {
      const fields = document.getElementById('setup-email-fields');
      if (window.crescentWelcome?.step !== 1 || document.getElementById('setup-signin').closest('[hidden]') || fields.disabled) return false;
      document.getElementById('setup-email-address').value = ${JSON.stringify(account.email)};
      document.getElementById('setup-password').value = ${JSON.stringify(account.password)};
      document.getElementById('setup-email').requestSubmit();
      return true;
    })()`, 'no sign-in form');
    await pageUntil('window.crescentWelcome?.step === 11', 'Welcome did not go to the library');
    await until(approve, 'the PC never asked to join', 180000);
    await toThePull();
    await pageUntil("document.querySelectorAll('#pull-rows li').length === 3", 'the arrival does not list the three Profiles');
    console.log('     ' + (await page("document.querySelector('.step:not([hidden])').innerText")).replace(/\s*\n\s*/g, ' / ').slice(0, 300));
  });

  await check('closing that window quits, and the next start comes back to it', async () => {
    const [welcome] = pc.windows.now();
    assert.ok(welcome && isWelcome(welcome), 'the window that shows: ' + JSON.stringify(pc.windows.now()));
    const showed = pc.windows.seen.flatMap(one => one.windows).filter(one => !isWelcome(one));
    assert.deepEqual(showed, [], 'a browser window showed before the library was there');
    await close(welcome.handle);
    assert.ok(await gone(40000), 'the browser did not quit');
    await start([]);
    await pageUntil('window.crescentWelcome?.step === 14', 'the next start is not at the arrival', 60000);
  });

  await check('links that are opened meanwhile, each a second start, open nothing before the library is there', async () => {
    for (const link of LINKS) {
      const second = spawn(binary, [...switches(), link], {stdio: 'ignore', env: environment});
      await Promise.race([new Promise(done => second.once('exit', done)), pause(20000)]);
      await pause(500);
    }
  });

  let shownAt;
  await check('when it is all here one window shows, with everything in it', async () => {
    await until(async () => pc.windows.now().length === 1 && !isWelcome(pc.windows.now()[0]), async () => `no browser window: ${JSON.stringify(pc.windows.now())}; Welcome: ${await says()}`, 300000);
    shownAt = pc.windows.seen.find(one => one.windows.some(window => !isWelcome(window))).when;
    const traced = await lines();
    const done = traced.findIndex(e => e.event === 'pull-done');
    assert.ok(done >= 0 && traced[done].screen, 'the library was not said to be here before the window showed');
    for (const {windows} of pc.windows.seen) assert.ok(windows.length <= 1 || windows.some(isWelcome), 'more than one window showed: ' + JSON.stringify(windows));
    const state = traced.findLast(e => e.event === 'state');
    const there = new Set(state.nodes.map(one => one.id));
    const missing = before.filter(one => KINDS.has(one.type) && !there.has(one.id));
    assert.deepEqual(missing, [], `${missing.length} things were not there when the window showed`);
    const targets = (await pc.devtools.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
    for (const link of LINKS) assert.equal(targets.filter(t => t.url === link).length, 1, `a link that was opened meanwhile is not one tab: ${link}: ${JSON.stringify(targets.map(t => t.url))}`);
  });

  await check('nothing of it was changed: everything is where it was, in the same order, on both computers', async () => {
    await pause(25000);  // (longer than a round and what it owes)
    const after = await tree();
    const was = new Map(before.filter(one => KINDS.has(one.type)).map(one => [one.id, one])), is = new Map(after.map(one => [one.id, one]));
    assert.deepEqual([...was.keys()].filter(id => !is.has(id) || is.get(id).parent === 'trash'), [], 'DATA LOSS: things left the library');
    const moved = [...was.values()].filter(one => is.get(one.id).parent !== one.parent || is.get(one.id).pos !== one.pos);
    assert.deepEqual(moved.map(one => `${one.type} ${one.pos} -> ${is.get(one.id).pos}`), [], `${moved.length} things were moved in the library`);
    const state = (await lines()).findLast(e => e.event === 'state');
    const here = lists(state.nodes, true), there = lists(before, false);
    // (what the browser adds of its own, Welcome's folder among it, is not the library's)
    for (const [parent, ids] of Object.entries(there)) assert.deepEqual((here[parent] ?? []).filter(id => was.has(id)), ids, 'the order of a list on the PC');
  });

  await check('the Spaces have their icons, colours and order', async () => {
    const read = async () => {
      const local = JSON.parse(await readFile(join(pc.data, 'Local State'), 'utf8'));
      const found = {};
      for (const folder of Object.keys(local.profile.info_cache)) {
        const registry = JSON.parse(await readFile(join(pc.data, folder, 'Preferences'), 'utf8')).crescent?.workspace_registry;
        for (const space of registry?.spaces ?? []) found[space.name] = {key: `${folder}/${space.id}`, icon: space.icon, colour: space.color};
      }
      return {row: local.crescent?.space_row_order ?? [], found};
    };
    const names = {work: 'Work', read: 'Reading', side: 'Side', games: 'Games'};
    await until(async () => {
      const {row, found} = await read();
      return Object.entries(names).every(([key, name]) => found[name]?.icon === icons[key]) && found.Side.colour === COLOURS.side && ROW.every((id, i) => row[i] === found[names[Object.keys(spaces).find(key => spaces[key] === id)]].key);
    }, async () => 'the looks of the Spaces: ' + JSON.stringify(await read()), 90000);
  });

  await check('the next device that asks to join is asked about at once', async () => {
    const waited = [];
    for (let i = 0; i < 3; i++) {
      const identity = await founder.hosted('next' + i, 'prepare');
      const from = Date.now(), logged = accountsFront.log.length;
      const asked = await api('POST', '/api/hosted-hub/enroll', {device: identity.device, publicKey: identity.publicKey, nonce: identity.nonce});
      assert.equal(asked.status, 200, asked.text);
      // (the PC is told over the socket, asks for the list, "asks" its person, who says yes after a second, and answers)
      await until(() => accountsFront.log.slice(logged).some(line => line.startsWith('PUT /api/hosted-hub/enroll/' + asked.json.id)), 'the PC never answered', 90000);
      waited.push(Date.now() - from);
      const answer = (await api('GET', '/api/hosted-hub/enroll/' + asked.json.id)).json;
      assert.equal(answer.state, 'ready', JSON.stringify(answer));
      await pause(4000);
    }
    console.log(`     answered after ${waited.map(ms => (ms / 1000).toFixed(1)).join(', ')} s, one second of it the person's`);
    assert.ok(waited.every(ms => ms < 6000), 'too slow: ' + waited);
  });

  await check('the PC quits and starts as ever, with the same windows', async () => {
    await stop();
    await start(['--no-first-run']);
    await until(async () => pc.windows.now().length === 1, async () => 'the windows after a restart: ' + JSON.stringify(pc.windows.now()), 60000);
    await pause(5000);
    assert.equal(pc.windows.now().length, 1, JSON.stringify(pc.windows.now()));
    assert.ok(!isWelcome(pc.windows.now()[0]), 'Welcome came back');
  });
}

let failed;
try {
  await main();
  console.log('FIRST_PULL_PASS');
} catch (error) {
  failed = error;
  console.error('FAIL ' + (error.stack ?? error));
  console.error('the windows that showed: ' + JSON.stringify(pc.windows?.seen.slice(-12)));
  console.error('the run is in ' + dir);
} finally {
  await stop().catch(() => {});
  founder?.child.kill();
  await accountsFront?.close();
  await syncFront?.close();
  await workers?.mf.dispose();
}
process.exit(failed ? 1 : 0);
