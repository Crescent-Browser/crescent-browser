// Copyright 2026 Crescent Authors. MIT License.
// Pins that keep their names and, closed, are called what their own page is; a pin made of the page another pin went on to; which pages of pins and Favorites the Close Tab key leaves
// loaded, their alerts from there, and that nobody is asked "Leave site?" (closing, asking, alerts, idle); and that F7 is the page's (f7): tried in a throwaway browser with
// a person's clicks and keys (NSEvents posted inside it by tools/mac-test-real-events.m), with a quit, a kill and a start after each.
// On a Mac whose screen is free (the test browser comes to the front; use neither mouse nor keyboard meanwhile):
//   node tools/chromium-pins-keep-names-qa.mjs --app "<ad-hoc signed test app>" [--only names,titles,below,favorites,closing,split,asking,typing,alerts,folders,idle,f7] [--shots <folder> --picture <program>] [--out <file.json>]
// The Profile is written to the disk first: a Space with pins, a folder in a folder, Favorites. <program> <process> <window, or "screen:" and the window for its menus too> <file> makes a picture.
// It exits 1 when a check fails.
import {execFile} from 'node:child_process';
import {createServer} from 'node:http';
import {connect} from 'node:net';
import {mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {parseArgs, promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';

const run = promisify(execFile);
const here = dirname(fileURLToPath(import.meta.url));
const {values: options} = parseArgs({options: {app: {type: 'string'}, only: {type: 'string', default: 'names,titles,below,favorites,closing,split,asking,typing,alerts,folders,idle,f7'}, shots: {type: 'string'}, picture: {type: 'string'}, out: {type: 'string'}}});
if (process.platform !== 'darwin' || !options.app) { console.error('macOS only: --app <test app> is needed'); process.exit(2); }
const sleep = ms => new Promise(r => setTimeout(r, ms));
async function until(what, condition, ms = 8000) {
  const end = Date.now() + ms;
  for (;;) {
    const value = await condition();
    if (value) return value;
    if (Date.now() > end) throw new Error('waited in vain: ' + what);
    await sleep(80);
  }
}

// --- Pages: <site>.test/<path>, titled by the path, else the site. Each counts how often it was asked for.
const asked = {};
const capital = text => text[0].toUpperCase() + text.slice(1).replaceAll('-', ' ');
const server = createServer((request, response) => {
  const site = request.headers.host.split('.')[0], path = request.url.slice(1).split('?')[0];
  if (path === 'favicon.ico') { response.writeHead(204).end(); return; }
  if (site === 'moved' && !path) { response.writeHead(302, {location: 'http://landed.test/home'}).end(); return; }  // (an address that leads to another)
  asked[`${site}/${path}`] = (asked[`${site}/${path}`] ?? 0) + 1;
  const title = capital(path || site);
  // (a site such as a video one goes on to its next page without loading one: go())
  response.writeHead(200, {'content-type': 'text/html;charset=utf-8', 'cache-control': 'no-store'})
    .end(`<!doctype html><title>${title}</title><body style="font:16px sans-serif;padding:24px"><h1>${title}</h1><input style="position:fixed;left:24px;top:120px;width:300px;height:40px"><script>window.born=Math.random();
      function go(path,title){history.pushState({},'','/'+path);document.title=title;document.querySelector('h1').textContent=title}
      const said=[];addEventListener('keydown',e=>said.push(e.key));
      // guard(): the page asks before it is left; guard(false): it has a handler, and does not ask; the third way takes a while to say so.
      function guard(asks=true,ms=0){addEventListener('beforeunload',e=>{said.push('leaving?');for(const t=Date.now();Date.now()-t<ms;);if(asks){e.preventDefault();e.returnValue='x'}})}
      // A message comes in after a while, as in a chat: a notification, a sound, a number in the title, another icon.
      function message(ms){setTimeout(()=>{const n=new Notification('A new message',{body:'from the test page'});n.onshow=()=>said.push('notification');n.onerror=()=>said.push('no notification');play(2600);document.title='(1) '+document.title;icon('red')},ms)}
      function icon(colour){document.querySelector('[rel=icon]')?.remove();const c=document.createElement('canvas');c.width=c.height=32;const x=c.getContext('2d');x.fillStyle=colour;x.fillRect(0,0,32,32);
        const l=document.createElement('link');l.rel='icon';l.href=c.toDataURL();document.head.append(l)}
      let sound;function play(ms){if(ms)setTimeout(()=>sound.close(),ms);sound=new AudioContext();const o=sound.createOscillator(),g=sound.createGain();g.gain.value=.002;o.connect(g).connect(sound.destination);o.start()}</script>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const port = server.address().port;

// --- Keys and clicks
const CMD = 1 << 20;
const codes = {a: 0, s: 1, d: 2, f: 3, h: 4, g: 5, z: 6, x: 7, c: 8, v: 9, b: 11, q: 12, w: 13, e: 14, r: 15, y: 16, t: 17, o: 31, u: 32, i: 34, p: 35, l: 37, j: 38, k: 40, n: 45, m: 46, ' ': 49};
const named = {Return: [36, '\r'], Escape: [53, '\x1b'], Tab: [48, '\t'], F7: [98, '\uf70a']};
function key(name, modifiers = 0, after = 30) {
  const [code, characters] = named[name] ?? [codes[name.toLowerCase()], name];
  const event = {code, characters, plain: characters, modifiers: modifiers | (name.length === 1 && name !== name.toLowerCase() ? 1 << 17 : 0)};
  return [{type: 'keydown', after, ...event}, {type: 'keyup', after: 12, ...event}];
}
const typed = text => [...text].flatMap(letter => key(letter));
const click = ([x, y], clicks = 1) => Array.from({length: clicks}, (_, n) => [{type: 'down', x, y, clicks: n + 1, after: n ? 90 : 0}, {type: 'up', x, y, clicks: n + 1, after: 40}]).flat();
const move = ([x, y]) => [{type: 'move', x: x - 6, y, after: 0}, {type: 'move', x, y, after: 60}];

// --- The Profile: ids are readable in a file of preferences
const id = (kind, n) => `0000000${kind}-0000-4000-8000-${String(n).padStart(12, '0')}`;
const SPACE = id(1, 1), OTHER = id(1, 2), FOLDER = id(2, 1), DEEP = id(2, 2);
const PINS = [['tube'], ['moved'], ['news'], ['inner', FOLDER], ['deep', DEEP], ['deeper', DEEP], ['last'], ['song', '', true], ['mail', '', true], ['chat', '', true]];
const MAY_NOTIFY = ['chat', 'inner'];  // the sites the person allowed to send notifications
const pinId = site => id(3, PINS.findIndex(([name]) => name === site) + 1);
async function seed(profile, more = {}) {
  await mkdir(join(profile, 'Default'), {recursive: true});
  const folder = (id, name, parent_id, before_pin) => ({id, name, space_id: SPACE, parent_id, collapsed: false, before_pin, slot: parent_id ? 1 : 2});
  await writeFile(join(profile, 'Default/Preferences'), JSON.stringify({...more, profile: {name: 'Person', using_default_name: false, exit_type: 'Normal',
    content_settings: {exceptions: {notifications: Object.fromEntries(MAY_NOTIFY.map(site => [`http://${site}.test:80,*`, {last_modified: '13400000000000000', setting: 1}]))}}}, crescent: {
    onboarding: {completed: true}, auto_archive_hours: 0,
    workspace_registry: {version: 1, spaces: [{id: SPACE, name: 'Home'}, {id: OTHER, name: 'Work'}]},
    sidebar_folders: {version: 1, folders: [folder(FOLDER, 'Music', '', pinId('last')), folder(DEEP, 'Live', FOLDER, '')]},
    kept_pins: PINS.map(([site, folder, favorite]) => ({id: pinId(site), url: `http://${site}.test/`, space: SPACE, title: capital(site), ...(folder ? {folder} : {}), ...(favorite ? {favorite} : {})})),
  }}));
  await writeFile(join(profile, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false}, internal_only_uis_enabled: true, profile: {info_cache: {Default: {name: 'Person', is_using_default_name: false}}}}));
}

