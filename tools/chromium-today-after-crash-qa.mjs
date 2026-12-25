// Live check: the open (Today) tabs of every Profile come back after the browser is killed, as they do after it
// is quit: each once, in its Space, in its order. Four Profiles, five Spaces, visited from one window as with
// Ctrl+1 to 9, so each Profile's window takes the place of the one before it. The cases:
//   a  every Space visited, then a kill while the person goes on switching
//   b  one Profile's window closed (Close Window, and Cmd+W on the last tab), the others open, then a kill
//   c  every window closed, the app still running, then a kill
//   d  a kill while the start is still bringing the tabs back, and a second one soon after the next start
//   e  the same with a quit instead of a kill (what the others are measured against)
//   f  what must not come back: tabs closed, archived and cleared by the person before the kill, and a private window;
//      and a page that loaded a second before the kill, which must
//   g  the browser stops again and again within moments of its start: it asks before it opens the tabs, and loses none
// Synthetic pages and throwaway Profiles only. Commands are sent through the browser's loopback debugger, so nothing
// is typed or clicked on the screen. Headless; macOS only (the keys carry macOS key codes).
//   node tools/chromium-today-after-crash-qa.mjs [browser binary] [report] [cases, such as abc] [rounds] [--headed]
import assert from 'node:assert/strict';
import {createServer} from 'node:http';
import {cp, mkdir, mkdtemp, readdir, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, join, resolve} from 'node:path';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

const headed = process.argv.includes('--headed');
const args = process.argv.slice(2).filter(a => !a.startsWith('--'));
const browser = await findTestBrowser(args[0]);
const reportPath = args[1] || 'build/chromium-today-after-crash-result.json';
const wanted = args[2] || 'abcdefg', rounds = Number(args[3] || 10);
const pause = ms => new Promise(r => setTimeout(r, ms));
const server = createServer((request, response) => {
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
  response.end(`<!doctype html><title>${request.url.slice(1)}</title><p>Synthetic Today fixture.</p>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}/`;

const uuid = n => `00000000-0000-4000-8000-00000000000${n}`;
// In the order of the row of Spaces, which is the order of the commands Go to Space 1 to 5.
const SPACES = [
  {name: 'a1', id: uuid(1), profile: 'Default'}, {name: 'a2', id: uuid(2), profile: 'Default'},
  {name: 'b', id: uuid(3), profile: 'Profile 1'}, {name: 'c', id: uuid(4), profile: 'Profile 2'},
  {name: 'd', id: uuid(5), profile: 'Profile 3'},
];
const PROFILES = [...new Set(SPACES.map(s => s.profile))];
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
      crescent: {onboarding: {completed: true}, auto_archive_hours: 0,
        workspace_registry: {version: 1, spaces: SPACES.filter(s => s.profile === profile).map(s => ({id: s.id, name: s.name}))}},
    }));
  }
  await writeFile(join(directory, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false},
    crescent: {shortcut_overrides: {version: 2, bindings}}, profile: {info_cache: cache}}));
  return directory;
}

