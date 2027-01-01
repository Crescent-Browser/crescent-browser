// What the live checks of a start after a crash share (chromium-today-after-crash-qa.mjs, chromium-crash-starts-qa.mjs): four
// throwaway Profiles with five Spaces and their synthetic pages, a person who opens, closes and switches, and what is on the disk.
// Commands are sent through the browser's loopback debugger, so nothing is typed or clicked on the screen.
// Arguments of both: [browser binary] [report] [cases] [rounds] [--headed]
import assert from 'node:assert/strict';
import {createServer} from 'node:http';
import {appendFile, cp, mkdir, mkdtemp, readdir, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, join, resolve} from 'node:path';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

export const WINDOWS = process.platform === 'win32';
const headed = process.argv.includes('--headed');
const args = process.argv.slice(2).filter(a => !a.startsWith('--'));
const browser = await findTestBrowser(args[0]);
export const reportPath = args[1] || 'build/chromium-crash-starts-result.json';
export const pause = ms => new Promise(r => setTimeout(r, ms));
// How long a page takes from its first words to its end, in milliseconds, in the browser of a person who is `slow` (two cases run at a
// time, and the other one's pages come at once), and how many are on their way.
export const site = {delay: 0, loading: 0};
const SLOW = 'crescent-slow-site';
const server = createServer(async (request, response) => {
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
  response.write(`<!doctype html><title>${request.url.slice(1)}</title><p>Synthetic Today fixture.</p>`);
  site.loading++;
  if (site.delay && request.headers['user-agent'] === SLOW) await pause(site.delay);
  site.loading--;
  response.end();
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
export const origin = `http://127.0.0.1:${server.address().port}/`;

const uuid = n => `00000000-0000-4000-8000-00000000000${n}`;
// In the order of the row of Spaces, which is the order of the commands Go to Space 1 to 5.
export const SPACES = [
  {name: 'a1', id: uuid(1), profile: 'Default'}, {name: 'a2', id: uuid(2), profile: 'Default'},
  {name: 'b', id: uuid(3), profile: 'Profile 1'}, {name: 'c', id: uuid(4), profile: 'Profile 2'},
  {name: 'd', id: uuid(5), profile: 'Profile 3'},
];
export const PROFILES = [...new Set(SPACES.map(s => s.profile))];
// Command ids (crescent/sidebar_commands.h, chrome_command_ids.h), each on Ctrl+Shift and a function key: the key, its
// Windows key code (what the Profile saves) and its macOS key code.
const KEYS = {
  space0: [2160, 'F5', 116, 96], space1: [2161, 'F6', 117, 97], space2: [2162, 'F7', 118, 98],
  space3: [2163, 'F8', 119, 100], space4: [2164, 'F9', 120, 101], closeTab: [34015, 'F2', 113, 120],
  pin: [35013, 'F11', 122, 103], closeWindow: [34012, 'F4', 115, 118], clearToday: [2191, 'F1', 112, 122], privateWindow: [34001, 'F10', 121, 109],
  newWindow: [34000, 'F12', 123, 111], reopen: [34028, 'F3', 114, 99],
};
const bindings = Object.fromEntries(Object.values(KEYS).map(([id, , key]) => [String(id), {key, modifiers: 2 | 4, priority: 'browser'}]));

async function seed() {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-today-crash-'));
  const cache = {};
  for (const [i, profile] of PROFILES.entries()) {
    const name = ['Alpha', 'Beta', 'Coral', 'Delta'][i];
    cache[profile] = {name, is_using_default_name: false};
    await mkdir(join(directory, profile));
    await writeFile(join(directory, profile, 'Preferences'), JSON.stringify({
      profile: {name, using_default_name: false},
      crescent: {onboarding: {completed: true}, auto_archive_hours: 0, peek: {new_tabs: false},  // (a page opened by another, as open() may, is a tab)
        workspace_registry: {version: 1, spaces: SPACES.filter(s => s.profile === profile).map(s => ({id: s.id, name: s.name}))}},
    }));
  }
  await writeFile(join(directory, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false},
    crescent: {shortcut_overrides: {version: 2, bindings}}, profile: {info_cache: cache}}));
  return directory;
}