// --- The browser
let browser;
class Browser {
  async start({profile, addresses = [], preferences, keys} = {}) {
    browser = this;
    this.own = await mkdtemp('/tmp/crescent-pin-names-');
    this.profile = profile ?? join(this.own, 'profile');
    if (profile) await rm(join(profile, 'DevToolsActivePort'), {force: true}); else await seed(this.profile, preferences);
    if (keys) { await mkdir(join(this.own, 'config'), {recursive: true}); await writeFile(join(this.own, 'config/keybindings.toml'), keys); }
    this.socket = join(this.own, 's');
    await run('/usr/bin/open', ['-n', '-a', resolve(options.app), '--env', `DYLD_INSERT_LIBRARIES=${library}`, '--env', `CRESCENT_TEST_EVENTS=${this.socket}`,
      '--args', `--user-data-dir=${this.profile}`, '--profile-directory=Default', `--crescent-config-dir=${join(this.own, 'config')}`, '--use-mock-keychain', '--no-first-run',
      '--no-default-browser-check', '--disable-background-networking', '--crescent-safe-browsing-proxy=off', '--disable-features=MacAppCodeSignClone,SystemNotifications',
      `--host-resolver-rules=MAP *.test 127.0.0.1:${port}, MAP * ^NOTFOUND, EXCLUDE 127.0.0.1`, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
      `--unsafely-treat-insecure-origin-as-secure=${MAY_NOTIFY.map(site => `http://${site}.test`)}`, ...addresses]);
    const [debug, path] = await until('the debugger', async () => { try { return (await readFile(join(this.profile, 'DevToolsActivePort'), 'utf8')).trim().split('\n'); } catch { return null; } }, 30000);
    this.port = debug; this.cdp = await connectCDP(`ws://127.0.0.1:${debug}${path}`);
    this.pid = Number((await run('/usr/bin/pgrep', ['-f', `user-data-dir=${this.profile} `])).stdout.split('\n')[0]);
    await until('the window', async () => (await this.state()).window, 30000);
    await this.ask({op: 'frame', rect: '{{10, 60}, {1180, 860}}'});
    let last = '', since = Date.now();  // (the pins come one after another)
    await until('the rows to hold still', async () => {
      const now = JSON.stringify((await this.rows()).map(r => [r.name, r.y]));
      if (now !== last) { last = now; since = Date.now(); }
      return now.length > 40 && Date.now() - since > 1500;
    }, 40000);
    return this;
  }
  ask(command) {
    return new Promise((done, fail) => {
      const socket = connect(this.socket); let text = '';
      socket.on('error', fail); socket.on('close', () => fail(new Error('the browser is gone')));
      socket.setTimeout(15000, () => { socket.destroy(); fail(new Error('the browser does not answer: ' + command.op)); });
      socket.on('data', data => { text += data; if (text.endsWith('\n')) { socket.end(); done(JSON.parse(text)); } });
      socket.write(JSON.stringify(command) + '\n');
    });
  }
  state() { return this.ask({op: 'state'}); }
  async things() { return (await this.ask({op: 'things'})).things; }
  async play(events, settle = 450) { await sleep((await this.ask({op: 'play', events: events.flat()})).ms + settle); }
  async front() {
    for (let go = 0; go < 6; ++go) { const s = await this.state(); if (s.key && s.active) return s; await this.ask({op: 'activate'}); await sleep(350); }
    throw new Error('the test window does not come to the front');
  }
  // The sidebar's rows and tiles, by where they are: {name, tile, x, y, w, h, spot}.
  async rows() {
    return (await this.things()).filter(t => t.role === 'AXRadioButton' && t.x < 240 && t.w > 12).map(t => ({...t, tile: t.w < 120 && t.y < 300,
      name: t.name.replace(/ - (Memory usage|Pinned|Audio|Unloaded|Away from|Left view|Right view).*$/i, '').replace(/^Open (pin|Favorite): /, ''), spot: [Math.round(t.x + Math.min(90, t.w / 2)), Math.round(t.y + t.h / 2)]}));
  }
  async names() { return (await this.rows()).map(r => r.name); }
  async row(name) { return until(`a row "${name}"`, async () => (await this.rows()).find(r => r.name === name || r.name === '/ ' + name)).catch(async e => { throw new Error(e.message + ' among ' + (await this.things()).filter(t => t.x < 240).map(t => t.role + ' ' + t.name).join(' | ')); }); }
  async click(name) { await this.front(); await this.play(click((await this.row(name)).spot), 900); }
  async rename(name, to) {
    if (process.env.RENAME_BY_MENU) { await this.menu(name, this.today ? 'Rename Tab…' : 'Rename Pinned Tab…'); await this.play([...typed(to), ...key('Return')], 900); return; }  // (v0.1.5 has no double click)
    await this.front(); await this.play(click((await this.row(name)).spot, 2), 700);
    await until('the name field', async () => (await this.things()).find(t => t.name === 'Tab name'));
    await this.play(typed(to), 100); const {text, lost, foreign, key: front} = await this.state();
    await this.play(key('Return'), 600);
    if (text !== to) console.log('       what was typed is not in the field:', JSON.stringify({text, lost, foreign, front}));
  }
  async close() { await this.front(); await this.play(key('w', CMD), 1100); }
  // Opens the menu of a row; picks `item` in it, or closes it again. The answer: its items, a greyed one with "(off)" after it.
  async menu(name, item, picture) {
    await this.front(); const [x, y] = (await this.row(name)).spot;
    await this.play([{type: 'rightdown', x, y, clicks: 1, after: 0}, {type: 'rightup', x, y, clicks: 1, after: 40}], 700);
    const {titles = [], enabled = []} = await this.ask({op: 'menu', path: ['no such item']});
    const items = titles.map((title, i) => title + (enabled[i] === false ? ' (off)' : ''));
    if (picture) await this.shot(picture, 'screen');
    if (item) { const {picked} = await this.ask({op: 'menu', path: [item]}); if (!picked) throw new Error(`no "${item}" in ${items.join(' | ')}`); await sleep(1200); }
    else await this.play(key('Escape'), 500);
    return items;
  }
  // The sidebar's pinned part, top to bottom, folders too: "Music/" is a folder. `window`: another window than the one in front.
  async outline(window) {
    const {things} = await this.ask({op: 'things', window});
    return things.filter(t => t.x < 240 && t.h > 12 && t.h < 60 && (t.role === 'AXRadioButton' && t.w > 120 || /^(Collapse|Expand) folder: /.test(t.name))).sort((a, b) => a.y - b.y)
      .map(t => /folder: /.test(t.name) ? t.name.replace(/^.*folder: /, '').replace(/,.*/, '') + '/' : t.name.replace(/ - .*$/, '').replace(/^Open pin: /, ''));
  }
  // The address of the page the window shows ("" for the empty page).
  async shown() {
    for (const t of await this.pages()) if (/\.test/.test(t.url) && await this.inPage(t.url.replace('http://', '').replace('.test', ''), 'document.visibilityState') === 'visible') return t.url.replace('http://', '').replace('.test', '');
    return '';
  }
  async pages() { return (await (await fetch(`http://127.0.0.1:${this.port}/json/list`)).json()).filter(t => t.type === 'page'); }
  // In a loaded page of `where` (a site, or a site and a path), else undefined: a page that is not loaded is listed all the same, and answers nothing.
  async inPage(where, expression) {
    const address = where.includes('/') ? t => t.url === 'http://' + where.replace('/', '.test/') : t => t.url.startsWith(`http://${where}.test/`);
    for (const target of (await this.pages()).filter(address)) {
      const cdp = await connectCDP(target.webSocketDebuggerUrl);
      try {
        const value = (await Promise.race([cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true}), sleep(1500)]))?.result?.value;
        if (value !== undefined) return value;
      } catch {} finally { cdp.close(); }
    }
    return undefined;
  }
  async goOn(site, path) { await this.inPage(site, `location.href='/${path}'`); await until('the page ' + path, () => this.inPage(site, `document.readyState==='complete'&&location.pathname==='/${path}'`)); await sleep(500); }
  async kept() { return JSON.parse(await readFile(join(this.profile, 'Default/Preferences'), 'utf8')).crescent.kept_pins; }
  // The dialog the browser shows, if any: a picture of it.
  async dialog(name) { const others = (await this.state()).others, [box] = others.filter(o => !/Popup|Tooltip|Menu/i.test(o.class)); if (process.env.DEBUG) console.log(JSON.stringify(others)); if (box && options.shots && options.picture) await run(options.picture, [String(this.pid), String(box.window), join(options.shots, name + '.png')]).catch(e => console.log('no picture', e.message)); return box; }
  async shot(name, of) { if (options.shots && options.picture) await run(options.picture, [String(this.pid), (of ? of + ':' : '') + (await this.state()).window, join(options.shots, name + '.png')]).catch(e => console.log('no picture', e.message)); }
  async end(how) {
    if (how === 'kill') process.kill(this.pid, 'SIGKILL'); else await this.cdp.send('Browser.close').catch(() => {});
    this.cdp.close();
    await until('the browser to end', () => { try { process.kill(this.pid, 0); return false; } catch { return true; } }, 30000).catch(() => process.kill(this.pid, 'SIGKILL'));
  }
  async again(how) { await sleep(1200); await this.end(how); await sleep(500); return new Browser().start({profile: this.profile}); }
}

