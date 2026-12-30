// Copyright 2026 Crescent Authors. MIT License.
// Pins that keep their names and, closed, are called what their own page is; a pin made of the page another pin went on to, and Favorites that stay loaded: tried in a throwaway browser with
// a person's clicks and keys (NSEvents posted inside it by tools/mac-test-real-events.m), with a quit, a kill and a start after each.
// On a Mac whose screen is free (the test browser comes to the front; use neither mouse nor keyboard meanwhile):
//   node tools/chromium-pins-keep-names-qa.mjs --app "<ad-hoc signed test app>" [--only names,titles,below,favorites] [--shots <folder> --picture <program>] [--out <file.json>]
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
const {values: options} = parseArgs({options: {app: {type: 'string'}, only: {type: 'string', default: 'names,titles,below,favorites'}, shots: {type: 'string'}, picture: {type: 'string'}, out: {type: 'string'}}});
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
    .end(`<!doctype html><title>${title}</title><body style="font:16px sans-serif;padding:24px"><h1>${title}</h1><script>window.born=Math.random();
      function go(path,title){history.pushState({},'','/'+path);document.title=title;document.querySelector('h1').textContent=title}
      let sound;function play(){sound=new AudioContext();const o=sound.createOscillator(),g=sound.createGain();g.gain.value=.002;o.connect(g).connect(sound.destination);o.start()}</script>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const port = server.address().port;

// --- Keys and clicks
const CMD = 1 << 20;
const codes = {a: 0, s: 1, d: 2, f: 3, h: 4, g: 5, z: 6, x: 7, c: 8, v: 9, b: 11, q: 12, w: 13, e: 14, r: 15, y: 16, t: 17, o: 31, u: 32, i: 34, p: 35, l: 37, j: 38, k: 40, n: 45, m: 46, ' ': 49};
const named = {Return: [36, '\r'], Escape: [53, '\x1b'], Tab: [48, '\t']};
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
const PINS = [['tube'], ['moved'], ['news'], ['inner', FOLDER], ['deep', DEEP], ['deeper', DEEP], ['last'], ['song', '', true], ['mail', '', true]];
const pinId = site => id(3, PINS.findIndex(([name]) => name === site) + 1);
async function seed(profile) {
  await mkdir(join(profile, 'Default'), {recursive: true});
  const folder = (id, name, parent_id, before_pin) => ({id, name, space_id: SPACE, parent_id, collapsed: false, before_pin, slot: parent_id ? 1 : 2});
  await writeFile(join(profile, 'Default/Preferences'), JSON.stringify({profile: {name: 'Person', using_default_name: false, exit_type: 'Normal'}, crescent: {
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
  async start({profile, addresses = []} = {}) {
    browser = this;
    this.own = await mkdtemp('/tmp/crescent-pin-names-');
    this.profile = profile ?? join(this.own, 'profile');
    if (profile) await rm(join(profile, 'DevToolsActivePort'), {force: true}); else await seed(this.profile);
    this.socket = join(this.own, 's');
    await run('/usr/bin/open', ['-n', '-a', resolve(options.app), '--env', `DYLD_INSERT_LIBRARIES=${library}`, '--env', `CRESCENT_TEST_EVENTS=${this.socket}`,
      '--args', `--user-data-dir=${this.profile}`, '--profile-directory=Default', `--crescent-config-dir=${join(this.own, 'config')}`, '--use-mock-keychain', '--no-first-run',
      '--no-default-browser-check', '--disable-background-networking', '--crescent-safe-browsing-proxy=off', '--disable-features=MacAppCodeSignClone,SystemNotifications',
      `--host-resolver-rules=MAP *.test 127.0.0.1:${port}, MAP * ^NOTFOUND, EXCLUDE 127.0.0.1`, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', ...addresses]);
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
      name: t.name.replace(/ - (Memory usage|Pinned|Audio|Unloaded|Away from).*$/i, '').replace(/^Open (pin|Favorite): /, ''), spot: [Math.round(t.x + Math.min(90, t.w / 2)), Math.round(t.y + t.h / 2)]}));
  }
  async names() { return (await this.rows()).map(r => r.name); }
  async row(name) { return until(`a row "${name}"`, async () => (await this.rows()).find(r => r.name === name || r.name === '/ ' + name)); }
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
  await b.click('Song'); await b.goOn('song', 'track'); await b.close(); check('a Favorite left with Cmd+W is open still, and says its page', (await b.names()).includes('Track') || await b.names());
  await b.menu('Track', 'Unload Tab'); check('a Favorite unloaded: its own page', (await b.names()).includes('Song') || await b.names());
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
// A Favorite that was opened stays loaded, whatever closes or is short of memory; its menu unloads it.
async function favorites() {
  let b = await new Browser().start({addresses: ['http://today.test/']});
  check('a Favorite nobody opened is not loaded', !asked['song/'] && !asked['mail/'] || asked);
  await b.click('Tube'); await b.close(); check('a pin is unloaded by Cmd+W, as before', await b.inPage('tube', 'born') === undefined);
  await b.click('Song'); await until('the page of Song', () => b.inPage('song', `document.readyState==='complete'&&born`)); await b.inPage('song', 'play()'); await sleep(1500); const born = await b.inPage('song', 'born'); await b.close();
  check('Cmd+W on a Favorite: it stays loaded, with its music', await b.inPage('song', 'born') === born && await b.inPage('song', 'sound.state') === 'running' || {born, now: await b.inPage('song', 'born'), sound: await b.inPage('song', 'sound.state')});
  check('… and the window shows another tab', await b.shown() === 'today/' || await b.shown()); await b.shot('favorites-left');
  await b.click('News'); await b.click('Mail'); await until('the page of Mail', () => b.inPage('mail', `document.readyState==='complete'&&born`)); await b.inPage('mail', `addEventListener('beforeunload',e=>e.preventDefault());document.body.append('typed')`); await b.play(click([700, 500])); const mail = await b.inPage('mail', 'born'); await b.close();
  check('a Favorite whose page asks before leaving: left without a question', await b.inPage('mail', 'born') === mail && ['news/', 'today/'].includes(await b.shown()) || await b.shown());
  await b.click('News'); await b.click('Today'); await b.close(); await b.close(); const empty = await b.shown(); check('Cmd+W on the last open tab: the empty page, not a Favorite that was left', empty === '' && (await b.rows()).length > 0 || empty);
  check('both Favorites are loaded still', await b.inPage('song', 'born') === born && await b.inPage('mail', 'born') === mail);
  // The browser short of memory, and idle: chrome://discards asks as the browser itself does then.
  await b.click('News'); await b.click('Last');
  const {targetId} = await b.cdp.send('Target.createTarget', {url: 'chrome://discards', background: true}); const {sessionId} = await b.cdp.send('Target.attachToTarget', {targetId, flatten: true}); await sleep(1500);
  const urgent = await b.cdp.send('Runtime.evaluate', {expression: DISCARD, awaitPromise: true, returnByValue: true}, sessionId); await sleep(1500);
  check('urgent unloads: an idle pin goes', await b.inPage('news', 'born') === undefined || urgent.result?.value); check('urgent unloads: both Favorites are loaded still', await b.inPage('song', 'born') === born && await b.inPage('mail', 'born') === mail || urgent.result?.value); await b.cdp.send('Target.closeTarget', {targetId});
  const items = await b.menu('Song', undefined, 'favorites-menu'); check('the menu of a Favorite with music: Unload Tab can be chosen', items.includes('Unload Tab') || items);
  await b.menu('Song', 'Unload Tab'); check('Unload Tab: unloaded, its tile stays', await b.inPage('song', 'born') === undefined && has(await b.names(), 'Song') === true || await b.names());
  await b.click('Song'); await b.menu('Song', 'Unload Tab'); check('Unload Tab on the Favorite in front: the window leaves it, and it is unloaded', await b.inPage('song', 'born') === undefined && await b.shown() !== 'song/' || await b.shown());
  await b.click('Song'); await b.goOn('song', 'track'); const close = (await b.menu('Track')).find(t => /^Close( Tab)?$/.test(t)); await b.menu('Track', close); check('Close in its menu unloads it as well', close && await b.inPage('song', 'born') === undefined); await b.click('Song'); check('… and it opens at its own address', await b.shown() === 'song/' || await b.shown());
  await b.close(); check('Cmd+W again: loaded still', await b.inPage('song', 'born') !== undefined); const loads = {...asked};
  for (const how of ['quit', 'kill']) { b = await b.again(how); check(`after a ${how}: the tiles are there, once, and not loaded`, (await b.names()).filter(n => n === 'Song' || n === 'Mail').length === 2 && asked['song/'] === loads['song/'] && asked['mail/'] === loads['mail/'] || {asked, loads}); }
  await b.end();
}

try {
  if (groups.has('names')) await names();
  if (groups.has('titles')) await titles();
  if (groups.has('below')) await below();
  if (groups.has('favorites')) await favorites();
} catch (error) { check('the run went on to its end', false, error.stack); await browser?.shot('broke-off'); }
finally {
  if (browser) { try { process.kill(browser.pid, 'SIGKILL'); } catch {} await sleep(500); await rm(browser.profile, {recursive: true, force: true}).catch(() => {}); await rm(browser.own, {recursive: true, force: true}).catch(() => {}); }
  await rm(work, {recursive: true, force: true}); server.close();
}
if (options.out) await writeFile(options.out, JSON.stringify(results, null, 1));
const failed = results.filter(r => !r.pass);
console.log(`${results.length - failed.length} of ${results.length} passed`);
process.exit(failed.length ? 1 : 0);