// A session file of a browser that has ended. (On Windows it stays locked for a moment, until the last of its processes is gone.)
export async function sessionFile(path) {
  for (const end = Date.now() + 15000; ; await pause(100)) {
    try { return await readFile(path); } catch (error) { if (error.code !== 'EBUSY' || Date.now() > end) throw error; }
  }
}

// The windows a Profile's newest session file holds, as the next start would read them.
export async function savedTabs(directory, profile) {
  const folder = join(directory, profile, 'Sessions');
  const files = (await readdir(folder).catch(() => [])).filter(f => /^Session_\d+$/.test(f)).sort().reverse();
  for (const file of files) {
    const b = await sessionFile(join(folder, file));
    if (b.length < 8 || b.toString('latin1', 0, 4) !== 'SNSS') continue;
    const tabs = new Map(), closedWindows = new Set();
    let marker = false;
    const tab = id => tabs.get(id) ?? tabs.set(id, {window: 0, index: 0, selected: 0, pages: new Map(), space: '', closed: false, pinned: false}).get(id);
    for (let at = 8; at + 3 <= b.length;) {
      const size = b.readUInt16LE(at); at += 2;
      if (!size || at + size > b.length) break;
      const id = b[at], p = b.subarray(at + 1, at + size); at += size;
      if (id === 255) marker = true;
      else if (id === 0) tab(p.readInt32LE(4)).window = p.readInt32LE(0);
      else if (id === 2) tab(p.readInt32LE(0)).index = p.readInt32LE(4);
      else if (id === 7) tab(p.readInt32LE(0)).selected = p.readInt32LE(4);
      else if (id === 12) tab(p.readInt32LE(0)).pinned = p[4] === 1;
      else if (id === 16) tab(p.readInt32LE(0)).closed = true;
      else if (id === 17) closedWindows.add(p.readInt32LE(0));
      else if (id === 6) { const n = p.readInt32LE(12); tab(p.readInt32LE(4)).pages.set(p.readInt32LE(8), p.toString('utf8', 16, 16 + n)); }
      else if (id === 33) {
        const n = p.readInt32LE(8), key = p.toString('utf8', 12, 12 + n), next = 12 + Math.ceil(n / 4) * 4;
        if (key === 'crescent.space_id.v1') tab(p.readInt32LE(4)).space = p.toString('utf8', next + 4, next + 4 + p.readInt32LE(next));
      }
    }
    if (!marker) continue;
    return [...tabs.values()].filter(t => !t.closed && !closedWindows.has(t.window) && t.pages.get(t.selected)?.startsWith(origin))
      .sort((x, y) => x.window - y.window || y.pinned - x.pinned || x.index - y.index)
      .map(t => ({page: t.pages.get(t.selected).slice(origin.length), space: SPACES.find(s => s.id === t.space)?.name ?? t.space, pinned: t.pinned}));
  }
  return [];
}