const results = [];
function check(name, pass, note = '') {
  const text = pass === true ? '' : JSON.stringify(note === '' ? pass : note);
  results.push({name, pass: pass === true, note: text});
  console.log(`${pass === true ? 'pass' : 'FAIL'}  ${name}${text ? '  -> ' + text : ''}`);
}
const has = (names, name) => names.includes(name) || names.includes('/ ' + name) || names;
const groups = new Set(options.only.split(','));
const work = await mkdtemp(join(tmpdir(), 'crescent-pin-names-build-'));
const library = join(work, 'events.dylib');
await run('xcrun', ['clang', '-dynamiclib', '-fobjc-arc', '-framework', 'AppKit', '-o', library, join(here, 'mac-test-real-events.m')]);
if (options.shots) await mkdir(options.shots, {recursive: true});

// The Spaces page, opened with the Library's buttons; and what its cards say.
async function spacesPage(b) {
  await b.front();
  for (let go = 0; go < 12; ++go) {
    const things = await b.things(), names = things.map(t => t.name);
    if (names.some(n => n.startsWith('Show Space: '))) return things;
    const step = things.find(t => t.role === 'AXButton' && t.name === (names.includes('Archived Tabs') ? 'Spaces' : 'Library'));
    if (step) await b.play(click([step.x + step.w / 2, step.y + step.h / 2]), 900); else await sleep(500);
  }
  throw new Error('the Spaces page did not open');
}

async function names() {
  let b = await new Browser().start({addresses: ['http://today.test/']});
  console.log('      ', (await b.names()).join(' | '));
  for (const [site, to] of [['tube', 'my videos'], ['deep', 'live set'], ['today', 'my page']]) {
    b.today = site === 'today'; await b.click(capital(site)); await b.rename(capital(site), to);
    check(`${site}: renamed`, has(await b.names(), to));
    await b.goOn(site, 'some-video'); check(`${site}: on another page`, has(await b.names(), to)); await b.shot(`names-${site}-away`);
    await b.inPage(site, `go('next','Next video')`); await sleep(500); check(`${site}: the page changes itself`, has(await b.names(), to));
    if (site === 'today') continue;
    await b.close(); check(`${site}: closed with Cmd+W`, (await b.names()).includes(to) || await b.names()); await b.shot(`names-${site}-closed`);
    await b.click(to); check(`${site}: opened again`, has(await b.names(), to)); await b.goOn(site, 'other');
    const {x, w, spot: [, y]} = await b.row(to); await b.play([...move([x + w - 14, y]), ...click([x + w - 14, y])], 1100);
    check(`${site}: closed with "−"`, (await b.names()).includes(to) || await b.names());
    await b.click(to); await b.goOn(site, 'third');
  }
  // A Favorite: its name is in the menu's dialog, its tile says it.
  await b.click('Song'); await b.menu('Song', 'Rename Pinned Tab…'); await b.play([...typed('radio'), ...key('Return')], 900);
  check('a Favorite: renamed', has(await b.names(), 'radio')); await b.goOn('song', 'track'); check('a Favorite: on another page', has(await b.names(), 'radio'));
  await b.close(); check('a Favorite: after Cmd+W', has(await b.names(), 'radio'));
  const all = ['my videos', 'live set', 'my page', 'radio'];
  const cards = async when => { const things = await spacesPage(b); if (process.env.DEBUG) console.log(things.map(t => `${t.role} ${Math.round(t.x)},${Math.round(t.y)} ${t.name}`).join('\n')); const said = things.filter(t => /^Open /.test(t.name)).map(t => t.name.replace(/^Open [^:]*: /, '')); check(`the cards of the Spaces page, ${when}`, all.every(n => said.some(s => s === n || s === '/ ' + n)) || said); await b.shot(`names-cards-${when.replaceAll(' ', '-')}`); };
  await cards('before a start');
  for (const how of ['quit', 'kill']) {
    b = await b.again(how); const now = await b.names();
    check(`after a ${how}: every name is there, once`, all.every(n => now.filter(m => m === n || m === '/ ' + n).length === 1) || now);
    check(`after a ${how}: the same pins`, (await b.kept()).length === PINS.length || await b.kept());
    await cards(`after a ${how}`);
  }
  await b.end();
}

