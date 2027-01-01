// Copyright 2026 Crescent Authors. MIT License.
// Windows only. A page moved to another Profile from its row's menu (Move To; docs/plans/all-profiles-sync.md, section 12) on one computer: one real browser, two Profiles, synthetic loopback pages, a throwaway data
// folder whose path has a space and letters outside ASCII. The browser is headless, so no window is shown; its menus and questions are driven through UI Automation and messages posted to its own windows
// (windows-uia-server.ps1): nothing moves the pointer, presses a real key or takes the focus.
//   move:*        each kind of move the menu offers, looked at, then again after a quit and a start
//   kill:*        the browser ended (TerminateProcess) while the move stands at each of its steps, then started twice: where the page may be is section 12's table
//   typed:*       a page with text typed into it asks first; text typed while a move is under way takes it back
//   unwritable:*  a Profile's Preferences held by another program, or read-only, during a move: nothing is lost, the person is told, and a new move works once the file is free
//   two:*         a second move while one is under way
//   control:*     the check of the check: a page removed or doubled on the disk behind the browser's back must make it fail
// After every start the two Profiles are read through the browser (the tabs of each Profile's window through the debugger, the rows of each window's sidebar through UI Automation) and then, after a quit, from their files.
// "Never in neither, never twice in one Profile" is checked for every page there is, not only for the one that moves.
// Not covered: a folder moved whole (only a drag on the Spaces page does that; messages posted to a hidden window start no drag).
// A build that is not official: `--crescent-row-move-qa` is compiled into no other. TEMP is where the run's folder is made (it must be a path of ASCII letters: the switch's file names are read as ASCII).
// Usage: node tools/windows-row-move-qa.mjs <chrome.exe> [case,case]     The run's folder is left, to look at. (`case` may be given up to any colon: "kill:pin" runs the four steps of a pin.)
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createWriteStream, existsSync} from 'node:fs';
import {chmod, mkdir, mkdtemp, readFile, rm, stat, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {UiaServer} from './chromium-archive-elsewhere-window.mjs';
import {findTestBrowser} from './chromium-test-process.mjs';
import {oneFeatureList, WINDOWS_OFFLINE} from './windows-archive-elsewhere-hub.mjs';
import {holdFile, killTree, leftOver} from './windows-qa-processes.mjs';

if (process.platform !== 'win32' || !process.argv[2]) throw Error('Usage (Windows): node tools/windows-row-move-qa.mjs <chrome.exe> [case,case]');
const binary = await findTestBrowser(process.argv[2]);
const wanted = process.argv[3]?.split(',').filter(Boolean);
const run = await mkdtemp(join(tmpdir(), 'crescent-row-move-'));
assert.ok(/^[\x20-\x7e]+$/.test(run) && !run.includes(','), 'TEMP must be a plain ASCII path: ' + run);
const root = join(run, 'Zoë’s moves ☂ ünï'), flags = join(run, 'flags');
const started = Date.now();
const say = text => console.log(`[${((Date.now() - started) / 1000).toFixed(0).padStart(4)} s] ${text}`);
const results = [];

// ---- the pages ----
const server = createServer((request, response) => {
  const name = decodeURIComponent(request.url.slice(1));
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
  response.end(`<!doctype html><title>${name}</title><p>Synthetic page.</p><textarea id="t" rows="4" cols="40"></textarea>`);
});
await new Promise((ok, fail) => server.once('error', fail).listen(0, '127.0.0.1', ok));
const origin = `http://127.0.0.1:${server.address().port}/`;
const nameOf = url => url.startsWith(origin) ? url.slice(origin.length) : null;

// ---- the two Profiles ----
const uuid = n => `00000000-0000-4000-8000-0000000000${String(n).padStart(2, '0')}`;
const pin = (n, name, space, more = {}) => ({id: uuid(n), url: origin + name, title: name, space, ...more});
const RECIPES = uuid(9), INBOX = uuid(8);
const SIDES = {
  A: {folder: 'Default', name: 'Homeside', spaces: [{id: uuid(1), name: 'Alpha'}, {id: uuid(2), name: 'Gamma'}],
    folders: [{id: RECIPES, name: 'Recipes', space_id: uuid(1), parent_id: '', collapsed: false}],
    pins: [pin(11, 'a-stays', uuid(1)), pin(12, 'pin-one', uuid(1)), pin(13, 'soup', uuid(1), {folder: RECIPES}), pin(14, 'bread', uuid(1), {folder: RECIPES}), pin(15, 'gamma-stays', uuid(2)), pin(16, 'gamma-pin', uuid(2))]},
  B: {folder: 'Profile 1', name: 'Workside', spaces: [{id: uuid(3), name: 'Beta'}, {id: uuid(4), name: 'Delta'}],
    folders: [{id: INBOX, name: 'Inbox', space_id: uuid(3), parent_id: '', collapsed: false}],
    pins: [pin(21, 'b-stays', uuid(3)), pin(22, 'delta-stays', uuid(4))]},
};
const TODAY = ['today-one', 'today-two'];  // open in Alpha, opened by each case that has them
const SEEDED = [...SIDES.A.pins, ...SIDES.B.pins].map(p => p.title);
const EVERY = [...SEEDED, ...TODAY];
const FOLDERS = {A: 'Recipes', B: 'Inbox'};
const home = page => SIDES.B.pins.some(p => p.title === page) ? 'B' : 'A';
// The folder a page is seeded in, by name ('' for none).
const seededFolder = page => [...SIDES.A.pins, ...SIDES.B.pins].find(p => p.title === page)?.folder === RECIPES ? 'Recipes' : '';

async function seed(data) {
  const cache = {};
  for (const side of Object.values(SIDES)) {
    cache[side.folder] = {name: side.name, is_using_default_name: false};
    await mkdir(join(data, side.folder), {recursive: true});
    await writeFile(join(data, side.folder, 'Preferences'), JSON.stringify({profile: {name: side.name, using_default_name: false},
      crescent: {onboarding: {completed: true}, auto_archive_hours: 0, peek: {new_tabs: false}, workspace_registry: {version: 1, spaces: side.spaces}, kept_pins: side.pins, sidebar_folders: {version: 1, folders: side.folders}}}));
  }
  await writeFile(join(data, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false}, profile: {info_cache: cache}}));
}

