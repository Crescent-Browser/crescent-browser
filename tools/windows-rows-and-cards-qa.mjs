// Copyright 2026 Crescent Authors. MIT License.
// Windows only. What pull requests #215 to #220 added, tried in the real browser with nothing on the screen: names that stay and what a closed pin is called, "Pin Current Page Below", one window after a crash,
// "New Tab" and folders named in their row, the extensions' icons in the page bar, the downloads list and its button, the Now Playing card and Go to Tab, what Ctrl+W leaves loaded, F7, and "New Tab Below".
// (chromium-pins-keep-names-qa.mjs is main's own check of much of it, on macOS; its pages, facts and cases are taken over here.) The browser is headless, so no window is shown. Its views are read and pressed
// through UI Automation and messages posted to its own windows (windows-uia-server.ps1: nothing moves the pointer, presses a real key or takes the focus), its pages through the debugger. A key with Ctrl is two
// posted messages read while this check's helper shares its input state with the window's thread. Sound goes to no device (--disable-audio-output: --mute-audio empties the samples before the browser listens to them,
// and no page is ever heard by it), and Chromium's handling of the computer's media keys is off.
// EVERY case starts a browser on a new data folder, and each such first start tries the Windows account with an empty password (Chromium's password_manager_util_win.cc): many in a few minutes lock the account.
// Synthetic loopback pages under *.test, throwaway data and configuration folders for every case.
// Usage: node tools/windows-rows-and-cards-qa.mjs <chrome.exe> [group,group]     The run's folder is left, to look at. It exits 1 when a check fails.
import assert from 'node:assert/strict';
import {mkdir, mkdtemp, readFile, readdir, stat, utimes, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {onlyLocalHosts, findTestBrowser} from './chromium-test-process.mjs';
import {say, TestBrowser, uia, until} from './windows-two-profiles.mjs';

if (process.platform !== 'win32' || !process.argv[2]) throw Error('Usage (Windows): node tools/windows-rows-and-cards-qa.mjs <chrome.exe> [group,group]');
const binary = await findTestBrowser(process.argv[2]);
const wanted = process.argv[3]?.split(',').filter(Boolean);
const run = await mkdtemp(join(tmpdir(), 'crescent-rows-cards-'));
assert.ok(/^[\x20-\x7e]+$/.test(run) && !run.includes(','), 'TEMP must be a plain ASCII path: ' + run);

// ======================================================================== the pages ========================================================================
// <site>.test/<path>, titled by the path, else the site. Each counts how often it was asked for.
const asked = {};
const capital = text => text[0].toUpperCase() + text.slice(1).replaceAll('-', ' ');

// Two minutes of a very quiet tone, as a WAV file: a page that plays it can be heard by the browser, and nothing comes out (there is no output device).
function tone(seconds) {
  const rate = 8000, data = rate * seconds, out = Buffer.alloc(44 + data);
  out.write('RIFF', 0); out.writeUInt32LE(36 + data, 4); out.write('WAVEfmt ', 8); out.writeUInt32LE(16, 16); out.writeUInt16LE(1, 20); out.writeUInt16LE(1, 22);
  out.writeUInt32LE(rate, 24); out.writeUInt32LE(rate, 28); out.writeUInt16LE(1, 32); out.writeUInt16LE(8, 34); out.write('data', 36); out.writeUInt32LE(data, 40);
  for (let i = 0; i < data; i++) out[44 + i] = (i >> 4) & 1 ? 129 : 127;
  return out;
}
const TONE = tone(120);

const PAGE = title => `<!doctype html><title>${title}</title><body style="font:16px sans-serif;padding:24px"><h1>${title}</h1><input id="t" style="position:fixed;left:24px;top:120px;width:300px;height:40px"><script>window.born=Math.random();
  function go(path,title){history.pushState({},'','/'+path);document.title=title;document.querySelector('h1').textContent=title}
  const said=[];addEventListener('keydown',e=>said.push(e.key));
  // guard(): the page asks before it is left; guard(false): it has a handler, and does not ask.
  function guard(asks=true){addEventListener('beforeunload',e=>{said.push('leaving?');if(asks){e.preventDefault();e.returnValue='x'}})}
  let sound;function play(){sound=new AudioContext();const o=sound.createOscillator(),g=sound.createGain();g.gain.value=.002;o.connect(g).connect(sound.destination);o.start()}
  </script>`;
// A page with a song: Media Session words, and the two track buttons.
const MEDIA = name => `<!doctype html><title>${capital(name)} player</title><body><h1>${capital(name)}</h1><audio id="a" src="/tone.wav" preload="auto"></audio><script>window.born=Math.random();const said=[];
  const a=document.getElementById('a');
  function play(){navigator.mediaSession.metadata=new MediaMetadata({title:${JSON.stringify(capital(name) + ' song')},artist:${JSON.stringify(capital(name) + ' artist')}});
    for(const k of ['previoustrack','nexttrack'])navigator.mediaSession.setActionHandler(k,()=>said.push(k));return a.play()}
  a.addEventListener('play',()=>said.push('play'));a.addEventListener('pause',()=>said.push('pause'));</script>`;

const slow = new Set();  // downloads that wait to be finished
const server = createServer((request, response) => {
  const site = request.headers.host.split('.')[0].split(':')[0], path = request.url.slice(1).split('?')[0];
  if (path === 'favicon.ico') { response.writeHead(204).end(); return; }
  if (path === 'tone.wav') {
    const range = /bytes=(\d*)-(\d*)/.exec(request.headers.range ?? '');
    const from = range?.[1] ? Number(range[1]) : 0, to = range?.[2] ? Number(range[2]) : TONE.length - 1;
    response.writeHead(range ? 206 : 200, {'content-type': 'audio/wav', 'accept-ranges': 'bytes', 'content-length': to - from + 1, ...(range ? {'content-range': `bytes ${from}-${to}/${TONE.length}`} : {})}).end(TONE.subarray(from, to + 1));
    return;
  }
  if (site === 'files' && path.startsWith('get/')) {
    const name = path.slice(4), body = 'synthetic file ' + name + '\n';
    response.writeHead(200, {'content-type': 'application/octet-stream', 'content-disposition': `attachment; filename="${name}"`, 'content-length': body.length}).end(body);
    return;
  }
  if (site === 'files' && path.startsWith('slow/')) {
    response.writeHead(200, {'content-type': 'application/octet-stream', 'content-disposition': `attachment; filename="${path.slice(5)}"`, 'content-length': 200000});
    response.write(Buffer.alloc(100000, 'a'));
    const held = {finish: () => { response.end(Buffer.alloc(100000, 'b')); slow.delete(held); }};
    slow.add(held);
    return;
  }
  if (site === 'moved' && !path) { response.writeHead(302, {location: 'http://landed.test/home'}).end(); return; }
  asked[`${site}/${path}`] = (asked[`${site}/${path}`] ?? 0) + 1;
  response.writeHead(200, {'content-type': 'text/html;charset=utf-8', 'cache-control': 'no-store'}).end(site.startsWith('media') ? MEDIA(site) : PAGE(capital(path || site)));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const port = server.address().port;

// ======================================================================== the Profiles ========================================================================
const id = (kind, n) => `0000000${kind}-0000-4000-8000-${String(n).padStart(12, '0')}`;
const SPACE = id(1, 1), OTHER = id(1, 2), BEYOND = id(1, 3), FOLDER = id(2, 1), DEEP = id(2, 2);
const PINS = [['tube'], ['moved'], ['news'], ['inner', FOLDER], ['deep', DEEP], ['deeper', DEEP], ['last'], ['song', '', true], ['mail', '', true], ['chat', '', true]];
const MAY_NOTIFY = ['chat', 'inner'];
const pinId = site => id(3, PINS.findIndex(([name]) => name === site) + 1);
const PROFILES = {A: {folder: 'Default', name: 'Person'}, B: {folder: 'Profile 1', name: 'Elsewhere'}};
const SECURE = [...MAY_NOTIFY, 'files', 'media-one', 'media-two', 'media-three', 'media-far'].map(site => `http://${site}.test`);

const allowed = sites => Object.fromEntries(sites.map(site => [`http://${site}.test:80,*`, {last_modified: '13400000000000000', setting: 1}]));

async function seed(data, {two = false, pins = PINS, downloads, prefs = {}} = {}) {
  const info = {};
  for (const side of two ? ['A', 'B'] : ['A']) {
    const {folder, name} = PROFILES[side];
    info[folder] = {name, is_using_default_name: false};
    await mkdir(join(data, folder), {recursive: true});
    const one = (fid, fname, parent_id, before_pin) => ({id: fid, name: fname, space_id: SPACE, parent_id, collapsed: false, before_pin, slot: parent_id ? 1 : 2});
    const crescent = side === 'A' ? {
      workspace_registry: {version: 1, spaces: [{id: SPACE, name: 'Home'}, {id: OTHER, name: 'Work'}]},
      sidebar_folders: {version: 1, folders: [one(FOLDER, 'Music', '', pins.length ? pinId('last') : ''), one(DEEP, 'Live', FOLDER, '')]},
      kept_pins: pins.map(([site, fold, favorite]) => ({id: pinId(site), url: `http://${site}.test/`, space: SPACE, title: capital(site), ...(fold ? {folder: fold} : {}), ...(favorite ? {favorite} : {})})),
    } : {workspace_registry: {version: 1, spaces: [{id: BEYOND, name: 'Beyond'}]}};
    await writeFile(join(data, folder, 'Preferences'), JSON.stringify({
      ...prefs, profile: {name, using_default_name: false, exit_type: 'Normal',
        content_settings: {exceptions: {notifications: allowed(MAY_NOTIFY), automatic_downloads: allowed(['files'])}}},
      ...(downloads ? {download: {default_directory: downloads, prompt_for_download: false, directory_upgrade: true}, savefile: {default_directory: downloads}} : {}),
      crescent: {onboarding: {completed: true}, auto_archive_hours: 0, peek: {new_tabs: false}, ...crescent},
    }));
  }
  await writeFile(join(data, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false}, profile: {info_cache: info, last_used: 'Default', ...(two ? {last_active_profiles: ['Profile 1', 'Default']} : {})}}));
}

// ======================================================================== the browser ========================================================================
const open = new Set();
let folderNumber = 0;
const words = new Set();  // every word of the interface that a window of the check has shown

const VK = {back: 8, tab: 9, return: 13, escape: 27, down: 40, f4: 115, f7: 118, f: 70, t: 84, w: 87, y: 89};

class Browser extends TestBrowser {
  // `addresses` are opened as tabs once the windows are there (a link on the command line would open in a Quick Window).
  static async fresh(label, options = {}) {
    const dir = join(run, `${++folderNumber} ${label}`), browser = new Browser();
    Object.assign(browser, {dir, name: label, data: join(dir, 'data'), config: join(dir, 'config'), log: join(dir, 'browser.log'), flags: join(dir, 'flags'), downloads: join(dir, 'downloads'), options});
    for (const folder of [browser.config, browser.flags, browser.downloads, join(dir, 'no other browsers')]) await mkdir(folder, {recursive: true});
    if (options.keys) await writeFile(join(browser.config, 'keybindings.toml'), options.keys);
    await seed(browser.data, {...options, downloads: browser.downloads});
    open.add(browser);
    await browser.start();
    for (const address of options.addresses ?? []) await browser.openTab(address);
    return browser;
  }
  get sides() { return this.options.two ? ['A', 'B'] : ['A']; }
  async start() {
    await this.launch(binary, {}, [
      this.options.output ?? '--disable-audio-output', '--autoplay-policy=no-user-gesture-required', '--disable-features=HardwareMediaKeyHandling',
      onlyLocalHosts([`MAP *.test 127.0.0.1:${port}`]), `--unsafely-treat-insecure-origin-as-secure=${SECURE}`,
      // (a browser without a window has a screen of 800 by 600, and popups stay on it; a case that asks where one opens needs a screen the window fits on)
      ...(this.options.screen ? [`--screen-info=${this.options.screen}`] : []),
      ...(this.options.extensions ? [`--load-extension=${this.options.extensions}`] : [])]);
    for (const side of this.sides) await until(async () => this.windowOf(side), async () => `no window of ${PROFILES[side].name}: ` + JSON.stringify(await this.windows()), 60000, 500);
    await this.still(async () => (await this.rows()).map(r => r.label), 40000);
  }
  async again(how) {
    await pause(1500);  // (the session is written half a second after a change)
    if (how === 'kill') await this.kill(); else await this.quit();
    await this.start();
    return this;
  }
  async end() { await this.kill().catch(() => {}); open.delete(this); }

  // ---- windows and their parts ----
  async elements(window) {
    const found = await super.elements(window);
    for (const e of found) { if (e.label) words.add(e.label); if (e.help) words.add(e.help); }
    return found;
  }
  // The window of a Profile: it has the sidebar's footer, and (with two Profiles) its name ends in the Profile's.
  async windowOf(side = 'A') {
    const all = await this.windows();
    if (all.some(w => w.id === this.windowIds[side])) return this.windowIds[side];
    for (const window of all) {
      const parts = await this.elements(window.id);
      if (!parts.some(e => e.role === 'Button' && e.label === 'Create new…')) continue;
      if (this.options.two && !parts.some(e => e.label.endsWith(' - Crescent - ' + PROFILES[side].name))) continue;
      return this.windowIds[side] = window.id;
    }
    return null;
  }
  async parts(side = 'A') { return this.elements(await this.windowOf(side)); }
  // Every part of every window: menus, dialogs and bubbles are windows of their own.
  async everything() {
    const out = [];
    for (const w of await this.windows()) out.push(...(await this.elements(w.id)).map(e => ({...e, window: w.id, rect: w})));
    return out;
  }
  async find(test, what, ms = 10000, side = 'A') {
    let last = [];
    return until(async () => (last = await this.parts(side)).find(test), () => `no ${what} in: ` + [...new Set(last.filter(e => e.label).map(e => e.role + ' ' + e.label))].join(' | ').slice(0, 3000), ms);
  }
  async anywhere(test, what, ms = 10000) {
    let last = [];
    return until(async () => (last = await this.everything()).find(test), () => `no ${what} in: ` + [...new Set(last.filter(e => e.label).map(e => e.role + ' ' + e.label))].join(' | ').slice(0, 3000), ms);
  }
  async press(name, role, side = 'A') {
    const window = await this.windowOf(side);
    return this.invoke(name, role, [window]);
  }
  // A look that says the same twice in a row.
  async still(look, ms = 30000, between = 700) {
    let last = '';
    return until(async () => {
      const now = await look(), text = JSON.stringify(now), same = text === last;
      last = text;
      return same && {now};
    }, () => 'it did not stop changing: ' + last.slice(0, 1500), ms, between).then(x => x.now);
  }

  // ---- the sidebar ----
  // The rows and tiles of the sidebar, top to bottom: {label, name, y, x, width}.
  async rows(side = 'A') {
    const parts = await this.parts(side);
    return parts.filter(e => e.role === 'TabItem' && e.frame && e.frame.width > 12)
      .map(e => ({...e, name: rowName(e.label)})).sort((a, b) => a.frame.y - b.frame.y || a.frame.x - b.frame.x);
  }
  async names(side = 'A') { return (await this.rows(side)).map(r => r.name); }
  async row(name, side = 'A', ms = 10000) {
    let last = [];
    return until(async () => (last = await this.rows(side)).find(r => r.name === name || r.name === '/ ' + name), () => `no row “${name}” among ${last.map(r => r.label).join(' | ')}`, ms);
  }
  // A click or a right click on the row or tile, where it is: posted to the window (the pointer is not moved). A row has no "press" of its own for a screen reader, and its words change (the memory it uses).
  async pointAt(what, row, side = 'A') {
    const {x, y, width, height} = row.frame;
    await uia.ask({do: 'mouse', what, window: await this.windowOf(side), x: Math.round(x + width / 2), y: Math.round(y + Math.min(height / 2, 14))});
  }
  async click(name, side = 'A') {
    const row = await this.row(name, side);
    await this.pointAt('click', row, side);
    await pause(900);
    return row;
  }
  // The sidebar's pinned part and Today, top to bottom, folders as "Music/".
  async outline(side = 'A') {
    const parts = await this.parts(side);
    return parts.filter(e => e.frame && (e.role === 'TabItem' && e.frame.width > 120 || /^(Collapse|Expand) folder: /.test(e.label)))
      .sort((a, b) => a.frame.y - b.frame.y).map(e => /folder: /.test(e.label) ? e.label.replace(/^.*?folder: /, '').replace(/,.*/, '') + '/' : rowName(e.label));
  }
  async dismissMenus() {
    for (let tries = 0; tries < 3; tries++) {
      const own = Object.values(this.windowIds);
      const menus = [];
      for (const w of await this.windows()) if (!own.includes(w.id) && (await this.elements(w.id)).some(e => e.role === 'MenuItem')) menus.push(w.id);
      if (!menus.length) return;
      for (const window of [...menus, await this.windowOf('A')]) await uia.ask({do: 'key', window, vk: VK.escape}).catch(() => {});
      await pause(500);
    }
  }
  // The menu of a row: its items {label, enabled, window, role}.
  async menu(name, {side = 'A'} = {}) {
    await this.dismissMenus();
    await this.pointAt('right', await this.row(name, side), side);
    return until(async () => { const items = await this.items(); return items.length && items; }, `no menu of “${name}”`, 8000);
  }
  async items() {
    const own = Object.values(this.windowIds), out = [];
    for (const w of await this.windows()) {
      if (own.includes(w.id)) continue;
      for (const e of await this.elements(w.id)) if (/^(MenuItem|CheckBox|RadioButton)$/.test(e.role)) out.push({label: e.label, enabled: e.enabled, role: e.role, window: w.id});
    }
    return out;
  }
  // Chooses an item of the open menu. An item's label may carry its key after it ("New Tab Below", "New Tab Ctrl+T").
  async choose(text) {
    let items = [];
    const found = await until(async () => (items = await this.items()).find(i => i.label === text || i.label.startsWith(text + ' Ctrl') || i.label.startsWith(text + '\t')), () => `the menu has no “${text}”: ` + items.map(i => i.label).join(', '), 8000);
    await uia.ask({do: 'invoke', window: found.window, name: found.label, role: found.role});
    await pause(900);
    return found;
  }
  async menuThen(name, item, options) { await this.menu(name, options); await this.choose(item); }
  async closeMenu() { await this.dismissMenus(); }

  // ---- pages ----
  async openTab(address) {
    const window = await this.windowOf('A');
    await this.chord('t', ['ctrl']);
    const field = await this.anywhere(e => e.role === 'Edit' && e.label === 'Search or Enter URL', 'the command bar');
    await uia.ask({do: 'value', window: field.window, name: field.label, role: 'Edit', text: address});
    await pause(500);
    await uia.ask({do: 'key', window: field.window, vk: VK.return});
    await until(async () => (await this.pages()).some(t => t.url === address || t.url === address + '/') && this.inPage(address.replace('http://', '').replace('.test', '').replace(/\/$/, ''), 'document.readyState === "complete"'), `${address} did not open`, 15000);
    await pause(800);
    return window;
  }
  siteUrl(where) { return where.includes('/') ? url => url === 'http://' + where.replace('/', '.test/') : url => url.startsWith(`http://${where}.test/`); }
  // In a loaded page of `where` (a site, or a site and a path), else undefined: a page that is not loaded is listed all the same, and answers nothing.
  async inPage(where, expression) {
    const matches = this.siteUrl(where);
    for (const target of (await this.pages()).filter(t => matches(t.url))) {
      let session;
      try {
        session = (await this.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
        const answer = await Promise.race([this.cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true, awaitPromise: true}, session), pause(1500)]);
        if (answer?.result?.value !== undefined) return answer.result.value;
      } catch {} finally { if (session) await this.cdp.send('Target.detachFromTarget', {sessionId: session}).catch(() => {}); }
    }
    return undefined;
  }
  // What a page is, now: loaded.
  async ready(site) { return until(async () => this.inPage(site, `document.readyState==='complete'&&window.born`), 'the page of ' + site + ' did not load', 20000); }
  // The address of the page the window shows ("" for none of ours).
  async shown() {
    for (const t of await this.pages()) if (/\.test/.test(t.url) && await this.inPage(t.url.replace('http://', '').replace('.test', ''), 'document.visibilityState') === 'visible') return t.url.replace('http://', '').replace('.test', '');
    return '';
  }
  async goOn(site, path) { await this.inPage(site, `location.href='/${path}'`); await until(() => this.inPage(site, `document.readyState==='complete'&&location.pathname==='/${path}'`), 'the page ' + path); await pause(600); }
  // A click and letters into the page's text field, as the debugger presses them (what a page counts as the person's own).
  async input(site, text = '') {
    const target = (await this.pages()).find(t => this.siteUrl(site)(t.url));
    assert.ok(target, 'no tab of ' + site);
    const session = (await this.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
    const at = {x: 60, y: 140, button: 'left', clickCount: 1};
    await this.cdp.send('Input.dispatchMouseEvent', {type: 'mousePressed', ...at}, session);
    await this.cdp.send('Input.dispatchMouseEvent', {type: 'mouseReleased', ...at}, session);
    for (const char of text) {
      const code = char.toUpperCase().charCodeAt(0);
      await this.cdp.send('Input.dispatchKeyEvent', {type: 'rawKeyDown', windowsVirtualKeyCode: code, key: char}, session);
      await this.cdp.send('Input.dispatchKeyEvent', {type: 'char', text: char, key: char}, session);
      await this.cdp.send('Input.dispatchKeyEvent', {type: 'keyUp', windowsVirtualKeyCode: code, key: char}, session);
    }
    await this.cdp.send('Target.detachFromTarget', {sessionId: session});
    await pause(500);
  }

  // ---- keys, posted to the window ----
  async key(name, side = 'A') { await uia.ask({do: 'key', window: await this.windowOf(side), vk: VK[name]}); await pause(500); }
  async chord(name, modifiers, side = 'A') { await uia.ask({do: 'chord', window: await this.windowOf(side), vk: VK[name], modifiers}); await pause(500); }
  async closeKey(side = 'A') { await this.chord('w', ['ctrl'], side); await pause(900); }

  async prefs(side = 'A') { return JSON.parse(await readFile(join(this.data, PROFILES[side].folder, 'Preferences'), 'utf8')); }
  async keptPins() { return (await this.prefs()).crescent.kept_pins; }
  // The questions "Leave site?" (and other dialogs) of the page of `site`, heard where the browser is about to show one.
  async questions(site) {
    const target = (await this.pages()).find(t => this.siteUrl(site)(t.url));
    const session = (await this.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
    await this.cdp.send('Page.enable', {}, session);
    return {
      // The words of a "Leave site?" question that any window shows.
      shown: async () => (await this.everything()).filter(e => /Leave site\?|Changes you made may not be saved/.test(e.label)).map(e => e.label),
      close: () => this.cdp.send('Target.detachFromTarget', {sessionId: session}).catch(() => {}),
    };
  }
}

// "Open pin: Tube - Pinned" is the row "Tube".
function rowName(label) {
  return label.replace(/^Open (pin|tab|Favorite|imported page|snoozed tab): /, '')
    .replace(/( - |, )(Memory usage|Pinned|Audio|Unloaded|Away from|Left view|Right view|Playing|Muted|High memory|playing|audio|muted|unloaded|a tab in it|wants attention|Current tab|Selected).*$/i, '');
}

// ======================================================================== the checks ========================================================================
const results = [];
let group = '';
function check(name, pass, note = '') {
  const text = pass === true ? '' : String(JSON.stringify(note === '' ? pass : note));
  results.push({group, name, pass: pass === true, note: text});
  say(`${pass === true ? 'pass' : 'FAIL'}  ${group}: ${name}${text ? '  -> ' + text.slice(0, 2000) : ''}`);
}
const has = (names, name) => names.includes(name) || names.includes('/ ' + name) || names;
const occurrences = (names, name) => names.filter(n => n === name || n === '/ ' + name).length;

const groups = {};

// ---- A look around, for whoever writes a check: what the parts of a window are called. Not part of a run unless asked for. ----
groups.probe = async () => {
  const b = await Browser.fresh('probe', {addresses: ['http://today.test/']});
  const dump = async what => {
    console.log('==== ' + what);
    for (const w of await b.windows()) console.log(`-- [${w.title}] ${w.width}x${w.height} at ${w.x},${w.y} visible=${w.visible}\n` + (await b.elements(w.id)).filter(e => e.label).map(e => `   ${e.role} "${e.label}"${e.enabled ? '' : ' (off)'}${e.value ? ' =' + e.value : ''} ${e.frame ? `@${Math.round(e.frame.x)},${Math.round(e.frame.y)} ${Math.round(e.frame.width)}x${Math.round(e.frame.height)}` : ''}`).join('\n'));
  };
  await dump('start');
  await b.menu('Tube'); await dump('menu of a pin'); await b.closeMenu();
  await b.menu('Today'); await dump('menu of a Today tab'); await b.closeMenu();
};

// ---- helpers of the checks ----
const TODAY = 'http://today.test/';
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
// A check that waits for what it asks about, at most `ms`; the note is what was there instead.
async function soon(name, look, ms = 6000) {
  let last;
  const pass = await until(async () => (last = await look()) === true, 'no', ms, 300).catch(() => false);
  check(name, pass === true, last);
}
// What a field in a row says, set as a whole: letters posted to a hidden window reach no native field (it has no input method while its window is not the one in use); keys such as Return and Escape do.
async function setName(b, text, label = 'Tab name', side = 'A') {
  await uia.ask({do: 'value', window: await b.windowOf(side), name: label, role: 'Edit', text});
  await until(async () => (await b.parts(side)).find(e => e.role === 'Edit' && e.label === label)?.value === text, async () => 'the name is not in the field: ' + JSON.stringify((await b.parts(side)).filter(e => e.role === 'Edit').map(e => [e.label, e.value])), 6000);
}
// Renamed through the row's menu: a field opens in the row, and Return keeps what it says. A Favorite's tile has no room for a field: the menu opens a dialog for it.
async function rename(b, name, to, pinned = true) {
  await b.menu(name);
  await b.choose(pinned ? 'Rename Pinned Tab…' : 'Rename Tab…');
  const field = await b.anywhere(e => e.role === 'Edit' && /^(Tab name|Pinned tab name)$/.test(e.label), 'the name field', 8000);
  await pause(900);
  if (field.label === 'Tab name') {
    await setName(b, to);
    await b.key('return');
  } else {
    await uia.ask({do: 'value', window: field.window, name: field.label, role: 'Edit', text: to});
    await pause(500);
    await uia.ask({do: 'invoke', window: field.window, name: 'Save', role: 'Button'});
  }
  await pause(700);
}
// The "−" of the pinned row in front, pressed as a screen reader presses it. A click posted to the window does not reach it (the same press by UI Automation does what it says), and on a row that is not in
// front the button only comes with a pointer that stays, which a window never shown does not have. A real press is covered by RowCardTest.TheButtonOfAPinClosesItsPageThenRemovesThePin
// (chromium/crescent/row_card_interactive_uitest.cc).
async function minus(b, name) {
  const row = await b.row(name), window = await b.windowOf('A');
  const button = await b.find(e => /^(Remove Pin|Close and Keep Pinned)$/.test(e.label) && e.frame && Math.abs(e.frame.y - row.frame.y) < 12, 'the "−" of the row', 6000);
  await uia.ask({do: 'invoke', window, name: button.label, role: 'Button'});
  await pause(1100);
}
// The Spaces page: the Library's button, then "Spaces".
async function spacesPage(b, side = 'A') {
  await until(async () => {
    const parts = await b.parts(side);
    if (parts.some(e => e.label.startsWith('Show Space: '))) return true;
    const nav = parts.find(e => e.role === 'Button' && e.label === 'Spaces') ?? parts.find(e => e.role === 'Button' && /^(Library|Downloads)/.test(e.label));
    if (nav) await uia.ask({do: 'invoke', window: await b.windowOf(side), name: nav.label, role: 'Button'}).catch(() => {});
    await pause(900);
    return false;
  }, 'the Spaces page did not open', 20000);
  await pause(600);
  return b.parts(side);
}
// What the rows and tiles of the cards say.
const cardNames = parts => parts.filter(e => /^Open (pin|tab|Favorite|imported page): /.test(e.label)).map(e => rowName(e.label));
async function leaveSpacesPage(b) {
  await b.press('Back to Browser', 'Button');
  await b.row('Tube').catch(() => {});
  await pause(500);
}
// The command bar's field, when it is open.
const barField = async b => (await b.everything()).find(e => e.role === 'Edit' && e.label === 'Search or Enter URL' && e.frame);
async function typeAddress(b, field, address) {
  await uia.ask({do: 'value', window: field.window, name: field.label, role: 'Edit', text: address});
  await pause(600);
  await uia.ask({do: 'key', window: field.window, vk: VK.return});
  await pause(1500);
}
async function closeBar(b) {
  const field = await barField(b);
  if (!field) return;
  await uia.ask({do: 'key', window: field.window, vk: VK.escape});
  await until(async () => !(await barField(b)), 'the command bar did not close', 5000).catch(() => {});
  await pause(400);
}
const isTop = async (b, items) => items[0]?.label.replace(/ Ctrl.*$/, '');
const space = async (b, side = 'A') => (await b.parts(side)).find(e => e.label.startsWith('Space: '))?.label.slice(7);
async function toSpace(b, name, side = 'A') {
  const button = await b.find(e => e.role === 'Button' && e.label.startsWith(`Switch to ${name}`), `footer button of ${name}`, 10000, side);
  await uia.ask({do: 'invoke', window: await b.windowOf(side), name: button.label, role: 'Button'});
  await pause(1500);
}
// The pages of a Space of another Profile come in that Profile's window: it takes over this one's place.
async function toOtherProfile(b, side, name, from) {
  await toSpace(b, name, from);
  await until(async () => b.windowOf(side), 'the window of ' + PROFILES[side].name, 30000, 500);
  await pause(1500);
}
// Which pages say that they are on screen: the page in front of a window that is shown. (A headless window is never on the computer's screen; the browser's own word for shown and hidden reaches the page.)
async function visiblePages(b) {
  const out = [];
  for (const t of await b.pages()) if (/\.test/.test(t.url)) {
    const where = t.url.replace('http://', '').replace('.test', '');
    if (await b.inPage(where, 'document.visibilityState') === 'visible') out.push(where);
  }
  return out.sort();
}

// ================================================================ #215: names that stay ================================================================
groups.names = async () => {
  const b = await Browser.fresh('names', {addresses: [TODAY]});
  await b.click('Today');
  await rename(b, 'Today', 'my page', false);
  check('a Today tab: renamed', has(await b.names(), 'my page'));
  await b.goOn('today', 'some-video'); check('a Today tab: on another page', has(await b.names(), 'my page'));
  await b.inPage('today', `go('next','Next video')`); await pause(800); check('a Today tab: the page changes itself', has(await b.names(), 'my page'));
  await b.click('Tube'); await rename(b, 'Tube', 'my videos'); await b.goOn('tube', 'some-video'); check('a pin: renamed, on another page', has(await b.names(), 'my videos'));
  await b.click('Song'); await rename(b, 'Song', 'radio'); await b.goOn('song', 'track'); check('a Favorite: renamed, on another page', has(await b.names(), 'radio'));
  const all = ['my page', 'my videos', 'radio'];
  const cards = async when => {
    const said = cardNames(await spacesPage(b));
    check(`the cards of the Spaces page, ${when}: the names somebody gave`, all.every(n => said.some(s => s === n || s === '/ ' + n)) || said);
    await leaveSpacesPage(b);
  };
  await cards('before a start');
  for (const how of ['quit', 'kill']) {
    await b.again(how);
    const now = await b.names();
    check(`after a ${how}: every name is there, once`, all.every(n => occurrences(now, n) === 1) || now);
    await cards(`after a ${how}`);
  }
};

// ============================================================ #215: what a closed pin is called ============================================================
groups.titles = async () => {
  const b = await Browser.fresh('titles', {addresses: [TODAY]});
  const closed = async (site, name, what) => {
    await b.closeKey();
    let names;
    await soon(`${site}: ${what}`, async () => (names = await b.names()).includes(name) && await b.inPage(site, 'window.born') === undefined || names);
  };
  await b.click('Tube'); await b.ready('tube'); await b.goOn('tube', 'some-video');
  check('a pin open on another page says that page', has(await b.names(), 'Some video'));
  await closed('tube', 'Tube', 'gone to another page, then Ctrl+W: its own page’s title');
  await b.click('Tube'); await b.ready('tube'); await b.inPage('tube', `go('next','Next video')`); await pause(800); await closed('tube', 'Tube', 'the page went on by itself, then Ctrl+W');
  await b.click('Tube'); await b.ready('tube'); await b.inPage('tube', `document.title='First the title'`); await pause(100); await b.inPage('tube', `go('later','First the title')`); await pause(800); await closed('tube', 'Tube', 'it went on by itself, its title first');
  await b.click('Tube'); await b.ready('tube'); await b.inPage('tube', `document.title='(3) Tube'`); await pause(1500); await b.goOn('tube', 'more'); await closed('tube', '(3) Tube', 'the title its own page had last');
  await b.click('(3) Tube'); await b.ready('tube'); await b.goOn('tube', 'other'); await minus(b, 'Other');
  await soon('gone to another page, then "−": its own page’s title', async () => (await b.names()).includes('Tube') && await b.inPage('tube', 'window.born') === undefined || await b.names());
  await b.click('Deep'); await b.ready('deep'); await b.goOn('deep', 'concert'); await closed('deep', 'Deep', 'in a folder in a folder');
  await b.click('Moved'); await b.ready('landed'); await b.goOn('landed', 'elsewhere'); await b.closeKey();
  await soon('an address that leads to another: what it leads to is its page', async () => (await b.names()).includes('Home') || await b.names());
  await b.click('Song'); await b.ready('song'); await b.goOn('song', 'track'); check('a Favorite open on another page says that page', (await b.names()).includes('/ Track') || (await b.names()).includes('Track') || await b.names());
  await closed('song', 'Song', 'a Favorite closed with Ctrl+W on another page: its own page');
  await b.click('Song'); await b.ready('song'); await b.goOn('song', 'track'); await b.menuThen('Track', 'Unload Tab');
  await soon('a Favorite unloaded by "Unload Tab" on another page: its own page', async () => (await b.names()).includes('Song') && await b.inPage('song', 'window.born') === undefined || await b.names());
  const all = ['Tube', 'Deep', 'Home', 'Song', 'News', 'Mail'], none = ['Some video', 'Next video', 'First the title', 'More', 'Concert', 'Elsewhere', 'Track', 'Story'];
  const right = names => all.every(n => names.includes(n)) && !none.some(n => names.some(m => m.endsWith(n))) || names;
  await b.click('News'); await b.ready('news'); await b.goOn('news', 'story');  // (open on another page when the browser stops)
  for (const how of ['quit', 'kill']) {
    await b.again(how);
    if ((await b.names()).some(n => n.endsWith('Story'))) {  // (the page in front comes back open: closed, it says its own)
      await b.click('Today'); await b.click('/ Story').catch(() => b.click('Story')); await b.ready('news'); await b.closeKey();
    }
    await soon(`after a ${how}: every pin says its own page`, async () => right(await b.names()));
    const said = cardNames(await spacesPage(b));
    check(`after a ${how}: the cards of the Spaces page say the same`, right(said));
    await leaveSpacesPage(b);
    const kept = (await b.keptPins()).map(k => k.title);
    check(`after a ${how}: what the Profile keeps`, !none.some(n => kept.includes(n)) && kept.includes('Deep') && kept.includes('News') || kept);
    if (how === 'quit') { await b.click('News'); await b.ready('news'); await b.goOn('news', 'story'); }
  }
};

// ================================================================ #215: Pin Current Page Below ================================================================
groups.below = async () => {
  const b = await Browser.fresh('below', {addresses: [TODAY]});
  const item = 'Pin Current Page Below';
  let items = await b.menu('Tube');
  check('a pin on its own page: the item is there, greyed', items.some(i => i.label === item && !i.enabled) || items.map(i => i.label + (i.enabled ? '' : ' (off)')));
  await b.closeMenu();
  items = await b.menu('Song');
  check('a Favorite: no such item', !items.some(i => i.label === item) || items.map(i => i.label));
  await b.closeMenu();
  items = await b.menu('Today');
  check('a Today tab: no such item', !items.some(i => i.label === item) || items.map(i => i.label));
  await b.closeMenu();
  await b.click('Deep'); await b.ready('deep'); await rename(b, 'Deep', 'live set');
  // `follows`: what comes after the new row.
  for (const [site, name, path, follows] of [['deep', 'live set', 'concert', 'Deeper'], ['news', 'News', 'story', 'Music/'], ['inner', 'Inner', 'album', 'Live/'], ['last', 'Last', 'end-page', undefined]]) {
    await b.click(name); await b.ready(site); await b.goOn(site, path);
    const born = await b.inPage(`${site}/${path}`, 'window.born'), loads = asked[`${site}/${path}`], title = capital(path);
    const shownAs = site === 'deep' ? name : title;
    const found = (await b.menu(shownAs)).find(i => i.label === item);
    check(`${site}: on another page the item can be chosen`, !!found?.enabled || found);
    await b.choose(item);
    let rows;
    await soon(`${site}: the new pin is right below, at its level`, async () => {
      rows = (await b.outline()).map(r => r.replace(/^\/ /, ''));
      const at = rows.indexOf(title);
      return at > 0 && rows[at - 1] === name && (follows ? rows[at + 1] === follows : !rows.slice(at + 1).some(r => ['Tube', 'Deeper', 'Music/'].includes(r))) || rows;
    });
    const now = await b.inPage(`${site}/${path}`, 'window.born'), shown = await b.shown();
    check(`${site}: the live page stays in front and is not loaded again`, born !== undefined && now === born && asked[`${site}/${path}`] === loads && shown === `${site}/${path}` || {born, now, loads, then: asked[`${site}/${path}`], shown});
  }
  const before = asked['deep/'];
  await b.click('live set'); await b.ready('deep');
  check('the pin it was: opened again at its own address, with its name', asked['deep/'] === before + 1 && await b.shown() === 'deep/' && (await b.names()).includes('live set') || {shown: await b.shown(), names: await b.names()});
  await b.click('Concert'); await b.closeKey();
  await soon('the new pin closed with Ctrl+W stays', async () => (await b.names()).includes('Concert') || await b.names());
  await b.click('Concert'); await b.ready('deep/concert'); check('… and opens its page', await b.shown() === 'deep/concert' || await b.shown());
  const trim = rows => JSON.stringify(rows.filter(r => r !== 'Today').map(r => r.replace(/^\/ /, '')));
  const outline = trim(await b.still(() => b.outline()));
  const list = async () => (await b.keptPins()).map(k => `${k.id === pinId(k.url.match(/\/\/(\w+)/)[1]) ? 'own' : 'new'} ${k.url} ${k.name ?? ''} ${k.folder ?? ''}`).sort();
  let saved;
  for (const how of ['quit', 'kill']) {
    await b.again(how);
    await soon(`after a ${how}: the same rows in the same order`, async () => trim(await b.outline()) === outline || {before: JSON.parse(outline), now: await b.outline()}, 15000);
    if (!saved) {
      saved = await list();
      check('saved: every pin at its own address with its name, and the new ones', saved.length === PINS.length + 4 && saved.includes(`own http://deep.test/ live set ${DEEP}`) && saved.includes(`new http://deep.test/concert  ${DEEP}`) && saved.includes(`new http://inner.test/album  ${FOLDER}`) || saved);
    } else check(`after a ${how}: the same pins saved`, same(await list(), saved) || await list());
  }
};

// ================================================== #215: after a kill with several Profiles, one window ==================================================
groups.onewindow = async () => {
  const b = await Browser.fresh('onewindow', {two: true});
  const shownNow = async () => (await visiblePages(b)).join();
  // A page in each Profile's window.
  await b.openTab('http://alpha.test/');
  await toOtherProfile(b, 'B', 'Beyond', 'A');
  {
    await uia.ask({do: 'chord', window: await b.windowOf('B'), vk: VK.t, modifiers: ['ctrl']});
    const field = await until(() => barField(b), 'the command bar of the other Profile', 10000);
    await typeAddress(b, field, 'http://beta.test/');
    await b.ready('beta');
  }
  await soon('the window of the Profile in front has taken over: its page alone is on screen', async () => await shownNow() === 'beta/' || await shownNow(), 10000);
  for (const [side, page, from] of [['B', 'beta/', null], ['A', 'alpha/', 'B']]) {
    if (from) { await toOtherProfile(b, side, 'Home', from); await soon(`switched back: ${page} alone is on screen`, async () => await shownNow() === page || await shownNow(), 10000); }
    // Three starts in a row that each stop within a minute make the browser ask before it brings the pages back (and then every window is there with its
    // question): a quit ends the row.
    if (from) await b.again('quit');
    for (let start = 1; start <= 2; start++) {
      await pause(1500);
      await b.kill();
      await b.start();
      await pause(5000);  // (Chromium brings a window to the front again at the end of a start)
      const shown = await shownNow(), windows = await b.windows();
      check(`after a kill with ${PROFILES[side].name} in front (${start}): one window comes back to the screen, that of ${PROFILES[side].name}`, shown === page || {shown, windows: windows.map(w => [w.title, w.visible])});
    }
  }
};

// ======================================================= #216: "New Tab" in the Space's menu =======================================================
groups.spacemenu = async () => {
  const b = await Browser.fresh('spacemenu', {addresses: [TODAY]});
  const pagesNow = async () => (await b.pages()).map(t => t.url).filter(u => !u.startsWith('chrome-untrusted:')).sort();
  const tried = async (where, open, expect) => {
    await b.dismissMenus();
    const before = await pagesNow();
    await open();
    const items = await until(async () => { const i = await b.items(); return i.length && i; }, 'no menu at ' + where, 8000).catch(() => []);
    check(`${where}: "New Tab" is the first item of the Space's menu`, (await isTop(b, items)) === 'New Tab' || items.map(i => i.label));
    if (!items.length) return;
    await b.choose('New Tab');
    const field = await until(() => barField(b), 'no dialog', 8000).catch(() => null);
    check(`${where}: it opens the New Tab dialog`, !!field);
    if (expect) await expect(before);
    await closeBar(b);
    check(`${where}: Escape closes it and no page is left`, !(await barField(b)));
  };
  const main = await b.windowOf('A');
  await tried('the Space’s title', () => b.press('Space options: Home', 'Button'));
  const tube = await b.row('Tube'), foot = (await b.parts()).find(e => e.label === 'Create new…');
  await tried('empty ground of the sidebar', () => uia.ask({do: 'mouse', what: 'right', window: main, x: Math.round(tube.frame.x + tube.frame.width / 2), y: Math.round(foot.frame.y - 60)}));
  const other = (await b.parts()).find(e => e.role === 'Button' && e.label.startsWith('Switch to Work'));
  await tried('the icon of a Space the window does not show', () => uia.ask({do: 'rightclick', window: main, name: other.label, role: 'Button'}),
    async () => soon('… the window went to that Space', async () => await space(b) === 'Work' || await space(b)));
  await toSpace(b, 'Home');
  // On a card the Spaces page stays where it is (space_menu.cc: NewTabOnSpacesPage returns before the menu's own action), and the window goes to the card's Space behind it (library_views.cc NewTabOfCard:
  // SwitchSpace(…, /*blank=*/true), then StayOnSpacesPage, which leaves the page of the same window alone). The sidebar, and its "Space: …", is seen after "Back to Browser".
  const onPage = async () => (await b.parts()).some(e => e.role === 'Button' && e.label === 'Back to Browser');
  const onCard = () => b.press('Space options: Work', 'Button');
  await spacesPage(b);
  await tried('a card of the Spaces page', onCard, async () => soon('… asked on a card, the Spaces page stays', async () => await onPage() || (await b.parts()).map(e => e.label).filter(Boolean)));
  await leaveSpacesPage(b);
  await soon('… and the window is in the card’s Space behind it', async () => await space(b) === 'Work' || await space(b));
  // A page chosen there lands in the card's Space.
  await toSpace(b, 'Home');
  await spacesPage(b);
  await b.dismissMenus();
  await onCard();
  await b.choose('New Tab');
  await typeAddress(b, await until(() => barField(b), 'no dialog', 8000), 'http://carded.test/');
  await b.ready('carded');
  if (await onPage()) await leaveSpacesPage(b);
  await soon('a page chosen from a card’s "New Tab" is in that Space', async () => await space(b) === 'Work' && (await b.names()).includes('Carded') || {space: await space(b), rows: await b.names()});
  await toSpace(b, 'Home');
  check('… and not in the Space the window showed before', !(await b.names()).includes('Carded') || await b.names());
};

// ================================================ #216: folders named in their row, a card's own names ================================================
groups.folders = async () => {
  const b = await Browser.fresh('folders', {addresses: [TODAY]});
  const saved = async () => (await b.prefs()).crescent.sidebar_folders.folders;
  const field = async () => (await b.parts()).find(e => e.role === 'Edit' && e.label === 'Folder name');
  const made = async (how, open, {type, key, expect}) => {
    const before = (await b.still(() => b.outline())).filter(r => r.endsWith('/'));
    await open();
    const found = await until(field, 'no name field in the row', 8000).catch(() => null);
    const asking = (await b.everything()).filter(e => e.role === 'Edit' && e.window !== b.windowIds.A).map(e => e.label);
    check(`${how}: the name field opens in the row, and no dialog asks`, !!found && !asking.length || {found: !!found, asking});
    if (!found) return;
    check(`${how}: the field is empty`, !found.value || found.value);
    if (type) await setName(b, type, 'Folder name');
    await b.key(key);
    await soon(`${how}: ${key === 'return' ? 'Return' : 'Escape'} ends the naming, the folder is “${expect}”`, async () => {
      const rows = (await b.outline()).filter(r => r.endsWith('/'));
      return !(await field()) && rows.filter(r => r === expect + '/').length === before.filter(r => r === expect + '/').length + 1 || {rows, before};
    });
  };
  const fromPlus = () => (async () => { await b.press('Create new…', 'Button'); await until(async () => (await b.items()).length, 'no "+" menu', 8000); await b.choose('New Folder'); })();
  const fromTitle = () => (async () => { await b.press('Space options: Home', 'Button'); await until(async () => (await b.items()).length, 'no Space menu', 8000); await b.choose('New Folder'); })();
  await made('New Folder (Space menu), a name typed', fromTitle, {type: 'Reading list', key: 'return', expect: 'Reading list'});
  await made('New Folder ("+" menu), Escape', fromPlus, {key: 'escape', expect: 'New Folder'});
  await made('New Folder, typed and then Escape', fromPlus, {type: 'Never', key: 'escape', expect: 'New Folder'});
  await made('New Folder, Return with nothing typed', fromPlus, {key: 'return', expect: 'New Folder'});
  await made('"New Folder Below" a pin', () => b.menuThen('News', 'New Folder Below'), {type: 'Below news', key: 'return', expect: 'Below news'});
  await soon('"New Folder Below": right below that row, at its level', async () => { const rows = await b.outline(), at = rows.indexOf('News'); return rows[at + 1] === 'Below news/' || rows; });
  await made('"New Folder Below" a pin in a folder', () => b.menuThen('Inner', 'New Folder Below'), {type: 'Inside music', key: 'return', expect: 'Inside music'});
  await b.again('quit');
  const list = await saved(), inside = list.find(f => f.name === 'Inside music');
  check('the folder below a pin in a folder is inside that folder', inside?.parent_id === FOLDER || list.map(f => [f.name, f.parent_id]));
  check('no folder is saved with an empty name', list.every(f => f.name) || list);
  await soon('after a quit and a start: the folders keep their names', async () => { const rows = await b.outline(); return ['Reading list/', 'Below news/', 'Inside music/'].every(r => rows.includes(r)) || rows; });
  // A card shows a Today tab's own name, and a row of a card is renamed by a double click.
  await b.click('Today').catch(() => {});
  await rename(b, 'Today', 'named today', false);
  let parts = await spacesPage(b);
  check('a card shows a Today tab’s own name', cardNames(parts).includes('named today') || cardNames(parts));
  const main = await b.windowOf('A'), row = parts.find(e => e.label.startsWith('Open tab: named today') && e.frame);
  if (row) {
    // The field opens in the card's row, with the whole name selected: Backspace and Return leave it empty, which gives the page's own title back (row_rename_policy.h). Only that field does that.
    await uia.ask({do: 'mouse', what: 'double', window: main, name: row.label});
    await pause(1500);
    // (UI Automation is not told of the field on a card: the list's virtual nodes stand for its rows (sidebar_row_list.cc SyncAX), and in Chromium those hide every real child view, the field with them)
    check('… and a screen reader is told of the name field there', (await b.parts()).some(e => e.role === 'Edit' && e.label === 'Tab name') || (await b.everything()).filter(e => e.focused).map(e => [e.role, e.label]));
    await b.key('back'); await b.key('return');
    await soon('a double click on a row of a card renames it there', async () => cardNames(await b.parts()).includes('Today') && !cardNames(await b.parts()).includes('named today') || cardNames(await b.parts()));
    await leaveSpacesPage(b);
    await soon('… in the sidebar too', async () => has(await b.names(), 'Today') === true && !(await b.names()).includes('named today') || await b.names());
  }
};

// ========================================================== #217: extensions in the page bar ==========================================================
// An unpacked extension of the check's own: a popup, a badge, a key.
async function extension(dir, name, key) {
  await mkdir(dir, {recursive: true});
  await writeFile(join(dir, 'manifest.json'), JSON.stringify({manifest_version: 3, name, version: '1.0', action: {default_title: name, default_popup: 'popup.html'},
    background: {service_worker: 'worker.js'}, ...(key ? {commands: {_execute_action: {suggested_key: {default: key}}}} : {})}));
  await writeFile(join(dir, 'worker.js'), `chrome.action.setBadgeText({text: '7'});`);
  await writeFile(join(dir, 'popup.html'), `<!doctype html><title>${name} popup</title><body style="width:220px;height:90px;margin:0;padding:12px">${name} popup</body>`);
  return dir;
}
const iconOf = (parts, name) => parts.find(e => e.role === 'Button' && (e.label === name || e.label.startsWith(name + '\n')) && e.frame && e.frame.width > 0);
const popups = async b => (await b.cdp.send('Target.getTargets')).targetInfos.filter(t => /^chrome-extension:\/\/.*popup\.html/.test(t.url));
const controls = async b => {
  const button = await b.find(e => e.role === 'Button' && e.label.startsWith('Page Controls'), 'Page Controls button');
  await uia.ask({do: 'invoke', window: await b.windowOf('A'), name: button.label, role: 'Button'});
  return b.anywhere(e => e.role === 'Button' && e.label === 'Add Extensions', 'the panel of Page Controls');
};
const panelPart = async (b, window, label) => (await b.elements(window)).find(e => e.label === label && e.frame && e.frame.width > 0);
async function closePanel(b, window) {
  await uia.ask({do: 'key', window, vk: VK.escape}).catch(() => {});
  await until(async () => !(await b.everything()).some(e => e.label === 'Add Extensions'), 'the panel did not close', 6000).catch(() => {});
  await pause(500);
}
groups.extensions = async () => {
  const name = 'QA Extension', folder = join(run, 'qa-extension');
  await extension(folder, name, 'Ctrl+Shift+Y');
  const b = await Browser.fresh('extensions', {addresses: [TODAY], extensions: folder, screen: '{1600x1000}'});
  await b.click('Today'); await b.ready('today');
  let icon;
  await soon('a new extension’s icon is shown in the page bar at first', async () => !!(icon = iconOf(await b.parts(), name)) || (await b.parts()).filter(e => e.frame && e.frame.y < 120).map(e => e.label), 20000);
  if (!icon) return;
  const main = await b.windowOf('A');
  const openedAtIcon = async (how, act) => {
    const before = new Set((await b.windows()).map(w => w.id));
    await act();
    const up = await until(async () => (await popups(b)).length, 'no popup', 8000).catch(() => 0);
    check(`${how}: the popup opens`, !!up);
    if (!up) return;
    await pause(1200);
    // (headless keeps a window's place to itself (hwnd_message_handler_headless.cc), so the system's rectangle of a popup stays 0 by 0: UI Automation says where it is)
    let box;
    for (const w of await b.windows()) {
      const frame = !before.has(w.id) && (await b.elements(w.id)).find(e => e.frame?.width > 100 && e.frame.height > 40)?.frame;
      if (frame) box ??= {id: w.id, ...frame};
    }
    const at = iconOf(await b.parts(), name).frame, middle = at.x + at.width / 2;
    check(`${how}: the popup is at the icon`, !!box && box.x <= middle && middle <= box.x + box.width && Math.abs(box.y - (at.y + at.height)) < 40 || {icon: at, popup: box});
    // Escape goes to the popup, which has the keyboard.
    await uia.ask({do: 'key', window: box?.id ?? main, vk: VK.escape}).catch(() => {});
    await soon(`${how}: Escape closes it`, async () => !(await popups(b)).length);
    await pause(500);
  };
  // (UI Automation offers the icon no press of its own, only "expand", which fails: Chromium's toolbar button. A click posted to the window opens it.)
  await openedAtIcon('a press on the icon', () => uia.ask({do: 'mouse', what: 'click', window: main, name: icon.label, role: 'Button'}));
  await openedAtIcon('the extension’s key (Ctrl+Shift+Y)', () => uia.ask({do: 'chord', window: main, vk: VK.y, modifiers: ['ctrl', 'shift']}));
  // Hidden and shown in Page Controls: the eye of its tile (on a tile of a shown one it comes with the pointer or the keyboard).
  const eye = async (does) => {
    let panel = await controls(b);
    await uia.ask({do: 'focus', window: panel.window, name, role: 'Button'}).catch(() => {});
    await pause(500);
    const label = `${does}: ${name}`;
    const found = await panelPart(b, panel.window, label);
    check(`Page Controls: the extension’s tile has the eye “${does}”`, !!found || (await b.elements(panel.window)).map(e => e.label).filter(Boolean));
    if (found) await uia.ask({do: 'invoke', window: panel.window, name: label, role: 'Button'});
    await pause(800);
    await closePanel(b, panel.window);
  };
  await eye('Hide from Toolbar');
  await soon('hidden in Page Controls: the icon leaves the page bar', async () => !iconOf(await b.parts(), name));
  await b.again('quit'); await b.click('Today'); await b.ready('today');
  check('after a quit and a start it stays hidden', !iconOf(await b.parts(), name));
  await eye('Show in Toolbar');
  await soon('shown in Page Controls: the icon is back', async () => !!iconOf(await b.parts(), name));
  // The icon's own menu.
  const window = await b.windowOf('A'), again = iconOf(await b.parts(), name);
  await uia.ask({do: 'rightclick', window, name: again.label, role: 'Button'});
  const items = await until(async () => { const i = await b.items(); return i.length && i; }, 'no menu of the icon', 8000).catch(() => []);
  check('the icon’s menu says "Hide from Toolbar", and nothing about pinning', items.some(i => i.label.startsWith('Hide from Toolbar')) && !items.some(i => /\bPin\b|Unpin/.test(i.label)) || items.map(i => i.label));
  if (items.length) await b.choose('Hide from Toolbar');
  await soon('hidden from the icon’s menu: the icon leaves the page bar', async () => !iconOf(await b.parts(), name));
  const panel = await controls(b);
  check('… and Page Controls offers "Show in Toolbar"', !!(await panelPart(b, panel.window, 'Show in Toolbar: ' + name)));
  if (await panelPart(b, panel.window, 'Show in Toolbar: ' + name)) await uia.ask({do: 'invoke', window: panel.window, name: 'Show in Toolbar: ' + name, role: 'Button'});
  await pause(500); await closePanel(b, panel.window);
  await soon('… which brings it back', async () => !!iconOf(await b.parts(), name));
};

// A narrow window: the icons leave from the last on, and the address keeps 160 points.
groups.narrow = async () => {
  const names = [1, 2, 3, 4, 5, 6].map(n => 'QA Icon ' + n);
  const folders = [];
  for (const name of names) folders.push(await extension(join(run, name.replaceAll(' ', '-')), name));
  const b = await Browser.fresh('narrow', {addresses: [TODAY], extensions: folders.join(',')});
  await b.click('Today'); await b.ready('today');
  await until(async () => iconOf(await b.parts(), names[0]), 'no icons', 20000).catch(() => {});
  const target = (await b.pages()).find(t => t.url === TODAY);
  const {windowId} = await b.cdp.send('Browser.getWindowForTarget', {targetId: target.targetId});
  const main = await b.windowOf('A');
  const seen = [];
  for (const width of [1400, 900, 800, 720, 660, 600, 560]) {
    await b.cdp.send('Browser.setWindowBounds', {windowId, bounds: {width, height: 900}});
    await pause(1500);
    const bounds = (await b.cdp.send('Browser.getWindowBounds', {windowId})).bounds;
    const parts = await b.parts();
    const icons = names.map(n => iconOf(parts, n)).filter(Boolean).sort((a, c) => a.frame.x - c.frame.x);
    const bar = parts.find(e => e.role === 'ToolBar' && e.label === 'Page toolbar' && e.frame);
    // (without a window on screen the handle's size does not follow these bounds: the scale is read off a button of the bar, 28 points wide)
    const buttons = parts.filter(e => e.role === 'Button' && /^(Show Sidebar|Back|Forward|Reload|Stop)$/.test(e.label) && e.frame && bar && Math.abs(e.frame.y - bar.frame.y) < bar.frame.height);
    const reload = buttons.find(e => /^(Reload|Stop)$/.test(e.label)), scale = (reload ?? buttons[0])?.frame.width / 28;
    // What is left for the middle of the bar (the address): from the last button at its start to the first icon.
    const room = icons.length && buttons.length ? Math.round((icons[0].frame.x - Math.max(...buttons.map(e => e.frame.x + e.frame.width))) / scale) : null;
    seen.push({width: bounds.width, bar: bar && Math.round(bar.frame.width / scale), icons: icons.length, room, order: icons.map(i => i.label.split('\n')[0])});
  }
  say('     ' + JSON.stringify(seen.map(({order, ...s}) => s)));
  check('a wide window shows every icon', seen[0].icons === names.length || seen[0]);
  check('a narrower window shows fewer, from the last one on', seen.at(-1).icons < names.length && seen.every((s, i) => !i || s.icons <= seen[i - 1].icons) && seen.every(s => same(s.order, seen[0].order.slice(0, s.icons))) || seen);
  // (kPageBarExtensionsLeave: the icons take only what leaves the address 160)
  check('wherever icons show, the address keeps 160 points', seen.every(s => !s.icons || s.room >= 160) || seen.map(({order, ...s}) => s));
};

// =============================================================== #217: the downloads list ===============================================================
const libraryButton = async b => (await b.parts()).find(e => e.role === 'Button' && /^(Library|Downloads)/.test(e.label) && e.frame);
const buttonName = async b => (await libraryButton(b))?.label;
const listRows = parts => parts.filter(e => e.label.startsWith('Remove from the list: ') || /\.(txt|zip|bin)$/.test(e.label));
async function download(b, path) { await b.inPage('files', `location.href='/${path}'`); await pause(800); }
async function openList(b) {
  const window = await b.windowOf('A'), button = await libraryButton(b);
  await uia.ask({do: 'rightclick', window, name: button.label, role: 'Button'});
  await until(async () => (await b.items()).some(i => i.label === 'Recent Downloads'), 'no menu of the button', 8000);
  await b.choose('Recent Downloads');
  return b.find(e => e.role === 'Edit' && e.label === 'Search Downloads', 'the downloads list');
}
async function closeList(b) {
  await b.key('escape');
  await until(async () => !(await b.parts()).some(e => e.label === 'Search Downloads'), 'the list did not close', 6000).catch(() => {});
  await pause(500);
}
const fileRow = (parts, name) => parts.find(e => e.label === name && e.frame && e.frame.height > 20);
groups.downloads = async () => {
  const b = await Browser.fresh('downloads', {addresses: ['http://files.test/']});
  await b.ready('files');
  check('with nothing downloaded the button is the Library', await buttonName(b) === 'Library' || await buttonName(b));
  await download(b, 'slow/big.bin');
  await soon('while a download runs the button says so (the ring’s state)', async () => (await buttonName(b)) === 'Downloads, 1 download in progress' || await buttonName(b), 10000);
  for (const held of [...slow]) held.finish();
  await soon('once it has finished the button says so until a list was looked at', async () => (await buttonName(b)) === 'Downloads, download finished' || await buttonName(b), 10000);
  await download(b, 'get/report.txt');
  await download(b, 'get/notes.txt');
  await pause(1500);
  const files = await readdir(b.downloads);
  check('the files are in the download folder', ['big.bin', 'report.txt', 'notes.txt'].every(f => files.includes(f)) || files);
  await openList(b);
  let parts = await b.parts();
  check('the list has a search field, a filter and "All Downloads"', ['Search Downloads', 'Filter Downloads', 'All Downloads'].every(n => parts.some(e => e.label === n)) || parts.map(e => e.label).filter(Boolean));
  check('the list has the group "Today", and no "Earlier" yet', parts.some(e => e.label === 'Today' && e.role !== 'Button') && !parts.some(e => e.label === 'Earlier') || parts.map(e => e.label).filter(Boolean));
  const order = ['notes.txt', 'report.txt', 'big.bin'].map(n => fileRow(parts, n)?.frame.y);
  check('the rows are newest first', order.every(Number.isFinite) && order[0] < order[1] && order[1] < order[2] || order);
  const main = await b.windowOf('A');
  // The line under the name is the row button's description (library_views.cc RecentDownloadRow::Describe: SetDescription), which UI Automation gives as FullDescription and as nothing else.
  const said = (await uia.ask({do: 'described', window: main})).find(e => e.label === 'report.txt')?.description;
  check('a row says when and from which site, under the name', /^(Just now|\d+ (min|hr) ago) · files\.test$/.test(said ?? '') || said || 'no description');
  const field = parts.find(e => e.label === 'Search Downloads');
  // The list filters as a person types (ContentsChanged). A value set as a whole is not typing to Chromium's text field (textfield.cc: kSetValue calls SetText, which tells no controller), and letters posted
  // to a hidden window reach no field: so the field is set to the text and one letter more, and that letter is taken away with a Backspace, which is an edit of the person's.
  const search = async text => {
    await uia.ask({do: 'focus', window: main, name: field.label, role: 'Edit'});
    await uia.ask({do: 'value', window: main, name: field.label, role: 'Edit', text: text + 'q'});
    await pause(300);
    await b.key('back');
    await pause(900);
    const now = await b.parts(), there = now.find(e => e.label === field.label)?.value;
    assert.equal(there, text, 'the search field does not say what was typed');
    return now;
  };
  parts = await search('report');
  check('search finds by name', !!fileRow(parts, 'report.txt') && !fileRow(parts, 'notes.txt') && !fileRow(parts, 'big.bin') || listRows(parts).map(e => e.label));
  parts = await search('files.test');
  check('search finds by site', !!fileRow(parts, 'report.txt') && !!fileRow(parts, 'notes.txt') || listRows(parts).map(e => e.label));
  parts = await search('zzzz');
  check('a search with no match says "No matching downloads."', parts.some(e => e.label === 'No matching downloads.') || parts.map(e => e.label).filter(Boolean));
  parts = await search('');
  // The bin of the row with the keyboard.
  await uia.ask({do: 'focus', window: main, name: 'report.txt'});
  const bin = await b.find(e => e.label === 'Remove from the list: report.txt' && e.frame && e.frame.width > 0, 'the bin of the row', 6000).catch(() => null);
  check('the row with the keyboard has a bin', !!bin);
  if (bin) {
    await uia.ask({do: 'invoke', window: main, name: bin.label, role: 'Button'});
    await soon('removing a row takes it from the list', async () => !fileRow(await b.parts(), 'report.txt'));
    check('… and leaves the file', (await readdir(b.downloads)).includes('report.txt'));
  }
  await closeList(b);
  await soon('after the list was looked at the button is the Library again', async () => (await buttonName(b)) === 'Library' || await buttonName(b));
  // A cancelled one leaves no ring.
  await download(b, 'slow/stopped.bin');
  await soon('another download runs', async () => (await buttonName(b)) === 'Downloads, 1 download in progress' || await buttonName(b), 10000);
  await openList(b);
  const cancel = await b.find(e => e.label === 'Cancel download: stopped.bin', 'its "×"', 6000).catch(() => null);
  check('a download that runs has a "×" in its row', !!cancel);
  if (cancel) await uia.ask({do: 'invoke', window: await b.windowOf('A'), name: cancel.label, role: 'Button'});
  await pause(1000);
  await closeList(b);
  await soon('a cancelled download leaves no ring', async () => (await buttonName(b)) === 'Library' || await buttonName(b));
  // Earlier: a download of some days ago (its time is moved in the History file while the browser is not running).
  await b.quit();
  const {DatabaseSync} = await import('node:sqlite');
  const history = new DatabaseSync(join(b.data, 'Default', 'History'));
  const moved = history.prepare("update downloads set start_time = start_time - 3*86400*1000000, end_time = end_time - 3*86400*1000000 where target_path like '%notes.txt'").run();
  history.close();
  assert.equal(Number(moved.changes), 1, 'the download to be moved back is not in the History file');
  await b.start();
  await openList(b);
  parts = await b.parts();
  const y = label => parts.find(e => e.label === label && e.frame)?.frame.y;
  check('an older download is under "Earlier", below "Today"', y('Today') < y('big.bin') && y('big.bin') < y('Earlier') && y('Earlier') < y('notes.txt') || {today: y('Today'), big: y('big.bin'), earlier: y('Earlier'), notes: y('notes.txt')});
  await closeList(b);
};

// ======================================================= #218: the Now Playing card, Go to Tab =======================================================
const cardParts = parts => parts.filter(e => e.frame && e.frame.width > 0);
const card = async (b, side = 'A') => cardParts(await b.parts(side)).find(e => e.label.startsWith('Now Playing: '));
const cardTitle = async (b, side = 'A') => (await card(b, side))?.label.slice('Now Playing: '.length);
async function cardPress(b, label, side = 'A') {
  await b.find(e => e.label === label && e.role === 'Button' && e.frame?.width > 0, `“${label}” on the card`, 6000, side);
  await uia.ask({do: 'invoke', window: await b.windowOf(side), name: label, role: 'Button'});
  await pause(900);
}
const media = (b, site) => b.inPage(site, `(()=>{const a=document.getElementById('a');return {paused:a.paused,time:a.currentTime,said:said.join()}})()`);
async function playOn(b, site) {
  await b.ready(site);
  await b.inPage(site, 'play().then(()=>true)');
  await until(async () => (await media(b, site))?.paused === false, site + ' does not play', 10000);
  await pause(1500);
}
groups.nowplaying = async () => {
  const b = await Browser.fresh('nowplaying', {addresses: ['http://media-one.test/', 'http://media-two.test/', TODAY]});
  await b.click('Media one player'); await playOn(b, 'media-one');
  check('the page on screen has no card', !(await card(b)));
  await b.click('Today');
  await soon('a page that plays has a card when another is in front', async () => (await cardTitle(b)) === 'Media one song' || await cardTitle(b), 10000);
  let parts = cardParts(await b.parts());
  check('the card says the title', parts.some(e => e.label === 'Go to Media one song') || parts.map(e => e.label).filter(Boolean));
  // The artist is the card's second line (now_playing.cc NowPlayingBody: a label inside the button, which a screen reader does not go into): in any name, help, value or description of the window.
  const described = await uia.ask({do: 'described', window: await b.windowOf('A')});
  const told = [...(await b.parts()).flatMap(e => [e.label, e.help, e.value]), ...described.map(e => e.description)].filter(Boolean);
  check('the card says the artist to a screen reader', told.some(t => t.includes('Media one artist')) || {card: parts.filter(e => /Media|Position/.test(e.label)).map(e => [e.label, e.help, e.value]), described: described.filter(e => /Media/.test(e.label + e.description))});
  const position = async () => cardParts(await b.parts()).find(e => e.label === 'Position')?.value;
  const first = await position(); await pause(2500); const second = await position();
  check('the card says the times, and they run', /\d:\d\d of 2:00/.test(first ?? '') && /\d:\d\d of 2:00/.test(second ?? '') && first !== second || {first, second});
  for (const name of ['Previous track', 'Pause', 'Next track', 'Go to Tab', 'Mute', 'Close Now Playing']) check(`the card has “${name}”`, parts.some(e => e.label === name && e.role === 'Button' && e.enabled) || parts.filter(e => e.role === 'Button').map(e => e.label));
  await cardPress(b, 'Previous track'); await cardPress(b, 'Next track');
  let now = await media(b, 'media-one');
  check('previous and next reach the page', /previoustrack/.test(now.said) && /nexttrack/.test(now.said) || now.said);
  await cardPress(b, 'Pause');
  check('pause pauses the page', (await media(b, 'media-one')).paused === true);
  await soon('… the card stays, and offers "Play"', async () => (await cardTitle(b)) === 'Media one song' && cardParts(await b.parts()).some(e => e.label === 'Play') || await cardTitle(b));
  await cardPress(b, 'Play');
  check('play plays it again', (await media(b, 'media-one')).paused === false);
  await cardPress(b, 'Mute');
  await soon('mute: the card offers "Unmute", and the page plays on', async () => cardParts(await b.parts()).some(e => e.label === 'Unmute') && (await media(b, 'media-one')).paused === false && (await cardTitle(b)) === 'Media one song');
  say('     rows while muted: ' + (await b.rows()).map(r => r.label).join(' | '));
  await cardPress(b, 'Unmute');
  // The page the media keys act on: the last that asked for sound.
  await b.click('Media two player'); await playOn(b, 'media-two');
  check('the page on screen has no card: a page that plays elsewhere has it', (await cardTitle(b)) === 'Media one song' || await cardTitle(b));
  await b.click('Today');
  await soon('one card, for the page that asked for sound last', async () => { const all = cardParts(await b.parts()).filter(e => e.label.startsWith('Now Playing: ')); return all.length === 1 && all[0].label === 'Now Playing: Media two song' || all.map(e => e.label); }, 10000);
  await cardPress(b, 'Close Now Playing');
  await soon('close takes that page’s card away: the other page that plays has it', async () => (await cardTitle(b)) === 'Media one song' || await cardTitle(b));
  await cardPress(b, 'Close Now Playing');
  await soon('closed, no card', async () => !(await card(b)));
  check('closing the card stops nothing', (await media(b, 'media-one')).paused === false && (await media(b, 'media-two')).paused === false);
  // #220: a closed card comes back once you went to the tab.
  await pause(3000);
  check('#220: a closed card stays away while the page plays on', !(await card(b)) || await cardTitle(b));
  await b.click('Media one player'); await pause(1500);
  check('#220: on the tab there is no card of it', (await cardTitle(b)) !== 'Media one song');
  await b.click('Today');
  await soon('#220: left again, the closed card is back', async () => (await cardTitle(b)) === 'Media one song' || await cardTitle(b), 10000);
};

groups.gotab = async () => {
  const pins = [...PINS, ['media-three', DEEP]];
  const b = await Browser.fresh('gotab', {two: true, pins, addresses: ['http://media-one.test/', TODAY]});
  const goes = async (what, site, extra) => {
    await soon(`${what}: the card is there`, async () => (await cardTitle(b)) === capital(site) + ' song' || await cardTitle(b), 10000);
    if ((await cardTitle(b)) !== capital(site) + ' song') return;
    await cardPress(b, 'Go to Tab');
    await soon(`${what}: Go to Tab brings the page to the screen`, async () => same(await visiblePages(b), [site + '/']) || await visiblePages(b), 10000);
    if (extra) await extra();
    check(`${what}: it plays on`, (await media(b, site)).paused === false);
  };
  const stop = site => b.inPage(site, `a.pause(), true`);
  await b.click('Media one player'); await playOn(b, 'media-one'); await b.click('Today');
  await goes('a page of the same Space', 'media-one');
  // Another Space.
  await toSpace(b, 'Work');
  await goes('a page of another Space', 'media-one', async () => soon('… the window shows that Space', async () => await space(b) === 'Home' || await space(b)));
  await stop('media-one');
  // A pin in a shut folder.
  await b.click('Media three'); await playOn(b, 'media-three'); await b.click('Today'); await pause(800);
  // (A folder's row says whether it is open (folder_views.cc: SetIsExpanded), so UI Automation offers it no press, only "expand and collapse": it is clicked, as a person shuts it.)
  await uia.ask({do: 'mouse', what: 'click', window: await b.windowOf('A'), name: (await b.find(e => e.label.startsWith('Collapse folder: Music'), 'the folder')).label});
  await pause(1500);
  await goes('a pin in a shut folder', 'media-three', async () => {
    const parts = await b.parts();
    check('… the folder stays shut and the row is in view', parts.some(e => e.label.startsWith('Expand folder: Music')) && (await b.names()).some(n => n.endsWith('player')) || {folders: parts.filter(e => /folder: /.test(e.label)).map(e => e.label), rows: await b.names()});
  });
  await stop('media-three');
  // Another Profile.
  await toOtherProfile(b, 'B', 'Beyond', 'A');
  await uia.ask({do: 'chord', window: await b.windowOf('B'), vk: VK.t, modifiers: ['ctrl']});
  await typeAddress(b, await until(() => barField(b), 'the command bar of the other Profile', 10000), 'http://media-far.test/');
  await playOn(b, 'media-far');
  await toOtherProfile(b, 'A', 'Home', 'B');
  await soon('switched back to the first Profile', async () => !(await visiblePages(b)).includes('media-far/') || await visiblePages(b), 10000);
  await soon('the card of a page of another Profile is in this window', async () => (await cardTitle(b)) === 'Media far song' || await cardTitle(b), 10000);
  if ((await cardTitle(b)) === 'Media far song') {
    await cardPress(b, 'Go to Tab');
    await soon('a page of another Profile: Go to Tab brings that Profile’s window with the page', async () => same(await visiblePages(b), ['media-far/']) || await visiblePages(b), 15000);
    check('a page of another Profile: it plays on', (await media(b, 'media-far')).paused === false);
  }
};

// =============================================== #219: what Ctrl+W leaves loaded, and that nobody is asked ===============================================
const STAYS = 'Stays Loaded: ';
const menuSays = items => items.map(i => i.label + (i.enabled ? '' : ' (off)'));
// With typed text the menu says why the page stays, and "Unload Tab" cannot be chosen.
const typedSays = items => items.some(i => i.label === STAYS + 'Has Text You Typed' && !i.enabled) && items.some(i => i.label === 'Can\'t Unload: Unsaved Input' && !i.enabled) && !items.some(i => i.label === 'Unload Tab') || menuSays(items);
async function leftBehind(b, site, born, name, stays, q) {
  let now, shown;
  await until(async () => (shown = await b.shown()) !== site + '/', 'no', 6000, 200).catch(() => {});
  await pause(900);
  now = await b.inPage(site, 'window.born'); shown = await b.shown();
  check(name, (stays ? now === born : now === undefined) && shown !== site + '/' || {stays, born, now, shown});
  if (q) { const asked = await q.shown(); check(`${name}: nobody is asked "Leave site?"`, !asked.length || asked); }
}
async function onPage(b, site) {
  await b.click('Today'); await b.click(capital(site));
  return b.ready(site);
}
groups.closing = async () => {
  const b = await Browser.fresh('closing', {addresses: [TODAY]});
  for (const [site, what, prepare, why] of [['song', 'a Favorite, nothing going on'], ['tube', 'a pin, nothing going on'], ['deep', 'a pin in a folder, nothing going on'],
    ['mail', 'a Favorite with sound', 'play(),true', 'Playing Sound'], ['news', 'a pin with sound', 'play(),true', 'Playing Sound'], ['deeper', 'a pin in a folder with sound', 'play(),true', 'Playing Sound'],
    ['chat', 'a Favorite that may send notifications', null, 'Can Send Notifications'], ['inner', 'a pin in a folder that may send notifications', null, 'Can Send Notifications'], ['last', 'a pin kept loaded', 'keep', '']]) {
    const name = capital(site);
    const born = await onPage(b, site);
    if (prepare === 'keep') await b.menuThen(name, 'Keep Loaded'); else if (prepare) { await b.inPage(site, prepare); await pause(1800); }
    if (why === 'Can Send Notifications') check(`${site}: the site may send notifications`, await b.inPage(site, 'Notification.permission') === 'granted' || await b.inPage(site, 'Notification.permission'));
    await b.closeKey();
    await leftBehind(b, site, born, `Ctrl+W on ${what}: ${why === undefined ? 'unloaded' : 'loaded still, the window left it'}`, why !== undefined);
    if (why === undefined) continue;
    const items = await b.menu(name), said = items.filter(i => i.label.startsWith(STAYS));
    check(`${what}: its menu says why, and can unload it`, same(said.map(i => [i.label, i.enabled]), why ? [[STAYS + why, false]] : []) && items.some(i => i.label === 'Unload Tab' && i.enabled) || menuSays(items));
    await b.closeMenu();
  }
  for (const site of ['mail', 'news', 'deeper', 'chat', 'inner', 'last']) {
    await b.menuThen(capital(site), 'Unload Tab');
    await soon(`"Unload Tab" of ${site}: unloaded`, async () => await b.inPage(site, 'window.born') === undefined);
  }
  // The Today tab is closed by the key, as ever: what the key does is the browser's own.
  await b.click('Today'); await b.ready('today'); await b.closeKey();
  await soon('Ctrl+W on a Today tab closes it', async () => !(await b.pages()).some(t => t.url === TODAY));
  // A restart: only what is kept loaded comes back loaded.
  await b.click('Last'); await b.ready('last'); await b.closeKey(); await b.click('Chat'); await b.ready('chat'); await b.closeKey();
  const before = {...asked};
  for (const how of ['quit', 'kill']) {
    await b.again(how); await pause(3000);
    check(`after a ${how}: the pin kept loaded is loaded, the one that may send notifications waits to be opened`, asked['last/'] > before['last/'] && asked['chat/'] === before['chat/'] || {last: [before['last/'], asked['last/']], chat: [before['chat/'], asked['chat/']]});
    before['last/'] = asked['last/'];
  }
};

groups.asking = async () => {
  const b = await Browser.fresh('asking', {addresses: [TODAY, 'http://other.test/']});
  // The detector first: a Today tab that asks is asked about.
  await b.click('Other'); await b.ready('other'); await b.input('other'); await b.inPage('other', 'guard(),true');
  const control = await b.questions('other');
  await b.closeKey();
  await soon('control: Ctrl+W on a Today tab that asks shows "Leave site?"', async () => (await control.shown()).length > 0 || (await b.everything()).map(e => e.label).filter(Boolean).slice(-20));
  if ((await control.shown()).length) {
    const cancel = (await b.everything()).find(e => e.role === 'Button' && /^(Cancel|Stay)$/.test(e.label));
    if (cancel) { await pause(900); await uia.ask({do: 'invoke', window: cancel.window, name: cancel.label, role: 'Button'}); await pause(800); }
  }
  await control.close();
  for (const [site, what] of [['mail', 'a Favorite'], ['tube', 'a pin'], ['deep', 'a pin in a folder']]) {
    const name = capital(site), born = await onPage(b, site);
    await b.input(site, 'hello'); await b.inPage(site, 'guard(),true');
    const q = await b.questions(site);
    await b.closeKey();
    await leftBehind(b, site, born, `${what} that would ask, with typed text: Ctrl+W leaves it loaded`, true, q);
    const items = await b.menu(name);
    check(`${what}: its menu says so, and does not unload it`, typedSays(items));
    await b.closeMenu();
    await b.click(name);
    check(`${what}: opened again, what was typed is there`, await b.inPage(site, `document.getElementById('t').value`) === 'hello' && await b.inPage(site, 'window.born') === born);
    await q.close();
  }
  // By its menu, with nothing typed: the question is shown, and holds or lets go.
  for (const [site, item] of [['song', 'Unload Tab'], ['news', 'Unload Tab'], ['last', 'Close']]) {
    const name = capital(site), born = await onPage(b, site);
    await b.input(site); await b.inPage(site, 'guard(),true');
    const q = await b.questions(site);
    await b.closeKey();
    await leftBehind(b, site, born, `${site}: a page that would ask, nothing typed: Ctrl+W leaves it loaded`, true, q);
    let items = await b.menu(name);
    check(`${site}: its menu says "Stays Loaded: Page Asks Before Leaving"`, items.some(i => i.label === STAYS + 'Page Asks Before Leaving' && !i.enabled) || menuSays(items));
    const real = items.find(i => i.label === item || i.label === item + ' Tab' || i.label.startsWith(item + ' Ctrl') || i.label.startsWith(item + ' Tab Ctrl'))?.label;
    check(`${site}: the menu has "${item}"`, !!real || menuSays(items));
    if (!real) { await b.closeMenu(); await q.close(); continue; }
    const answer = async button => {
      await until(async () => (await q.shown()).length, 'no question', 8000);
      const found = (await b.everything()).find(e => e.role === 'Button' && e.label === button);
      assert.ok(found, `the question has no button “${button}”: ` + (await b.everything()).filter(e => e.role === 'Button').map(e => e.label).join(', '));
      await pause(900);
      await uia.ask({do: 'invoke', window: found.window, name: button, role: 'Button'});
      await pause(1200);
    };
    await b.choose(real);
    await soon(`${site}: "${item}" in its menu asks`, async () => (await q.shown()).length > 0 || 'no question');
    await answer('Cancel');
    check(`${site}: "Cancel" keeps the page`, await b.inPage(site, 'window.born') === born);
    await b.menuThen(name, real);
    await answer('Leave');
    await soon(`${site}: "Leave" unloads it`, async () => await b.inPage(site, 'window.born') === undefined);
    await q.close();
  }
  await onPage(b, 'inner'); await b.input('inner'); await b.inPage('inner', 'guard(false),true'); await b.closeKey();
  await soon('a page with a handler that does not ask, and no other reason but notifications, stays', async () => await b.inPage('inner', 'window.born') !== undefined);
  await onPage(b, 'tube').catch(() => {});
};

groups.typing = async () => {
  const b = await Browser.fresh('typing', {addresses: [TODAY]});
  const text = site => b.inPage(site, `document.getElementById('t').value`);
  for (const [site, what] of [['song', 'a Favorite'], ['tube', 'a pin'], ['deep', 'a pin in a folder']]) {
    const name = capital(site), born = await onPage(b, site);
    await b.input(site, 'hello'); const there = await text(site);
    await b.closeKey();
    await leftBehind(b, site, born, `${what} with typed text and no question of its own: Ctrl+W leaves it loaded`, true);
    check(`${what}: the text was typed`, there === 'hello' || there);
    const items = await b.menu(name);
    check(`${what}: its menu says so, and "Unload Tab" cannot be chosen`, typedSays(items));
    await b.closeMenu();
    await b.click(name); check(`${what}: opened again, the text is there`, await text(site) === 'hello' && await b.inPage(site, 'window.born') === born || await text(site));
    await b.closeKey();
  }
  const tube = await b.inPage('tube', 'window.born');
  await b.click('Tube'); await b.inPage('tube', `history.pushState({},'','/same'),true`); await pause(600); await b.closeKey();
  await soon('another address of the same document: it stays', async () => await b.inPage('tube', 'window.born') === tube);
  await b.click('/ Tube').catch(() => b.click('Same').catch(() => b.click('Tube'))); await b.goOn('tube', 'other'); await b.closeKey();
  await soon('gone on to another document: Ctrl+W unloads it', async () => await b.inPage('tube', 'window.born') === undefined);
  await onPage(b, 'news'); await b.input('news', 'hello');
  let items = await b.menu('News');
  const close = items.find(i => /^Close( Tab)?( Ctrl.*)?$/.test(i.label));
  check('with typed text the menu still has "Close"', !!close?.enabled || menuSays(items));
  if (close) { await b.choose(close.label); await soon('"Close" unloads it, as it says', async () => await b.inPage('news', 'window.born') === undefined); }
  await onPage(b, 'mail'); await b.input('mail'); await b.closeKey();
  await soon('a page only clicked in: unloaded', async () => await b.inPage('mail', 'window.born') === undefined);
};

// ================================================================ #219: F7 is the page's ================================================================
groups.f7 = async () => {
  const press = async b => {
    await b.click('Today'); await b.ready('today'); await b.input('today');
    await b.key('f7'); await pause(1200);
    const dialog = (await b.everything()).map(e => e.label).filter(l => /Caret Browsing/i.test(l));
    return {dialog, got: await b.inPage('today', `said.filter(k=>k==='F7').length`)};
  };
  const on = async b => (await b.prefs()).settings?.a11y?.caretbrowsing?.enabled ?? false;
  // The control: a key of the person's own for the command, so that a posted F7 is seen to go through the browser's own keys.
  let b = await Browser.fresh('f7-own-key', {addresses: [TODAY], keys: '[all]\n"F7" = "caret_browsing.toggle"\n'});
  let r = await press(b);
  check('control: with a key of the person’s own, F7 asks about Caret Browsing', r.dialog.length > 0 || r);
  b = await Browser.fresh('f7-plain', {addresses: [TODAY]});
  r = await press(b);
  check('F7 does nothing in the browser: nothing asks', !r.dialog.length || r);
  check('F7 reaches the page', r.got === 1 || r);
  await b.quit(); check('Caret Browsing stays off', await on(b) === false);
  b = await Browser.fresh('f7-before', {addresses: [TODAY], prefs: {settings: {a11y: {caretbrowsing: {enabled: true}}}}});
  r = await press(b);
  await b.quit(); check('Caret Browsing switched on before stays on, and F7 reaches the page', !r.dialog.length && r.got === 1 && await on(b) === true || {r, on: await on(b)});
};

// ====================================================================== #220: New Tab Below ======================================================================
groups.newtabbelow = async () => {
  const b = await Browser.fresh('newtabbelow', {addresses: ['http://today.test/first', 'http://today.test/second']});
  const pagesNow = async () => (await b.pages()).map(t => t.url).filter(u => u.startsWith('http')).sort();
  const state = async () => ({pages: await pagesNow(), rows: await b.outline(), front: await visiblePages(b)});
  let below = 0;
  for (const [name, what, today] of [['First', 'a Today row', true], ['Second', 'the Today row in front', true], ['News', 'a pin', false], ['Song', 'a Favorite', false], ['Inner', 'a pin in a folder', false]]) {
    await b.click('Second'); await pause(500);
    const before = await b.still(state);
    let items = await b.menu(name);
    check(`${what}: its menu says "New Tab Below", in title case`, items.some(i => i.label.startsWith('New Tab Below')) || menuSays(items));
    await b.choose('New Tab Below');
    let field = await until(() => barField(b), 'no command bar', 8000).catch(() => null);
    check(`${what}: the command bar opens`, !!field);
    check(`${what}: no page is made before one is chosen`, same(await pagesNow(), before.pages) || await pagesNow());
    await closeBar(b);
    const after = await b.still(state);
    check(`${what}: Escape leaves everything as it was`, same(after, before) || {before, after});
    await b.menuThen(name, 'New Tab Below');
    field = await until(() => barField(b), 'no command bar', 8000).catch(() => null);
    if (!field) continue;
    const path = `below-${++below}`, title = capital(path);
    await typeAddress(b, field, 'http://today.test/' + path);
    await b.ready('today/' + path);
    let rows;
    await soon(`${what}: the chosen page ${today ? 'lands right below that row' : 'is an ordinary tab of Today'}`, async () => {
      rows = await b.outline();
      const at = rows.indexOf(title);
      return at >= 0 && (today ? rows[at - 1] === name : rows.indexOf(name) < 0 || at > rows.indexOf('Deeper') && (await b.keptPins()).every(p => !p.url.endsWith(path))) || rows;
    });
  }
};

// ======================================================================== running ========================================================================
const chosen = Object.keys(groups).filter(name => wanted ? wanted.includes(name) : name !== 'probe');
for (const w of wanted ?? []) assert.ok(chosen.includes(w), `no group "${w}": ${Object.keys(groups).join(', ')}`);
console.log('Run folder: ' + run);
const close = async () => { for (const b of [...open]) await b.end(); uia.end(); server.close(); server.closeAllConnections(); };
for (const signal of ['SIGINT', 'SIGTERM', 'SIGBREAK']) process.on(signal, () => close().finally(() => process.exit(130)));
try {
  for (const name of chosen) {
    group = name;
    say('---- ' + name);
    try {
      await groups[name]();
    } catch (error) {
      check('the group went on to its end', false, String(error.message ?? error).slice(0, 3000) + ' | ' + (error.stack?.split('\n').find(l => l.includes('windows-rows-and-cards')) ?? '').trim());
      for (const b of open) {
        say('     ' + b.dir);
        for (const window of await b.windows().catch(() => [])) console.log(`       [${window.title}] ${(await b.elements(window.id)).filter(e => e.label).map(e => `${e.role}:${e.label}`).join(' | ').slice(0, 2500)}`);
        console.log('       pages: ' + JSON.stringify(await b.pages().then(all => all.map(t => t.url)).catch(e => e.message)));
      }
    } finally {
      for (const b of [...open]) await b.end();
      for (const held of [...slow]) held.finish();
    }
  }
  // Every word of the interface that the windows of this run showed: none may be said for a Mac.
  group = 'words';
  const mac = [...words].filter(w => !w.includes('unsupported command-line flag') && (/\bCmd\b|\bCommand[- +](?!Bar|line)|[⌘⌥⇧⌃↩]|\bFinder\b|\bMac\b|macOS|\bOption[- +]|Keychain|System Settings|System Preferences|\bTrash\b|menu bar|Dock\b/i.test(w)));
  if (words.size > 20) check('no word of the interface is said for a Mac', !mac.length || mac);
} finally {
  await close();
  const failed = results.filter(r => !r.pass);
  console.log(`\n${results.length - failed.length} of ${results.length} checks passed in ${chosen.length} groups; data in ${run}`);
  for (const r of failed) console.log(`FAIL  ${r.group}: ${r.name}  -> ${r.note.slice(0, 600)}`);
  process.exitCode = failed.length || !results.length ? 1 : 0;
}