// A pin with no name of its own that is closed on another page: it opens at its own address again, and is called what that page is called.
async function titles() {
  let b = await new Browser().start({addresses: ['http://today.test/']});
  const closed = async (site, name, how, what) => { if (how === 'minus') { const now = await b.row('Other'); const x = now.x + now.w - 14, y = now.spot[1]; await b.play([...move([x, y]), ...click([x, y])], 1100); } else await b.close();
    const names = await b.names(); check(`${site}: ${what}`, names.includes(name) && await b.inPage(site, 'born') === undefined || names); };
  await b.click('Tube'); await b.goOn('tube', 'some-video'); check('tube: open on another page, it says that page, as before', (await b.names()).includes('Some video') || await b.names()); await b.shot('titles-tube-open');
  await closed('tube', 'Tube', 'key', 'another page, then Cmd+W'); await b.shot('titles-tube-closed');
  await b.click('Tube'); await b.goOn('tube', 'other'); await closed('tube', 'Tube', 'minus', 'another page, then "−"');
  await b.click('Tube'); await sleep(800); await b.inPage('tube', `go('next','Next video')`); await sleep(500); await closed('tube', 'Tube', 'key', 'the page went on by itself');
  await b.click('Tube'); await sleep(800); await b.inPage('tube', `document.title='First the title'`); await sleep(60); await b.inPage('tube', `go('later','First the title')`); await sleep(500); await closed('tube', 'Tube', 'key', 'it went on by itself, its title first');
  await b.click('Tube'); await sleep(800); await b.inPage('tube', `document.title='(3) Tube'`); await sleep(1200); await b.goOn('tube', 'more'); await closed('tube', '(3) Tube', 'key', 'the title its own page had last');
  await b.click('Deep'); await b.goOn('deep', 'concert'); await closed('deep', 'Deep', 'key', 'in a folder in a folder');
  await b.click('Moved'); await until('the page it leads to', () => b.inPage('landed', 'born')); await sleep(500); await b.goOn('landed', 'elsewhere'); await b.close(); check('an address that leads to another: what it leads to is its page', (await b.names()).includes('Home') || await b.names());
  await b.click('Song'); await b.goOn('song', 'track'); await b.close(); check('a Favorite closed with Cmd+W on another page: its own page', (await b.names()).includes('Song') || await b.names());
  await b.click('Song'); await b.goOn('song', 'track'); check('a Favorite open on another page says that page', (await b.names()).includes('Track') || await b.names()); await b.menu('Track', 'Unload Tab'); check('a Favorite unloaded: its own page', (await b.names()).includes('Song') || await b.names());
  await b.play(move([60, 82]), 1500); await b.shot('titles-favorite-pointed-at'); await b.play(move([700, 600]), 500);
  const all = ['(3) Tube', 'Deep', 'Home', 'Song', 'News', 'Mail'], none = ['Some video', 'Next video', 'First the title', 'More', 'Concert', 'Elsewhere', 'Track', 'Story'];
  const right = names => all.every(n => names.includes(n)) && !none.some(n => names.some(m => m.endsWith(n))) || names;
  await b.click('News'); await b.goOn('news', 'story');  // (open on another page when the browser stops)
  const cards = async when => { const said = (await spacesPage(b)).filter(t => /^Open /.test(t.name)).map(t => t.name.replace(/^Open [^:]*: /, '')); check(`the cards of the Spaces page, ${when}`, right(said)); await b.shot(`titles-cards-${when.replaceAll(' ', '-')}`); };
  for (const how of ['quit', 'kill']) {
    b = await b.again(how); if (how === 'quit') await b.click('Today'); let names = await b.names();
    if (names.some(n => n.endsWith('Story'))) { await b.click('Today'); names = await b.names(); if (names.some(n => n.endsWith('Story'))) { await b.click('Story'); await b.close(); names = await b.names(); } }  // (the page in front comes back open)
    check(`after a ${how}: every pin says its own page`, right(names)); await cards(`after a ${how}`);
    const kept = (await b.kept()).map(k => k.title); check(`after a ${how}: what the Profile keeps`, !none.some(n => kept.includes(n)) && kept.includes('Deep') && kept.includes('News') || kept);
    if (how === 'quit') { b = await b.again('quit'); await b.click('News'); await b.goOn('news', 'story'); }
  }
  await b.end();
}

// "Pin Current Page Below": in a folder in a folder, before a folder, and at the end; the live page stays, and the pin is there again at its own address.
async function below() {
  let b = await new Browser().start({addresses: ['http://today.test/']});
  const item = 'Pin Current Page Below';
  check('a pin on its own page: the item is there, greyed', (await b.menu('Tube')).includes(item + ' (off)') || await b.menu('Tube'));
  check('a Favorite: no such item', !(await b.menu('Song')).some(t => t.startsWith(item)));
  await b.front(); const first = (await b.state()).window; await b.play(key('n', CMD), 3500); const second = (await b.state()).window; await b.ask({op: 'activate', window: first}); await sleep(600);
  await b.click('Deep'); await b.rename('Deep', 'live set'); const made = [];
  // `follows`: what comes after the new row.
  for (const [site, name, path, follows] of [['deep', 'live set', 'concert', 'Deeper'], ['news', 'News', 'story', 'Music/'], ['inner', 'Inner', 'album', 'Live/'], ['last', 'Last', 'end-page', undefined]]) {
    await b.click(name); await b.goOn(site, path); const born = await b.inPage(`${site}/${path}`, 'born'), loads = asked[`${site}/${path}`];
    if (site === 'last') await b.menu(capital(path), 'Keep Loaded');  // (the pin's own choice, which it keeps)
    if (site === 'deep') { await b.shot('below-before'); await b.menu(name, undefined, 'below-menu').then(items => check('on another page: the item can be chosen', items.includes(item) || items)); }
    const title = capital(path); await b.menu(site === 'deep' ? name : title, item); await sleep(500); const rows = await b.outline(first), at = rows.indexOf(title); made.push([site, path, title]);
    check(`${site}: the new pin is right below`, rows[at - 1] === name && (follows ? rows[at + 1] === follows : !rows.slice(at + 1).some(r => ['Tube', 'Deeper', 'Music/'].includes(r))) || rows);
    check(`${site}: the page went on, not loaded again`, born !== undefined && await b.inPage(`${site}/${path}`, 'born') === born && asked[`${site}/${path}`] === loads && await b.shown() === `${site}/${path}` || {born, now: await b.inPage(site, 'born'), shown: await b.shown()});
    if (site === 'deep') await b.shot('below-after');
    if (site === 'last') { await sleep(800); check('last: kept loaded, so it is loaded at its own address, and the new pin is an ordinary one', await b.inPage('last/', 'born') !== undefined && !(await b.kept()).some(k => k.keep_loaded)); }
    await sleep(900); const other = await b.outline(second); check(`${site}: the same place in the other window`, other[other.indexOf(title) - 1] === name && (!follows || other[other.indexOf(title) + 1] === follows) || other);
  }
  const list = async () => (await b.kept()).map(k => `${k.id === pinId(k.url.match(/\/\/(\w+)/)[1]) ? 'own' : 'new'} ${k.url} ${k.name ?? ''} ${k.folder ?? ''}`).sort();
  const loads = asked['deep/']; await b.click('live set'); check('the pin opened again: its own page, its name', asked['deep/'] === loads + 1 && await b.shown() === 'deep/' && has(await b.names(), 'live set') === true || await b.shown());
  await b.click('Concert'); await b.close(); check('the new pin closed with Cmd+W stays, and opens its page', (await b.names()).includes('Concert')); await b.click('Concert'); check('… opened again', await b.shown() === 'deep/concert' || await b.shown());
  await b.row('Concert'); await sleep(400); const before = await b.outline(first); let saved;
  const today = async () => { let n = 0; for (const w of (await b.state()).windows) n += (await b.outline(w)).filter(r => r === 'Today').length; return n; };
  for (const how of ['quit', 'kill']) {
    b = await b.again(how); const rows = list => JSON.stringify(list.filter(r => r !== 'Today'));  // (the other window may be the one in front)
    let now; await until('the rows', async () => rows(now = await b.outline()) === rows(before)).catch(() => {});  // (one that is loaded at the start says its address until its page is there)
    check(`after a ${how}: the same rows in the same order`, rows(now) === rows(before) || {before, now});
    if (!saved) {
      saved = await list();
      check('saved: every pin at its own address with its name, and the new ones', saved.length === PINS.length + 4 && saved.includes(`own http://deep.test/ live set ${DEEP}`) && saved.includes(`new http://deep.test/concert  ${DEEP}`) && saved.includes(`new http://inner.test/album  ${FOLDER}`) || saved);
    }
    check(`after a ${how}: the open Today tab is there, once`, await today() === 1 || await today());
    check(`after a ${how}: the same pins saved`, JSON.stringify(await list()) === JSON.stringify(saved) || await list());
  }
  await b.end();
}