// `count` more pages in the first Space of the saved session, z001 and on, made from the page a1-3: the file is what a person with
// that many tabs has. Only the clear file is left; the browser reads it when there is no other.
export async function large(directory, count) {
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

const begun = new Set();  // What is still to be stopped and removed, however this ends.
class Run {
  // `binary`: another browser than the one the check is given.
  constructor(directory) { this.directory = directory; begun.add(this); }

  // `profile`: only this one opens; the others when their Space is visited.
  async start(settle = true, profile = null, addresses = []) {
    await rm(join(this.directory, 'DevToolsActivePort'), {force: true});
    this.process = launchTestBrowser(this.binary ?? browser, this.directory, this.extension ?? null, profile,
      [...(headed || this.shown ? [] : ['--headless=new']), '--disable-features=MacAppCodeSignClone,DisableLoadExtensionCommandLineSwitch,CalculateNativeWinOcclusion',
        // (the keys are kept there: each start needs the folder of the one before it)
        `--crescent-config-dir=${join(this.directory, 'config')}`, ...(this.slow ? [`--user-agent=${SLOW}`] : []), ONLY_LOCAL_HOSTS], addresses, {...process.env, ...this.environment});
    if (settle) await this.connect();
  }
  async connect() {
    let endpoint;
    for (let i = 0; i < 400 && !endpoint; i++, await pause(50)) {
      const [port, path] = (await readFile(join(this.directory, 'DevToolsActivePort'), 'utf8').catch(() => '')).trim().split('\n');
      if (path) endpoint = `ws://127.0.0.1:${port}${path}`;
    }
    assert.ok(endpoint, 'no debugger: ' + this.process.output().slice(-1500));
    this.cdp = await connectCDP(endpoint);
    this.sessions = new Map();
    for (let i = 0; i < 100 && !(await this.targets()).length; i++) await pause(100);
  }
  targets = async () => (await this.cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
  async session(target) {
    if (!this.sessions.has(target.targetId))
      this.sessions.set(target.targetId, (await this.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId);
    return this.sessions.get(target.targetId);
  }
  // Our own pages that are open, by name, in every Profile.
  live = async () => (await this.targets()).map(t => t.url).filter(u => u.startsWith(origin)).map(u => u.slice(origin.length)).sort();
  async evaluate(target, expression) {
    const answer = this.cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true}, await this.session(target));
    return (await Promise.race([answer.catch(() => null), pause(1500)]))?.result?.value;
  }
  // The page on screen: the window that shows is the one of the Profile in front. (A web app's own window beside it has no Spaces to go to.)
  async front() {
    for (let i = 0; i < 60; i++, await pause(100)) {
      const targets = (await this.targets()).filter(t => !t.url.startsWith(origin + 'app-'));
      const shown = await Promise.any(targets.map(async t => {
        assert.equal(await this.evaluate(t, 'document.visibilityState'), 'visible');
        return t;
      })).catch(() => null);
      if (shown) return shown;
    }
    throw Error('no page is in front');
  }
  async press(command, target) {
    target ??= await this.front();
    // (Windows gives a command key only to the window that is active, which one shown by a program in the background is not)
    if (WINDOWS) { await this.cdp.send('Target.activateTarget', {targetId: target.targetId}).catch(() => {}); await pause(100); }
    const session = await this.session(target);
    const [, key, windowsVirtualKeyCode, nativeVirtualKeyCode] = KEYS[command];
    for (const type of ['rawKeyDown', 'keyUp'])
      this.cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode, nativeVirtualKeyCode: WINDOWS ? windowsVirtualKeyCode : nativeVirtualKeyCode, key, code: key}, session).catch(() => {});
  }
  async go(index, wait = 900) { await this.press('space' + index); await pause(wait); }
  async kill() { this.ended = false; this.cdp?.close(); this.cdp = null; await this.process.kill(); }
  async quit() {
    if (this.ended && await this.exited()) return this.kill();
    this.cdp.send('Browser.close').catch(() => {});
    assert.ok(await Promise.race([this.process.exited, pause(60000)]), 'the browser did not quit');
    this.cdp.close(); this.cdp = null;
    await this.process.stop();
  }
}

export const random = ms => Math.round(Math.random() * ms);

