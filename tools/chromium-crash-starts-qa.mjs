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
// Synthetic pages and throwaway Profiles only; nothing is typed or clicked on the screen. macOS only.
//   node tools/chromium-crash-starts-qa.mjs [browser binary] [report] [cases, such as hi] [rounds] [--headed]
import assert from 'node:assert/strict';
import {execFileSync, spawn} from 'node:child_process';
import {appendFile, mkdir, readdir, readFile, rename, rm, stat, symlink, writeFile} from 'node:fs/promises';
import {join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {origin, pause, Person, PROFILES, random, runCases, savedTabs, site, SPACES} from './chromium-crash-fixture.mjs';

const until = async (check, what, ms = 20000) => {
  let last = '';
  for (const end = Date.now() + ms; ; await pause(100)) {
    const value = await Promise.resolve().then(check).catch(error => { last = ': ' + String(error.message).slice(0, 300); });
    if (value) return value;
    assert.ok(Date.now() < end, what + last);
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
const sendEvent = (person, url) => until(() => execFileSync('/usr/bin/osascript',
  ['-l', 'JavaScript', '-e', EVENT, String(person.process.pid), ...(url ? [url] : [])]).toString().trim() === 'sent', 'the event was not taken');

// The test extension of a Profile: it makes windows and split views, and tells what there is.
async function inExtension(person, profile, expression) {
  const context = (await person.pageOf(profile)).browserContextId;
  return until(async () => {
    const worker = (await person.cdp.send('Target.getTargets')).targetInfos.find(t => t.type === 'service_worker' && t.browserContextId === context && t.url.endsWith('/worker.js'));
    const answer = await person.cdp.send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, await person.session(worker));
    if (answer.exceptionDetails) throw Error(JSON.stringify(answer.exceptionDetails));
    return {value: answer.result.value};
  }, `the extension of ${profile} did not answer: ${expression.slice(0, 80)}`).then(a => a.value);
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
  await chrome.tabs.createSplit([at('${one}'), at('${two}')]); await chrome.tabs.update(at('${one}'), {active: true}); return true; })()`);
async function pin(person, page) {
  await person.press('pin', await person.show(page));
  await pause(500);
}

// Two windows of the first Profile, a pinned split view in b and an unpinned one in c.
async function shapes(person, how) {
  await inExtension(person, 'Default', `chrome.windows.create({url: ['${origin}two-1', '${origin}two-2', '${origin}two-3']}).then(() => true)`);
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
  for (const profile of PROFILES) assert.deepEqual(await shape(person, profile), before[profile], `${profile} after a ${how}`);
  person.done = true;
}

// `count` more pages in the first Space of the saved session, z001 and on, made from the page a1-3: the file is what a person with
// that many tabs has. Only the clear file is left; the browser reads it when there is no other.
async function large(directory, count) {
  const sessions = join(directory, 'Default/Sessions');
  const file = join(sessions, (await readdir(sessions)).filter(f => /^Session_\d+$/.test(f)).sort().at(-1));
  const b = await readFile(file), own = [];
  const place = id => [0, 6, 19, 33].includes(id) ? 7 : 3;  // Where a command names its tab.
  let model;
  for (let at = 8; at + 3 <= b.length;) {
    const size = b.readUInt16LE(at), whole = b.subarray(at, at + 2 + size), id = whole[2];
    if (!size) break;
    at += 2 + size;
    if (![0, 2, 6, 7, 12, 19, 21, 25, 33].includes(id)) continue;
    const tab = whole.readInt32LE(place(id));
    own.push({id, tab, whole});
    if (id === 6 && whole.includes(origin + 'a1-3')) model = tab;
  }
  assert.ok(model, 'no page to copy');
  const mine = own.filter(c => c.tab === model), parts = [];
  for (let n = 1; n <= count; n++) {
    const name = 'z' + n.toString(36).padStart(3, '0'), key = `00000000-0000-4000-9000-${String(n).padStart(12, '0')}`;
    for (const {id, whole} of mine) {
      const c = Buffer.from(whole);
      c.writeInt32LE(1700000000 + n, place(id));
      if (id === 2) c.writeInt32LE(100 + n, 7);
      for (let i = c.indexOf('a1-3'); i >= 0; i = c.indexOf('a1-3', i + 1)) c.write(name, i, 'latin1');
      for (let i = c.indexOf(Buffer.from('a1-3', 'utf16le')); i >= 0; i = c.indexOf(Buffer.from('a1-3', 'utf16le'), i + 1)) c.write(name, i, 'utf16le');
      const mark = c.indexOf('crescent.tab_identity.v1');
      if (mark >= 0) c.write(key, mark + 28, 'latin1');
      parts.push(c);
    }
  }
  await appendFile(file, Buffer.concat(parts));
  await rm(join(directory, 'Default/Sessions_Encrypted'), {recursive: true, force: true});
}

const NO_WINDOW = ['--no-startup-window'];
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
    await pause(62000 - (Date.now() - person.since));
  }, true],
  ['i', 'two windows, a pinned split view and one that is not, after a kill', person => shapes(person, 'kill'), true],
  ['i', 'the same after a quit', person => shapes(person, 'quit'), true],
  ['j', 'a web app\'s window comes back after a kill', async person => {
    await person.quit();
    person.shown = true;
    await person.begun();
    spawn(process.argv[2], [`--user-data-dir=${person.directory}`, '--profile-directory=Default', '--use-mock-keychain', '--disable-features=MacAppCodeSignClone',
      `--crescent-config-dir=${join(person.directory, 'config')}`, `--app=${origin}app-1`], {stdio: 'ignore'});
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
    await person.start(false);
    await sendEvent(person, origin + 'link-1');
    await person.connect();
    await until(async () => (await person.live()).includes('link-1'), 'the link did not open');
    await until(async () => { const live = await person.live(); return today(person.all()).every(p => live.includes(p)); }, 'not all is back');
    await pause(random(3000));
    await person.kill();
    await person.begun();
    person.also = ['link-1'];
  }, true],
  ['k', 'a link onto a large session after a quit, and a kill while it is read', async person => {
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
  ['n', 'a start by a link is counted', async person => {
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
    const d = (await savedTabs(person.directory, 'Profile 3')).map(t => t.page);
    assert.deepEqual([...d].sort(), ['d-1', 'd-2', 'd-3', 'd-9', 'd-pin'], 'the saved pages');
    person.pages.d = d;
    await person.quit();
    await person.begun();
  }, true],
  ['q', 'a start has not lasted while its pages are still loading', async person => {
    await person.kill();
    site.delay = 40000;
    try {
      await person.begun();
      await pause(64000 - (Date.now() - person.since));
      person.note = `at 64 s: ${await person.quickStops('Default')}`;
      assert.equal(await person.quickStops('Default'), 1, 'the row ended with pages still loading');
    } finally { site.delay = 0; }
    await until(async () => await person.quickStops('Default') === 0, 'the row did not end once they had loaded', 90000);
  }, true],
];

const prepare = async filled => {
  const extension = join(filled.directory, 'extension');
  await mkdir(extension);
  await writeFile(join(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'Synthetic windows', version: '1', permissions: ['tabs'], background: {service_worker: 'worker.js'}}));
  await writeFile(join(extension, 'worker.js'), 'chrome.tabs.onCreated.addListener(() => {});\nsetInterval(() => chrome.runtime.getPlatformInfo(), 10000);\n');
  prepare.extension = extension;
};
await runCases(CASES, 'CRASH_STARTS', prepare);
