// Copyright 2026 Crescent Authors. MIT License.
// Windows only. A whole Space moved to another Profile from its menu (Set Profile) on one computer: one real browser, two Profiles, synthetic loopback pages, a throwaway data folder whose path has a space and
// letters outside ASCII. The rules are docs/plans/all-profiles-sync.md, section 13. The Space that moves (Alpha, of Homeside) has an icon, a pin, a folder with two pins (one with a name and emoji of its own) and two
// Today pages. In the other Profile it is made anew, under new ids, so what is compared is told by name. The browser is headless, so no window is shown; its menus and questions are driven through UI Automation
// (windows-uia-server.ps1): nothing moves the pointer, presses a real key or takes the focus.
//   move:*        the move, looked at, then again after a quit and a start
//   kill:*        the browser ended (TerminateProcess) while the move stands at each of its steps, then started twice. Before the old Profile's one write the Space is there whole and the other Profile's copy of it
//                 is taken out; pages that the other Profile's session brought back stay, in its first Space. After that write the Space is in the other Profile only; a page that the old session brings back stays
//                 in the old Profile's first Space. The second start closes nothing and adds nothing.
//   typed:*       a page of the Space with text typed into it asks first
//   meanwhile:*   text typed while the move is under way takes it back
//   copy:*        a copy used in the other Profile while the move is under way, which is then taken back (the session write is failed): the used page stays there, in its first Space, the others do not
//   new:*         the move into a Profile made for it
//   leave:*       a page of the Space that asks "Leave site?". While the question is open no other move takes it along. Told to stay, it is a page of the old Profile like any other, in its first Space: a move of another
//                 Space leaves it there, a move of that one takes it along
//   fail:*, unwritable:*  a move whose session write fails, or during which another program holds a Profile's Preferences: nothing is lost. (What the person is told is written in the log, not required: section 13
//                 says nothing of it.) Where the old Profile's one write failed, its session may have been saved without the Space's tabs: its Today pages may then be in the other Profile only.
//   control:*     the check of the check: the Space damaged, doubled or misplaced on the disk behind the browser's back must make it fail
// What is compared: the synthetic pages among the tabs of each Profile (the debugger); the Spaces the footer of a window names, each with its Profile; after switching to every Space in turn, the rows its
// sidebar shows (UI Automation); and, after a quit, the Spaces, folders and pins of each Profile's Preferences, their ids (none is in two Profiles) and the list of moves in Local State. All of it is compared
// whole: a page, pin or name that is missing, in two places or in another Space fails. The only tolerance is the one above, for the copies and pages that a move which did not run to its end may leave.
// Not covered: a Space moved by a drag on the Spaces page or by deleting its Profile; sync, and so the question before a move into a Profile that does not sync (with sync off none is asked: move:plain), the
// deletion markers and what other computers see; split views; a shown window and real input.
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
const ICON = '🧪';  // Alpha's
const BREAD = {name: 'Rye loaf', emoji: '🍞'};  // a pin's own name and emoji
const SIDES = {
  A: {folder: 'Default', name: 'Homeside', spaces: [{id: uuid(1), name: 'Alpha', icon: ICON}, {id: uuid(2), name: 'Gamma'}],
    folders: [{id: RECIPES, name: 'Recipes', space_id: uuid(1), parent_id: '', collapsed: false}],
    pins: [pin(12, 'pin-one', uuid(1)), pin(13, 'soup', uuid(1), {folder: RECIPES}), pin(14, 'bread', uuid(1), {folder: RECIPES, ...BREAD}), pin(15, 'a-stays', uuid(2)), pin(16, 'gamma-pin', uuid(2))]},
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
const PAGES = [...MOVING, ...STAYS.A, ...STAYS.B, 'elsewhere', 'zeta-pin'];
const FOLDERS = ['Recipes', 'Inbox'];
// The Spaces that never move, each with its rows.
const HOME = {A: {Gamma: ['a-stays', 'gamma-pin']}, B: {Beta: ['Folder: Inbox', 'b-stays'], Delta: ['delta-stays']}};
const ALPHA = ['Folder: Recipes', ...MOVING].sort();
const ALPHA_PINS = ['pin-one in Alpha', 'soup in Alpha/Recipes', `bread “${BREAD.name}” ${BREAD.emoji} in Alpha/Recipes`];  // as `disk` tells them
const ALPHA_IDS = [uuid(1), RECIPES, uuid(12), uuid(13), uuid(14)];  // what the Space and all in it are called in Homeside before a move
const PIN_IDS = {'pin-one': uuid(12), soup: uuid(13), bread: uuid(14)};
const GONE_FOLDER = '/no such folder';
const OTHER = {A: 'B', B: 'A'};
const FIRST = {A: 'Gamma', B: 'Beta'};  // the first Space of each Profile, Alpha aside

async function seed(data, more = {}) {  // (`more`: {spaces, pins} that Homeside has besides)
  const cache = {};
  for (const side of Object.values(SIDES)) {
    cache[side.folder] = {name: side.name, is_using_default_name: false};
    await mkdir(join(data, side.folder), {recursive: true});
    await writeFile(join(data, side.folder, 'Preferences'), JSON.stringify({profile: {name: side.name, using_default_name: false},
      crescent: {onboarding: {completed: true}, auto_archive_hours: 0, peek: {new_tabs: false}, workspace_registry: {version: 1, spaces: [...side.spaces, ...side === SIDES.A ? more.spaces ?? [] : []]}, kept_pins: [...side.pins, ...side === SIDES.A ? more.pins ?? [] : []], sidebar_folders: {version: 1, folders: side.folders}}}));
  }
  await writeFile(join(data, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false}, profile: {info_cache: cache}}));
}