// One set of Profiles with their open pages. `pages` is what the person has: per Space, the names in order (the first is a pin).
export class Person extends Run {
  // The pages are opened once; each case then starts on a copy.
  static async filled() {
    const person = new Person(await seed());
    person.contexts = new Map();
    person.pages = Object.fromEntries(SPACES.map(s => [s.name, []]));
    await person.start();
    await pause(1200);
    for (const [i, space] of SPACES.entries()) {
      await person.go(i, 600);
      // The Space's empty page: in the first Space, and in each new one, the only page that is not ours.
      let first;
      for (let n = 0; n < 150 && !first; n++, await pause(100)) {
        const page = await person.front();
        const profile = person.contexts.get(page.browserContextId);
        if (!page.url.startsWith(origin) && (!profile || profile === space.profile)) first = page;
      }
      assert.ok(first, 'the Space ' + space.name + ' did not open');
      person.contexts.set(first.browserContextId, space.profile);
      await person.cdp.send('Page.navigate', {url: `${origin}${space.name}-pin`}, await person.session(first));
      person.pages[space.name].push(`${space.name}-pin`);
      await pause(700);
      await person.press('pin', first);
      await pause(500);
      for (const n of [1, 2, 3]) await person.open(space, `${space.name}-${n}`, first.browserContextId);
    }
    if (WINDOWS) for (const page of person.all()) await person.loaded(page);  // (one still loading is no page yet, and is not saved)
    const wrong = await person.saved(undefined, 40000);
    assert.equal(wrong.length, 0, 'the pages were not saved: ' + wrong);
    await person.quit();
    // On Windows the files can be read only now.
    const lost = WINDOWS ? await person.saved() : [];
    assert.equal(lost.length, 0, 'the pages were not saved at the quit: ' + lost);
    return person;
  }
  static async from(filled, extension) {
    const person = new Person(await mkdtemp(join(tmpdir(), 'crescent-today-crash-')));
    await cp(filled.directory, person.directory, {recursive: true});
    person.pages = structuredClone(filled.pages);
    person.extension = extension;
    await person.begun();
    // A Profile is marked as running, which a kill leaves as "Crashed", some ten seconds after a start: a kill before that
    // looks like the quit before it.
    for (const end = Date.now() + 25000; ; await pause(300)) {
      const marks = await Promise.all(PROFILES.map(async p => JSON.parse(await readFile(join(person.directory, p, 'Preferences'), 'utf8')).profile.exit_type));
      if (marks.every(mark => mark === 'Crashed')) break;
      assert.ok(Date.now() < end, 'the start was not marked in ' + marks);
    }
    return person;
  }
  async open(space, page, browserContextId) {
    // (the debugger opens pages only in the Profile used last, which a Profile just switched to becomes a moment later)
    for (let i = 0; ; i++, await pause(300)) {
      try { await this.cdp.send('Target.createTarget', {url: origin + page, browserContextId}); break; } catch (error) {
        // Without a screen a window on Windows counts as active for good once it was, hidden or not, so a second switch to its Profile can leave
        // another one the last used: the page on screen opens it then.
        const shown = WINDOWS && i > 5 ? await this.front() : null;
        if (shown?.browserContextId === browserContextId && await this.evaluate(shown, `window.open(${JSON.stringify(origin + page)}, '_blank', 'noopener'), true`)) break;
        if (i > 20) throw error;
      }
    }
    this.pages[space.name].push(page);
    await pause(450);
  }
  all = () => SPACES.flatMap(s => this.pages[s.name]);
  // Waits until the session files hold exactly the person's pages: right Space, order and pins, each once.
  async saved(expected = space => this.pages[space], ms = 9000) {
    // On Windows a running browser keeps its session files to itself: they are written within half a second, and what they held shows at the next start.
    if (WINDOWS && this.cdp) { await pause(Math.min(ms, 1500)); return []; }
    let wrong;
    for (const end = Date.now() + ms; ; await pause(300)) {
      wrong = [];
      for (const profile of PROFILES) {
        const tabs = (await savedTabs(this.directory, profile)).filter(t => !this.windows || !t.pinned);
        for (const space of SPACES.filter(s => s.profile === profile)) {
          const found = tabs.filter(t => t.space === space.name).map(t => t.page + (t.pinned ? '*' : ''));
          const right = expected(space.name).filter(p => !this.windows || !p.endsWith('-pin')).map(p => p + (p.endsWith('-pin') ? '*' : ''));
          if (found.join() !== right.join()) wrong.push(`${space.name}: ${found.join(' ') || 'nothing'}`);
        }
        const strays = tabs.filter(t => !SPACES.some(s => s.name === t.space && s.profile === profile));
        if (strays.length) wrong.push(`${profile}, in no Space: ${strays.map(t => t.page)}`);
      }
      if (!wrong.length || Date.now() > end) return wrong;
    }
  }
  // A row of quick stops makes a start ask (crescent/crash_recovery.h). Most cases stop sooner than the minute that ends a row, so
  // each start of theirs is the first of one; with `counting` the browser counts them as it does.
  async begun(profile, addresses = []) {
    if (!this.counting) {
      for (const p of PROFILES) {
        const file = join(this.directory, p, 'Preferences'), prefs = JSON.parse(await readFile(file, 'utf8'));
        if (!prefs.crescent?.quick_stops) continue;
        delete prefs.crescent.quick_stops;
        await writeFile(file, JSON.stringify(prefs));
      }
    }
    await this.start(true, profile, addresses);
    this.since = Date.now();
    await pause(1500);
  }
  // A Profile's preferences and saved copies of its sessions, as they are on the disk.
  preferences = async profile => JSON.parse(await readFile(join(this.directory, profile, 'Preferences'), 'utf8'));
  quickStops = async profile => (await this.preferences(profile)).crescent?.quick_stops ?? 0;
  copies = async profile => (await readdir(join(this.directory, profile, 'Sessions'))).filter(f => f.startsWith('crescent-crash-')).length;
  // Each Space is visited; the ones that did not open.
  async visit() {
    // One press each; the next only when the Space's pages are there, as a second press gives up on the first, and when the page that had
    // the press is off the screen: a window another Profile's is taking over from goes while the next key is sent to it.
    const unopened = [];
    for (const [i, {name}] of SPACES.entries()) {
      const left = await this.front();
      await this.press('space' + i, left);
      await pause(700);
      let open = false;
      for (let n = 0; n < 150 && !open; n++, await pause(100)) open = (await this.live()).some(p => p.startsWith(name + '-'));
      // It goes when it is another Space's by its name, in another Profile, or in the Space of this Profile that was gone to just before (one
      // without a Space's name may be in the first Space already, and stay).
      const spaceOf = url => SPACES.find(s => url.startsWith(`${origin}${s.name}-`))?.name;
      const goes = open && (spaceOf(left.url) ? spaceOf(left.url) !== name : SPACES[i - 1]?.profile === SPACES[i].profile ||
        !(await this.targets()).some(t => spaceOf(t.url) === name && t.browserContextId === left.browserContextId));
      const stays = async () => (await this.targets()).some(t => t.targetId === left.targetId) && await this.evaluate(left, 'document.visibilityState') !== 'hidden';
      for (let n = 0, shows = goes; n < 50 && shows; n++) if ((shows = await stays())) { await pause(100); if (n === 49) open = false; }
      if (!open) unopened.push(name);
    }
    return unopened;
  }
  // The next start: each Space is visited again, and the open pages counted.
  async returned() {
    const unopened = await this.visit();
    const today = list => list.filter(p => !p.endsWith('-pin'));
    const right = today(this.all()).sort();
    let live;
    for (let i = 0; i < 75; i++, await pause(200)) if ((live = today(await this.live()).filter(p => !this.also?.includes(p))).join() === right.join()) break;
    const count = new Map();
    for (const page of live) count.set(page, (count.get(page) ?? 0) + 1);
    const result = {
      ...(unopened.length ? {unopened} : {}),
      had: right.length, back: right.filter(p => count.has(p)).length,
      missing: right.filter(p => !count.has(p)), twice: [...count].filter(([, n]) => n > 1).map(([p]) => p),
      unwanted: [...count.keys()].filter(p => !right.includes(p)),
    };
    result.saved = await this.saved(undefined, 10000);
    result.pass = !unopened.length && !result.missing.length && !result.twice.length && !result.unwanted.length && !result.saved.length;
    return result;
  }
  async end() { await this.process?.kill().catch(() => {}); begun.delete(this); await removeAfterExit(this.directory); }