// Unloads as the browser asks for them when memory is short, one page at a time.
const DISCARD = `(async()=>{const p=(await import('chrome://discards/discards.mojom-webui.js')).DetailsProvider.getRemote();for(let i=0;i<8;++i){await p.discard();await new Promise(r=>setTimeout(r,350))}
  return JSON.stringify((await p.getTabDiscardsInfo()).infos.map(i=>[i.tabUrl,i.loadingState,i.cannotDiscardReasons]))})()`;
// A Favorite with music on is left with it; its menu unloads it; idle and with nothing to say it goes as a pin does.
async function favorites() {
  let b = await new Browser().start({addresses: ['http://today.test/']});
  check('a Favorite nobody opened is not loaded', !asked['song/'] && !asked['mail/'] || asked);
  await b.click('Tube'); await b.close(); check('a pin is unloaded by Cmd+W, as before', await b.inPage('tube', 'born') === undefined);
  await b.click('Song'); await until('the page of Song', () => b.inPage('song', `document.readyState==='complete'&&born`)); await b.inPage('song', 'play()'); await sleep(1500); const born = await b.inPage('song', 'born'); await b.close();
  check('Cmd+W on a Favorite: it stays loaded, with its music', await b.inPage('song', 'born') === born && await b.inPage('song', 'sound.state') === 'running' || {born, now: await b.inPage('song', 'born'), sound: await b.inPage('song', 'sound.state')});
  check('… and the window shows another tab', await b.shown() === 'today/' || await b.shown()); await b.shot('favorites-left');
  await b.click('News'); await b.click('Today'); await b.close(); await b.close(); const empty = await b.shown(); check('Cmd+W on the last open tab: the empty page, not a Favorite that was left', empty === '' && (await b.rows()).length > 0 || empty);
  check('the Favorite plays still', await b.inPage('song', 'born') === born && await b.inPage('song', 'sound.state') === 'running');
  const items = await b.menu('Song', undefined, 'favorites-menu'); check('the menu of a Favorite with music: Unload Tab can be chosen', items.includes('Unload Tab') || items);
  await b.menu('Song', 'Unload Tab'); check('Unload Tab: unloaded, its tile stays', await b.inPage('song', 'born') === undefined && has(await b.names(), 'Song') === true || await b.names());
  await b.click('Song'); await b.menu('Song', 'Unload Tab'); check('Unload Tab on the Favorite in front: the window leaves it, and it is unloaded', await b.inPage('song', 'born') === undefined && await b.shown() !== 'song/' || await b.shown());
  await b.click('Song'); await b.goOn('song', 'track'); const close = (await b.menu('Track')).find(t => /^Close( Tab)?$/.test(t)); await b.menu('Track', close); check('Close in its menu unloads it as well', close && await b.inPage('song', 'born') === undefined); await b.click('Song'); check('… and it opens at its own address', await b.shown() === 'song/' || await b.shown());
  await b.close(); check('Cmd+W with nothing going on: unloaded', await b.inPage('song', 'born') === undefined); const loads = {...asked};
  for (const how of ['quit', 'kill']) { b = await b.again(how); check(`after a ${how}: the tiles are there, once, and not loaded`, (await b.names()).filter(n => n === 'Song' || n === 'Mail').length === 2 && asked['song/'] === loads['song/'] && asked['mail/'] === loads['mail/'] || {asked, loads}); }
  await b.end();
}

// What a page is, now: loaded still (the same document), and not in front.
const ready = (b, site) => until('the page of ' + site, () => b.inPage(site, `document.readyState==='complete'&&born`));
async function left(b, site, born, name, stays, extra = true) {
  await until('the window to leave ' + site, async () => await b.shown() !== site + '/').catch(() => {}); await sleep(500);
  const now = await b.inPage(site, 'born'), shown = await b.shown();
  check(name, (stays ? now === born : now === undefined) && shown !== site + '/' && extra || {stays, born, now, shown, extra});
}
// The question "Leave site?" of a page, heard where the browser is about to show it.
async function questions(b, site) {
  const target = (await b.pages()).find(t => t.url.startsWith(`http://${site}.test/`)), heard = [];
  const cdp = await connectCDP(target.webSocketDebuggerUrl, {onEvent: e => { if (e.method === 'Page.javascriptDialogOpening') heard.push(e.params.type); }}); await cdp.send('Page.enable');
  return {heard, close: () => cdp.close()};
}
const input = async (b, text) => { const {width, height} = await b.state(); const web = await b.inPage(await b.shown().then(s => s.replace(/\/$/, '')), '[innerWidth,innerHeight].join()'); const [w, h] = web.split(',').map(Number);
  await b.play(click([width - w - 6 + 60, height - h - 6 + 140])); if (text) await b.play(typed(text)); };
const line = 'Stays Loaded: ';
// With typed text the menu says why the page stays, and that "Unload Tab" would lose it.
const typedSays = items => items.includes(line + 'Has Text You Typed (off)') && items.includes("Can't Unload: Unsaved Input (off)") && !items.some(t => t.startsWith('Unload Tab'));
const gone = async (b, name, site) => { await b.menu(name, 'Unload Tab'); return await b.inPage(site, 'born') === undefined; };

