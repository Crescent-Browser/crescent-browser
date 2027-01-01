// Live check of the ways a start after a crash or a quit can go (chromium-today-after-crash-qa.mjs has the plain ones):
//   h  the browser stops 2 to 3 seconds after a start that follows a quit, three times: the fourth start asks
//   i  two windows of one Profile, a pinned split view and one that is not: as they were, after a kill and after a quit
//   j  a web app's window comes back after a kill (this one opens windows on the screen)
//   k  a start by a link, after a kill and after a quit, and one onto a large session that is still being read
//   l  a start with no window, then the Dock: the pins as they were, split views whole, the last one made too
//   m  a Profile opened a minute and a half after the start that followed a kill
//   n  what is counted: a restore is one, whoever asks for it and how often; the session files are copied once
//   o  a full disk: fewer and fewer tries, and all is saved once there is room again
//   p  a page opened while the browser asks is there with the others once it has lasted, and after a quit
//   q  a start has not lasted while its pages are still loading
//   r  a Profile without pins, and one with two windows, both switched away from while the browser asks: nothing takes the
//      front, and their pages come when the person is back (on the screen)
//   s  a start that asks and has only pins to bring back: its row of quick stops ends too
//   t  a web app database that cannot be read: the tabs come without it
//   u  a window closed while its large session is being read: the session comes with the next one, after a kill or a quit
//   w  the last session is still held by the browser that crashed: the start waits for it, and takes no older one (Windows)
//   v  a new window passes the question over, which goes; a page's popup does not (on the screen)
// Synthetic pages and throwaway Profiles only; nothing is typed or clicked on the screen. macOS; on Windows the cases without a Dock,
// a start that waits with no window, a pipe or a disk image (all but l, o, u and one each of k and n).
//   node tools/chromium-crash-starts-qa.mjs [browser binary] [report] [cases, such as hi] [rounds] [--headed]
import assert from 'node:assert/strict';
import {execFileSync, spawn} from 'node:child_process';
import {appendFile, mkdir, readdir, readFile, rename, rm, stat, symlink, writeFile} from 'node:fs/promises';
import {join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {large, origin, pause, Person, PROFILES, random, runCases, savedTabs, site, SPACES, WINDOWS} from './chromium-crash-fixture.mjs';

const until = async (check, what, ms = 20000) => {
  let last = '';
  for (const end = Date.now() + ms; ; await pause(100)) {
    const value = await Promise.resolve().then(check).catch(error => { last = ': ' + String(error.message).slice(0, 300); });
    if (value) return value;
    assert.ok(Date.now() < end, (typeof what === 'function' ? what() : what) + last);
  }
};
const today = pages => pages.filter(p => !p.endsWith('-pin'));

// An Apple event to one process, as the Dock (reopen) and another app's link (its address) send it.
const EVENT = `function run([pid, url]) {
  ObjC.import('Foundation');
  const code = s => s.split('').reduce((n, c) => n * 256 + c.charCodeAt(0), 0);
  const event = $.NSAppleEventDescriptor.appleEventWithEventClassEventIDTargetDescriptorReturnIDTransactionID(
    code(url ? 'GURL' : 'aevt'), code(url ? 'GURL' : 'rapp'), $.NSAppleEventDescriptor.descriptorWithProcessIdentifier(+pid), -1, 0);
  if (url) event.setParamDescriptorForKeyword($.NSAppleEventDescriptor.descriptorWithString(url), code('----'));
  const error = Ref();
  event.sendEventWithOptionsTimeoutError(1, 5, error);  // (no reply is waited for)
  return error[0] && !error[0].isNil() ? 'no' : 'sent';
}`;
// (On Windows another app's link starts the browser's program once more, which hands the address to the one that runs.)
const again = (person, ...what) => spawn(process.argv[2], [`--user-data-dir=${person.directory}`, ...(WINDOWS ? [] : ['--use-mock-keychain', '--disable-features=MacAppCodeSignClone']),
  `--crescent-config-dir=${join(person.directory, 'config')}`, ...what], {stdio: 'ignore'});
const sendEvent = async (person, url) => WINDOWS ? again(person, url) : until(() => execFileSync('/usr/bin/osascript',
  ['-l', 'JavaScript', '-e', EVENT, String(person.process.pid), ...(url ? [url] : [])]).toString().trim() === 'sent', 'the event was not taken');

// The test extension of a Profile: it makes windows and split views, and tells what there is. Asked again when no answer came, so
// `expression` does nothing that is done already.
async function inExtension(person, profile, expression) {
  const context = (await person.pageOf(profile)).browserContextId;
  return until(async () => {
    const worker = (await person.cdp.send('Target.getTargets')).targetInfos.find(t => t.type === 'service_worker' && t.browserContextId === context && t.url.endsWith('/worker.js'));
    const answer = await person.cdp.send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, await person.session(worker));
    if (answer.exceptionDetails) throw Error(JSON.stringify(answer.exceptionDetails));
    return {value: answer.result.value};
  }, `the extension of ${profile} did not answer: ${expression.slice(0, 80)}`, 60000).then(a => a.value);
}
// Its windows, each with its pages in order: "*" is a pin, and the pages of one split view are in brackets. Without the pins every
// window has (a window that is restored gets the Profile's, after a quit too).
async function shape(person, profile) {
  const tabs = await inExtension(person, profile, `chrome.tabs.query({windowType: 'normal'}).then(ts => ts.map(t => ({url: t.url || t.pendingUrl, window: t.windowId, pinned: t.pinned, split: t.splitViewId})))`);
  const windows = new Map();
  for (const [i, t] of tabs.entries()) {
    if (!t.url.startsWith(origin) || t.url.endsWith('-pin')) continue;
    const next = tabs[i + 1], before = tabs[i - 1], same = o => o && o.window === t.window && t.split !== -1 && o.split === t.split;
    const text = (same(before) ? '' : t.split !== -1 ? '[' : '') + t.url.slice(origin.length) + (t.pinned ? '*' : '') + (t.split !== -1 && !same(next) ? ']' : '');
    windows.set(t.window, [...(windows.get(t.window) ?? []), text]);
  }
  return [...windows.values()].map(w => w.join(' ')).sort();
}
const split = (person, profile, one, two) => inExtension(person, profile, `(async () => { const ts = await chrome.tabs.query({});
  const at = page => ts.find(t => t.url === '${origin}' + page).id;
  if (ts.find(t => t.id === at('${one}')).splitViewId === -1) await chrome.tabs.createSplit([at('${one}'), at('${two}')]);
  await chrome.tabs.update(at('${one}'), {active: true}); return true; })()`);