  async switchFor(ms) { for (const end = Date.now() + ms; Date.now() < end;) await this.go(random(4), 250 + random(500)); }
  pageOf = async profile => (await this.targets()).find(t => SPACES.some(s => s.profile === profile && t.url.startsWith(`${origin}${s.name}-`)));
  // Puts an open page in front, in its window.
  async show(page) {
    // (A busy computer may need longer than a case's fixed pause to open the Profile a Space belongs to.)
    let target;
    for (let i = 0; i < 150 && !target; i++, await pause(100)) target = (await this.targets()).find(t => t.url === origin + page);
    assert.ok(target, page + ' is not open');
    await this.cdp.send('Target.activateTarget', {targetId: target.targetId});
    await pause(500);
    return target;
  }
  async loaded(page) {
    for (let i = 0; i < 300; i++, await pause(50)) {
      const target = (await this.targets()).find(t => t.url === origin + page);
      if (target && await this.evaluate(target, 'document.title + document.readyState') === page + 'complete') return;
    }
    throw Error(page + ' did not load');
  }
  exited = async () => await Promise.race([this.process.exited.then(() => true), pause(20)]) === true;
  // On Windows the browser ends with the last window on the screen, whatever a switch has hidden (one without a screen stays, with no window).
  gone = async () => WINDOWS && (this.ended = await this.exited() || !(await this.targets().catch(() => [])).length);
  // A start that asked has lasted, and the pages are there. On Windows only one Profile's window is on the screen after a crash; the
  // others ask, and count their minute, from when the person first comes to them.
  async lasted() {
    await pause(62000 - (Date.now() - this.since));
    if (!WINDOWS) return;
    assert.equal((await this.visit()).join(), '', 'a Space did not open after the start that asked');
    await pause(62000);
    for (const [i, {name}] of SPACES.entries()) {
      await this.go(i);
      for (let n = 0; n < 120; n++, await pause(100)) { const live = await this.live(); if (this.pages[name].every(p => live.includes(p))) break; }
    }
  }
  // Close Window in the window of one Profile, brought to the front first (a switch may have hidden it).
  async closeWindow(profile) {
    const open = await this.pageOf(profile).catch(() => null);
    if (WINDOWS && !open) { for (let i = 0; i < 100; i++, await pause(100)) if (await this.gone()) return; }
    const page = await this.show(open.url.slice(origin.length));
    await this.press('closeWindow', page);
    for (let i = 0; i < 50; i++, await pause(100))
      if (await this.gone() || !(await this.targets()).some(t => t.browserContextId === page.browserContextId)) return;
    throw Error(`the window of ${profile} did not close`);
  }
  // Cmd+W until a Space has none of its open pages left.
  async closePages(index) {
    const {name} = SPACES[index];
    await this.go(index);
    for (let i = 0; i < 12; i++, await pause(500)) {
      const today = (await this.targets()).filter(t => t.url.startsWith(`${origin}${name}-`) && !t.url.endsWith('-pin'));
      if (!today.length) { this.pages[name] = this.pages[name].filter(p => p.endsWith('-pin')); return; }
      await this.press('closeTab', await this.show(today.at(-1).url.slice(origin.length)));
    }
    throw Error('the pages did not close');
  }
}