async function until(look, why, ms = 30000, step = 200) {
  const deadline = Date.now() + ms;
  for (;;) {
    const value = await look();
    if (value) return value;
    if (Date.now() > deadline) throw Error('Timed out: ' + (typeof why === 'function' ? await why() : why));
    await pause(step);
  }
}

// ---- one browser ----
const QUIT_MS = 150000;
const uia = {server: null, ask(request) { if (!this.server || this.server.gone) this.server = new UiaServer(); return this.server.ask(request); }, end() { this.server?.end(); this.server = null; }};
const open = new Set();
let folderNumber = 0;

class Browser {
  static async fresh(label) {
    const dir = join(root, `${++folderNumber} ${label.replaceAll(':', ' ')}`), browser = new Browser();
    Object.assign(browser, {dir, data: join(dir, 'data'), config: join(dir, 'config'), log: join(dir, 'browser.log'), flags: join(flags, String(folderNumber))});
    await mkdir(join(dir, 'no other browsers'), {recursive: true});
    await mkdir(browser.flags, {recursive: true});
    await seed(browser.data);
    open.add(browser);
    return browser;
  }
  prefsFile(side) { return join(this.data, SIDES[side].folder, 'Preferences'); }
  flag(what) { return join(this.flags, what); }

  // `qa`: what --crescent-row-move-qa says, as {step: true, slow: ms, time: true}. Both Profiles get their window.
  async start(qa = {}) {
    const began = Date.now();
    const state = JSON.parse(await readFile(join(this.data, 'Local State'), 'utf8'));
    (state.profile ??= {}).last_active_profiles = [SIDES.B.folder, SIDES.A.folder];
    state.profile.last_used = SIDES.A.folder;
    await writeFile(join(this.data, 'Local State'), JSON.stringify(state));
    await rm(join(this.data, 'DevToolsActivePort'), {force: true});
    const parts = Object.entries(qa).map(([what, value]) => what === 'slow' ? `slow:${value}` : `${what}:${this.flag(what)}`);
    for (const what of Object.keys(qa)) await rm(this.flag(what), {force: true});
    this.holding = Object.keys(qa).some(what => what in TABLE);
    this.child = spawn(binary, oneFeatureList(['--user-data-dir=' + this.data, '--use-mock-keychain', '--headless=new', '--disable-gpu', '--window-size=1200,900', '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
      '--crescent-safe-browsing-proxy=off', '--disable-features=SystemNotifications', ...WINDOWS_OFFLINE, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--enable-logging=stderr',
      '--crescent-config-dir=' + this.config, '--crescent-import-source-root=' + join(this.dir, 'no other browsers'), ...(parts.length ? ['--crescent-row-move-qa=' + parts.join(',')] : [])]),
      {stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true, env: {...process.env, CRESCENT_CONFIG_DIR: this.config}});
    const log = createWriteStream(this.log, {flags: 'a'});
    this.child.stdout.pipe(log, {end: false});
    this.child.stderr.pipe(log, {end: false});
    this.exited = new Promise(done => { this.child.once('exit', done); this.child.once('error', done); });
    this.cdp = await until(async () => {
      assert.ok(this.child.exitCode === null, 'the browser ended as it started: ' + this.log);
      const [port, path] = (await readFile(join(this.data, 'DevToolsActivePort'), 'utf8').catch(() => '')).trim().split('\n');
      return path && connectCDP(`ws://127.0.0.1:${port}${path}`).catch(() => null);
    }, 'no debugger: ' + this.log, 60000);
    this.sessions = new Map();
    this.windowIds = {};
    await until(async () => (await this.windowOf('A')) && (await this.windowOf('B')), async () => 'the two Profiles have no window each: ' + JSON.stringify(await this.windows()), 60000, 500);
    await this.settled();
    this.slow('start', began, 30000);
  }
  slow(what, began, ms) { if (Date.now() - began > ms) say(`     (the ${what} of ${this.dir.slice(root.length + 1)} took ${Math.round((Date.now() - began) / 1000)} s)`); }
  async quit() {
    if (!this.child) return;
    const child = this.child, began = Date.now();
    this.cdp.send('Browser.close').catch(() => {});
    const gone = await Promise.race([this.exited.then(() => true), pause(QUIT_MS, false, {ref: false})]);
    this.slow('quit', began, 10000);
    this.cdp.close();
    const left = gone ? await leftOver(this.data) : [];
    await killTree(child, this.data);
    this.child = undefined;
    assert.ok(gone && !left.length, gone ? `${left.length} processes were left after a quit` : `the browser did not quit in ${QUIT_MS / 1000} s`);
  }
  // As a crash does: TerminateProcess, and nothing is saved on the way out. Returns when none of its processes is left, so that its files are free.
  async kill() {
    if (!this.child) return;
    const child = this.child;
    this.cdp.close();
    this.child = undefined;
    assert.ok(await killTree(child, this.data), 'processes of the killed browser are still there');
  }
  async end() { await this.kill().catch(() => {}); open.delete(this); }