// The Close Tab key on a Favorite, a pin and a pin in a folder: what plays, may notify or is kept loaded is left; the rest unloads. Then "Unload Tab" of each.
async function closing() {
  let b = await new Browser().start({addresses: ['http://today.test/']});
  for (const [site, what, prepare, why] of [['song', 'a Favorite, nothing going on'], ['tube', 'a pin, nothing going on'], ['deep', 'a pin in a folder, nothing going on'],
    ['mail', 'a Favorite with sound', 'play()', 'Playing Sound'], ['news', 'a pin with sound', 'play()', 'Playing Sound'], ['deeper', 'a pin in a folder with sound', 'play()', 'Playing Sound'],
    ['chat', 'a Favorite that may send notifications', '0', 'Can Send Notifications'], ['inner', 'a pin in a folder that may send notifications', '0', 'Can Send Notifications'], ['last', 'a pin kept loaded', 'keep', '']]) {
    const name = capital(site); await b.click('Today'); await b.click(name); const born = await ready(b, site);
    if (prepare === 'keep') await b.menu(name, 'Keep Loaded'); else if (prepare) { await b.inPage(site, prepare); await sleep(prepare === 'play()' ? 1500 : 200); }
    await b.close(); await left(b, site, born, `Cmd+W on ${what}: ${why === undefined ? 'unloaded' : 'loaded still, the window left it'}`, why !== undefined, prepare !== 'play()' || await b.inPage(site, 'sound.state') === 'running');
    if (why === undefined) continue;
    const items = await b.menu(name, undefined, ['mail', 'chat', 'inner'].includes(site) ? `closing-menu-${site}` : undefined), said = items.filter(t => t.startsWith(line));
    check(`${what}: its menu says why, and can unload it`, JSON.stringify(said) === JSON.stringify(why ? [line + why + ' (off)'] : []) && items.includes('Unload Tab') || items);
  }
  await b.shot('closing-all-left');
  for (const site of ['mail', 'news', 'deeper', 'chat', 'inner', 'last']) check(`Unload Tab of ${site}: unloaded`, await gone(b, capital(site), site));
  // On the page in front, and "−" on a pin that is not in front, which the key would leave loaded.
  await b.click('Chat'); await ready(b, 'chat'); check('Unload Tab of the page in front: the window leaves it, unloaded', await gone(b, 'Chat', 'chat') && await b.shown() !== 'chat/' || await b.shown());
  const minus = async name => { const {x, w, spot: [, y]} = await b.row(name); await b.play([...move([x + w - 14, y]), ...click([x + w - 14, y])], 1300); };
  await b.click('Inner'); const born = await ready(b, 'inner'); await minus('Inner'); await left(b, 'inner', born, '"−" on a pin in front that may send notifications: as Cmd+W, left loaded', true);
  await minus('Inner'); check('"−" again, not in front: unloaded', await b.inPage('inner', 'born') === undefined);
  // The key pressed twice quickly takes two pages, and a page that is opened again while it is asked stays.
  await b.click('Tube'); await ready(b, 'tube'); await b.click('News'); await ready(b, 'news'); await b.front(); await b.play([...key('w', CMD), ...key('w', CMD, 120)], 1500);
  check('Cmd+W twice, quickly: both unloaded', await b.inPage('news', 'born') === undefined && await b.inPage('tube', 'born') === undefined);
  await b.click('Song'); const slow = await ready(b, 'song'); await input(b); await b.inPage('song', 'guard(false,900)'); const {spot} = await b.row('Song'); await b.front(); await b.play([...key('w', CMD), ...click(spot).map((e, i) => i ? e : {...e, after: 250})], 1800);
  check('opened again before the page has answered: it stays, loaded', await b.inPage('song', 'born') === slow && await b.shown() === 'song/' || {now: await b.inPage('song', 'born'), slow, shown: await b.shown()});
  await b.close(); await sleep(1200); check('… and the next Cmd+W unloads it', await b.inPage('song', 'born') === undefined);
  // A restart: only what is kept loaded comes back loaded.
  await b.click('Last'); await ready(b, 'last'); await b.close(); await b.click('Chat'); await ready(b, 'chat'); await b.close(); await b.click('Today'); const before = {...asked};
  for (const how of ['quit', 'kill']) { b = await b.again(how); await sleep(2500); check(`after a ${how}: the pin kept loaded is loaded, the one that may send notifications waits to be opened`, asked['last/'] > before['last/'] && asked['chat/'] === before['chat/'] || {asked, before}); before['last/'] = asked['last/']; }
  await b.end();
}

// A pinned split view closes as one, and each of its pages goes by the rule of a pin on its own.
async function split() {
  const b = await new Browser().start({addresses: ['http://today.test/', 'http://left.test/', 'http://right.test/']}); await b.click('Left'); await b.menu('Right', 'New Split View with Current Tab'); await sleep(800); await b.front(); await b.play(key('d', CMD), 1500);
  const left = await ready(b, 'left'); let right = await ready(b, 'right'); await b.inPage('left', 'play()'); await sleep(1500); await b.shot('split-open'); await b.close(); await sleep(900); const front = () => b.shown();
  check('a pinned split view with one page that plays: that one stays loaded, the other unloads, the window leaves both', await b.inPage('left', 'born') === left && await b.inPage('left', 'sound.state') === 'running' && await b.inPage('right', 'born') === undefined && await front() === 'today/' || {left: await b.inPage('left', 'born'), right: await b.inPage('right', 'born'), shown: await front()}); await b.shot('split-left');
  await b.click('Right'); await until('the page on the right', () => b.inPage('right', 'born')); await sleep(800); check('… opened again: both pages are there, the one that played as it was', await b.inPage('left', 'born') === left);
  await b.inPage('left', 'sound.close()'); await sleep(3000); right = await b.inPage('right', 'born'); const {width} = await b.state(); await b.play(click([width - 150, 600])); await b.inPage('right', 'guard()'); const q = await questions(b, 'right'); await b.close(); await sleep(900);
  check('one page that would ask: it stays loaded with no question, the other unloads', q.heard.length === 0 && await b.inPage('right', 'born') === right && await b.inPage('left', 'born') === undefined && await front() === 'today/' || {heard: q.heard, right: await b.inPage('right', 'born'), was: right, left: await b.inPage('left', 'born'), shown: await front()});
  const items = await b.menu('Right'), close = items.find(t => /^Close( Split View| Tab)?$/.test(t)); await b.menu('Right', close); const asks = q.heard.length; await b.play(key('Return'), 1500); check('Close in its menu: it asks, and "Leave" unloads it', asks === 1 && await b.inPage('right', 'born') === undefined || {items, asks, right: await b.inPage('right', 'born')}); q.close();
  await b.end();
}

// A page that would ask "Leave site?": by the key it is left loaded and nobody is asked, with what was typed; by its menu it may ask.
async function asking() {
  const b = await new Browser().start({addresses: ['http://today.test/']});
  for (const [site, what] of [['mail', 'a Favorite'], ['tube', 'a pin'], ['deep', 'a pin in a folder']]) {
    const name = capital(site); await b.click('Today'); await b.click(name); const born = await ready(b, site); await input(b, 'hello'); await b.inPage(site, 'guard()'); const q = await questions(b, site);
    const typedText = await b.inPage(site, `document.querySelector('input').value`); await b.close();
    await left(b, site, born, `${what} that would ask: Cmd+W leaves it loaded, with no question`, true, q.heard.length === 0 && typedText === 'hello' || {heard: q.heard, typedText}); if (site === 'mail') await b.shot('asking-left');
    const items = await b.menu(name, undefined, site === 'mail' ? 'asking-menu' : undefined); check(`${what}: its menu says so`, typedSays(items) || items);
    await b.click(name); check(`${what}: opened again, what was typed is there`, await b.inPage(site, `document.querySelector('input').value`) === 'hello' && await b.inPage(site, 'born') === born);
    await b.close(); check(`${what}: Cmd+W again: the same`, q.heard.length === 0 && await b.inPage(site, 'born') === born && await b.shown() !== site + '/'); q.close();
  }
  // By its menu, with nothing typed: the question is shown, and holds or lets go.
  for (const [site, item] of [['song', 'Unload Tab'], ['news', 'Unload Tab'], ['last', 'Close']]) {
    const name = capital(site); await b.click('Today'); await b.click(name); const born = await ready(b, site); await input(b); await b.inPage(site, 'guard()'); const q = await questions(b, site); await b.close(); const silent = q.heard.length === 0 && await b.inPage(site, 'born') === born && (await b.menu(name)).includes(line + 'Page Asks Before Leaving (off)');
    const real = (await b.menu(name)).find(t => t === item || t === item + ' Tab'); await b.menu(name, real); const box = await b.dialog(`asking-question-${site}`); const asks = q.heard.length; await b.play(key('Escape'), 900);
    check(`${site}: "${item}" in its menu asks, and "Cancel" keeps the page`, silent && asks === 1 && await b.inPage(site, 'born') === born || {silent, real, asks, now: await b.inPage(site, 'born')});
    await b.menu(name, real); await b.play(key('Return'), 1300); check(`… "Leave" unloads it`, q.heard.length === 2 && await b.inPage(site, 'born') === undefined || q.heard); q.close();
  }
  // Handlers that do not ask keep nothing.
  await b.click('Inner'); await b.click('Tube'); await b.menu('Tube', 'Close').catch(() => b.menu('Tube', 'Close Tab')); await b.play(key('Return'), 1300);
  await b.click('Tube'); await ready(b, 'tube'); await input(b); await b.inPage('tube', 'guard(false)'); await b.close(); check('a page with a handler that does not ask: unloaded', await b.inPage('tube', 'born') === undefined);
  await b.end();
}

