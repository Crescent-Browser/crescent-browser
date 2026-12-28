// Copyright 2026 Crescent Authors. MIT License.
// Windows only. A whole Space moved to another Profile from its menu (Set Profile) on one computer: one real browser, two Profiles, synthetic loopback pages, a throwaway data folder whose path has a space and
// letters outside ASCII. The Space that moves (Alpha, of Homeside) has a pin, a folder with two pins and two Today pages. The browser is headless, so no window is shown; its menus and questions are driven
// through UI Automation (windows-uia-server.ps1): nothing moves the pointer, presses a real key or takes the focus.
//   move:*        the move, looked at, then again after a quit and a start
//   kill:*        the browser ended (TerminateProcess) while the move stands at each of its steps, then started twice: before the final mark the Space is in the old Profile only, after it in the new one only
//   typed:*       a page of the Space with text typed into it asks first
//   meanwhile:*   text typed while the move is under way takes it back
//   copy:*        a copy used in the other Profile while the move is under way, which is then taken back (the session write is failed): the used page stays there, the others do not
//   new:*         the move into a Profile made for it
//   fail:*, unwritable:*  a move whose session write fails, or whose Profile's Preferences another program holds: nothing is lost (what the person is told is written in the log, and only "the move is not saved yet"
//                 is required)
//   control:*     the check of the check: the Space damaged or doubled on the disk behind the browser's back must make it fail
// What is compared: the synthetic pages among the tabs of each Profile (the debugger); the Spaces the footer of a window names, each with its Profile; after switching to every Space in turn, the rows its
// sidebar shows (UI Automation); and, after a quit, the Spaces, folders and pins of each Profile's Preferences and the list of moves in Local State. All of it is compared whole: a page or a Space that is
// missing, in two places or in another Space fails.
// Not covered: a Space moved by a drag on the Spaces page or by deleting its Profile; sync; a shown window and real input.
// A build that is not official: `--crescent-row-move-qa` is compiled into no other. TEMP is where the run's folder is made (it must be a path of ASCII letters: the switch's file names are read as ASCII).
// Usage: node tools/windows-space-move-qa.mjs <chrome.exe> [case,case]     The run's folder is left, to look at. (`case` may be given up to any colon: "kill" runs every kill case.)
import assert from 'node:assert/strict';
import {chmod, mkdir, mkdtemp, readFile, readdir, rm, stat, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {findTestBrowser} from './chromium-test-process.mjs';
import {holdFile} from './windows-qa-processes.mjs';
import {isPageRow, pageServer, say, TestBrowser, uia, until} from './windows-two-profiles.mjs';

if (process.platform !== 'win32' || !process.argv[2]) throw Error('Usage (Windows): node tools/windows-space-move-qa.mjs <chrome.exe> [case,case]');
const binary = await findTestBrowser(process.argv[2]);
const wanted = process.argv[3]?.split(',').filter(Boolean);
const run = await mkdtemp(join(tmpdir(), 'crescent-space-move-'));
assert.ok(/^[\x20-\x7e]+$/.test(run) && !run.includes(','), 'TEMP must be a plain ASCII path: ' + run);
const root = join(run, 'Zoë’s Spaces ☂ ünï'), flags = join(run, 'flags');
const results = [];
const pages = await pageServer();
const {origin, nameOf} = pages;

// ---- the two Profiles (and the one a case may make) ----
const uuid = n => `00000000-0000-4000-8000-0000000000${String(n).padStart(2, '0')}`;
const pin = (n, name, space, more = {}) => ({id: uuid(n), url: origin + name, title: name, space, ...more});
const RECIPES = uuid(9), INBOX = uuid(8);
const SIDES = {
  A: {folder: 'Default', name: 'Homeside', spaces: [{id: uuid(1), name: 'Alpha'}, {id: uuid(2), name: 'Gamma'}],
    folders: [{id: RECIPES, name: 'Recipes', space_id: uuid(1), parent_id: '', collapsed: false}],
    pins: [pin(12, 'pin-one', uuid(1)), pin(13, 'soup', uuid(1), {folder: RECIPES}), pin(14, 'bread', uuid(1), {folder: RECIPES}), pin(15, 'a-stays', uuid(2)), pin(16, 'gamma-pin', uuid(2))]},
  B: {folder: 'Profile 1', name: 'Workside', spaces: [{id: uuid(3), name: 'Beta'}, {id: uuid(4), name: 'Delta'}],
    folders: [{id: INBOX, name: 'Inbox', space_id: uuid(3), parent_id: '', collapsed: false}],
    pins: [pin(21, 'b-stays', uuid(3)), pin(22, 'delta-stays', uuid(4))]},
};
const NEW = 'Fresh';  // the Profile a case makes; "N" below
const PROFILE = {A: SIDES.A.name, B: SIDES.B.name, N: NEW};
const TODAY = ['today-one', 'today-two'];  // open in Alpha
const PINS = ['pin-one', 'soup', 'bread'];
const MOVING = [...PINS, ...TODAY];
const STAYS = {A: ['a-stays', 'gamma-pin'], B: ['b-stays', 'delta-stays']};
const PAGES = [...MOVING, ...STAYS.A, ...STAYS.B, 'elsewhere'];
const FOLDERS = ['Recipes', 'Inbox'];
// The Spaces that never move, each with its rows.
const HOME = {A: {Gamma: ['a-stays', 'gamma-pin']}, B: {Beta: ['Folder: Inbox', 'b-stays'], Delta: ['delta-stays']}};
const ALPHA = ['Folder: Recipes', ...MOVING].sort();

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

// ---- one browser ----
const open = new Set();
let folderNumber = 0;

class Browser extends TestBrowser {
  static async fresh(label) {
    const dir = join(root, `${++folderNumber} ${label.replaceAll(':', ' ')}`), browser = new Browser();
    Object.assign(browser, {dir, name: dir.slice(root.length + 1), data: join(dir, 'data'), config: join(dir, 'config'), log: join(dir, 'browser.log'), flags: join(flags, String(folderNumber))});
    await mkdir(join(dir, 'no other browsers'), {recursive: true});
    await mkdir(browser.flags, {recursive: true});
    await seed(browser.data);
    open.add(browser);
    return browser;
  }
  async end() { await this.kill().catch(() => {}); open.delete(this); }
  async state() { return JSON.parse(await readFile(join(this.data, 'Local State'), 'utf8')); }
  async folderOf(side) {
    if (SIDES[side]) return SIDES[side].folder;
    return Object.entries((await this.state()).profile.info_cache).find(([, p]) => p.name === NEW)?.[0];
  }
  async prefsFile(side) { return join(this.data, await this.folderOf(side), 'Preferences'); }

  // Every Profile there is gets its window. `qa`: what --crescent-row-move-qa says.
  async start(qa = {}) {
    const began = Date.now();
    const state = await this.state();
    const made = await this.folderOf('N');
    (state.profile ??= {}).last_active_profiles = [SIDES.B.folder, ...(made ? [made] : []), SIDES.A.folder];
    state.profile.last_used = SIDES.A.folder;
    await writeFile(join(this.data, 'Local State'), JSON.stringify(state));
    this.holding = Object.keys(qa).some(what => what in KILL);
    await this.launch(binary, qa);
    this.sides = ['A', 'B', ...(made ? ['N'] : [])];
    await until(async () => { for (const side of this.sides) if (!await this.windowOf(side)) return false; return true; }, async () => 'not every Profile has a window: ' + JSON.stringify(await this.windows()), 60000, 500);
    this.slow('start', began, 30000);
  }

  // ---- what is there ----
  // The window of a Profile is told by its name, which ends the name of what it shows.
  async windowOf(side) {
    const all = await this.windows();
    if (all.some(w => w.id === this.windowIds[side])) return this.windowIds[side];
    for (const window of all) {
      if ((await this.elements(window.id)).some(e => e.role === 'Pane' && e.label.endsWith(' - Crescent - ' + PROFILE[side]))) return this.windowIds[side] = window.id;
    }
    return null;
  }
  // The browser context of each Profile: A's and B's by the pages that never move, the made Profile's by being neither.
  async contexts() {
    const all = await this.pages();
    const of = own => all.find(t => own.includes(nameOf(t.url)))?.browserContextId;
    const A = of(STAYS.A), B = of(STAYS.B);
    return {A, B, N: all.find(t => PAGES.includes(nameOf(t.url)) && t.browserContextId !== A && t.browserContextId !== B)?.browserContextId};
  }
  // The synthetic pages among the tabs of each Profile.
  async tabs() {
    const contexts = await this.contexts(), all = await this.pages(), out = {};
    for (const side of ['A', 'B', 'N']) if (contexts[side]) out[side] = all.filter(t => t.browserContextId === contexts[side]).map(t => nameOf(t.url)).filter(Boolean).sort();
    return out;
  }
  // The same twice in a row, a second apart.
  async still(look, ms = 40000) {
    let last = '';
    return until(async () => {
      const now = await look().catch(error => ({error: error.message}));
      const text = JSON.stringify(now), same = text === last && !now.error;
      last = text;
      return same && {now};
    }, () => 'it did not stop changing: ' + last, ms, 1000).then(x => x.now);
  }
  // The Spaces the footer of A's window names, as "Alpha — Homeside".
  async footer() {
    const window = await this.windowOf('A');
    return (await this.elements(window)).filter(e => e.role === 'Button' && e.label.startsWith('Switch to ')).map(e => {
      const space = e.label.slice('Switch to '.length).split(' — ')[0];
      const profile = Object.values(PROFILE).find(name => e.label.endsWith(' ' + name));
      return `${space} — ${profile ?? e.label}`;
    }).sort();
  }
  rowsOf(elements) {
    return elements.flatMap(e => [...FOLDERS.filter(f => e.label === 'Folder: ' + f).map(f => 'Folder: ' + f), ...PAGES.filter(page => isPageRow(e, page, origin))]).sort();
  }
  // The window of `side` shown in `space`, and the rows of its sidebar.
  async rowsIn(side, space) {
    const window = await this.windowOf(side);
    const button = (await this.elements(window)).find(e => e.role === 'Button' && e.label.startsWith(`Switch to ${space} — `) && e.label.endsWith(' ' + PROFILE[side]));
    assert.ok(button, `the footer of ${PROFILE[side]} has no Space ${space}`);
    await uia.ask({do: 'invoke', window, name: button.label, role: 'Button'});
    await until(async () => (await this.elements(window)).some(e => e.label === 'Space: ' + space), `${PROFILE[side]} did not come to show ${space}`, 15000);
    // A window that another Profile's has taken over from is hidden, and lays nothing out until it is shown again: rows of the Space it showed before stay in it. A page of the Space, activated, shows the window.
    const own = {Alpha: 'pin-one', Gamma: 'a-stays', Beta: 'b-stays', Delta: 'delta-stays'}[space];
    const context = (await this.contexts())[side], there = own && (await this.pages()).find(t => t.browserContextId === context && nameOf(t.url) === own);
    if (there) {
      await this.cdp.send('Target.activateTarget', {targetId: there.targetId});
      await pause(1000);
    }
    return this.still(async () => this.rowsOf(await this.elements(window)), 20000);
  }
  // Every Space of every Profile, shown in turn: {A: {Gamma: [rows]}, ...}. Each window is left at the last of its Spaces shown.
  async layout() {
    const out = {};
    for (const entry of await this.footer()) {
      const [space, profile] = entry.split(' — ');
      const side = Object.keys(PROFILE).find(key => PROFILE[key] === profile);
      assert.ok(side, 'a Space of no Profile of the check: ' + entry);
      (out[side] ??= {})[space] = await this.rowsIn(side, space);
    }
    return out;
  }
  async showSpace(side, space) { await this.rowsIn(side, space); }

  // ---- what a person does ----
  async target(side, page) {
    const context = (await this.contexts())[side];
    const found = (await this.pages()).find(t => t.browserContextId === context && nameOf(t.url) === page);
    assert.ok(found, `${page} has no tab in Profile ${PROFILE[side]}`);
    return found;
  }
  // The page in front in its window, loaded.
  async show(side, page) {
    const target = await this.target(side, page);
    await this.cdp.send('Target.activateTarget', {targetId: target.targetId});
    await this.loaded(target, page);
    return target;
  }
  async loaded(target, page) {
    await until(async () => await this.evaluate(target, 'document.title + " " + document.readyState').catch(() => '') === page + ' complete', page + ' did not load');
  }
  // The Today pages of Alpha, as a link opens them.
  async openToday() {
    for (const name of TODAY) {
      const from = await this.show('A', 'pin-one');
      await this.evaluate(from, `window.open(${JSON.stringify(origin + name)}, '_blank', 'noopener'), true`);
      await until(async () => (await this.pages()).some(t => nameOf(t.url) === name), name + ' did not open');
      await this.show('A', name);
    }
    await this.show('A', 'pin-one');
    await pause(1500);  // (the session is written half a second after a change)
  }
  // Set Profile in the menu of Alpha, in A's window: the Profile to move it to, or "New Profile…". A browser that will stand at a step is not asked anything more.
  async setProfile(choice) {
    const window = await this.windowOf('A');
    if (!(await this.elements(window)).some(e => e.label === 'Space options: Alpha')) await this.showSpace('A', 'Alpha');
    for (let tries = 1; ; tries++) {
      // (a window that another has taken over from is not the one in use; a person clicks into it again, a posted message does not)
      if (tries > 1) await this.show('A', 'pin-one');
      await this.invoke('Space options: Alpha', 'Button', [window]);
      if (await until(async () => (await this.menuItems()).some(i => i.label === 'Set Profile'), 'no menu', 5000).catch(() => false)) break;
      assert.ok(tries < 3, 'the menu of Alpha did not open');
      say('     (no menu of the Space: its window is made the one in use, and once more)');
    }
    let found = await this.item(label => label === 'Set Profile', 'Set Profile');
    await uia.ask({do: 'open', window: found.window, name: found.label, role: found.role});  // (a submenu is opened, not invoked)
    found = await this.item(label => label === choice, choice);
    await uia.ask({do: 'invoke', window: found.window, name: found.label, role: found.role});
    if (!this.holding) await until(async () => !(await this.menuItems().catch(() => [])).some(i => i.label === 'Set Profile'), 'the menu did not close', 8000).catch(() => {});
  }
  // New Profile…, its name typed, and Create Profile.
  async newProfile() {
    await this.setProfile('New Profile…');
    const dialog = await until(() => this.said('moves into the new Profile'), 'no dialog asks for the new Profile’s name', 10000);
    await pause(900);
    await uia.ask({do: 'value', window: dialog.window, name: 'Profile name', role: 'Edit', text: NEW});
    await this.invoke('Create Profile', 'Button', [dialog.window]);
  }

  // ---- the files, while the browser is not running ----
  async disk() {
    const state = await this.state(), out = {journal: state.crescent?.pending_space_moves ?? []};
    for (const [folder, info] of Object.entries(state.profile.info_cache)) {
      const side = Object.keys(PROFILE).find(key => PROFILE[key] === info.name);
      assert.ok(side, 'a Profile the check does not know: ' + info.name);
      const prefs = JSON.parse(await readFile(join(this.data, folder, 'Preferences'), 'utf8')).crescent ?? {};
      const spaces = new Map((prefs.workspace_registry?.spaces ?? []).map(s => [s.id, s.name]));
      const folders = new Map((prefs.sidebar_folders?.folders ?? []).map(f => [f.id, {name: f.name, space: spaces.get(f.space_id) ?? 'no such Space'}]));
      out[side] = {
        spaces: [...spaces.values()].sort(),
        folders: [...folders.values()].map(f => `${f.name} in ${f.space}`).sort(),
        pins: (prefs.kept_pins ?? []).map(p => `${nameOf(p.url)} in ${spaces.get(p.space) ?? 'no such Space'}${p.folder ? '/' + (folders.get(p.folder)?.name ?? 'no such folder') : ''}`).sort(),
      };
    }
    return out;
  }
}

// ---- what must hold ----
const sidesOf = owner => ['A', 'B', ...(owner === 'N' ? ['N'] : [])];
// The synthetic pages of each Profile's tabs when Alpha is in `owner`'s.
const tabsOf = owner => Object.fromEntries(sidesOf(owner).map(side => [side, [...(STAYS[side] ?? []), ...(side === owner ? MOVING : [])].sort()]));
const footerOf = owner => [...['Gamma — Homeside', 'Beta — Workside', 'Delta — Workside'], `Alpha — ${PROFILE[owner]}`].sort();
const layoutOf = owner => Object.fromEntries(sidesOf(owner).map(side => [side, {...HOME[side], ...(side === owner ? {Alpha: ALPHA} : {})}]));
// What a Profile made by the browser has besides the Space that moved into it (its own first Space, with nothing of ours) says nothing here.
function madeProfileOnly(owner, value) {
  if (owner !== 'N') return value;
  if (Array.isArray(value)) return value.filter(entry => !entry.endsWith(' — ' + NEW) || entry.startsWith('Alpha '));
  for (const [space, rows] of Object.entries(value.N ?? {})) if (space !== 'Alpha' && !rows.length) delete value.N[space];
  return value;
}

// The browser comes to have the pages where `owner` says; what it then has is compared whole.
async function check(b, owner, when, {ms = 45000, walk = true} = {}) {
  const expected = tabsOf(owner);
  await until(async () => JSON.stringify(await b.tabs().catch(() => null)) === JSON.stringify(expected), 'no', ms, 500).catch(() => {});
  await pause(2000);
  const tabs = await b.still(() => b.tabs());
  assert.deepEqual(tabs, expected, `${when}: the tabs of each Profile are ${JSON.stringify(tabs)}, not ${JSON.stringify(expected)}`);
  for (const side of sidesOf(owner)) assert.ok(await b.windowOf(side), `${when}: ${PROFILE[side]} has no window`);
  const footer = madeProfileOnly(owner, await b.still(() => b.footer()));
  assert.deepEqual(footer, footerOf(owner), `${when}: the Spaces are ${footer.join(', ')}`);
  if (!walk) return;
  const layout = madeProfileOnly(owner, await b.layout());
  assert.deepEqual(layout, layoutOf(owner), `${when}: the rows of the Spaces are ${JSON.stringify(layout)}`);
}
// The files after a quit say the same.
async function files(b, owner, when) {
  const disk = await b.disk();
  const all = `${when}: ${JSON.stringify(disk)}`;
  for (const side of sidesOf(owner)) {
    assert.ok(disk[side], `the Profile ${PROFILE[side]} is not in Local State — ${all}`);
    const own = side === owner, home = SIDES[side];
    const spaces = [...(home?.spaces.map(s => s.name).filter(n => n !== 'Alpha') ?? []), ...(own ? ['Alpha'] : [])].sort();
    const seen = side === 'N' ? disk[side].spaces.filter(n => n === 'Alpha') : disk[side].spaces;
    assert.deepEqual(seen, spaces, `the Spaces in the file of ${PROFILE[side]} — ${all}`);
    const folders = [...(side === 'B' ? ['Inbox in Beta'] : []), ...(own ? ['Recipes in Alpha'] : [])].sort();
    assert.deepEqual(disk[side].folders, folders, `the folders in the file of ${PROFILE[side]} — ${all}`);
    const stays = (home?.pins ?? []).filter(p => !PINS.includes(p.title)).map(p => `${p.title} in ${home.spaces.find(s => s.id === p.space).name}`);
    const pins = [...stays, ...(own ? ['pin-one in Alpha', 'soup in Alpha/Recipes', 'bread in Alpha/Recipes'] : [])].sort();
    assert.deepEqual(disk[side].pins, pins, `the pins in the file of ${PROFILE[side]} — ${all}`);
  }
  assert.deepEqual(disk.journal, [], `a move is still written down in Local State — ${all}`);
}
// Quit, started again: the same, in the browser and then in the files.
async function againAndFiles(b, owner, when = 'after a quit and a start') {
  await b.quit();
  await b.start();
  await check(b, owner, when);
  await b.quit();
  await files(b, owner, when);
}

async function ready(label, qa = {}) {
  const b = await Browser.fresh(label);
  await b.start(qa);
  await b.openToday();
  await check(b, 'A', 'before the move', {walk: false});
  return b;
}
const notes = async b => (await b.said('The Space was not moved')) ?? (await b.said('The move is not saved yet')) ?? (await b.said('Nothing was moved'));

async function moved(label) {
  const b = await ready(label);
  await b.setProfile('Workside');
  await check(b, 'B', 'after the move');
  const note = await notes(b);
  assert.ok(!note, 'a note says that something went wrong: ' + note?.text);
  await againAndFiles(b, 'B');
}

// Where the Space may be after a kill that found the move at that step: before the final mark in the old Profile, after it in the new one.
const KILL = {'space-registry': 'A', 'space-made': 'A', 'space-written': 'A', 'space-closed': 'B', 'space-saved': 'B'};
async function killed(label, step) {
  const b = await ready(label, {[step]: true});
  await b.setProfile('Workside');
  await b.held(step);
  await pause(200);
  // The browser stands for a minute at most and then goes on: a kill later than that would be a kill of a finished move.
  const stood = Date.now() - (await stat(b.flag(step))).mtimeMs;
  assert.ok(stood < 20000, `the kill came ${Math.round(stood / 1000)} s after the move stood at “${step}”: too late to say anything of that step`);
  await b.kill();
  await b.start();
  await check(b, KILL[step], 'the first start after the kill', {ms: 60000});
  await pause(3000);
  await againAndFiles(b, KILL[step], 'the second start after the kill');
  return 'in ' + PROFILE[KILL[step]];
}

const QUESTION = 'isn\'t sent or saved';
const TYPED = {pin: {page: 'pin-one', front: 'today-one'}, today: {page: 'today-one', front: 'pin-one'}};
async function typeThenBack(b, kind) {
  const {page, front} = TYPED[kind];
  await b.keys(await b.show('A', page), 'my own words');
  await b.show('A', front);
}
async function typedThenAsked(label, kind, button) {
  const b = await ready(label), {page} = TYPED[kind];
  await typeThenBack(b, kind);
  await b.setProfile('Workside');
  const question = await until(() => b.said(QUESTION), 'nothing was asked about the typed text', 10000);
  assert.ok(question.text.includes('Move “Alpha” to Workside?'), 'the question: ' + question.text);
  await pause(3000);
  await check(b, 'A', 'while the question is open', {walk: false});
  await b.answer(QUESTION, button);
  if (button === 'Cancel') {
    await pause(4000);
    assert.equal(await b.textOf(await b.target('A', page)), 'my own words', 'the text is gone after Cancel');
    assert.ok(!await notes(b), 'a note after Cancel');
    await check(b, 'A', 'after Cancel');
    await b.quit();
    await files(b, 'A', 'after Cancel');
  } else {
    await check(b, 'B', 'after Move');
    await b.showSpace('B', 'Alpha');
    assert.equal(await b.textOf(await b.show('B', page)), '', 'the page in the other Profile has the text');
    await againAndFiles(b, 'B');
  }
}

async function typedMeanwhile(label, kind) {
  const b = await ready(label, {'space-slow': 15000, time: true}), {page, front} = TYPED[kind];
  await b.show('A', page);
  await b.show('A', front);
  await b.setProfile('Workside');
  await b.stepped('space-made');
  const target = await b.target('A', page);
  await b.keys(target, 'typed meanwhile');  // (the page is not brought to the front: its window has been taken over from)
  const note = await until(() => b.said('The Space was not moved'), 'nothing was said', 45000);
  assert.ok(note.text.includes('typed into one of its pages'), 'the note: ' + note.text);
  await pause(2000);
  assert.equal(await b.textOf(await b.target('A', page)), 'typed meanwhile', 'the text typed during the move is gone');
  await b.answer('The Space was not moved', 'OK');
  await check(b, 'A', 'after the take-back');
  await againAndFiles(b, 'A');
  return note.text;
}

// A copy in the other Profile is used while the move is under way, which is then taken back. `use`: it is typed into, sent on to another page, or only looked at (which is no use of it).
async function usedCopy(label, kind, use) {
  const b = await ready(label, {'space-slow': 20000, 'space-fail': 1, time: true}), page = kind === 'pin' ? 'soup' : 'today-two';
  await b.setProfile('Workside');
  await b.stepped('space-made');
  await until(async () => (await b.tabs()).B?.includes(page), 'the copy is not there', 15000);
  const copy = await b.target('B', page);
  await b.cdp.send('Target.activateTarget', {targetId: copy.targetId});
  await b.loaded(copy, page);
  if (use === 'typed') await b.keys(copy, 'typed in the copy');
  if (use === 'navigated') {
    await b.evaluate(copy, `location.href = ${JSON.stringify(origin + 'elsewhere')}, true`);
    await b.loaded(copy, 'elsewhere');
  }
  const left = use === 'looked' ? null : use === 'navigated' ? 'elsewhere' : page;
  const expected = {A: tabsOf('A').A, B: [...STAYS.B, ...(left ? [left] : [])].sort()};
  await until(async () => JSON.stringify(await b.tabs().catch(() => null)) === JSON.stringify(expected), 'no', 45000, 500).catch(() => {});
  await pause(3000);
  const what = async (when) => {
    const tabs = await b.still(() => b.tabs());
    assert.deepEqual(tabs, expected, `${when}: the tabs of each Profile are ${JSON.stringify(tabs)}, not ${JSON.stringify(expected)}`);
  };
  await what('after the take-back');
  const note = await notes(b);
  if (left) {
    assert.ok(note, 'the person was not told that a page stays');
    assert.ok(note.text.includes('A page you used there stays open in Workside'), 'the note: ' + note.text);
    await b.answer('A page you used there', 'OK');
  }
  if (use === 'typed') assert.equal(await b.textOf(await b.target('B', page)), 'typed in the copy', 'the text typed into the copy is gone');
  // The rows: A as before; in B the used page in one of its own Spaces, and nothing else of Alpha.
  const rows = async when => {
    assert.deepEqual(await b.still(() => b.footer()), footerOf('A'), `${when}: the Spaces are not as before the move`);
    const layout = await b.layout();
    assert.deepEqual(layout.A, layoutOf('A').A, `${when}: the rows of Homeside are ${JSON.stringify(layout.A)}`);
    const inB = Object.values(layout.B).flat(), own = Object.values(HOME.B).flat();
    const extra = inB.filter(row => !own.includes(row));
    assert.equal(inB.length - extra.length, own.length, `${when}: a row of Workside is gone: ${JSON.stringify(layout.B)}`);
    // (a pin's row may go by the pin's own name after the page has gone on)
    if (left) assert.ok(extra.length === 1 && (extra[0] === left || extra[0] === page), `${when}: the used page is not one row of Workside: ${JSON.stringify(layout.B)}`);
    else assert.deepEqual(extra, [], `${when}: Workside has more than it had: ${JSON.stringify(layout.B)}`);
    return Object.entries(layout.B).find(([, list]) => extra.length && list.includes(extra[0]))?.[0];
  };
  const space = await rows('after the take-back');
  const inFiles = async when => {
    const disk = await b.disk(), all = `${when}: ${JSON.stringify(disk)}`;
    assert.deepEqual(disk.A.spaces, ['Alpha', 'Gamma'], all);
    assert.deepEqual(disk.A.folders, ['Recipes in Alpha'], all);
    assert.deepEqual(disk.A.pins, ['a-stays in Gamma', 'bread in Alpha/Recipes', 'gamma-pin in Gamma', 'pin-one in Alpha', 'soup in Alpha/Recipes'], all);
    assert.deepEqual(disk.B.spaces, ['Beta', 'Delta'], `Workside has another Space in its file — ${all}`);
    const extra = disk.B.pins.filter(p => !['b-stays in Beta', 'delta-stays in Delta'].includes(p));
    assert.ok(extra.length <= (left && kind === 'pin' ? 1 : 0), `Workside has pins of Alpha in its file — ${all}`);
    assert.deepEqual(disk.journal, [], `a move is still written down in Local State — ${all}`);
    return `${disk.B.folders.join(', ')}; ${extra.join(', ') || 'no pin of Alpha'}`;
  };
  await b.quit();
  const kept = await inFiles('after the quit');
  await b.start();
  await pause(3000);
  await what('after a quit and a start');
  await rows('after a quit and a start');
  await b.quit();
  await inFiles('after a quit and a start');
  return left ? `the used page is in Workside/${space}; files of Workside: ${kept}; note: ${note.text}` : `nothing stays in Workside; note: ${note?.text ?? 'none'}`;
}

// The session write of the other Profile fails and nobody has used a copy: the move is taken back, and the person is told.
async function failedWrite(label) {
  const b = await ready(label, {'space-fail': 1, time: true});
  await b.setProfile('Workside');
  await b.stepped('space-written');
  await pause(3000);
  const note = await until(() => notes(b), 'nothing', 8000).catch(() => null);
  assert.ok(note, 'the person is told nothing');
  await b.answer('OK', 'OK').catch(() => {});
  await check(b, 'A', 'after the take-back');
  await againAndFiles(b, 'A');
  return 'said: ' + note.text;
}

// A Profile's Preferences are held by another program while the Space moves. `share`: with no sharing (held: it can be neither read nor written) or so that it can be read only (held-read).
// Before the final mark the move is not made, and once the file is free it can be made. With the old Profile's file readable only, the move is final: it is finished now or at the next start.
async function unwritable(label, side, share, {kill = false} = {}) {
  const b = await ready(label), file = await b.prefsFile(side);
  const release = await holdFile(file, share);
  const told = note => note ? 'said: ' + note.text : 'the person is told nothing';
  try {
    await b.setProfile('Workside');
    const note = await until(() => notes(b), 'nothing', 40000).catch(() => null);
    await pause(3000);
    assert.ok(note, 'the person is told nothing');
    if (side === 'B' || share === 'None') {
      await check(b, 'A', 'with a Profile not writable');
      await release();
      if (note) await b.answer('OK', 'OK').catch(() => {});
      // Once the file is free the Space can be moved: at once, or (when the browser says that the move before is still written down) after a restart.
      await b.setProfile('Workside');
      let refused = null;
      await until(async () => (refused = await notes(b)) || (await b.tabs()).B?.includes('pin-one'), 'the new move did not begin and nothing was said', 40000, 500);
      if (refused) {
        await b.answer('OK', 'OK').catch(() => {});
        await check(b, 'A', 'after the refused move');
        await b.quit();
        await b.start();
        await check(b, 'A', 'after a restart, the move before not made');
        await b.setProfile('Workside');
      }
      await check(b, 'B', 'after a new move');
      await againAndFiles(b, 'B');
      return told(note) + (refused ? `; a new move at once is refused: ${refused.text}` : '; a new move at once works');
    }
    assert.ok(note, 'the person was not told that the old Profile was not saved');
    await check(b, 'B', 'with the old Profile not writable');
    if (kill) await b.kill(); else await b.quit();
    await release();
    await b.start();
    await check(b, 'B', 'after a start with the file free', {ms: 60000});
    await againAndFiles(b, 'B');
    return told(note);
  } finally {
    await release().catch(() => {});
  }
}

async function intoNew(label, typed) {
  const b = await ready(label);
  if (typed) await typeThenBack(b, 'pin');
  await b.newProfile();
  if (typed) {
    const question = await until(() => b.said(QUESTION), 'nothing was asked about the typed text', 15000);
    assert.ok(question.text.includes(`Move “Alpha” to ${NEW}?`), 'the question: ' + question.text);
    await pause(2000);
    assert.ok(!await b.folderOf('N'), 'a Profile was made before the question was answered');
    await b.answer(QUESTION, typed);
    if (typed === 'Cancel') {
      await pause(4000);
      assert.ok(!await b.folderOf('N'), 'a Profile was made although the move was cancelled');
      assert.equal(await b.textOf(await b.target('A', 'pin-one')), 'my own words', 'the text is gone after Cancel');
      await check(b, 'A', 'after Cancel');
      await b.quit();
      await files(b, 'A', 'after Cancel');
      assert.equal(Object.keys((await b.state()).profile.info_cache).length, 2, 'a Profile was made although the move was cancelled');
      return;
    }
  }
  await until(async () => await b.folderOf('N') && await b.windowOf('N'), 'the new Profile was not made with a window', 60000, 500);
  b.sides = ['A', 'B', 'N'];
  await check(b, 'N', 'after the move', {ms: 60000});
  const note = await notes(b);
  assert.ok(!note, 'a note says that something went wrong: ' + note?.text);
  if (typed) {
    await b.showSpace('N', 'Alpha');
    assert.equal(await b.textOf(await b.show('N', 'pin-one')), '', 'the page in the new Profile has the text');
  }
  await againAndFiles(b, 'N');
}

// The check of the check: the files are damaged while the browser is not running, and the same looks that the cases make must fail, on the damage that was done (`shows`).
// The pages that a failure of the tabs' look says each Profile had.
const hadTabs = failed => JSON.parse(/the tabs of each Profile are (\{.*?\}), not/.exec(failed)?.[1] ?? 'null');
async function control(label, damage, shows) {
  const b = await ready(label);
  await b.setProfile('Workside');
  await check(b, 'B', 'after the move', {walk: false});
  await b.quit();
  await damage(b);
  let failed = '';
  try { await b.start(); await check(b, 'B', 'after the damage'); await b.quit(); await files(b, 'B', 'after the damage'); } catch (error) { failed = error.message; }
  await b.quit().catch(() => {});
  assert.ok(shows(failed), `the check did not fail as it should: ${failed || 'it passed'}`);
  return 'it failed with: ' + failed.split('\n')[0].slice(0, 400);
}
const editPrefs = async (b, side, edit) => { const file = await b.prefsFile(side), value = JSON.parse(await readFile(file, 'utf8')); edit(value.crescent); await writeFile(file, JSON.stringify(value)); };

const cases = {
  'move:plain': moved,
  ...Object.fromEntries(Object.keys(KILL).map(step => [`kill:${step}`, label => killed(label, step)])),
  ...Object.fromEntries(['pin', 'today'].flatMap(kind => ['Cancel', 'Move'].map(button => [`typed:${kind}:${button.toLowerCase()}`, label => typedThenAsked(label, kind, button)]))),
  'meanwhile:pin': label => typedMeanwhile(label, 'pin'),
  'meanwhile:today': label => typedMeanwhile(label, 'today'),
  ...Object.fromEntries(['typed', 'navigated', 'looked'].flatMap(use => ['pin', 'today'].map(kind => [`copy:${use}:${kind}`, label => usedCopy(label, kind, use)]))),
  'new:plain': label => intoNew(label),
  'new:typed:cancel': label => intoNew(label, 'Cancel'),
  'new:typed:move': label => intoNew(label, 'Move'),
  'fail:session': failedWrite,
  'unwritable:B:held': label => unwritable(label, 'B', 'None'),
  'unwritable:B:held-read': label => unwritable(label, 'B', 'Read'),
  'unwritable:A:held': label => unwritable(label, 'A', 'None'),
  'unwritable:A:held-read': label => unwritable(label, 'A', 'Read'),
  'unwritable:A:held-read:kill': label => unwritable(label, 'A', 'Read', {kill: true}),
  'control:lost': label => control(label, async b => {
    await editPrefs(b, 'B', crescent => { crescent.kept_pins = crescent.kept_pins.filter(p => nameOf(p.url) !== 'pin-one'); });
    const folder = join(b.data, SIDES.B.folder);
    for (const name of await readdir(folder)) if (name.startsWith('Sessions')) await rm(join(folder, name), {recursive: true, force: true});
  }, failed => { const had = hadTabs(failed); return !!had && !had.A.includes('pin-one') && !had.B.includes('pin-one'); }),
  'control:twice': label => control(label, async b => {
    const moved = JSON.parse(await readFile(await b.prefsFile('B'), 'utf8')).crescent;
    const space = moved.workspace_registry.spaces.find(s => s.name === 'Alpha');
    await editPrefs(b, 'A', crescent => {
      crescent.workspace_registry.spaces.push(space);
      crescent.kept_pins.push(...moved.kept_pins.filter(p => p.space === space.id));
      (crescent.sidebar_folders ??= {version: 1, folders: []}).folders.push(...moved.sidebar_folders.folders.filter(f => f.space_id === space.id));
      delete crescent.dead_spaces;
    });
  }, failed => { const had = hadTabs(failed); return !!had && had.A.includes('pin-one') && had.B.includes('pin-one'); }),
};
const chosen = Object.keys(cases).filter(name => !wanted || wanted.some(w => name === w || name.startsWith(w + ':')));
for (const w of wanted ?? []) assert.ok(chosen.some(name => name === w || name.startsWith(w + ':')), `no case "${w}": ${Object.keys(cases).join(', ')}`);

console.log('Run folder: ' + run);
const close = async () => { for (const b of [...open]) await b.end(); uia.end(); pages.close(); };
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
      for (const b of open) {
        say('     ' + b.dir);
        for (const window of await b.windows().catch(() => [])) console.log(`       [${window.title}] ${(await b.elements(window.id)).filter(e => e.label).map(e => `${e.role}:${e.label}`).join(' | ').slice(0, 2500)}`);
        console.log('       tabs: ' + JSON.stringify(await b.tabs().catch(error => error.message)));
      }
    } finally {
      for (const b of [...open]) { const began = Date.now(); await b.end(); b.slow('end', began, 10000); }
    }
  }
} finally {
  await close();
  console.log(`\n${results.filter(r => r.ok).length} of ${chosen.length} cases passed; data in ${run}`);
  process.exitCode = results.length === chosen.length && results.every(r => r.ok) ? 0 : 1;
}