async function pin(person, page) {
  await person.press('pin', await person.show(page));
  await pause(500);
}

// Two windows of the first Profile, a pinned split view in b and an unpinned one in c.
async function shapes(person, how) {
  await inExtension(person, 'Default', `chrome.tabs.query({}).then(ts => ts.some(t => (t.pendingUrl || t.url).includes('/two-')) ||
    chrome.windows.create({url: ['${origin}two-1', '${origin}two-2', '${origin}two-3']})).then(() => true)`);
  await until(async () => (await person.live()).filter(p => p.startsWith('two-')).length === 3, 'the second window did not open');
  await split(person, 'Profile 1', 'b-1', 'b-2');
  await pin(person, 'b-1');
  await split(person, 'Profile 2', 'c-2', 'c-3');
  await pause(1500);
  const before = {};
  for (const profile of PROFILES) before[profile] = await shape(person, profile);
  assert.ok(before.Default.length === 2 && /\[b-1\* b-2\*\]/.test(before['Profile 1'][0]) && /\[c-2 c-3\]/.test(before['Profile 2'][0]), 'not made: ' + JSON.stringify(before));
  await person[how]();
  await person.begun();
  await person.visit();
  await until(async () => (await person.live()).length >= 23, 'not all pages are open: ' + await person.live());
  await pause(1500);
  // (the second window brings the Profile's pins once more, so 23 can be open while pages of it are still to load: what is missing has half a minute to come)
  for (const profile of PROFILES) {
    let now = await shape(person, profile);
    for (const end = Date.now() + 30000; now.join('|') !== before[profile].join('|') && Date.now() < end; now = await shape(person, profile)) await pause(500);
    assert.deepEqual(now, before[profile], `${profile} after a ${how}`);
  }
  person.done = true;
}

const NO_WINDOW = ['--no-startup-window'];