// With another tab in front: the notification and its sound arrive, and the tile and the row show the dot and the speaker.
async function alerts() {
  const b = await new Browser().start({addresses: ['http://today.test/']});
  for (const site of ['chat', 'inner']) {
    const name = capital(site); await b.click(name); await ready(b, site); await input(b); await b.inPage(site, 'message(3500)'); await b.close(); await b.shot(`alerts-${site}-before`); const shown = await b.shown();
    await until('the message', () => b.inPage(site, `said.includes('notification')||said.includes('no notification')`), 9000); await sleep(700); await b.shot(`alerts-${site}-arrived`, 'screen'); const at = (await b.things()).filter(t => t.role === 'AXRadioButton' && t.name.includes(name)).map(t => t.name);
    check(`${site}: with another tab in front the notification arrives and the sound plays`, shown === 'today/' && await b.inPage(site, `said.includes('notification')`) && await b.inPage(site, 'sound.state') === 'running' || {shown, said: await b.inPage(site, 'said.join()')});
    if (site === 'chat') check('chat: its tile says it plays', at.some(n => /audio|playing/i.test(n)) || at);  // (a row in a folder says it in its description: look at the picture) await sleep(5500); await b.shot(`alerts-${site}-after`);
  }
  await b.click('(1) Chat'); await sleep(300); await b.click('Today');
  for (const [name, set] of Object.entries({none: `document.title='Chat';icon('green')`, number: `document.title='(3) Chat'`, inside: `document.title='Inbox (12) - Chat'`, star: `document.title='* Chat'`, bang: `document.title='! Chat'`, icon: `document.title='Chat';icon('red')`})) { await b.inPage('chat', set); await b.inPage('inner', set.replaceAll('Chat', 'Inner')); await sleep(900); await b.shot('dot-' + name); }
  await b.end();
}

// Text typed into a page with no question of its own: a key press, or "−", never loses it.
async function typing() {
  let b = await new Browser().start({addresses: ['http://today.test/']}); const text = site => b.inPage(site, `document.querySelector('input').value`);
  for (const [site, what] of [['song', 'a Favorite'], ['tube', 'a pin'], ['deep', 'a pin in a folder']]) {
    const name = capital(site); await b.click('Today'); await b.click(name); const born = await ready(b, site); await input(b, 'hello'); const there = await text(site); await b.close();
    await left(b, site, born, `${what} with typed text and no question of its own: Cmd+W leaves it loaded`, true, there === 'hello' || there);
    const items = await b.menu(name, undefined, site === 'song' ? 'typing-menu' : undefined); check(`${what}: its menu says so, and does not unload it`, typedSays(items) || items);
    await b.click(name); check(`${what}: opened again, the text is there`, await text(site) === 'hello' && await b.inPage(site, 'born') === born || await text(site)); await b.close();
  }
  const minus = async name => { const {x, w, spot: [, y]} = await b.row(name); await b.play([...move([x + w - 14, y]), ...click([x + w - 14, y])], 1300); };
  const tube = await b.inPage('tube', 'born'); await minus('Tube'); check('"−" on that pin, not in front: it stays, with the text', await b.inPage('tube', 'born') === tube && await text('tube') === 'hello');
  await b.click('Tube'); await b.inPage('tube', `history.pushState({},'','/same')`); await sleep(400); await b.close(); check('another address of the same document: it stays', await b.inPage('tube', 'born') === tube);
  // What ends it: the page loaded anew, and another document.
  await b.click('Tube'); await b.goOn('tube', 'other'); await b.close(); await sleep(600); check('gone on to another document: unloaded', await b.inPage('tube', 'born') === undefined);
  await b.click('Deep'); await b.front(); await b.play(key('r', CMD), 1500); await ready(b, 'deep'); const again = await text('deep'); await b.close(); await sleep(600); console.log(`      loaded again: its text is "${again}", and Cmd+W ${await b.inPage('deep', 'born') === undefined ? 'unloads it' : 'leaves it loaded'}`);
  check('loaded again: unloaded, or left with the text it got back', await b.inPage('deep', 'born') === undefined ? again === '' : again === 'hello');
  await b.click('News'); await ready(b, 'news'); await input(b, 'hello'); const close = (await b.menu('News')).find(t => /^Close( Tab)?$/.test(t)); await b.menu('News', close); check('Close in its menu unloads it, as before', await b.inPage('news', 'born') === undefined);
  // The browser short of memory: it stays too. And an idle page clicked, nothing typed: it goes with Cmd+W.
  await b.click('Mail'); await ready(b, 'mail'); await input(b); await b.close(); await sleep(500); check('a page only clicked in: unloaded', await b.inPage('mail', 'born') === undefined);
  await b.end();
}