  // ---- what is there ----
  async windows() { return uia.ask({do: 'windows', pid: this.child.pid}); }
  async elements(window) { return uia.ask({do: 'elements', window, query: ''}).catch(() => []); }  // (a window that has just gone)
  // The window of a Profile: the one whose sidebar has one of the pages that never leave it.
  async windowOf(side) {
    const own = side === 'A' ? ['a-stays', 'gamma-stays'] : ['b-stays', 'delta-stays'];
    const all = await this.windows();
    if (all.some(w => w.id === this.windowIds[side])) return this.windowIds[side];
    for (const window of all) {
      if ((await this.elements(window.id)).some(e => own.some(page => isRow(e, page)))) return this.windowIds[side] = window.id;
    }
    return null;
  }
  async pages() { return (await this.cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page'); }
  async contexts() {
    const pages = await this.pages();
    const of = own => pages.find(t => own.includes(nameOf(t.url)))?.browserContextId;
    return {A: of(['a-stays', 'gamma-stays']), B: of(['b-stays', 'delta-stays'])};
  }
  // Each Profile as the browser has it: the pages of its tabs (every Space), and the rows its sidebar shows (the Space in front).
  async look() {
    const contexts = await this.contexts(), pages = await this.pages(), out = {};
    for (const side of ['A', 'B']) {
      assert.ok(contexts[side], 'no tab of Profile ' + side);
      const tabs = pages.filter(t => t.browserContextId === contexts[side]).map(t => nameOf(t.url)).filter(Boolean).sort();
      const window = await this.windowOf(side);
      const elements = window ? await this.elements(window) : [];
      const rows = elements.flatMap(e => EVERY.concat(Object.values(FOLDERS)).filter(name => isRow(e, name))).sort();
      (this.seen ??= {})[side] = elements.filter(e => e.label).map(e => `${e.role}:${e.label}`).join(' | ');  // (for the log of a failure)
      out[side] = {tabs, rows};
    }
    return out;
  }
  // The same twice in a row, a second apart: the pages of a start are made one after another.
  async settled(ms = 30000) {
    let last = '';
    return until(async () => {
      const now = await this.look().catch(error => ({error: error.message}));
      const text = JSON.stringify(now), same = text === last && !now.error;
      last = text;
      return same && now;
    }, () => 'the two Profiles did not stop changing: ' + last, ms, 1000);
  }

  // ---- what a person does ----
  async target(side, page) {
    const context = (await this.contexts())[side];
    const found = (await this.pages()).find(t => t.browserContextId === context && nameOf(t.url) === page);
    assert.ok(found, `${page} has no tab in Profile ${side}`);
    return found;
  }
  async session(target) {
    if (!this.sessions.has(target.targetId)) this.sessions.set(target.targetId, (await this.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId);
    return this.sessions.get(target.targetId);
  }
  async evaluate(target, expression) {
    const answer = await this.cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true}, await this.session(target));
    return answer.result?.value;
  }
  // The page in front in its window, loaded.
  async show(side, page) {
    const target = await this.target(side, page);
    await this.cdp.send('Target.activateTarget', {targetId: target.targetId});
    await until(async () => await this.evaluate(target, 'document.title + " " + document.readyState').catch(() => '') === page + ' complete', page + ' did not load');
    return target;
  }
  // The Today tabs of Alpha, as a link opens them.
  async openToday() {
    for (const name of TODAY) {
      const from = await this.show('A', 'a-stays');
      await this.evaluate(from, `window.open(${JSON.stringify(origin + name)}, '_blank', 'noopener'), true`);
      await until(async () => (await this.pages()).some(t => nameOf(t.url) === name), name + ' did not open');
      await this.show('A', name);
    }
    await this.show('A', 'a-stays');
    await pause(1500);  // (the session is written half a second after a change)
  }
  async invoke(name, role, windows, ms = 8000) {
    let refused = '';
    return until(async () => {
      for (const window of windows ?? (await this.windows()).map(w => w.id))
        if (await uia.ask({do: 'invoke', window, name, role}).then(() => true, error => { refused = error.message; return false; })) return window;
      return null;
    }, () => `“${name}” could not be pressed: ${refused}`, ms);
  }
  async menuItems() {
    const own = Object.values(this.windowIds), out = [];
    for (const w of await this.windows()) if (!own.includes(w.id)) out.push(...(await this.elements(w.id)).filter(e => e.role === 'MenuItem').map(e => ({window: w.id, label: e.label})));
    return out;
  }
  // Move To, from the menu of the row of `page` in Profile A: the Space of the other Profile, and the place in it. Returns when the menu has gone: the move has begun.
  async moveTo(page, {space = 'Beta', place = 'Pin at Top Level'} = {}) {
    const window = await this.windowOf('A');
    const item = async (test, what) => until(async () => (await this.menuItems()).find(i => test(i.label)), async () => `the menu has no ${what}: ${(await this.menuItems()).map(i => i.label).join(', ')}`, 8000);
    for (let tries = 1; ; tries++) {
      // A window follows a moved page to the other Profile's window, which is then the one in use. A person clicks into this one again; a posted message does not make it the one in use.
      if (tries > 1) {
        const stays = (await this.elements(window)).some(e => isRow(e, 'gamma-stays')) ? 'gamma-stays' : 'a-stays';
        await this.cdp.send('Target.activateTarget', {targetId: (await this.target('A', stays)).targetId});
        await pause(700);
      }
      await uia.ask({do: 'focus', window, name: page, role: 'TabItem'}).catch(() => {});
      await uia.ask({do: 'rightclick', window, name: page, role: 'TabItem'});
      if (await until(async () => (await this.menuItems()).length, 'no menu', 5000).catch(() => false)) break;
      if (tries === 3) {
        const shown = [];
        for (const w of await this.windows()) shown.push(`[${w.title}] ` + (await this.elements(w.id)).map(e => e.label).filter(Boolean).join(' | ').slice(0, 500));
        throw Error(`three right-clicks on ${page} opened no menu; the windows: ${shown.join(' // ')}`);
      }
      say(`     (no menu after a right-click on ${page}: its window is made the one in use, and once more)`);
    }
    let found = await item(label => label.startsWith('Move To'), 'Move To');
    await uia.ask({do: 'open', window: found.window, name: found.label, role: 'MenuItem'});  // (a submenu is opened, not invoked)
    found = await item(label => label.startsWith(space + '  '), 'Space ' + space);
    await uia.ask({do: 'open', window: found.window, name: found.label, role: 'MenuItem'});
    found = await item(label => label.includes(place), place);
    await uia.ask({do: 'invoke', window: found.window, name: found.label, role: 'MenuItem'});
    // (A browser that will stand at a step answers nothing while it stands: a look for the menu would wait until the hold is over, and the kill would come too late.)
    if (!this.holding) await until(async () => !(await this.menuItems().catch(() => [])).length, 'the menu did not close', 8000).catch(() => {});
  }
  // The windows that say `words`: a question or a note. Its window, and all it says.
  async said(words) {
    const own = Object.values(this.windowIds), all = await this.windows();
    for (const w of [...all.filter(w => !own.includes(w.id)), ...all.filter(w => own.includes(w.id))]) {
      const labels = (await this.elements(w.id)).map(e => e.label ?? '');
      if (labels.some(label => label.includes(words))) return {window: w.id, text: [...new Set(labels)].join(' | ')};
    }
    return null;
  }
  // A button of a question or a note, and it goes. (One just shown takes no press for half a second, so that none is made unawares.)
  async answer(words, button) {
    const shown = await until(() => this.said(words), `nothing says “${words}”`, 10000);
    await pause(900);
    await this.invoke(button, 'Button', [shown.window]);
    await until(async () => !(await this.said(words)), `“${words}” did not go`, 10000);
  }
  // Keys, as the debugger presses them.
  async type(side, page, text) {
    const target = await this.show(side, page), session = await this.session(target);
    await this.evaluate(target, "document.getElementById('t').focus()");
    for (const char of text) {
      const code = char === ' ' ? 32 : char.toUpperCase().charCodeAt(0);
      await this.cdp.send('Input.dispatchKeyEvent', {type: 'rawKeyDown', windowsVirtualKeyCode: code, key: char}, session);
      await this.cdp.send('Input.dispatchKeyEvent', {type: 'char', text: char, key: char}, session);
      await this.cdp.send('Input.dispatchKeyEvent', {type: 'keyUp', windowsVirtualKeyCode: code, key: char}, session);
    }
    await until(async () => (await this.typed(side, page)).endsWith(text), 'the text was not typed');
  }
  async typed(side, page) { return this.evaluate(await this.target(side, page), "document.getElementById('t')?.value ?? ''"); }

  // ---- the move under way ----
  async held(step) { await until(() => existsSync(this.flag(step)), `the move never stood at “${step}”`, 30000, 50); }
  async stepped(step, count = 1) {
    await until(async () => (await readFile(this.flag('time'), 'utf8').catch(() => '')).split('\n').filter(l => l.startsWith(step + ' ')).length >= count, `the move never came to “${step}”`, 30000, 50);
  }

  // ---- the files, while the browser is not running ----
  async disk() {
    const out = {};
    for (const side of ['A', 'B']) {
      const prefs = JSON.parse(await readFile(this.prefsFile(side), 'utf8')).crescent ?? {};
      const folders = new Map((prefs.sidebar_folders?.folders ?? []).map(f => [f.id, f.name]));
      const pins = (prefs.kept_pins ?? []).map(p => ({name: nameOf(p.url), folder: p.folder ? folders.get(p.folder) ?? 'a folder that is not there' : '', space: SIDES[side].spaces.find(s => s.id === p.space)?.name ?? p.space}));
      out[side] = {pins, folders: [...folders.values()].sort()};
    }
    return out;
  }
}

// A row of a sidebar is called after its page, with what else is said of it after a comma or a dash ("pin-one - Pinned"); a pin in a folder is "Open pin: soup", a folder "Folder: Recipes". (A Today tab that came back
// after a kill and is not loaded yet, or a page still loading after a start, may be called by its address.)
function isRow(element, name) {
  const label = element.label ?? '';
  if (Object.values(FOLDERS).includes(name)) return label === 'Folder: ' + name;
  if (element.role !== 'TabItem') return false;
  const address = origin.slice('http://'.length) + name;
  return [name, address, 'Open pin: ' + name, 'Open pin: ' + address].some(start => label === start || label.startsWith(start + ',') || label.startsWith(start + ' - ') || label.startsWith(start + ' ('));
}

// ---- what must hold ----
// Where `page` is: 'A', 'B', 'AB' or '' (lost).
const where = (seen, page) => ['A', 'B'].filter(side => seen[side].tabs.includes(page)).join('');
// The Space a window has in front, told by the pin that never leaves it.
function front(seen, side) {
  const [first, second] = side === 'A' ? ['a-stays', 'gamma-stays'] : ['b-stays', 'delta-stays'];
  assert.ok(seen[side].rows.includes(first) !== seen[side].rows.includes(second), `which Space Profile ${side} shows cannot be told: ${seen[side].rows}`);
  return SIDES[side].spaces[seen[side].rows.includes(first) ? 0 : 1].name;
}
// The Space a page is to be found in: where it was seeded, or (a Today tab, a moved page) the first Space, or Delta.
function spaceOf(side, page, delta) {
  const seeded = SIDES[side].pins.find(p => p.title === page);
  if (seeded) return SIDES[side].spaces.find(s => s.id === seeded.space).name;
  return side === 'A' ? 'Alpha' : delta.includes(page) ? 'Delta' : 'Beta';
}
// Every page there is: once in a Profile at most, never in neither; the ones of the move (`moving`: page -> where it may be) there, the others at home. `pages`: the ones that exist in this case.
// `delta`: the pages that go to Delta, which is not the Space in front.
function holds(seen, {moving = {}, pages, delta = []}, when) {
  const all = `${when}: ${JSON.stringify(seen)}`;
  for (const side of ['A', 'B']) {
    for (const [what, list] of [['tabs', seen[side].tabs], ['rows', seen[side].rows]]) {
      const twice = list.filter((page, i) => list.indexOf(page) !== i);
      assert.ok(!twice.length, `TWICE in Profile ${side} (${what}): ${twice} — ${all}`);
    }
    if (front(seen, side) === SIDES[side].spaces[0].name) assert.ok(seen[side].rows.includes(FOLDERS[side]), `the folder ${FOLDERS[side]} is gone from Profile ${side} — ${all}`);
  }
  for (const page of pages) {
    const is = where(seen, page);
    assert.ok(is, `LOST: ${page} is in neither Profile — ${all}`);
    if (moving[page]) assert.ok(moving[page].includes(is), `${page} is in ${is}, not in ${moving[page].join(' or ')} — ${all}`);
    else assert.equal(is, home(page), `${page}, which did not move, is in ${is} — ${all}`);
    // The sidebar of the Space in front has a row for each of its tabs.
    for (const side of is) if (spaceOf(side, page, delta) === front(seen, side)) assert.ok(seen[side].rows.includes(page), `${page} has no row in the sidebar of Profile ${side} — ${all}`);
  }
}
// The files after a quit say the same as the browser: a pin is in the list of the Profile that shows it, in its folder and Space, and in no other.
function filesAgree(disk, seen, {moving = {}, pages, asPin = false, into = '', delta = []}, when) {
  const all = `${when}: ${JSON.stringify(disk)} / ${JSON.stringify(seen)}`;
  for (const side of ['A', 'B']) assert.deepEqual(disk[side].folders, [FOLDERS[side]], `the folders of Profile ${side} — ${all}`);
  for (const page of pages) for (const side of ['A', 'B']) {
    const records = disk[side].pins.filter(p => p.name === page);
    const pinned = seen[side].tabs.includes(page) && (!TODAY.includes(page) || (asPin && side === 'B' && !!moving[page]));
    assert.equal(records.length, pinned ? 1 : 0, `the file of Profile ${side} has ${records.length} of ${page} — ${all}`);
    if (!records.length) continue;
    const arrived = side === 'B' && !!moving[page];
    assert.equal(records[0].folder, arrived ? into : seededFolder(page), `the folder of ${page} in Profile ${side} — ${all}`);
    if (arrived) assert.equal(records[0].space, delta.includes(page) ? 'Delta' : 'Beta', `the Space of ${page} in Profile ${side} — ${all}`);
  }
}

// ---- the moves ----
// What Move To offers to another Profile. (A pin's menu has no Today of another Profile: MoveTabsAcross refuses it.)
const KINDS = {
  'pin': {page: 'pin-one', asPin: true, to: {}},
  'into-folder': {page: 'pin-one', asPin: true, into: 'Inbox', to: {place: 'Inbox'}},
  'folder-pin': {page: 'soup', asPin: true, to: {}},
  'today': {page: 'today-one', today: true, to: {place: 'Keep in Today'}},
  'today-to-pin': {page: 'today-one', today: true, asPin: true, to: {}},
  // the page in front of its window, which the window then follows
  'front-pin': {page: 'pin-one', front: true, asPin: true, to: {}},
  'front-today': {page: 'today-one', front: true, today: true, to: {place: 'Keep in Today'}},
};
const go = (b, kind) => b.moveTo(KINDS[kind].page, KINDS[kind].to);
const pagesOf = kind => KINDS[kind].today ? EVERY : SEEDED;
// What `holds` and `filesAgree` need of a move of one kind: where its page may be.
const after = (kind, allowed = ['B'], more = {}) => ({moving: {[KINDS[kind].page]: allowed}, pages: pagesOf(kind), asPin: KINDS[kind].asPin, into: KINDS[kind].into, ...more});

async function ready(label, kind, qa = {}) {
  const b = await Browser.fresh(label);
  await b.start(qa);
  const today = !kind || KINDS[kind].today;
  if (today) await b.openToday();
  holds(await b.settled(), {pages: today ? EVERY : SEEDED}, 'before the move');
  return b;
}
// The browser comes to have the moving page where `allowed` says, and stops changing.
async function arrived(b, page, allowed = ['B'], ms = 40000) {
  let last = '';
  await until(async () => {
    const seen = await b.look().catch(() => null);
    if (!seen) return false;
    last = JSON.stringify(seen);
    return allowed.includes(where(seen, page));
  }, () => `${page} is not in ${allowed}: ${last}`, ms, 500);
  await pause(1500);
  return b.settled();
}
// Quit, started again: the same, in the browser and then in the files.
async function againAndFiles(b, must, when = 'after a quit and a start') {
  await b.quit();
  await b.start();
  const seen = await b.settled();
  holds(seen, must, when);
  await b.quit();
  filesAgree(await b.disk(), seen, must, when);
  return seen;
}

async function moved(label, kind) {
  const b = await ready(label, kind);
  if (KINDS[kind].front) await b.show('A', KINDS[kind].page);
  await go(b, kind);
  holds(await arrived(b, KINDS[kind].page), after(kind), 'after the move');
  assert.ok(!(await b.said('Nothing was moved')) && !(await b.said('perhaps not all of it')), 'a note says that something went wrong');
  await againAndFiles(b, after(kind));
}

// Section 12's table: where the page may be after a kill that found the move at that step.
const TABLE = {made: ['A'], counted: ['AB'], closed: ['AB', 'B'], saved: ['B']};
async function killed(label, kind, step) {
  const b = await ready(label, kind, {[step]: true}), page = KINDS[kind].page;
  await go(b, kind);
  await b.held(step);
  await pause(200);
  // The browser stands for a minute at most and then goes on: a kill later than that would be a kill of a finished move.
  const stood = Date.now() - (await stat(b.flag(step))).mtimeMs;
  assert.ok(stood < 20000, `the kill came ${Math.round(stood / 1000)} s after the move stood at “${step}”: too late to say anything of that step`);
  await b.kill();
  await b.start();
  const first = await b.settled(60000);
  holds(first, after(kind, TABLE[step]), 'the first start after the kill');
  await pause(3000);
  const second = await againAndFiles(b, after(kind, TABLE[step]), 'the second start after the kill');
  return `in ${where(first, page)}, then ${where(second, page)}`;
}

async function typedThenAsked(label, kind, button) {
  const b = await ready(label, kind), page = KINDS[kind].page, pages = pagesOf(kind);
  await b.type('A', page, 'my own words');
  await b.show('A', 'a-stays');
  await go(b, kind);
  const question = await until(() => b.said('isn\'t sent or saved'), 'nothing was asked about the typed text', 10000);
  assert.ok(question.text.includes(`Move “${page}” to Workside?`), 'the question: ' + question.text);
  await pause(3000);
  holds(await b.look(), {pages}, 'while the question is open');
  await b.answer('isn\'t sent or saved', button);
  if (button === 'Cancel') {
    await pause(4000);
    holds(await b.settled(), {pages}, 'after Cancel');
    assert.equal(await b.typed('A', page), 'my own words', 'the text is gone after Cancel');
    assert.ok(!(await b.said('Nothing was moved')), 'a note after Cancel');
    await b.quit();
  } else {
    holds(await arrived(b, page), after(kind), 'after Move');
    await b.show('B', page);
    assert.equal(await b.typed('B', page), '', 'the page in the other Profile has the text');
    await againAndFiles(b, after(kind));
  }
}

async function typedMeanwhile(label, kind) {
  const b = await ready(label, kind, {slow: 9000, time: true}), page = KINDS[kind].page, pages = pagesOf(kind);
  await b.show('A', page);
  await b.show('A', 'a-stays');
  await go(b, kind);
  await b.stepped('counted');
  await b.type('A', page, 'typed meanwhile');
  const note = await until(() => b.said('Nothing was moved'), 'nothing was said', 30000);
  assert.ok(note.text.includes('changed while it was moved'), 'the note: ' + note.text);
  await pause(2000);
  holds(await b.settled(), {pages}, 'after the take-back');
  assert.equal(await b.typed('A', page), 'typed meanwhile', 'the text typed during the move is gone');
  await againAndFiles(b, after(kind, ['A']));
}

// B's or A's Preferences cannot be written while a pin moves. `how`: held by another program with no sharing ('held'), held so that it can be read only ('held-read'), or read-only ('readonly').
async function unwritable(label, side, how, {kill = false} = {}) {
  const b = await ready(label, 'pin'), file = b.prefsFile(side), page = KINDS.pin.page;
  let release;
  if (how === 'readonly') { await chmod(file, 0o444); release = () => chmod(file, 0o666); }
  else release = await holdFile(file, how === 'held' ? 'None' : 'Read');
  try {
    const bytes = how === 'held' ? null : await readFile(file);  // (held with no sharing, it cannot be read either)
    await go(b, 'pin');
    const words = side === 'B' ? 'Nothing was moved' : 'perhaps not all of it was saved';
    const note = await until(() => b.said(words), 'the person was not told “' + words + '”', 60000);
    await pause(3000);
    const seen = await b.settled(60000), is = where(seen, page);
    if (side === 'B') {
      holds(seen, after('pin', ['A', 'AB']), 'with the other Profile not writable');
      assert.ok(is === 'A' || note.text.includes('A copy may have stayed'), 'a copy stayed in the other Profile and the note does not say so: ' + note.text);
    } else {
      // The other Profile has it on its disk already: the move counts, and it is said that the old Profile was not saved.
      holds(seen, after('pin'), 'with the old Profile not writable');
    }
    if (bytes) assert.ok(bytes.equals(await readFile(file)), 'the file was written although it could not be');
    if (kill) {
      await b.kill();
      await release();
      await b.start();
      const now = await b.settled(60000), allowed = side === 'B' ? ['A', 'AB'] : ['B', 'AB'];
      holds(now, after('pin', allowed), 'the start after a kill with the file held');
      await againAndFiles(b, after('pin', allowed));
      return `${note.text} | after a kill: ${where(now, page)}`;
    }
    await release();
    await b.answer(words, 'OK');
    if (side === 'B') {
      // Once the file is free a new move works. (With a copy that stayed, the person has both: that one is theirs to close, and no second move is made.)
      if (is === 'A') {
        await go(b, 'pin');
        holds(await arrived(b, page), after('pin'), 'after the new move');
        assert.ok(!(await b.said('Nothing was moved')), 'the new move was taken back too');
      }
      await againAndFiles(b, after('pin', is === 'A' ? ['B'] : ['AB']));
      return `${note.text} | then: ${is === 'A' ? 'moved' : 'both kept'}`;
    }
    // A new move of another page works. After a start nothing is lost: the old Profile may bring the first one back.
    await b.moveTo('soup');
    holds(await arrived(b, 'soup'), {moving: {[page]: ['B'], soup: ['B']}, pages: SEEDED}, 'after a new move');
    await b.quit();
    await b.start();
    const now = await b.settled(60000), must = {moving: {[page]: ['B', 'AB'], soup: ['B']}, pages: SEEDED};
    holds(now, must, 'after a quit and a start');
    await againAndFiles(b, must, 'after two starts');
    return `${note.text} | after the start: ${where(now, page)}`;
  } finally {
    await release().catch(() => {});
  }
}

// A second move while the first is under way: from the same Space it is refused and nothing of it is begun; from another Space into another Space both go.
async function twoMoves(label, sameSpace) {
  const b = await ready(label, undefined, {slow: 15000, time: true});
  await b.moveTo('pin-one');
  await b.stepped('counted');
  const second = sameSpace ? 'today-one' : 'gamma-pin';
  if (sameSpace) {
    await b.moveTo('today-one', {place: 'Keep in Today'});
    const note = await until(() => b.said('Nothing was moved'), 'the second move was not answered', 15000);
    assert.ok(note.text.includes('already part of a move'), 'the note: ' + note.text);
    await b.answer('Nothing was moved', 'OK');
    holds(await arrived(b, 'pin-one'), {moving: {'pin-one': ['B']}, pages: EVERY}, 'after the first move');
    await b.moveTo('today-one', {place: 'Keep in Today'});
  } else {
    await b.invoke('Switch to Gamma', 'Button', [await b.windowOf('A')]);
    await until(async () => (await b.look()).A.rows.includes('gamma-pin'), 'Gamma did not come to the front');
    await b.moveTo('gamma-pin', {space: 'Delta'});
    await b.stepped('counted', 2);
    await until(async () => { const seen = await b.look(); return where(seen, 'pin-one') === 'B' && where(seen, 'gamma-pin') === 'B'; }, 'the two moves did not end', 60000, 500);
    assert.ok(!(await b.said('Nothing was moved')), 'one of the two was refused or taken back');
    await b.invoke('Switch to Alpha', 'Button', [await b.windowOf('A')]);
  }
  await arrived(b, second);
  const must = {moving: {'pin-one': ['B'], [second]: ['B']}, pages: EVERY, delta: sameSpace ? [] : ['gamma-pin']};
  holds(await b.settled(), must, 'after both');
  await againAndFiles(b, must);
}

// The check of the check: the files are damaged while the browser is not running, and the same look that the cases make must fail.
async function control(label, damage, expected) {
  const b = await ready(label, 'pin');
  await go(b, 'pin');
  await arrived(b, 'pin-one');
  await b.quit();
  await damage(b);
  let failed = '';
  try { await b.start(); holds(await b.settled(), after('pin'), 'after the damage'); } catch (error) { failed = error.message; }
  await b.quit().catch(() => {});
  assert.ok(failed.includes(expected), `the check did not fail as it should (${expected}): ${failed || 'it passed'}`);
}
const editPrefs = async (b, side, edit) => { const value = JSON.parse(await readFile(b.prefsFile(side), 'utf8')); edit(value.crescent); await writeFile(b.prefsFile(side), JSON.stringify(value)); };

const cases = {
  ...Object.fromEntries(Object.keys(KINDS).map(kind => [`move:${kind}`, label => moved(label, kind)])),
  ...Object.fromEntries(['pin', 'today', 'folder-pin', 'into-folder'].flatMap(kind => Object.keys(TABLE).map(step => [`kill:${kind}:${step}`, label => killed(label, kind, step)]))),
  ...Object.fromEntries(['pin', 'today'].flatMap(kind => ['Cancel', 'Move'].map(button => [`typed:${kind}:${button.toLowerCase()}`, label => typedThenAsked(label, kind, button)]))),
  'typed:pin:meanwhile': label => typedMeanwhile(label, 'pin'),
  'typed:today:meanwhile': label => typedMeanwhile(label, 'today'),
  ...Object.fromEntries(['B', 'A'].flatMap(side => ['held', 'held-read', 'readonly'].map(how => [`unwritable:${side}:${how}`, label => unwritable(label, side, how)]))),
  'unwritable:B:held:kill': label => unwritable(label, 'B', 'held', {kill: true}),
  'unwritable:A:held:kill': label => unwritable(label, 'A', 'held', {kill: true}),
  'two:same-space': label => twoMoves(label, true),
  'two:two-spaces': label => twoMoves(label, false),
  'control:lost': label => control(label, async b => {
    await editPrefs(b, 'B', crescent => { crescent.kept_pins = crescent.kept_pins.filter(p => nameOf(p.url) !== 'pin-one'); });
    for (const folder of ['Sessions', 'Sessions_Encrypted']) await rm(join(b.data, SIDES.B.folder, folder), {recursive: true, force: true});
  }, 'LOST: pin-one'),
  'control:twice': label => control(label, b => editPrefs(b, 'B', crescent => { const one = crescent.kept_pins.find(p => nameOf(p.url) === 'pin-one'); crescent.kept_pins.push({...one, id: uuid(77)}); }), 'TWICE in Profile B'),
};
const chosen = Object.keys(cases).filter(name => !wanted || wanted.some(w => name === w || name.startsWith(w + ':')));
for (const w of wanted ?? []) assert.ok(chosen.some(name => name === w || name.startsWith(w + ':')), `no case "${w}": ${Object.keys(cases).join(', ')}`);

console.log('Run folder: ' + run);
const close = async () => { for (const b of [...open]) await b.end(); uia.end(); server.close(); server.closeAllConnections(); };
for (const signal of ['SIGINT', 'SIGTERM', 'SIGBREAK']) process.on(signal, () => close().finally(() => process.exit(130)));
try {
  for (const name of chosen) {
    say('---- ' + name);
    try {
      const more = await cases[name](name);
      results.push({name, ok: true});
      say(`OK   ${name}${more ? ' (' + more + ')' : ''}`);
    } catch (error) {
      results.push({name, ok: false});
      say(`FAIL ${name}: ${String(error.message ?? error).slice(0, 2500)}`);
      for (const b of open) if (b.seen) say(`     ${b.dir}\n       window of A: ${b.seen.A}\n       window of B: ${b.seen.B}`);
    } finally {
      for (const b of [...open]) { const began = Date.now(); await b.end(); b.slow('end', began, 10000); }
    }
  }
} finally {
  await close();
  console.log(`\n${results.filter(r => r.ok).length} of ${chosen.length} cases passed; data in ${run}`);
  process.exitCode = results.length === chosen.length && results.every(r => r.ok) ? 0 : 1;
}