// The windows a Profile's newest session file holds, as the next start would read them.
async function savedTabs(directory, profile) {
  const folder = join(directory, profile, 'Sessions');
  const files = (await readdir(folder).catch(() => [])).filter(f => /^Session_\d+$/.test(f)).sort().reverse();
  for (const file of files) {
    const b = await readFile(join(folder, file));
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

const begun = new Set();  // What is still to be stopped and removed, however this ends.
class Run {
  constructor(directory) { this.directory = directory; begun.add(this); }

  // `profile`: only this one opens; the others when their Space is visited.
  async start(settle = true, profile = null) {
    await rm(join(this.directory, 'DevToolsActivePort'), {force: true});
    this.process = launchTestBrowser(browser, this.directory, null, profile,
      [...(headed ? [] : ['--headless=new']), '--disable-features=MacAppCodeSignClone',
        // (the keys are kept there: each start needs the folder of the one before it)
        `--crescent-config-dir=${join(this.directory, 'config')}`, ONLY_LOCAL_HOSTS], []);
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
  // The page on screen: the window that shows is the one of the Profile in front.
  async front() {
    for (let i = 0; i < 60; i++, await pause(100)) {
      const targets = await this.targets();
      const shown = await Promise.any(targets.map(async t => {
        assert.equal(await this.evaluate(t, 'document.visibilityState'), 'visible');
        return t;
      })).catch(() => null);
      if (shown) return shown;
    }
    throw Error('no page is in front');
  }
  async press(command, target) {
    const session = await this.session(target ?? await this.front());
    const [, key, windowsVirtualKeyCode, nativeVirtualKeyCode] = KEYS[command];
    for (const type of ['rawKeyDown', 'keyUp'])
      this.cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode, nativeVirtualKeyCode, key, code: key}, session).catch(() => {});
  }
  async go(index, wait = 900) { await this.press('space' + index); await pause(wait); }
  async kill() { this.cdp?.close(); this.cdp = null; await this.process.kill(); }
  async quit() {
    this.cdp.send('Browser.close').catch(() => {});
    assert.ok(await Promise.race([this.process.exited, pause(60000)]), 'the browser did not quit');
    this.cdp.close(); this.cdp = null;
    await this.process.stop();
  }
}

const random = ms => Math.round(Math.random() * ms);
const LIVED = 17000;  // A Profile that is open this long before a stop does not have one more quick stop (crescent/crash_recovery.h).

// One set of Profiles with their open pages. `pages` is what the person has: per Space, the names in order (the first is a pin).
class Person extends Run {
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
    const wrong = await person.saved(undefined, 40000);
    assert.equal(wrong.length, 0, 'the pages were not saved: ' + wrong);
    await person.quit();
    return person;
  }
  static async from(filled) {
    const person = new Person(await mkdtemp(join(tmpdir(), 'crescent-today-crash-')));
    await cp(filled.directory, person.directory, {recursive: true});
    person.pages = structuredClone(filled.pages);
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
      try { await this.cdp.send('Target.createTarget', {url: origin + page, browserContextId}); break; } catch (error) { if (i > 20) throw error; }
    }
    this.pages[space.name].push(page);
    await pause(450);
  }
  all = () => SPACES.flatMap(s => this.pages[s.name]);
  // Waits until the session files hold exactly the person's pages: right Space, order and pins, each once.
  async saved(expected = space => this.pages[space], ms = 9000) {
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
  async begun(profile) { await this.start(true, profile); this.since = Date.now(); await pause(1500); }
  // The next start: each Space is visited again, and the open pages counted.
  async returned() {
    // One press each; the next only when the Space's pages are there, as a second press gives up on the first.
    const unopened = [];
    for (const [i, {name}] of SPACES.entries()) {
      const here = (await this.live()).some(p => p.startsWith(name + '-'));
      await this.go(i, 700);
      if (!here) this.since = Date.now();
      let open = false;
      for (let n = 0; n < 150 && !open; n++, await pause(100)) open = (await this.live()).some(p => p.startsWith(name + '-'));
      if (!open) unopened.push(name);
    }
    const today = list => list.filter(p => !p.endsWith('-pin'));
    const right = today(this.all()).sort();
    let live;
    for (let i = 0; i < 75; i++, await pause(200)) if ((live = today(await this.live())).join() === right.join()) break;
    const count = new Map();
    for (const page of live) count.set(page, (count.get(page) ?? 0) + 1);
    const result = {
      ...(unopened.length ? {unopened} : {}),
      had: right.length, back: right.filter(p => count.has(p)).length,
      missing: right.filter(p => !count.has(p)), twice: [...count].filter(([, n]) => n > 1).map(([p]) => p),
      unwanted: [...count.keys()].filter(p => !right.includes(p)),
    };
    result.saved = await this.saved(undefined, 10000);
    result.pass = !result.missing.length && !result.twice.length && !result.unwanted.length && !result.saved.length;
    await pause(Math.max(0, LIVED - (Date.now() - this.since)));
    return result;
  }
  async end() { await this.process?.kill().catch(() => {}); begun.delete(this); await removeAfterExit(this.directory); }

  async switchFor(ms) { for (const end = Date.now() + ms; Date.now() < end;) await this.go(random(4), 250 + random(500)); }
  pageOf = async profile => (await this.targets()).find(t => SPACES.some(s => s.profile === profile && t.url.startsWith(`${origin}${s.name}-`)));
  // Puts an open page in front, in its window.
  async show(page) {
    const target = (await this.targets()).find(t => t.url === origin + page);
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
  // Close Window in the window of one Profile, brought to the front first (a switch may have hidden it).
  async closeWindow(profile) {
    const page = await this.show((await this.pageOf(profile)).url.slice(origin.length));
    await this.press('closeWindow', page);
    for (let i = 0; i < 50; i++, await pause(100))
      if (!(await this.targets()).some(t => t.browserContextId === page.browserContextId)) return;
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

// What the person does before the browser stops, and how it stops. Each round goes on from the one before it.
const ACTS = {
  async switching(person) { await person.switchFor(500 + random(3500)); },
  async oneWindow(person, round) {
    await person.go(random(4));
    await person.closeWindow(PROFILES[(round + 1) % PROFILES.length]);
    await pause(random(5000));
  },
  async allWindows(person) {
    for (const profile of [...PROFILES].sort(() => Math.random() - 0.5)) await person.closeWindow(profile);
    await pause(random(5000));
  },
  async lastTab(person, round) {
    const index = 2 + round % 3;
    if (person.pages[SPACES[index].name].length > 1) await person.closePages(index);
    await pause(1000 + random(3000));  // (what is closed is written within half a second)
  },
};
const stop = {kill: person => person.kill(), quit: person => person.quit()};
const again = (act, how, profile) => async (person, round) => { await act(person, round); await stop[how](person); await person.begun(profile); };
// What must not come back. Each round has Profiles of its own: what was closed stays closed.
async function closedStaysClosed(person) {
  const contexts = new Set((await person.targets()).map(t => t.browserContextId));
  await person.press('privateWindow');
  let blank;
  for (let i = 0; i < 50 && !blank; i++, await pause(100)) blank = (await person.targets()).find(t => !contexts.has(t.browserContextId));
  assert.ok(blank, 'no private window opened');
  await person.cdp.send('Page.navigate', {url: `${origin}private-1`}, await person.session(blank));
  await person.loaded('private-1');
  await person.press('closeTab', await person.show('b-2'));
  person.pages.b = person.pages.b.filter(p => p !== 'b-2');
  await person.press('clearToday', await person.show('c-2'));
  person.pages.c = ['c-pin'];
  await pause(1000 + random(500));  // (written within half a second)
  await person.kill();
  for (const profile of PROFILES) {
    const folder = join(person.directory, profile, 'Sessions');
    for (const file of await readdir(folder, {recursive: true, withFileTypes: true}))
      if (file.isFile()) assert.ok(!(await readFile(join(file.parentPath, file.name))).includes('private-1'), 'a private page is in ' + file.name);
  }
  await person.begun();
}

// A page that loaded a second before the kill comes back. (One that has not loaded is in no session, after a quit either.)
async function justOpened(person) {
  await person.go(4);
  const {browserContextId} = await person.show('d-3');
  await person.open(SPACES[4], 'd-4', browserContextId);
  await person.loaded('d-4');
  await pause(1000 + random(500));
  await person.kill();
  await person.begun();
}

// Three starts that each stop within moments: the next one asks, and nothing is lost by waiting.
async function quickStops(person) {
  await person.kill();
  for (let i = 0; i < 3; i++) { await person.start(); await pause(1500 + random(500)); await person.kill(); }
  await person.begun();
  await pause(2000);
  const today = (await person.live()).filter(p => !p.endsWith('-pin'));
  assert.equal(today.join(), '', 'the fourth start did not ask first');
}
const CASES = [
  ['a', 'every Space visited, then a kill', again(ACTS.switching, 'kill')],
  ['a', 'the same, and only one Profile opens at the next start', again(ACTS.switching, 'kill', 'Default')],
  ['b', 'one Profile\'s window closed, then a kill', again(ACTS.oneWindow, 'kill')],
  ['b', 'Cmd+W to the last tab of a Profile, then a kill', again(ACTS.lastTab, 'kill')],
  ['c', 'every window closed, then a kill', again(ACTS.allWindows, 'kill')],
  ['d', 'killed, killed while it starts, and killed soon after the next start', async person => {
    await person.kill();
    for (const ms of [random(2500), 500 + random(4500)]) { await person.start(false); await pause(ms); await person.kill(); }
    await person.begun();
  }],
  ['e', 'every Space visited, then a quit', again(ACTS.switching, 'quit')],
  ['e', 'the same, and only one Profile opens at the next start', again(ACTS.switching, 'quit', 'Default')],
  ['e', 'one Profile\'s window closed, then a quit', again(ACTS.oneWindow, 'quit')],
  ['e', 'Cmd+W to the last tab of a Profile, then a quit', again(ACTS.lastTab, 'quit')],
  ['e', 'every window closed, then a quit', again(ACTS.allWindows, 'quit')],
  ['f', 'closed, cleared and private pages stay away', closedStaysClosed, true],
  ['f', 'a page that loaded a second before the kill comes back', justOpened, true],
  ['g', 'after three quick stops it asks; left unanswered, the next start brings all back', async person => {
    await quickStops(person);
    assert.equal((await person.saved(undefined, 500)).join(), '', 'the saved session changed while it asked');
    await pause(LIVED - (Date.now() - person.since));
    await person.kill();
    await person.begun();
  }, true],
  ['g', 'after three quick stops it asks; passed over with a new window, the pages can be reopened', async person => {
    await quickStops(person);
    const page = await person.show('d-pin');
    await person.press('newWindow', page);
    await pause(2500);
    person.windows = 'several';  // (each window has the pins)
    let live;
    for (let i = 0; i < 6; i++) {
      await person.press('reopen', page);
      await pause(1200);
      live = await person.live();
      if (['d-1', 'd-2', 'd-3'].every(p => live.includes(p))) break;
    }
    assert.ok(['d-1', 'd-2', 'd-3'].every(p => live.includes(p)), 'not found again; open are ' + live);
    await person.quit();
    await person.begun();
  }, true],
];

const results = [];
let filled;
try {
  filled = await Person.filled();
  // Two cases at a time: each has a browser of its own.
  const waiting = CASES.filter(([letter]) => wanted.includes(letter));
  await Promise.all([0, 1].map(async () => {
    for (let next; (next = waiting.shift());) {
      const [letter, name, run, alone] = next, tries = [];
      let person;
      for (let round = 0; round < rounds; round++) {
        let result;
        try {
          person ??= await Person.from(filled);
          await run(person, round);
          result = await person.returned();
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
console.log(pass ? 'TODAY_AFTER_CRASH_PASS' : 'TODAY_AFTER_CRASH_FAIL');
process.exit(pass ? 0 : 1);