// A shut folder shows what the pins in it do that have no row in view, and nothing for one it keeps in view: no alert is drawn twice. In the sidebar and on the cards of the Spaces page.
async function folders() {
  const b = await new Browser().start({addresses: ['http://today.test/']}); const fold = async (name, open) => { const t = (await b.things()).find(t => t.name.startsWith(`${open ? 'Expand' : 'Collapse'} folder: ${name}`)); if (!t) throw new Error('no folder ' + name); await b.play([...click([t.x + 60, t.y + t.h / 2]), ...move([700, 600])], 900); };
  const says = things => Object.fromEntries(['Music', 'Live'].map(name => [name, things.find(t => t.name.includes(`folder: ${name}`))?.name.match(/a tab in it wants attention|audio|playing/gi)?.join() ?? '']));
  const said = async (what, music, live) => { const now = says(await b.things()); check(what, music === !!now.Music && (live === undefined || live === !!now.Live) || now); };
  const wants = 'a tab in it wants attention';
  // (the arrow at the foot of the Library's column)
  const leaveCards = async () => { const back = (await b.things()).filter(t => t.role === 'AXButton' && t.x < 112 && t.w < 112).sort((a, c) => c.y - a.y)[0]; await b.play(click([back.x + back.w / 2, back.y + back.h / 2]), 900); await b.row('Tube'); };
  // A chat left loaded: the shut folder keeps its row in view, which shows it all.
  await b.click('Inner'); await ready(b, 'inner'); await input(b); await b.inPage('inner', 'message(5000)'); await b.close(); await fold('Music'); await b.shot('folders-kept-before');
  await until('the message', () => b.inPage('inner', `said.includes('notification')`), 9000); await sleep(900); await b.shot('folders-kept-arrived'); await said('a message in a pin the shut folder keeps in view: its row shows it, the folder nothing', false);
  check('… its row is there', (await b.names()).includes('(1) Inner') || await b.names()); await sleep(3000); await fold('Music', true);
  // One that is not loaded, with something unread: hidden by the inner folder, then by both.
  await b.click('Deep'); await ready(b, 'deep'); await b.inPage('deep', `document.title='(2) Deep'`); await sleep(600); await b.close(); await sleep(500); check('a pin with something unread is unloaded, and says so still', await b.inPage('deep', 'born') === undefined && (await b.names()).includes('(2) Deep') || await b.names());
  await b.shot('folders-open'); await said('both folders open: neither says anything', false, false);
  await fold('Live'); await b.shot('folders-inner-shut'); await said('the inner folder shut, and its pin hidden: it says so, the open one round it does not', false, true); check('… with the words for it', says(await b.things()).Live === wants || says(await b.things()));
  await fold('Music'); await b.shot('folders-both-shut'); check('both shut, the inner one hidden too: the outer one says it', says(await b.things()).Music === wants && !(await b.things()).some(t => /folder: Live/.test(t.name)) || says(await b.things()));
  let cards = await spacesPage(b); await sleep(800); await b.shot('folders-card'); check('the card of the Spaces page: the same', says(cards).Music === wants || says(cards)); await leaveCards();
  // A pin beside it in the inner folder that sounds is kept in view, and so is that folder: each alert once.
  await fold('Music', true); await fold('Live', true); await b.click('Deeper'); await ready(b, 'deeper'); await b.inPage('deeper', 'play()'); await sleep(1500); await b.close(); await fold('Live'); await fold('Music'); await b.shot('folders-both-in-view');
  { const now = says(await b.things()); check('the inner folder in view under the outer one: it alone says what it hides, and nothing of the pin that sounds in view', now.Live === wants && now.Music === '' || now); }
  cards = await spacesPage(b); await sleep(800); await b.shot('folders-card-in-view'); check('… on the card too', says(cards).Live === wants && says(cards).Music === '' || says(cards)); await leaveCards();
  // Read: nothing any more.
  await fold('Music', true); await fold('Live', true); await b.click('(2) Deep'); await ready(b, 'deep'); await sleep(500); await b.close(); await fold('Live'); await fold('Music'); await b.shot('folders-read'); await said('read: neither says anything', false, false);
  await b.end();
}

// The browser short of memory: what may send notifications, plays, asks or is kept loaded stays; an idle Favorite and an idle pin go.
async function idle() {
  const b = await new Browser().start({addresses: ['http://today.test/']}), born = {};
  for (const [site, does] of [['chat', '0'], ['inner', '0'], ['mail', 'play()'], ['news', 'guard()'], ['last', 'keep'], ['song', '0'], ['tube', '0']]) { await b.click(capital(site)); born[site] = await ready(b, site); if (does === 'keep') await b.menu('Last', 'Keep Loaded'); else { if (does === 'guard()') await input(b); await b.inPage(site, does); await sleep(300); } }
  await b.click('Today'); await sleep(1500);
  const {targetId} = await b.cdp.send('Target.createTarget', {url: 'chrome://discards', background: true}); const {sessionId} = await b.cdp.send('Target.attachToTarget', {targetId, flatten: true}); await sleep(1500);
  const urgent = await b.cdp.send('Runtime.evaluate', {expression: DISCARD, awaitPromise: true, returnByValue: true}, sessionId); await sleep(1500);
  for (const [site, stays] of [['chat', true], ['inner', true], ['mail', true], ['news', true], ['last', true], ['song', false], ['tube', false]]) { const now = await b.inPage(site, 'born'); check(`urgent unloads: ${site} ${stays ? 'stays' : 'goes'}`, (stays ? now === born[site] : now === undefined) || JSON.parse(urgent.result?.value ?? '[]').filter(i => i[0].includes(site))); }
  await b.end();
}

// F7: no question, no change; the page gets the key. A choice from before, and a key of the person's own, hold.
async function f7() {
  const FN = 1 << 23, on = async b => JSON.parse(await readFile(join(b.profile, 'Default/Preferences'), 'utf8')).settings?.a11y?.caretbrowsing?.enabled;
  const press = async (b, name) => { await b.front(); await b.play(click([700, 600])); await b.play(key('F7', FN), 900); await b.shot(`f7-${name}`, 'screen'); await input(b, 'ab'); await b.play(key('F7', FN), 900); await b.play(typed('c')); return b.inPage('today', `said.filter(k=>k==='F7').length+' '+document.querySelector('input').value`); };
  let b = await new Browser().start({addresses: ['http://today.test/']}); let got = await press(b, 'plain'); await sleep(700); await b.end(); check('F7 on a page and in a text field: the page has it, nothing asks, typing goes on', got === '2 abc' && !await on(b) || {got, on: await on(b)});
  b = await new Browser().start({addresses: ['http://today.test/'], preferences: {settings: {a11y: {caretbrowsing: {enabled: true}}}}}); got = await press(b, 'chosen-before'); await b.end(); check('Caret Browsing switched on before: it stays on, F7 does not touch it', got === '2 abc' && await on(b) === true || {got, on: await on(b)});
  b = await new Browser().start({addresses: ['http://today.test/'], keys: '[all]\n"F7" = "caret_browsing.toggle"\n'}); await b.front(); await b.play(click([700, 600])); await b.play(key('F7', FN), 1200); await b.dialog('f7-own-key'); await b.play(key('Return'), 1200); await b.end(); check('a key of the person\'s own for it: it asks, and "Turn On" turns it on', await on(b) === true || await on(b));
}

try {
  if (groups.has('names')) await names();
  if (groups.has('titles')) await titles();
  if (groups.has('below')) await below();
  if (groups.has('favorites')) await favorites();
  if (groups.has('closing')) await closing();
  if (groups.has('split')) await split();
  if (groups.has('asking')) await asking();
  if (groups.has('alerts')) await alerts();
  if (groups.has('typing')) await typing();
  if (groups.has('folders')) await folders();
  if (groups.has('idle')) await idle();
  if (groups.has('f7')) await f7();
} catch (error) { check('the run went on to its end', false, error.stack); await browser?.shot('broke-off'); }
finally {
  if (browser) { try { process.kill(browser.pid, 'SIGKILL'); } catch {} await sleep(500); await rm(browser.profile, {recursive: true, force: true}).catch(() => {}); await rm(browser.own, {recursive: true, force: true}).catch(() => {}); }
  await rm(work, {recursive: true, force: true}); server.close();
}
if (options.out) await writeFile(options.out, JSON.stringify(results, null, 1));
const failed = results.filter(r => !r.pass);
console.log(`${results.length - failed.length} of ${results.length} passed`);
process.exit(failed.length ? 1 : 0);