// ---- one browser ----
const open = new Set();
let folderNumber = 0;

class Browser extends TestBrowser {
  static async fresh(label, more) {
    const dir = join(root, `${++folderNumber} ${label.replaceAll(':', ' ')}`), browser = new Browser();
    Object.assign(browser, {dir, name: dir.slice(root.length + 1), data: join(dir, 'data'), config: join(dir, 'config'), log: join(dir, 'browser.log'), flags: join(flags, String(folderNumber))});
    await mkdir(join(dir, 'no other browsers'), {recursive: true});
    await mkdir(browser.flags, {recursive: true});
    await seed(browser.data, more);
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
    if (this.told) return this.told;  // (a case that moves the pages which tell them)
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
  // Folders and pages, by their names. (A pin with a name of its own is shown by it: in a folder after its emoji, "Open pin: 🍞 Rye loaf", out of one alone, "Rye loaf - Pinned". One that has gone on from its page says "/ " before what it shows.)
  rowsOf(elements) {
    return elements.flatMap(found => {
      const e = {...found, label: (found.label ?? '').replace(/^Open pin: \/ /, 'Open pin: ')};
      const folders = FOLDERS.filter(f => e.label === 'Folder: ' + f).map(f => 'Folder: ' + f);
      const names = page => [page, ...(page === 'bread' ? [BREAD.name, `${BREAD.emoji} ${BREAD.name}`] : [])];
      const pages = PAGES.filter(page => names(page).some(name => isPageRow(e, name, origin)));
      // (a tab's row that is none of these is told as it is: it is a row that should not be there)
      return folders.length || pages.length || e.role !== 'TabItem' ? [...folders, ...pages] : ['row: ' + found.label];
    }).sort();
  }
  // The window of `side` shown in `space`, and the rows of its sidebar.
  async rowsIn(side, space) {
    const window = await this.windowOf(side);
    const button = (await this.elements(window)).find(e => e.role === 'Button' && e.label.startsWith(`Switch to ${space} — `) && e.label.endsWith(' ' + PROFILE[side]));
    assert.ok(button, `the footer of ${PROFILE[side]} has no Space ${space}`);
    await uia.ask({do: 'invoke', window, name: button.label, role: 'Button'});
    await until(async () => (await this.elements(window)).some(e => e.label === 'Space: ' + space), `${PROFILE[side]} did not come to show ${space}`, 15000);
    // A window that another Profile's has taken over from is hidden, and lays nothing out until it is shown again: rows of the Space it showed before stay in it. A page of the Space, activated, shows the window.
    const own = {Alpha: 'pin-one', Gamma: 'a-stays', Beta: 'b-stays', Delta: 'delta-stays', Zeta: 'zeta-pin'}[space];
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
  // Set Profile in the menu of a Space of Homeside (Alpha), in its window: the Profile to move it to, or "New Profile…". A browser that will stand at a step is not asked anything more.
  async setProfile(choice, space = 'Alpha') {
    const window = await this.windowOf('A'), own = {Alpha: 'pin-one', Gamma: 'a-stays', Zeta: 'zeta-pin'}[space], options = 'Space options: ' + space;
    if (!(await this.elements(window)).some(e => e.label === options)) await this.showSpace('A', space);
    for (let tries = 1; ; tries++) {
      // (a window that another has taken over from is not the one in use; a person clicks into it again, a posted message does not)
      if (tries > 1) await this.show('A', own);
      await this.invoke(options, 'Button', [window]);
      if (await until(async () => (await this.menuItems()).some(i => i.label === 'Set Profile'), 'no menu', 5000).catch(() => false)) break;
      assert.ok(tries < 3, `the menu of ${space} did not open`);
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

  async logged(words) { await until(async () => (await readFile(this.log, 'utf8')).includes(words), `the browser never logged “${words}”`, 60000, 500); }

  // ---- the files, while the browser is not running ----
  async disk() {
    const state = await this.state(), out = {journal: state.crescent?.pending_space_moves ?? []};
    for (const [folder, info] of Object.entries(state.profile.info_cache)) {
      const side = Object.keys(PROFILE).find(key => PROFILE[key] === info.name);
      assert.ok(side, 'a Profile the check does not know: ' + info.name);
      const prefs = JSON.parse(await readFile(join(this.data, folder, 'Preferences'), 'utf8')).crescent ?? {};
      const spaces = prefs.workspace_registry?.spaces ?? [], folders = prefs.sidebar_folders?.folders ?? [], pins = prefs.kept_pins ?? [];
      const spaceNames = new Map(spaces.map(s => [s.id, s.name])), folderNames = new Map(folders.map(f => [f.id, f.name]));
      out[side] = {
        spaces: spaces.map(s => s.name).sort(),
        icons: Object.fromEntries(spaces.filter(s => s.icon).map(s => [s.name, s.icon])),
        folders: folders.map(f => `${f.name} in ${spaceNames.get(f.space_id) ?? 'no such Space'}`).sort(),
        pins: pins.map(p => `${nameOf(p.url)}${p.name ? ` “${p.name}”` : ''}${p.emoji ? ' ' + p.emoji : ''} in ${spaceNames.get(p.space) ?? 'no such Space'}${p.folder ? '/' + (folderNames.get(p.folder) ?? 'no such folder') : ''}`).sort(),
        ids: [...spaces, ...folders, ...pins].map(x => x.id),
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

// The tabs are where `owner` says. `left`: the moved pages that may besides be in the other Profile, or back in the old one (each once). `elsewhere`: those that may be there instead. Gives the extra ones.
function extraTabs(tabs, owner, left, when, elsewhere = []) {
  const want = tabsOf(owner), said = why => `${when}: the tabs of each Profile are ${JSON.stringify(tabs)}, not as they should be: ${why}`;
  assert.deepEqual(Object.keys(tabs).sort(), Object.keys(want).sort(), said('the Profiles that have pages'));
  let extra = [];
  for (const side of sidesOf(owner)) {
    const rest = [...tabs[side]];
    for (const page of want[side]) {
      if (!rest.includes(page) && side === owner && elsewhere.includes(page) && tabs[OTHER[owner]].includes(page)) continue;
      assert.ok(rest.includes(page), said(`${page} is not in ${PROFILE[side]}`));
      rest.splice(rest.indexOf(page), 1);
    }
    if (side === OTHER[owner]) {
      assert.ok(rest.every(page => left.includes(page)) && new Set(rest).size === rest.length, said(`${PROFILE[side]} has more than it may`));
      extra = rest.sort();
    } else {
      assert.deepEqual(rest, [], said(`${PROFILE[side]} has more than it should`));
    }
  }
  return extra;
}
// The browser comes to have the pages where `owner` says; what it then has is compared whole. Extra pages that `left` allows are rows of the first Space of their Profile. Gives the extra pages.
async function check(b, owner, when, {ms = 45000, walk = true, left = [], elsewhere = []} = {}) {
  await until(async () => { try { extraTabs(await b.tabs(), owner, left, when, elsewhere); return true; } catch { return false; } }, 'no', ms, 500).catch(() => {});
  await pause(2000);
  const tabs = await b.still(() => b.tabs()), extra = extraTabs(tabs, owner, left, when, elsewhere);
  for (const side of sidesOf(owner)) assert.ok(await b.windowOf(side), `${when}: ${PROFILE[side]} has no window`);
  const footer = madeProfileOnly(owner, await b.still(() => b.footer()));
  assert.deepEqual(footer, footerOf(owner), `${when}: the Spaces are ${footer.join(', ')}`);
  if (!walk) return extra;
  const layout = madeProfileOnly(owner, await b.layout()), want = layoutOf(owner);
  const gone = elsewhere.filter(page => !tabs[owner].includes(page));
  if (gone.length) want[owner] = {...want[owner], Alpha: want[owner].Alpha.filter(row => !gone.includes(row))};
  if (extra.length) {
    const side = OTHER[owner];
    want[side] = {...want[side], [FIRST[side]]: [...want[side][FIRST[side]], ...extra].sort()};
  }
  assert.deepEqual(layout, want, `${when}: the rows of the Spaces are ${JSON.stringify(layout)}, not ${JSON.stringify(want)}`);
  return extra;
}
// No id is in two Profiles.
function idsApart(disk, when) {
  const seen = new Map();
  for (const side of ['A', 'B', 'N']) for (const id of disk[side]?.ids ?? []) {
    assert.ok(!seen.has(id) || seen.get(id) === side, `${when}: the id ${id} is in ${PROFILE[seen.get(id)]} and in ${PROFILE[side]} — ${JSON.stringify(disk)}`);
    seen.set(id, side);
  }
}
// The files after a quit say the same. `left`: the extra pages that `check` found: a pin among them may be kept, in the first Space of its Profile and in no folder. After a move, a pin that the old Profile's old
// session brought back is the old page: it has its old id, and may still name the folder it was in, which is gone (no folder is shown: `check`). Gives those that do.
async function files(b, owner, when, left = []) {
  const disk = await b.disk();
  const all = `${when}: ${JSON.stringify(disk)}`;
  idsApart(disk, when);
  for (const side of sidesOf(owner)) {
    assert.ok(disk[side], `the Profile ${PROFILE[side]} is not in Local State — ${all}`);
    const own = side === owner, home = SIDES[side];
    const spaces = [...(home?.spaces.map(s => s.name).filter(n => n !== 'Alpha') ?? []), ...(own ? ['Alpha'] : [])].sort();
    const seen = side === 'N' ? disk[side].spaces.filter(n => n === 'Alpha') : disk[side].spaces;
    assert.deepEqual(seen, spaces, `the Spaces in the file of ${PROFILE[side]} — ${all}`);
    const folders = [...(side === 'B' ? ['Inbox in Beta'] : []), ...(own ? ['Recipes in Alpha'] : [])].sort();
    assert.deepEqual(disk[side].folders, folders, `the folders in the file of ${PROFILE[side]} — ${all}`);
    const stays = (home?.pins ?? []).filter(p => !PINS.includes(p.title)).map(p => `${p.title} in ${home.spaces.find(s => s.id === p.space).name}`);
    const extra = [...disk[side].pins];
    for (const line of [...stays, ...(own ? ALPHA_PINS : [])]) {
      assert.ok(extra.includes(line), `the pin “${line}” is not in the file of ${PROFILE[side]} — ${all}`);
      extra.splice(extra.indexOf(line), 1);
    }
    const kept = extra.map(line => line.split(' ')[0]), where = ' in ' + FIRST[side], old = side === 'A' && owner !== 'A';
    assert.ok(extra.every((line, i) => side === OTHER[owner] && left.includes(kept[i]) && PINS.includes(kept[i]) && (line.endsWith(where) || old && line.endsWith(where + GONE_FOLDER))) && new Set(kept).size === kept.length,
      `the file of ${PROFILE[side]} has pins it may not have (${extra.join('; ')}) — ${all}`);
    if (own) assert.equal(disk[side].icons.Alpha, ICON, `the icon of the Space is gone — ${all}`);
  }
  // A moved Space is made anew; one that was not moved is as it was.
  if (owner === 'A') assert.deepEqual(ALPHA_IDS.filter(id => !disk.A.ids.includes(id)), [], `Alpha or something in it has another id although it was not moved — ${all}`);
  else {
    const back = left.map(page => PIN_IDS[page]);
    assert.deepEqual(ALPHA_IDS.filter(id => disk[owner].ids.includes(id) || disk.A.ids.includes(id) && !back.includes(id)), [], `an id of the old Space lives on — ${all}`);
  }
  assert.deepEqual(disk.journal, [], `a move is still written down in Local State — ${all}`);
  return disk.A.pins.filter(line => line.endsWith(GONE_FOLDER));
}
// Quit, started again: the same, in the browser and then in the files.
async function againAndFiles(b, owner, when = 'after a quit and a start') {
  await b.quit();
  await b.start();
  await check(b, owner, when);
  await b.quit();
  await files(b, owner, when);
}
// After a move that did not run to its end: two starts. Copies may be left (`left` of check) and the second start closes and adds nothing. `must`: those that have to be there.
async function twoStarts(b, owner, what, must) {
  await b.start();
  const first = await check(b, owner, `the first start ${what}`, {ms: 60000, left: MOVING});
  if (must) assert.deepEqual(first, [...must].sort(), `the first start ${what}: the pages left in ${PROFILE[OTHER[owner]]} are [${first.join(', ')}], not [${[...must].sort().join(', ')}]`);
  await pause(3000);
  await b.quit();
  await files(b, owner, `after the first start ${what}`, first);
  await b.start();
  const second = await check(b, owner, `the second start ${what}`, {left: MOVING});
  assert.deepEqual(second, first, `the second start ${what} did not leave what the first had left`);
  await b.quit();
  const gone = await files(b, owner, `after the second start ${what}`, second);
  return `in ${PROFILE[owner]}; pages left in ${PROFILE[OTHER[owner]]}: ${first.join(', ') || 'none'}${gone.length ? `; kept pins of ${PROFILE.A} that name a folder it no longer has: ${gone.join(', ')}` : ''}`;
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
  assert.ok(!await b.said('your other computers'), 'a question about other computers although sync is off');
  await againAndFiles(b, 'B');
}

// Section 13's table, by the steps of `--crescent-row-move-qa`: where the Space is after a kill there, and which of its pages must then be in the other Profile (none given: any).
//   space-registry  2. taken in: the other Profile's file has the Space. No page is there yet.
//   space-made      3. made, its session not yet written.
//   space-written   3. made, its session written: it brings the pages back.
//   space-closed    4. the old Profile has let go in memory; its one write has not happened.
//   space-saved     4. let go, on the disk.
const KILL = {'space-registry': {owner: 'A', back: []}, 'space-made': {owner: 'A'}, 'space-written': {owner: 'A', back: MOVING}, 'space-closed': {owner: 'A', back: MOVING}, 'space-saved': {owner: 'B'}};
const whole = side => side.spaces.includes('Alpha') && side.folders.includes('Recipes in Alpha') && ALPHA_PINS.every(line => side.pins.includes(line));
const nothing = side => !side.spaces.includes('Alpha') && !side.folders.some(f => f.startsWith('Recipes ')) && !side.pins.some(line => PINS.includes(line.split(' ')[0]));
// The browser ended while the move stands at `step`.
async function endedAt(label, step) {
  const b = await ready(label, {[step]: true});
  await b.setProfile('Workside');
  await b.held(step);
  await pause(200);
  // The browser stands for a minute at most and then goes on: a kill later than that would be a kill of a finished move.
  const stood = Date.now() - (await stat(b.flag(step))).mtimeMs;
  assert.ok(stood < 20000, `the kill came ${Math.round(stood / 1000)} s after the move stood at “${step}”: too late to say anything of that step`);
  await b.kill();
  return b;
}
async function killed(label, step) {
  const b = await endedAt(label, step), {owner, back} = KILL[step];
  // What the files say at the kill: the step is where the table puts it, the old Profile has all of the Space or nothing of it, and no id is in both.
  const disk = await b.disk(), all = `at the kill: ${JSON.stringify(disk)}`;
  assert.equal(disk.journal.length, 1, `the move is not written down — ${all}`);
  assert.ok(whole(disk.A) || nothing(disk.A), `the old Profile has a part of the Space — ${all}`);
  assert.equal(whole(disk.A), owner === 'A', `the old Profile's file — ${all}`);
  assert.ok(disk.B.spaces.includes('Alpha') && disk.B.folders.includes('Recipes in Alpha'), `the other Profile's file has not taken the Space in — ${all}`);
  idsApart(disk, 'at the kill');
  return twoStarts(b, owner, 'after the kill', back);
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
  const may = left ? [left] : [];
  const what = async when => assert.deepEqual(extraTabs(await b.still(() => b.tabs()), 'A', may, when), may, `${when}: the used page is not in Workside`);
  await until(async () => { try { await what('now'); return true; } catch { return false; } }, 'no', 45000, 500).catch(() => {});
  await pause(3000);
  await what('after the take-back');
  const note = await notes(b);
  if (left) {
    assert.ok(note, 'the person was not told that a page stays');
    assert.ok(note.text.includes('A page you used there stays open in Workside'), 'the note: ' + note.text);
    await b.answer('A page you used there', 'OK');
  }
  if (use === 'typed') assert.equal(await b.textOf(await b.target('B', page)), 'typed in the copy', 'the text typed into the copy is gone');
  // The rows: A as before; in B the used page in its first Space, and nothing else of Alpha.
  const rows = async when => {
    assert.deepEqual(await b.still(() => b.footer()), footerOf('A'), `${when}: the Spaces are not as before the move`);
    const layout = await b.layout();
    assert.deepEqual(layout.A, layoutOf('A').A, `${when}: the rows of Homeside are ${JSON.stringify(layout.A)}`);
    // (a pin's row may go by the pin's own name after the page has gone on)
    const shown = left && layout.B.Beta.includes(left) ? left : page;
    assert.deepEqual(layout.B, {...HOME.B, Beta: [...HOME.B.Beta, ...(left ? [shown] : [])].sort()}, `${when}: the rows of Workside are ${JSON.stringify(layout.B)}`);
  };
  await rows('after the take-back');
  const inFiles = async when => {
    const disk = await b.disk(), all = `${when}: ${JSON.stringify(disk)}`;
    idsApart(disk, when);
    assert.ok(whole(disk.A), `Alpha is not whole in Homeside — ${all}`);
    assert.deepEqual(disk.A.spaces, ['Alpha', 'Gamma'], all);
    assert.deepEqual(disk.B.spaces, ['Beta', 'Delta'], `Workside has another Space in its file — ${all}`);
    assert.deepEqual(disk.B.folders, ['Inbox in Beta'], `the folders of Workside — ${all}`);
    const extra = disk.B.pins.filter(p => !['b-stays in Beta', 'delta-stays in Delta'].includes(p));
    assert.ok(extra.length <= (left && kind === 'pin' ? 1 : 0) && extra.every(p => p === 'soup in Beta'), `Workside has pins of Alpha in its file — ${all}`);
    assert.deepEqual(disk.journal, [], `a move is still written down in Local State — ${all}`);
    return extra.join(', ') || 'no pin of Alpha';
  };
  await b.quit();
  const kept = await inFiles('after the quit');
  await b.start();
  await pause(3000);
  await what('after a quit and a start');
  await rows('after a quit and a start');
  await b.quit();
  await inFiles('after a quit and a start');
  return left ? `the used page is in Workside/Beta; pins of Alpha in Workside's file: ${kept}` : `nothing stays in Workside; ${told(note)}`;
}

const told = note => note ? 'said: ' + note.text : 'the person is told nothing';

// The session write of the other Profile fails and nobody has used a copy: the move is taken back.
async function failedWrite(label) {
  const b = await ready(label, {'space-fail': 1, time: true});
  await b.setProfile('Workside');
  await b.logged('a Space move is taken back: the receiving Profile\'s session');
  await pause(3000);
  const note = await notes(b);
  if (note) await b.answer('OK', 'OK');
  await check(b, 'A', 'after the take-back');
  await againAndFiles(b, 'A');
  return told(note);
}

// After a move whose write of the old Profile did not reach the disk: the old Profile's session may have been saved without the Space's tabs, so a Today page may be in the other Profile only. Required: the Space
// and its pins in one Profile, every page in at least one, and the next start changes nothing more. Says where the pages ended.
async function startsAfterFailedWrite(b, owner) {
  let first, where;
  for (const nth of ['first', 'second']) {
    const when = `the ${nth} start with the file free`;
    await b.start();
    const extra = await check(b, owner, when, {ms: 60000, left: MOVING, elsewhere: TODAY});
    const tabs = await b.still(() => b.tabs());
    if (where) {
      assert.deepEqual(tabs, where, `${when} changed the tabs`);
      assert.deepEqual(extra, first, `${when} did not leave what the first had left`);
    }
    [first, where] = [extra, tabs];
    await pause(3000);
    await b.quit();
    await files(b, owner, `after ${when}`, extra);
  }
  const at = page => ['A', 'B'].filter(side => where[side].includes(page)).map(side => PROFILE[side]).join(' and ');
  return `the Space and its pins in ${PROFILE[owner]}; ${TODAY.map(page => `${page} in ${at(page)}`).join(', ')}; moved pages also in ${PROFILE[OTHER[owner]]}'s first Space: ${first.join(', ') || 'none'}`;
}

// A file that can be neither read nor written ('None') stops the move before it begins: what is written down of it is read back beside both Profiles' files.
const NOT_BEGUN = 'a Space move could not be written down';
// The other Profile's Preferences are held by another program (`share`: what it still lets others do): the move is not made, and once the file is free it can be made.
async function newUnwritable(label, share) {
  const b = await ready(label), release = await holdFile(await b.prefsFile('B'), share);
  try {
    await b.setProfile('Workside');
    await b.logged(share === 'None' ? NOT_BEGUN : 'a Space move could not be saved in the receiving Profile');
    await pause(3000);
    const note = await notes(b);
    await check(b, 'A', 'with the other Profile not writable');
    await release();
    if (note) await b.answer('OK', 'OK');
    await b.setProfile('Workside');
    await check(b, 'B', 'after a new move');
    await againAndFiles(b, 'B');
    return told(note);
  } finally {
    await release().catch(() => {});
  }
}
// The old Profile's Preferences are held while the Space moves. Readable ('Read'), the move is made and only its one write of the old Profile does not happen; not readable ('None'), it is not begun. Then the browser
// ends (`end`: 'quit' or 'kill' while the file is still held, 'freed' a quit after it is free) and the file says which holds: the old Profile still has all of the Space (the other Profile's copy is taken out at
// the next start) or nothing of it.
async function oldUnwritable(label, share, end) {
  const b = await ready(label), release = await holdFile(await b.prefsFile('A'), share), made = share !== 'None';
  try {
    await b.setProfile('Workside');
    await b.logged(made ? 'a Space move could not be saved in the old Profile' : NOT_BEGUN);
    await pause(3000);
    const note = await notes(b);
    if (note) await b.answer('OK', 'OK');
    await check(b, made ? 'B' : 'A', 'with the old Profile not writable');
    if (end === 'freed') await release();
    if (end === 'kill') await b.kill(); else await b.quit();
    await release();
    const disk = await b.disk(), all = `after the browser ended: ${JSON.stringify(disk)}`;
    assert.ok(whole(disk.A) || nothing(disk.A), `the old Profile has a part of the Space — ${all}`);
    idsApart(disk, 'after the browser ended');
    const owner = whole(disk.A) ? 'A' : 'B';
    if (!made) assert.equal(owner, 'A', `a move that was not begun has taken the Space — ${all}`);
    const after = !made ? await twoStarts(b, owner, 'with the file free', []) : end === 'freed' ? await twoStarts(b, owner, 'with the file free') : await startsAfterFailedWrite(b, owner);
    return `${told(note)}; after the next start ${after}`;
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

// A page of the Space (today-one) asks "Leave site?" when the move closes it. While the question is open no other move takes it along; told to stay, it is a page of the old Profile like any other, shown in its
// first Space (space_menu.cc, class LeavingPage; section 13). Homeside has two Spaces more here: Zeta with a pin, and Eta, which never moves.
const MORE = {spaces: [{id: uuid(5), name: 'Zeta'}, {id: uuid(6), name: 'Eta'}], pins: [pin(17, 'zeta-pin', uuid(5))]};
const HOMESIDE = [...STAYS.A, 'zeta-pin', 'today-one'], WORKSIDE = [...STAYS.B, ...MOVING];  // the tabs once Alpha has moved
// Alpha is moved, and the question is open.
async function asking(label) {
  const b = await Browser.fresh(label, MORE);
  await b.start();
  await b.openToday();
  const page = await b.show('A', 'today-one');
  await b.evaluate(page, "window.onbeforeunload = () => 'stay', true");
  await b.show('A', 'pin-one');
  await b.setProfile('Workside');
  await until(() => b.said('Leave site?'), 'the page did not ask', 15000);
  await until(async () => (await b.tabs()).B?.includes('today-two'), 'the pages did not come to Workside');
  b.told = await b.contexts();  // (Gamma's pages, which tell Homeside's, are about to leave it)
  return {b, page};
}
async function hasTabs(b, A, B, when) {
  const expected = {A: [...A].sort(), B: [...B].sort()};
  await until(async () => JSON.stringify(await b.tabs().catch(() => null)) === JSON.stringify(expected), 'no', 30000, 500).catch(() => {});
  await pause(3000);
  const tabs = await b.still(() => b.tabs());
  assert.deepEqual(tabs, expected, `${when}: the tabs of each Profile are ${JSON.stringify(tabs)}, not ${JSON.stringify(expected)}`);
}
async function hasRows(b, side, space, rows, when) {
  const shown = await b.rowsIn(side, space);
  assert.deepEqual(shown, [...rows].sort(), `${when}: ${space} of ${PROFILE[side]} shows ${shown.join(', ')}`);
}
// Quit, and what the files say of the Spaces.
async function quitWith(b, A, B) {
  await b.quit();
  const disk = await b.disk(), all = JSON.stringify(disk);
  idsApart(disk, 'after the quit');
  assert.deepEqual(disk.A.spaces, A, `the Spaces in the file of Homeside — ${all}`);
  assert.deepEqual(disk.B.spaces, B, `the Spaces in the file of Workside — ${all}`);
  assert.deepEqual(disk.journal, [], `a move is still written down in Local State — ${all}`);
}
// The first Space, where the page is shown, moves while the question is still open.
async function leaveOpen(label) {
  const {b, page} = await asking(label);
  await hasTabs(b, HOMESIDE, WORKSIDE, 'after the move, while the page asks');
  await b.setProfile('Workside', 'Gamma');
  const A = ['zeta-pin', 'today-one'], B = [...WORKSIDE, ...STAYS.A];
  await hasTabs(b, A, B, 'after Gamma moved while the page still asks');
  await b.cdp.send('Target.activateTarget', {targetId: page.targetId});  // (the question is shown with its page)
  await b.answer('Leave site?', 'Cancel');
  await hasTabs(b, A, B, 'after Stay');
  await hasRows(b, 'B', 'Gamma', STAYS.A, 'after Stay');
  await hasRows(b, 'B', 'Alpha', ALPHA, 'after Stay');
  await hasRows(b, 'A', 'Zeta', A, 'after Stay');  // (the first Space now)
  await b.evaluate(page, 'window.onbeforeunload = null, true');
  await quitWith(b, ['Eta', 'Zeta'], ['Alpha', 'Beta', 'Delta', 'Gamma']);
  return 'it stayed in Homeside, and Workside has the one copy of the first move';
}
// Told to stay first; then another Space moves, then the one the page is in.
async function leaveStayed(label) {
  const {b} = await asking(label);
  await b.answer('Leave site?', 'Cancel');
  await hasTabs(b, HOMESIDE, WORKSIDE, 'after Stay');
  await hasRows(b, 'A', 'Gamma', [...STAYS.A, 'today-one'], 'after Stay');
  await hasRows(b, 'B', 'Alpha', ALPHA, 'after Stay');
  await b.setProfile('Workside', 'Zeta');
  await hasTabs(b, [...STAYS.A, 'today-one'], [...WORKSIDE, 'zeta-pin'], 'after another Space moved');
  assert.ok(!await b.said('Leave site?'), 'the page asked when another Space moved');
  await hasRows(b, 'A', 'Gamma', [...STAYS.A, 'today-one'], 'after another Space moved');
  await b.setProfile('Workside', 'Gamma');
  const asked = await until(() => b.said('Leave site?'), 'no', 15000).catch(() => null);
  if (asked) await b.answer('Leave site?', 'Leave');
  await hasTabs(b, [], [...WORKSIDE, 'zeta-pin', ...STAYS.A, 'today-one'], 'after the Space it was in moved');
  await hasRows(b, 'B', 'Gamma', [...STAYS.A, 'today-one'], 'after the Space it was in moved');
  await quitWith(b, ['Eta'], ['Alpha', 'Beta', 'Delta', 'Gamma', 'Zeta']);
  return `it went along with Gamma${asked ? ' (and asked again)' : ''}`;
}

// The check of the check: the files are damaged while the browser is not running, and the same looks that the cases make must fail, on the damage that was done (`shows`).
// The pages that a failure of the tabs' look says each Profile had.
const hadTabs = failed => JSON.parse(/the tabs of each Profile are (\{.*?\}), not/.exec(failed)?.[1] ?? 'null');
async function mustFail(b, owner, left, shows) {
  let failed = '';
  try {
    await b.start();
    const extra = await check(b, owner, 'after the damage', {left});
    await b.quit();
    await files(b, owner, 'after the damage', extra);
  } catch (error) { failed = error.message; }
  await b.quit().catch(() => {});
  assert.ok(shows(failed), `the check did not fail as it should: ${failed || 'it passed'}`);
  return 'it failed with: ' + failed.split('\n')[0].slice(0, 400);
}
// A finished move, then damaged.
async function control(label, damage, shows) {
  const b = await ready(label);
  await b.setProfile('Workside');
  await check(b, 'B', 'after the move', {walk: false});
  await b.quit();
  await damage(b);
  return mustFail(b, 'B', [], shows);
}
// A move cut short by a kill, then damaged: the look that tolerates what such a move may leave must still fail.
async function controlKilled(label, step, damage, shows) {
  const b = await endedAt(label, step);
  await damage(b);
  return mustFail(b, 'A', MOVING, shows);
}
const editPrefs = async (b, side, edit) => { const file = await b.prefsFile(side), value = JSON.parse(await readFile(file, 'utf8')); edit(value.crescent); await writeFile(file, JSON.stringify(value)); };
// A Profile loses a pin: from its list of pins, and its session, which would bring the tab back.
async function losePin(b, side, page) {
  await editPrefs(b, side, crescent => { crescent.kept_pins = crescent.kept_pins.filter(p => nameOf(p.url) !== page); });
  const folder = join(b.data, SIDES[side].folder);
  for (const name of await readdir(folder)) if (name.startsWith('Sessions')) await rm(join(folder, name), {recursive: true, force: true});
}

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
  'leave:open': leaveOpen,
  'leave:stayed': leaveStayed,
  'unwritable:B:held': label => newUnwritable(label, 'None'),
  'unwritable:B:held-read': label => newUnwritable(label, 'Read'),
  'unwritable:A:held': label => oldUnwritable(label, 'None', 'quit'),
  'unwritable:A:held-read': label => oldUnwritable(label, 'Read', 'quit'),
  'unwritable:A:held-read:freed': label => oldUnwritable(label, 'Read', 'freed'),
  'unwritable:A:held-read:kill': label => oldUnwritable(label, 'Read', 'kill'),
  'control:lost': label => control(label, b => losePin(b, 'B', 'pin-one'), failed => { const had = hadTabs(failed); return !!had && !had.A.includes('pin-one') && !had.B.includes('pin-one'); }),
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
  // The old Profile lacks a pin that the other has a copy of: the copy does not make up for it.
  'control:left:lost': label => controlKilled(label, 'space-written', b => losePin(b, 'A', 'pin-one'), failed => { const had = hadTabs(failed); return !!had && !had.A.includes('pin-one') && had.B.includes('pin-one'); }),
  // A copy that is not in the first Space of the other Profile.
  'control:left:elsewhere': label => controlKilled(label, 'space-registry', b => editPrefs(b, 'B', crescent => { crescent.kept_pins.push(pin(40, 'soup', uuid(4))); }),
    failed => failed.includes('the rows of the Spaces are') && failed.includes('"Delta":["delta-stays","soup"]')),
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
        if (!b.child) continue;  // (it failed with its browser ended: there is nothing to look at)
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