// Runs `cases` ([letter, name, run, alone]) two at a time, `rounds` times each, and writes the report. `alone`: each round on Profiles of its own.
export async function runCases(cases, passWord, prepare) {
  const rounds = Number(args[3] || 10);
  const results = [];
  let filled;
  try {
    filled = await Person.filled();
    await prepare?.(filled);
    // Two cases at a time: each has a browser of its own.
    const waiting = cases.filter(([letter]) => !args[2] || args[2].includes(letter));
    await Promise.all([0, 1].map(async () => {
      for (let next; (next = waiting.shift());) {
        const [letter, name, run, alone] = next, tries = [];
        let person;
        for (let round = 0; round < rounds; round++) {
          let result;
          try {
            person ??= await Person.from(filled, prepare?.extension);
            await run(person, round);
            // (`done`: the case has looked for itself; `also`: pages that are there besides the person's; `note`: what to report)
            result = person.done ? {pass: true} : await person.returned();
            if (person.note) result.note = person.note;
          } catch (error) { result = {pass: false, error: String(error.message || error)}; }
          tries.push(result);
          // After a failure the next round starts afresh, so one fault is not counted twice.
          if (!result.pass) console.log(JSON.stringify({case: letter, name, round, ...result}));
          if (!result.pass || alone) { await person?.end(); person = null; }
        }
        await person?.end();
        results.push({case: letter, name, rounds, passed: tries.filter(t => t.pass).length,
          had: tries.reduce((n, t) => n + (t.had ?? 0), 0), back: tries.reduce((n, t) => n + (t.back ?? 0), 0), tries});
        const {tries: _, ...line} = results.at(-1);
        console.log(JSON.stringify(line));
      }
    }));
  } finally {
    server.close();
    for (const person of begun) await person.end();
  }
  results.sort((x, y) => x.case.localeCompare(y.case));
  const pass = results.length > 0 && results.every(r => r.passed === r.rounds);
  await mkdir(dirname(resolve(reportPath)), {recursive: true});
  await writeFile(reportPath, JSON.stringify({pass, results}, null, 2) + '\n');
  console.log(`${passWord}_${pass ? 'PASS' : 'FAIL'}`);
  process.exit(pass ? 0 : 1);
}