// The windows of the browser that are on the screen, from the front to the back, and the app in front.
const LOOK = `function run([pid]) {
  ObjC.import('AppKit'); ObjC.import('CoreGraphics');
  const list = ObjC.deepUnwrap(ObjC.castRefToObject($.CGWindowListCopyWindowInfo(17, 0)));
  return JSON.stringify({app: $.NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier, windows: list.filter(w =>
    w.kCGWindowOwnerPID === +pid && w.kCGWindowLayer === 0).map(w => ({id: w.kCGWindowNumber, width: w.kCGWindowBounds.Width}))});
}`;
// The same on Windows, in the pixels of a screen at 100%.
const LOOK_WINDOWS = `$q = [uint32]$env:CRESCENT_LOOK_AT
Add-Type @"
using System; using System.Collections.Generic; using System.Runtime.InteropServices;
public class Look {
  public delegate bool Each(IntPtr h, IntPtr l); public struct R { public int l, t, r, b; }
  [DllImport("user32.dll")] static extern bool EnumWindows(Each f, IntPtr l);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out R r);
  [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
  [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int a, out int v, int n);
  public static string At(uint q) {
    var list = new List<string>(); uint front;
    GetWindowThreadProcessId(GetForegroundWindow(), out front);
    EnumWindows((h, l) => { uint p; R r; int cloaked; GetWindowThreadProcessId(h, out p);
      if (p == q && IsWindowVisible(h) && GetWindowRect(h, out r) && (DwmGetWindowAttribute(h, 14, out cloaked, 4) != 0 || cloaked == 0))
        list.Add("{\\"id\\":" + h.ToInt64() + ",\\"width\\":" + (r.r - r.l) + "}");
      return true; }, IntPtr.Zero);
    return "{\\"app\\":" + front + ",\\"windows\\":[" + string.Join(",", list) + "]}";
  }
}
"@
[Look]::At($q)`;
const look = person => {
  const {app, windows} = JSON.parse((WINDOWS
    ? execFileSync('powershell', ['-NoProfile', '-NonInteractive', '-EncodedCommand', Buffer.from(LOOK_WINDOWS, 'utf16le').toString('base64')],
      {env: {...process.env, CRESCENT_LOOK_AT: String(person.process.pid)}, windowsHide: true, stdio: ['ignore', 'pipe', 'ignore']})
    : execFileSync('/usr/bin/osascript', ['-l', 'JavaScript', '-e', LOOK, String(person.process.pid)])).toString());
  return {app, front: windows.find(w => w.width > 500)?.id, big: windows.filter(w => w.width > 500).length, questions: windows.filter(w => w.width > (WINDOWS ? 300 : 250) && w.width < 450).length};  // (the card of a tab under a resting mouse is 270 wide)
};
// The next start asks at once, as after three quick stops.
async function asksNext(person) {
  person.counting = true;
  for (const profile of PROFILES) {
    const file = join(person.directory, profile, 'Preferences'), prefs = await person.preferences(profile);
    prefs.crescent.quick_stops = 3;
    await writeFile(file, JSON.stringify(prefs));
  }
}
// How many pages of large() the file a next start would read holds.
const lastSession = async person => (await savedTabs(person.directory, 'Default')).filter(t => t.page.startsWith('z')).length;
// The web apps' database still opens, and cannot be read: one record more in its log, whole (LevelDB's format, with its
// checksum), that does not hold what its key says.
async function unreadableWebApps(store) {
  const log = join(store, (await readdir(store)).filter(f => f.endsWith('.log')).sort().at(-1));
  const short = text => Buffer.concat([Buffer.from([text.length]), Buffer.from(text, 'latin1')]);
  const batch = Buffer.concat([Buffer.alloc(12), Buffer.from([1]), short('web_apps-GlobalMetadata'), short('\xff\xff\xff\xff no message')]);
  batch.writeBigUInt64LE(1n << 40n, 0);  // (a sequence number after all others)
  batch.writeUInt32LE(1, 8);
  const body = Buffer.concat([Buffer.from([1]), batch]);
  let crc = ~0;
  for (const byte of body) { crc ^= byte; for (let i = 0; i < 8; i++) crc = crc & 1 ? (crc >>> 1) ^ 0x82f63b78 : crc >>> 1; }
  crc = ~crc >>> 0;
  const head = Buffer.alloc(6);
  head.writeUInt32LE((((crc >>> 15) | (crc << 17)) + 0xa282ead8) >>> 0, 0);
  head.writeUInt16LE(batch.length, 4);
  const left = 32768 - (await stat(log)).size % 32768;  // (a record does not cross the end of a block)
  await appendFile(log, Buffer.concat([Buffer.alloc(left < head.length + body.length ? left : 0), head, body]));
}
// Holds the reading of the last session until the returned function is called: the newest file is a pipe, which gives the browser
// nothing until then, and then ends without being a whole session, so that the one before it is taken.
async function holdReading(directory) {
  const sessions = join(directory, 'Default/Sessions');
  const last = (await readdir(sessions)).filter(f => /^Session_\d+$/.test(f)).sort().at(-1);
  const pipe = join(sessions, 'Session_' + (BigInt(last.slice(8)) + 1n));
  const head = (await readFile(join(sessions, last))).subarray(0, 8);
  execFileSync('/usr/bin/mkfifo', [pipe]);
  return async () => { await writeFile(pipe, head); await rm(pipe, {force: true}); };
}
async function closedWhileReading(person, how) {
  await person[how]();
  await large(person.directory, 300);
  const goOn = await holdReading(person.directory);
  await person.start(false, 'Default', NO_WINDOW);
  await person.connect();
  await sendEvent(person, origin + 'link-1');
  const page = await until(async () => (await person.targets())[0], 'the link opened no window');
  await person.loaded('link-1');
  await person.press('closeWindow', page);
  await until(async () => !(await person.targets()).length, 'the window did not close');
  await pause(1000);
  await goOn();
  await pause(3000);
  assert.equal(await lastSession(person), 300, 'the session was written over after the window closed');
  // The next window brings the session, and all is saved from then on.
  await sendEvent(person, origin + 'link-2');
  await until(async () => (await person.live()).filter(p => p.startsWith('z')).length === 300, 'the next window did not bring the session', 30000);
  await until(async () => { const pages = (await savedTabs(person.directory, 'Default')).map(t => t.page); return pages.includes('link-2') && pages.includes('z00a'); }, 'it is not saved again');
  await person.kill();
  await person.start(true, 'Default');
  await until(async () => (await person.live()).filter(p => p.startsWith('z')).length === 300, 'the session is not back after the kill', 30000);
  person.done = true;
}
// A split view and a page pinned just before a kill, a start that opens no window, and a window asked for by the person.
async function noWindow(person, ask, environment) {
  await person.go(4, 1500);
  await split(person, 'Profile 3', 'd-1', 'd-2');
  await pin(person, 'd-1');
  await pin(person, 'd-3');  // (it is in the session file, and not yet in the list of pins that is written every ten seconds)
  const before = await shape(person, 'Profile 3');
  assert.match(before[0], /\[d-1\* d-2\*\]/, 'not made');
  await person.kill();
  const counted = await person.quickStops('Profile 3');
  person.environment = environment;
  await person.start(false, null, NO_WINDOW);
  await pause(3000);
  await ask();
  await person.connect();
  await until(async () => (await person.live()).includes('d-pin'), 'no window with the pages');
  await pause(3000);
  assert.deepEqual(await shape(person, 'Profile 3'), before);
  assert.equal(await person.quickStops('Profile 3'), counted + 1, 'restores counted');
  person.done = true;
}

const CASES = [
  ['h', 'stopped 2 to 3 seconds after a start that follows a quit, three times: the fourth asks, and all is back when it lasts', async person => {
    person.counting = true;
    await person.quit();
    for (let i = 0; i < 3; i++) { await person.start(); await pause(1000 + random(1000)); await person.kill(); }
    await person.begun();
    await pause(2500);
    assert.equal(today(await person.live()).join(), '', 'the fourth start did not ask');
    await person.lasted();
  }, true],
  ['i', 'two windows, a pinned split view and one that is not, after a kill', person => shapes(person, 'kill'), true],
  ['i', 'the same after a quit', person => shapes(person, 'quit'), true],
  ['j', 'a web app\'s window comes back after a kill', async person => {
    await person.quit();
    person.shown = true;
    await person.begun();
    again(person, '--profile-directory=Default', `--app=${origin}app-1`);
    await person.loaded('app-1');
    await pause(2000);
    await person.kill();
    await person.begun();
    await until(async () => {
      const live = await person.live();
      assert.equal(live.filter(p => p === 'app-1').length, 1, 'open are ' + live);
      return true;
    }, 'the web app\'s window is not back once');
    person.also = ['app-1'];
  }, true],
  ['k', 'a start by a link after a kill, then a kill and a start', async person => {
    await person.kill();
    person.shown = WINDOWS;  // (one without a screen takes no links there)
    await person.start(WINDOWS);  // (there a program started before the first one is ready would be the browser)
    await sendEvent(person, origin + 'link-1');
    if (!WINDOWS) await person.connect();
    await until(async () => (await person.live()).includes('link-1'), 'the link did not open');
    await until(async () => { const live = await person.live(); return today(person.all()).every(p => live.includes(p)); }, 'not all is back');
    await pause(random(3000));
    await person.kill();
    await person.begun();
    person.also = ['link-1'];
  }, true],
  ['k', 'a link onto a large session after a quit, and a kill while it is read, on macOS', async person => {
    await person.quit();
    // (so many that reading them takes longer than the wait before a save)
    await large(person.directory, 20000);
    const sessions = join(person.directory, 'Default/Sessions');
    await person.start(false, 'Default', NO_WINDOW);
    await sendEvent(person, origin + 'link-1');
    // At every moment the newest whole file, which a next start would read, must be the large one.
    let small = '';
    for (const end = Date.now() + 4000 + random(4000); Date.now() < end && !small; await pause(20)) {
      for (const file of (await readdir(sessions)).filter(f => /^Session_\d+$/.test(f)).sort().reverse()) {
        const path = join(sessions, file);
        if ((await stat(path)).size > 5e6) break;
        if ((await readFile(path)).includes(Buffer.from([1, 0, 255]))) { small = file; break; }  // (its first part is whole)
      }
    }
    await person.kill();
    assert.equal(small, '', 'a file with only the link was the last session; it held ' + (small && (await savedTabs(person.directory, 'Default')).map(t => t.page)));
    person.done = true;
  }, true],
  ['l', 'a start with no window after a kill, then the Dock', person => noWindow(person, () => sendEvent(person)), true],
  ['l', 'the same, then File > New Window', async person => {
    const library = join(person.directory, 'menu.dylib'), request = join(person.directory, 'menu-request');
    execFileSync('/usr/bin/clang', ['-dynamiclib', '-fobjc-arc', '-framework', 'AppKit', '-o', library, fileURLToPath(new URL('mac-test-last-tab-menu.m', import.meta.url))]);
    await noWindow(person, async () => {
      await writeFile(request, 'window');
      assert.equal(await until(() => readFile(request + '.result', 'utf8'), 'the menu did not answer'), 'invoked');
    }, {DYLD_INSERT_LIBRARIES: library, CRESCENT_TEST_LAST_TAB_MENU: request});
  }, true],
  ['m', 'a Profile opened a minute and a half after the start', async person => {
    person.counting = true;
    await person.kill();
    await person.begun('Default');
    await pause(90000);
    assert.equal(await person.quickStops('Default'), 0, 'the start has lasted, and is still counted');
  }, true],
  ['n', 'two quick switches to a Profile: one restore counted, one copy', async person => {
    await person.kill();
    await person.begun('Default');
    const page = await person.front();
    for (let i = 0; i < 2; i++) { await person.press('space2', page); await pause(random(120)); }
    await until(async () => (await person.live()).some(p => p.startsWith('b-')), 'the Space did not open');
    await pause(1000);
    assert.equal(await person.quickStops('Profile 1'), 1, 'restores counted');
    assert.equal(await person.copies('Profile 1'), 1, 'copies of the session files');
    assert.equal((await person.targets()).filter(t => !t.url.startsWith(origin)).length, 0, 'a second, empty window opened');
  }, true],
  ['n', 'a start by a link is counted, on macOS', async person => {
    await person.kill();
    const counted = await person.quickStops('Default');
    await person.start(false, 'Default', NO_WINDOW);
    await pause(2500);
    await sendEvent(person, origin + 'link-1');
    await person.connect();
    await until(async () => (await person.live()).includes('a1-1'), 'the session is not back');
    await pause(1000);
    assert.equal(await person.quickStops('Default'), counted + 1, 'restores counted');
    person.done = true;
  }, true],
  ['o', 'a full disk: ever fewer tries, and all is saved once there is room', async person => {
    await person.quit();
    const disk = join(person.directory, 'disk'), profile = join(person.directory, 'Profile 1');
    execFileSync('/usr/bin/hdiutil', ['create', '-size', '3m', '-fs', 'HFS+', '-volname', 'today-crash', disk + '.dmg']);
    execFileSync('/usr/bin/hdiutil', ['attach', disk + '.dmg', '-nobrowse', '-mountpoint', disk]);
    try {
      for (const folder of ['Sessions', 'Sessions_Encrypted']) {
        await mkdir(join(disk, folder));
        execFileSync('/bin/cp', ['-R', join(profile, folder) + '/.', join(disk, folder)]);
        await rename(join(profile, folder), join(profile, folder + '-was'));
        await symlink(join(disk, folder), join(profile, folder));
      }
      await person.begun();
      await person.go(2, 3000);
      let filler = 0;
      for (const size of [100000, 1000, 10]) for (;;) { try { await appendFile(join(disk, 'filler' + size), Buffer.alloc(size)); if (++filler > 1e4) break; } catch { break; } }
      // Every try of the four Profiles; only b's fail, and go on by themselves.
      const tries = async () => (await person.cdp.send('Browser.getHistograms', {query: 'SessionRestore.Encrypted.AppendCommands.Truncate.Status'})).histograms.reduce((n, h) => n + h.count, 0);
      await person.press('closeTab', await person.show('b-3'));
      person.pages.b = person.pages.b.filter(p => p !== 'b-3');
      const start = await tries(), each = [];
      for (let i = 0; i < 6; i++) { await pause(10000); each.push(await tries() - start - each.reduce((a, b) => a + b, 0)); }
      const total = each.reduce((a, b) => a + b, 0);
      person.note = `tries in each ten seconds of a full disk: ${each}`;
      assert.ok(total >= 2 && total <= 7, person.note);
      for (const size of [100000, 1000, 10]) await rm(join(disk, 'filler' + size), {force: true});
      const close = async page => {
        await person.press('closeTab', await person.show(page));
        person.pages.b = person.pages.b.filter(p => p !== page);
      };
      await close('b-2');
      assert.equal((await person.saved(undefined, 65000)).join(), '', 'not saved once there was room');
      await close('b-1');
      assert.equal((await person.saved(undefined, 3000)).join(), '', 'the wait did not end with the first good write');
      await person.quit();
    } finally {
      await person.process.kill().catch(() => {});
      execFileSync('/usr/bin/hdiutil', ['detach', disk, '-force']);
    }
    person.done = true;
  }, true],
  ['p', 'a page opened while the browser asks', async person => {
    person.counting = true;
    await person.kill();
    for (let i = 0; i < 3; i++) { await person.start(); await pause(1500 + random(500)); await person.kill(); }
    await person.begun();
    await pause(2000);
    assert.equal(today(await person.live()).join(), '', 'the start did not ask');
    await person.go(4);
    await person.cdp.send('Target.createTarget', {url: origin + 'd-9', browserContextId: (await person.show('d-pin')).browserContextId});
    await person.loaded('d-9');
    await pause(63000 - (Date.now() - person.since));
    if (WINDOWS) await person.quit();  // (a running browser keeps its session files to itself)
    const d = (await savedTabs(person.directory, 'Profile 3')).map(t => t.page);
    assert.deepEqual([...d].sort(), ['d-1', 'd-2', 'd-3', 'd-9', 'd-pin'], 'the saved pages');
    person.pages.d = d;
    if (!WINDOWS) await person.quit();
    await person.begun();
  }, true],
  ['q', 'a start has not lasted while its pages are still loading', async person => {
    await person.kill();
    person.slow = true;
    site.delay = 40000;
    try {
      await person.begun();
      const at = () => `${Math.round((Date.now() - person.since) / 1000)} s with ${site.loading} pages loading, ${today(person.all()).length} in all`;
      // (Chromium takes a page without an answer for five seconds off its list, so a computer too busy to answer sooner can end the row here)
      while (Date.now() - person.since < 64000) {
        assert.equal(await person.quickStops('Default').catch(() => 1), 1, 'the row ended at ' + at());
        await pause(500);
      }
      person.note = 'the row went on at ' + at();
    } finally { site.delay = 0; }
    await until(async () => await person.quickStops('Default') === 0, 'the row did not end once they had loaded', 90000);
  }, true],
  ['r', 'the pages that come by themselves take the front from nothing', async person => {
    // Delta has no pin left; Coral has a second window, without pins, whose pages only its session knows.
    await person.press('pin', await person.show('d-pin'));
    await inExtension(person, 'Profile 2', `chrome.tabs.query({}).then(ts => ts.some(t => (t.pendingUrl || t.url).includes('/two-')) ||
      chrome.windows.create({url: ['${origin}two-1', '${origin}two-2']})).then(() => true)`);
    const inFile = async (profile, ...pages) => { const saved = (await savedTabs(person.directory, profile)).filter(t => !t.pinned).map(t => t.page); return pages.every(p => saved.includes(p)); };
    if (WINDOWS) await pause(3000);  // (a running browser keeps its session files to itself)
    else await until(async () => await inFile('Profile 2', 'two-1', 'two-2') && await inFile('Profile 3', 'd-pin'), 'the windows were not saved');
    await person.kill();
    if (WINDOWS) assert.ok(await inFile('Profile 2', 'two-1', 'two-2') && await inFile('Profile 3', 'd-pin'), 'the windows were not saved');
    await asksNext(person);
    person.shown = true;
    await person.begun();
    await pause(2500);
    // At the start every Profile's window shows, one on the other: each key is pressed in a window that is named. Delta has no
    // page of its own open, which tells its window.
    let silent = 0;
    const inWindow = letter => until(async () => {
      const targets = await person.targets(), own = t => t.url.startsWith(origin) && t.url.slice(origin.length);
      const others = new Set(targets.filter(t => /^[abc]/.test(own(t))).map(t => t.browserContextId));
      const contexts = letter === 'd' ? targets.filter(t => !others.has(t.browserContextId)) : targets.filter(t => own(t) && own(t).startsWith(letter));
      const pages = targets.filter(t => t.browserContextId === contexts[0].browserContextId);
      const seen = await Promise.all(pages.map(t => letter !== 'd' && /-pin$/.test(t.url) ? null : person.evaluate(t, 'document.visibilityState')));  // (an unloaded pin takes no keys)
      person.sawLast = JSON.stringify({profiles: targets.map(t => `${t.browserContextId.slice(0, 4)} ${t.url}`), of: letter, seen});
      // A page that never answers: does it answer a session of its own, and what does the browser say of it?
      if (seen.every(state => !state) && ++silent % 5 === 0) person.sawLast += await Promise.all(pages.map(async t => {
        const ask = async (method, params, session) => Promise.race([person.cdp.send(method, params, session).then(JSON.stringify, error => 'error ' + error.message), pause(3000).then(() => 'no answer')]);
        const attached = await ask('Target.attachToTarget', {targetId: t.targetId, flatten: true}), session = /"sessionId":"([^"]+)"/.exec(attached)?.[1];
        return ` ${t.url}: ${session ? await ask('Runtime.evaluate', {expression: 'document.visibilityState + document.readyState + location.href', returnByValue: true}, session) : attached}; ${await ask('Target.getTargetInfo', {targetId: t.targetId})}`;
      }));
      return pages[seen.indexOf('visible')];
    }, () => `no page shows in the window of ${letter}: ${person.sawLast}`);
    const move = async (from, to) => {  // (again if the key was lost: no other window shows)
      for (let i = 0, front = look(person).front; i < 3 && look(person).front === front; i++) {
        await person.press('space' + to, await inWindow(from));
        await pause(1500);
      }
    };
    if (WINDOWS) {
      // One Profile's windows show after a start there, those of the one used last; Delta's page is asked for, which brings its window.
      const shows = await Promise.all((await person.targets()).filter(t => !/-pin$/.test(t.url)).map(async t => [t, await person.evaluate(t, 'document.visibilityState')]));
      const profiles = new Set(shows.filter(([, state]) => state === 'visible').map(([t]) => t.browserContextId));
      person.note = `${profiles.size} of ${new Set(shows.map(([t]) => t.browserContextId)).size} Profiles show after the start`;
      const others = new Set(shows.filter(([t]) => /^[abc]/.test(t.url.startsWith(origin) ? t.url.slice(origin.length) : '')).map(([t]) => t.browserContextId));
      for (const t of await person.targets()) if (/[abc]\d?-pin$/.test(t.url)) others.add(t.browserContextId);
      const delta = shows.find(([t]) => !others.has(t.browserContextId));
      assert.ok(delta, 'Delta has no window: ' + JSON.stringify(shows.map(([t, state]) => `${t.url} ${state}`)));
      await person.cdp.send('Target.activateTarget', {targetId: delta[0].targetId});
      await pause(800);
    }
    await person.cdp.send('Target.activateTarget', {targetId: (await inWindow('d')).targetId});
    await pause(800);
    await move('d', 3);
    await move('c', 0);
    assert.equal(look(person).big, WINDOWS ? 1 : 2, 'the windows of Delta and Coral are not hidden');  // (on macOS Beta's still shows, behind)
    const before = look(person), moved = [];
    const watch = async (ms, what) => {
      for (const end = Date.now() + ms; Date.now() < end; await pause(150)) {
        const now = look(person);
        if (now.front !== before.front || (now.app !== before.app && now.app === person.process.pid)) { moved.push(`${what}: ${JSON.stringify(before)} -> ${JSON.stringify(now)}`); break; }
      }
    };
    await watch(75000 - (Date.now() - person.since), 'while away');
    assert.deepEqual(moved, [], 'something took the front');
    const away = await person.live();
    // Back to each: its pages come, and the window the person is in stays in front.
    for (const [from, index, pages] of [['a', 4, ['d-1', 'd-2', 'd-3']], ['d', 3, ['c-1', 'c-2', 'c-3', 'two-1', 'two-2']]]) {
      await move(from, index);
      const now = look(person);
      assert.notEqual(now.front, before.front, 'the switch showed no other window');
      Object.assign(before, now);
      const deadline = Date.now() + 16000;
      while (Date.now() < deadline && !pages.every(p => person.now?.includes(p))) { await watch(300, 'back in ' + SPACES[index].name); person.now = await person.live(); }
      await watch(1500, 'after the pages of ' + SPACES[index].name);
      assert.ok(pages.every(p => person.now.includes(p)), `${SPACES[index].name}: open are ${person.now}${WINDOWS ? '' : '; saved ' + (await savedTabs(person.directory, SPACES[index].profile)).map(t => t.page)}`);
    }
    assert.deepEqual(moved, [], 'something took the front');
    assert.ok(!away.some(p => /^(d-\d|two-)/.test(p)), 'pages came while the person was away: ' + away);
    const all = await person.targets(), open = today(await person.live()).sort();
    assert.equal(new Set(open).size, open.length, 'a page came twice: ' + open);
    // (on Windows the window of Beta, where nobody has been, still waits with its question and a new tab)
    const empties = targets => {
      const beta = WINDOWS && targets.find(t => t.url === origin + 'b-pin')?.browserContextId;
      return targets.filter(t => !t.url.startsWith(origin) && t.browserContextId !== beta);
    };
    let left = empties(all);
    for (const end = Date.now() + 8000; left.length && Date.now() < end; await pause(500)) left = empties(await person.targets());
    assert.equal(left.length, 0, 'an empty window stayed: ' + JSON.stringify([left, all].map(ts => ts.map(t => [t.url, t.browserContextId?.slice(0, 4)]))));
    person.note = `${look(person).big} windows at the end, front one the same throughout`;
    person.done = true;
  }, true],
  ['s', 'a start that asks with pins only: the row ends', async person => {
    for (const i of [0, 1, 2, 3, 4]) await person.closePages(i);
    await pause(1500);
    await person.kill();
    await asksNext(person);
    await person.begun('Profile 3');
    await pause(2000);
    await person.press('newWindow', await person.show('d-pin'));  // (passed over: nothing else is restored)
    await until(async () => await person.quickStops('Profile 3') === 0, 'the row did not end', 95000);
    person.done = true;
  }, true],
  ['t', 'a web app database that cannot be read', async person => {
    await person.quit();
    await unreadableWebApps(join(person.directory, 'Default/Sync Data/LevelDB'));
    await person.begun();
    await pause(12000);
    await person.kill();
    await person.start(false);
    await person.connect().catch(() => {});
    const start = Date.now();
    await until(async () => { const live = await person.live(); return today(person.all()).every(p => live.includes(p)); }, 'the tabs did not come', 45000);
    person.note = `all tabs after ${Date.now() - start} ms`;
    await person.press('closeTab', await person.show('b-3'));
    person.pages.b = person.pages.b.filter(p => p !== 'b-3');
  }, true],
  ['u', 'a window closed while its session is read, after a kill', person => closedWhileReading(person, 'kill'), true],
  ['u', 'the same after a quit', person => closedWhileReading(person, 'quit'), true],
  ['w', 'a start while the browser that crashed still holds its last session, on Windows', async person => {
    // (a second start, so that there is an older session to take by mistake)
    await person.kill();
    await person.begun();
    await person.go(4);
    const {browserContextId} = await person.show('d-3');
    await person.open(SPACES[4], 'd-4', browserContextId);
    await person.loaded('d-4');
    await pause(1500);
    await person.kill();
    // (a session is written twice; the encrypted one is read first)
    const held = await Promise.all(['Sessions', 'Sessions_Encrypted'].map(async name => {
      const folder = join(person.directory, 'Profile 3', name);
      return join(folder, (await readdir(folder)).filter(f => /^Session_\d+$/.test(f)).sort().at(-1));
    }));
    // As the browser itself holds it: nobody else may read, write or remove it.
    const holder = spawn('powershell', ['-NoProfile', '-NonInteractive', '-Command', "$ErrorActionPreference = 'Stop'; $f = $env:CRESCENT_HELD.Split('|') | % { for ($n = 0; ; $n++) { try { [IO.File]::Open($_, 'Open', 'Read', 'None'); break } catch { if ($n -gt 50) { throw }; Start-Sleep -m 200 } } }; 'held'; Start-Sleep 9; $f | % { $_.Close() }"],
      {env: {...process.env, CRESCENT_HELD: held.join('|')}, stdio: ['ignore', 'pipe', 'ignore'], windowsHide: true});
    await new Promise((resolve, reject) => { holder.stdout.once('data', resolve); holder.once('exit', () => reject(Error('the file was not held'))); });
    await person.begun('Profile 3');  // (that one alone, so that its session is read at once)
  }, true],
  ['v', 'a new window passes the question over; a popup does not', async person => {
    await person.kill();
    await asksNext(person);
    person.shown = true;
    await person.begun('Profile 3');
    await until(() => look(person).questions === 1, 'no question on the screen');
    await until(async () => (await person.live()).includes('d-pin'), 'the pin did not open');  // (the question can be there first)
    const pin = await person.show('d-pin');
    await person.loaded('d-pin');
    await person.evaluate(pin, "void window.open('/popup-1', 'p', 'width=700,height=500')");
    await until(async () => (await person.live()).includes('popup-1'), 'no popup');
    await pause(2500);
    assert.equal(look(person).questions, 1, 'the popup passed the question over');
    assert.equal((await person.saved(undefined, 500)).filter(w => w.startsWith('d')).join(), '', 'the popup had the session written over');
    await person.press('newWindow', await person.show('d-pin'));
    await until(() => look(person).questions === 0, 'the question is still there after a new window');
    await pause(62000 - (Date.now() - person.since));
    assert.ok(!(await person.live()).includes('d-1'), 'the pages came although the question was passed over');
    person.done = true;
  }, true],
];

const prepare = async filled => {
  const extension = join(filled.directory, 'extension');
  await mkdir(extension);
  await writeFile(join(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'Synthetic windows', version: '1', permissions: ['tabs'], background: {service_worker: 'worker.js'}}));
  await writeFile(join(extension, 'worker.js'), 'chrome.tabs.onCreated.addListener(() => {});\nsetInterval(() => chrome.runtime.getPlatformInfo(), 10000);\n');
  prepare.extension = extension;
};
await runCases(WINDOWS ? CASES.filter(([letter, name]) => !'lou'.includes(letter) && !name.endsWith('on macOS')) : CASES.filter(([, name]) => !name.endsWith('on Windows')), 'CRASH_STARTS', prepare);
