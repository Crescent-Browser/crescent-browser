// Copyright 2026 Crescent Authors. MIT License.
// Renaming a tab in its sidebar row, with a person's key presses and clicks: NSEvents posted inside a throwaway browser by
// tools/mac-test-real-events.m. On a Mac whose screen is free (the test browser comes to the front; use neither mouse nor keyboard meanwhile):
//   node tools/chromium-rename-real-keys-qa.mjs --app "<ad-hoc signed test app>" [--only type,end,rows,keys,folders,windows,pointer,look,commands,zoom] [--shots <folder>] [--out <file.json>]
// The browser starts with a new Profile that --crescent-sidebar-bench fills with Spaces, folders and pins (it only fills it: the bench waits for a
// file nobody writes), serves its own pages, and uses a private pasteboard (tools/mac-test-pasteboard.m). It exits 1 when a check fails.
import {execFile} from 'node:child_process';
import {createServer} from 'node:http';
import {connect} from 'node:net';
import {mkdtemp, readFile, rm, writeFile, mkdir} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {parseArgs, promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';

const run = promisify(execFile);
const here = dirname(fileURLToPath(import.meta.url));
const {values: options} = parseArgs({options: {
  app: {type: 'string'}, only: {type: 'string', default: 'type,end,rows,keys,folders,windows,pointer,look,commands,zoom'}, shots: {type: 'string'}, out: {type: 'string'},
  // A program that brings a window to the front, given the process and the window, for when another app took it (a script over ssh may not).
  front: {type: 'string'}, picture: {type: 'string'},
  // A program that moves the computer's own pointer and presses its keys (it needs the right to), for the group "pointer", which is left out without it:
  // <program> <process> <window> click <x> <y> <times> | drag <x> <y> <x2> <y2> | keys <a word>   (points from the window's top left)
  pointer: {type: 'string'},
}});
if (process.platform !== 'darwin' || !options.app) { console.error('macOS only: --app <test app> is needed'); process.exit(2); }

const sleep = ms => new Promise(r => setTimeout(r, ms));
async function until(what, condition, ms = 2500) {
  const end = Date.now() + ms;
  for (;;) {
    const value = await condition();
    if (value) return value;
    if (Date.now() > end) throw new Error('waited in vain: ' + what);
    await sleep(60);
  }
}

// --- Pages -----------------------------------------------------------------
const box = '<textarea id=t style="width:480px;height:120px"></textarea><script>window.keys="";window.ups="";addEventListener("keydown",e=>keys+=e.key);addEventListener("keyup",e=>ups+=e.key)</script>';
const pages = {
  '/auto': ['Autofocus page', '<script>t.focus()</script>'],
  '/grab': ['Grabbing page', '<script>window.tries=0;setInterval(()=>{++tries;window.focus();t.blur();t.focus()},100)</script>'],
  '/ticker': ['Ticker page', '<script>let n=0;setInterval(()=>document.title="Ticker page "+(++n),120)</script>'],
};
const server = createServer(async (request, response) => {
  const path = request.url.split('?')[0];
  if (path === '/favicon.ico') { response.writeHead(204).end(); return; }
  if (path === '/pin8') await sleep(2500);  // (a pin that takes its time: it takes the keyboard when it has loaded)
  const [title, extra] = pages[path] ?? ['Page ' + path.slice(1), ''];
  response.writeHead(200, {'content-type': 'text/html;charset=utf-8'});
  response.write(`<!doctype html><title>${title}</title><body style="font:16px sans-serif;padding:24px"><h1>${title}</h1>${box}${extra}`);
  if (path.startsWith('/slow')) for (let i = 0; i < 60 && !response.destroyed; ++i) { await sleep(250); response.write('<p>more</p>'); }
  response.end();
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;

// --- Keys ------------------------------------------------------------------
const SHIFT = 1 << 17, CTRL = 1 << 18, ALT = 1 << 19, CMD = 1 << 20, ARROW = (1 << 23) | (1 << 21);
const codes = {a: 0, s: 1, d: 2, f: 3, h: 4, g: 5, z: 6, x: 7, c: 8, v: 9, b: 11, q: 12, w: 13, e: 14, r: 15, y: 16, t: 17, 1: 18, 2: 19, 3: 20, 4: 21, 6: 22, 5: 23,
  '`': 50, 9: 25, 7: 26, 8: 28, 0: 29, o: 31, u: 32, i: 34, p: 35, l: 37, j: 38, k: 40, n: 45, m: 46, ' ': 49};
const named = {Return: [36, '\r'], Tab: [48, '\t'], Backspace: [51, '\x7f'], Escape: [53, '\x1b'], Left: [123, '\uf702', ARROW], Right: [124, '\uf703', ARROW],
  Down: [125, '\uf701', ARROW], Up: [126, '\uf700', ARROW]};
function key(name, modifiers = 0, after = 30) {
  let code, characters, plain;
  if (named[name]) { [code, characters] = named[name]; plain = characters; modifiers |= named[name][2] ?? 0; }
  else {
    code = codes[name.toLowerCase()]; characters = plain = name;
    if (name !== name.toLowerCase()) modifiers |= SHIFT;
    if (modifiers & CTRL) characters = String.fromCharCode(name.toUpperCase().charCodeAt(0) & 31);
  }
  const event = {code, characters, plain, modifiers};
  return [{type: 'keydown', after, ...event}, {type: 'keyup', after: 12, ...event}];
}
// A key held down: once, `times` repeats, and up.
function held(name, times, after = 30) {
  const [down, up] = key(name, 0, after);
  return [down, ...Array(times).fill({...down, repeat: true}), up];
}
const typed = (text, after = 30) => [...text].flatMap(letter => key(letter, 0, after));
function click(x, y, clicks = 1, more = {}, gap = 90, hold = 40) {
  const events = [];
  for (let n = 1; n <= clicks; ++n) events.push({type: 'down', x, y, clicks: n, after: n === 1 ? 0 : gap, ...more}, {type: 'up', x, y, clicks: n, after: hold, ...more});
  return events;
}

// --- The browser -----------------------------------------------------------
class Browser {
  async start({profile, addresses = [], seed = true, theme, spec = 'spaces=2,pins=30,folders=4,today=6,favorites=2,others=2,collapsed=50'}) {
    browser = this;  // (one whose start fails is ended too)
    if (profile) await rm(join(profile, 'DevToolsActivePort'), {force: true});  // (the last run's)
    this.own = await mkdtemp('/tmp/crescent-real-keys-');  // (a unix socket's path is short)
    this.profile = profile ?? join(this.own, 'profile');
    this.socket = join(this.own, 's');
    if (theme) { await mkdir(join(this.profile, 'Default'), {recursive: true}); await writeFile(join(this.profile, 'Default', 'Preferences'), JSON.stringify({crescent: {theme: {id: theme}}})); }
    const pins = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10].map(n => `${origin}/pin${n}`).join(',');
    await run('/usr/bin/open', ['-n', '-a', resolve(options.app),
      '--env', `DYLD_INSERT_LIBRARIES=${library}:${pasteboard}`, '--env', `CRESCENT_TEST_EVENTS=${this.socket}`,
      '--env', 'CRESCENT_TEST_PASTEBOARD=crescent-real-keys', '--env', `CRESCENT_TEST_PASTEBOARD_LOG=${join(this.own, 'pasteboard.log')}`,
      '--args', `--user-data-dir=${this.profile}`, '--profile-directory=Default', `--crescent-config-dir=${join(this.own, 'config')}`, '--use-mock-keychain',
      '--no-first-run', '--no-default-browser-check', '--disable-background-networking', '--crescent-safe-browsing-proxy=off',
      '--disable-features=MacAppCodeSignClone,SystemNotifications', '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
      ...(seed ? [`--crescent-qa-pin-urls=${pins}`, `--crescent-sidebar-bench=${spec}`] : []), ...addresses]);
    const [port, path] = await until('the debugger', async () => { try { return (await readFile(join(this.profile, 'DevToolsActivePort'), 'utf8')).trim().split('\n'); } catch { return null; } }, 30000);
    this.port = port;
    this.cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
    this.pid = Number((await run('/usr/bin/pgrep', ['-f', `user-data-dir=${this.profile} `])).stdout.split('\n')[0]);
    if (seed) await until('the seeded sidebar', async () => (await this.things()).some(t => t.name.includes('Bench today')), 30000);
    else await until('a window', async () => (await this.state()).window, 30000);
    // The rows come one after another: their places count once they have held still for a second.
    let last = '', since = Date.now();
    await until('the rows to hold still', async () => {
      const now = JSON.stringify((await this.things()).filter(t => t.x < 230).map(t => [t.role, t.y]));
      if (now !== last) { last = now; since = Date.now(); }
      return Date.now() - since > 1000;
    }, 20000);
    return this;
  }
  ask(command) {
    return new Promise((done, fail) => {
      const socket = connect(this.socket); let text = '';
      socket.on('error', fail); socket.on('close', () => fail(new Error('the browser is gone')));  // (after an answer this does nothing)
      socket.setTimeout(15000, () => { socket.destroy(); fail(new Error('the browser does not answer: ' + command.op)); });
      socket.on('data', data => { text += data; if (text.endsWith('\n')) { socket.end(); done(JSON.parse(text)); } });
      socket.write(JSON.stringify(command) + '\n');
    });
  }
  state(window) { return this.ask({op: 'state', window}); }
  async things(window) { return (await this.ask({op: 'things', window})).things; }
  // `watch`: notes where each press lands; `holds`: the button counts as held down meanwhile (a long press).
  async play(events, settle = 350, {watch = false, holds = false} = {}) { await sleep((await this.ask({op: 'play', events: events.flat(), watch, holds})).ms + settle); }
  async front() {
    for (let go = 0; go < 6; ++go) {
      const state = await this.state();
      if (state.key && state.active) return state;
      await this.ask({op: 'activate'}); if (go && options.front) await run(options.front, [String(this.pid), String(state.window)]).catch(() => {});
      await sleep(350);
    }
    throw new Error('the test window does not come to the front');
  }
  // The row of the sidebar whose name holds `text`; `role` radio (a tab) unless given.
  async row(text, role = 'AXRadioButton') { return (await this.things()).find(t => t.role === role && t.x < 230 && t.w > 40 && t.name.includes(text)); }
  async point(text, role) { const row = await until(`a row "${text}"`, () => this.row(text, role)); return [Math.round(row.x + Math.min(90, row.w / 2)), Math.round(row.y + row.h / 2)]; }
  // What the row at a point is called now: a check finds its row by its place, so that one that failed to name it does not fail the next.
  async nameAt([, y]) { return (await this.things()).find(t => t.role === 'AXRadioButton' && t.x < 230 && t.y <= y && y < t.y + t.h)?.name.replace(/ - (Memory usage|Pinned).*$/, '').replace(/^Open pin: /, '') ?? ''; }
  async field() { return (await this.things()).find(t => t.name === 'Tab name'); }
  // What is typed in the field and what of it is selected; null when there is no field or it does not have the keyboard.
  async text() { const [field, state] = [await this.field(), await this.state()]; return field && state.text !== undefined ? state : null; }
  // `row`: a part of its name, or its place.
  async openField(row) {
    await this.front();
    if (await this.field()) await this.play([key('Escape')], 600);  // (left by a check that was interrupted)
    await this.play(click(...Array.isArray(row) ? row : await this.point(row), 2), 0);
    await until('the name field', () => this.text());
  }
  async page(path, expression) {
    const target = (await (await fetch(`http://127.0.0.1:${this.port}/json/list`)).json()).find(t => t.type === 'page' && t.url.startsWith(origin + path));
    if (!target) return undefined;
    const cdp = await connectCDP(target.webSocketDebuggerUrl);
    try { return (await cdp.send('Runtime.evaluate', {expression, returnByValue: true})).result.value; } finally { cdp.close(); }
  }
  // Letters typed now go to the page in front and nowhere else.
  async pageHasKeys(path) {
    await this.page(path, 'keys=""'); await this.play(typed('zq'));
    return (await this.page(path, 'keys')) === 'zq';
  }
  // What the window shows (its page's title).
  async title() { return (await this.things()).find(t => t.role === 'AXGroup' && t.name.endsWith(' - Crescent'))?.name; }
  async focusPage(path) {
    const target = (await (await fetch(`http://127.0.0.1:${this.port}/json/list`)).json()).find(t => t.type === 'page' && t.url.startsWith(origin + path));
    const cdp = await connectCDP(target.webSocketDebuggerUrl); try { await cdp.send('Page.bringToFront'); } finally { cdp.close(); }
  }
  newTab(url, more = {}) { return this.cdp.send('Target.createTarget', {url, background: true, ...more}); }
  async shot(name) { if (options.shots && options.picture) await run(options.picture, [String(this.pid), String((await this.state()).window), join(options.shots, name + '.png')]).catch(() => {}); }
  async quit({keep = false} = {}) {
    await this.cdp.send('Browser.close').catch(() => {}); this.cdp.close();
    await until('the browser has quit', () => { try { process.kill(this.pid, 0); return false; } catch { return true; } }, 30000).catch(() => process.kill(this.pid, 'SIGKILL'));
    if (!keep) await rm(this.own, {recursive: true, force: true});
  }
}

const results = [];
async function check(group, name, body) {
  let pass = false, note = '';
  const notes = [];
  const drop = async () => { try { if (await browser.field()) { await browser.front(); await browser.play([key('Escape')]); } } catch {} };
  for (let go = 0; go < 4 && !pass; ++go) {
    note = '';
    const {lost = 0, foreign = []} = await browser.state().catch(() => ({}));
    try { const got = await body(); pass = got === true; if (!pass) note = typeof got === 'string' ? got : JSON.stringify(got); } catch (error) { note = error.message; }
    // Another go only when another program took the screen in between.
    if (!pass) {
      const now = await browser.ask({op: 'state'}).catch(() => ({})), pressed = (now.foreign ?? []).slice(foreign.length), interrupted = now.lost > lost || (pressed.length > 0 && !group.startsWith('pointer'));
      await browser.shot(`failed-${group}-${results.length}`);
      const rows = (await browser.things().catch(() => [])).filter(t => t.role === 'AXRadioButton' && t.x < 230).map(t => `${Math.round(t.y)} ${t.name.slice(0, 24)}`).join(' | ');
      notes.push(note + ` [${now.windows?.length} windows; ${rows}]` + (pressed.length ? ` (presses that are not the test's: ${pressed.join(' ')})` : '') + (now.lost > lost ? ' (another program came to the front)' : ''));
      if (!interrupted) break;
      await drop(); await sleep(1500);
    }
  }
  note = notes.join('; then ');
  results.push({group, name, pass, note});
  console.log(`${pass ? 'pass' : 'FAIL'}  ${group}: ${name}${note ? '  -> ' + note : ''}`);
  // Nothing of a failed check is left for the next one.
  await drop();
}
const same = (got, want) => got === want || `got ${JSON.stringify(got)}, not ${JSON.stringify(want)}`;
const groups = new Set(options.only.split(','));
const work = await mkdtemp(join(tmpdir(), 'crescent-real-keys-build-'));
const library = join(work, 'events.dylib'), pasteboard = join(work, 'pasteboard.dylib');
await Promise.all([[library, 'mac-test-real-events.m'], [pasteboard, 'mac-test-pasteboard.m']].map(([to, from]) =>
  run('xcrun', ['clang', '-dynamiclib', '-fobjc-arc', '-framework', 'AppKit', '-o', to, join(here, from)])));
if (options.shots) await mkdir(options.shots, {recursive: true});
let browser;

try {
  if (groups.has('type')) {
    browser = await new Browser().start({addresses: [origin + '/one', origin + '/two']});
    const b = browser;
    const spot = await b.point('Page two');
    const named = async want => (await b.field()) ? 'the field is still there' : same(await b.nameAt(spot), want);
    const renamed = async (events, want) => { await b.openField(spot); await b.play([...events, key('Return')]); return named(want); };
    await check('type', 'the first letter 60 ms after the double click', async () => {
      await b.front();
      await b.play([...click(...spot, 2), ...key('F', 0, 60), ...typed('ast', 20), ...key('Return')]);
      return named('Fast');
    });
    await check('type', 'a click and a double click right after it, and a triple click: the whole name is still selected', async () => {
      await b.front(); await b.play([...click(...spot), ...click(...spot, 2).map((e, i) => i ? e : {...e, after: 200})], 250); const after_click = (await b.text())?.selected;
      await b.play([key('Escape')], 700); await b.play(click(...spot, 3), 250); const {selected, text} = (await b.text()) ?? {}; await b.play([key('Escape')], 700);
      return after_click?.[0] === 0 && after_click[1] === text?.length && selected?.[0] === 0 && selected[1] === text.length || {after_click, selected, text}; });
    await check('type', 'capitals, digits, spaces', () => renamed(typed('Ab 3 cD 90'), 'Ab 3 cD 90'));
    await check('type', 'an emoji from the character viewer, between letters', () => renamed([...typed('Fun '), {type: 'text', characters: '😀', after: 40}, ...typed(' x')], 'Fun 😀 x'));
    await check('type', 'an accented letter (Option+E, E)', async () => {
      await b.openField(spot); await b.play(typed('Caf'), 60);
      await b.ask({op: 'inputmethod', on: true}); await b.play([{type: 'keydown', after: 30, code: 14, characters: '', plain: 'e', modifiers: ALT}, {type: 'keyup', after: 12, code: 14, characters: '´', plain: 'e', modifiers: ALT}, ...key('e')], 60);
      await b.ask({op: 'inputmethod', on: false}); await b.play([...typed(' s'), ...key('Return')]); return named('Café s'); });
    await check('type', 'Pinyin: marked while spelled, Space chooses, the field stays', async () => {
      await b.openField(spot); await b.ask({op: 'inputmethod', on: true}); await b.play(typed('nihao'));
      const spelled = await b.text(); await b.play([key(' ')]); const chosen = await b.text(); await b.ask({op: 'inputmethod', on: false});
      return spelled?.marked && spelled.text === 'nihao' && !chosen?.marked && chosen?.text === '你好' || {spelled, chosen};
    });
    await check('type', 'Pinyin: Return that confirms the letters does not end the rename, the next one does', async () => {
      await b.openField(spot); await b.ask({op: 'inputmethod', on: true}); await b.play([...typed('nihao'), ...key(' '), ...typed('ok'), ...key('Return')]);
      const after = await b.text(); await b.play([key('Return')]); await b.ask({op: 'inputmethod', on: false});
      return after?.text === '你好ok' && await named('你好ok') === true || {after, name: await b.nameAt(spot)};
    });
    await check('type', 'Pinyin: Escape drops the spelling and leaves the field', async () => {
      await b.openField(spot); await b.ask({op: 'inputmethod', on: true}); await b.play([...typed('ni'), ...key('Escape')]);
      const after = await b.text(); await b.ask({op: 'inputmethod', on: false}); await b.play([key('Escape')]);
      return after?.text === '' && !(await b.field()) || {after};
    });
    await check('type', 'editing keys: Shift and Cmd with arrows, Option+Backspace, Cmd+A, C, X, V, Z', async () => {
      await b.openField(spot);
      const at = async (events, want) => { await b.play(events, 150); const now = (await b.text())?.text; if (now !== want) throw new Error(`"${now}" where "${want}" was due`); };
      await at(typed('one two three', 15), 'one two three');
      await at([...Array(5).fill(key('Left', SHIFT)).flat(), ...typed('X')], 'one two X');
      await at([...key('Left', CMD), ...typed('S')], 'Sone two X');
      await at([...key('Right', CMD), ...typed('E')], 'Sone two XE');
      await at(key('Backspace', ALT), 'Sone two ');
      await at([...key('Left', ALT), ...typed('T')], 'Sone Ttwo ');
      await at(typed('3'), 'Sone T3two ');
      await at([...key('Right', CMD), ...key('Backspace')], 'Sone T3two');
      await at([...key('a', CMD), ...key('c', CMD), ...key('x', CMD)], '');
      await at([...key('v', CMD), ...key('v', CMD)], 'Sone T3twoSone T3two');
      await at(key('z', CMD), 'Sone T3two');
      await b.play([key('Return')]); return named('Sone T3two');
    });
    await check('type', 'Control with A, E, B, F, H, D, K and Y', async () => {
      await b.openField(spot); await b.play(typed('one two', 15), 100);
      const at = async (events, want) => { await b.play(events, 150); const now = (await b.text())?.text; if (now !== want) throw new Error(`"${now}" where "${want}" was due`); };
      await at([...key('a', CTRL), ...typed('S')], 'Sone two'); await at([...key('e', CTRL), ...typed('E')], 'Sone twoE');
      await at([...key('b', CTRL), ...key('b', CTRL), ...typed('x')], 'Sone twxoE'); await at([...key('f', CTRL), ...key('h', CTRL)], 'Sone twxE');
      await at([...key('a', CTRL), ...key('d', CTRL)], 'one twxE'); await at([...key('f', CTRL), ...key('k', CTRL)], 'o'); await at(key('y', CTRL), 'one twxE');
      await b.play([key('Return')]); return named('one twxE');
    });
    await check('type', 'a letter held down: as in the command bar', async () => {
      const got = [];
      for (const letter of ['x', 'e']) {
        await b.openField(spot); await b.play(held(letter, 5), 500); const field = (await b.text())?.text; await b.play([key('Escape'), key('Escape')], 500);
        await b.play(key('t', CMD), 700); await b.play(held(letter, 5), 500); const bar = (await b.state()).keyTyped; await b.play([key('Escape'), key('Escape')], 500);
        got.push([field, bar]);
      }
      return got.every(([field, bar], i) => field?.startsWith('xe'[i]) && field === bar) || got; });
    await check('type', 'the menu of a right click in the field: Select All, and the field stays', async () => {
      await b.openField(spot); await sleep(700); await b.play(typed('menu text'), 100); const f = await b.field(), x = f.x + 30, y = f.y + f.h / 2;
      await b.play([{type: 'rightdown', x, y, clicks: 1, after: 0}, {type: 'rightup', x, y, clicks: 1, after: 40}], 500);
      let menu = await b.ask({op: 'menu', path: ['Select All']}); if (!menu.picked) menu = await b.ask({op: 'menu', path: ['Select all']});
      await sleep(500); const {selected, text} = (await b.text()) ?? {}; await b.play([...typed('after'), ...key('Return')]);
      return menu.picked && text === 'menu text' && selected?.[1] === 9 && await named('after') === true || {menu, text, selected, name: await b.nameAt(spot)}; });
    await browser.quit();
  }

  if (groups.has('end')) {
    browser = await new Browser().start({addresses: [origin + '/one', origin + '/two']});
    const b = browser; let count = 0;
    await b.play(click(...await b.point('Page one')));
    const spot = await b.point('Page one');
    // Renames the row of /one, ends it with `events` and says whether the name was saved, the field is gone and (with `path`) the page of `path` has the keyboard.
    const end = async (events, path) => {
      const name = 'Ended ' + 'abcdefghijklmnopqrst'[count++];
      await b.openField(spot); await b.play(typed(name, 15), 60);
      await b.play(typeof events === 'function' ? await events() : events, 500);
      if (await b.field()) return 'the field is still there';
      const saved = same(await b.nameAt(spot), name);
      return saved !== true ? saved : !path || (await b.pageHasKeys(path)) || 'letters do not reach the page';
    };
    const {width, height} = await b.state();
    await check('end', 'a click in the page', () => end(click(width * 0.7, height * 0.8), '/one'));
    await check('end', 'a click in another row', async () => { const done = await end(async () => click(...await b.point('Page two')), '/two'); await b.play(click(...spot)); return done; });
    await check('end', 'a click in empty sidebar', () => end(async () => { const last = (await b.things()).filter(t => t.role === 'AXRadioButton' && t.x < 230).reduce((m, t) => Math.max(m, t.y + t.h), 0); return click(120, last + 16); }, '/one'));
    await check('end', 'a click in the header, beside the window buttons', () => end(click(170, 26), '/one'));
    await check('end', 'a click on the Space title', () => end(async () => { const space = (await b.things()).find(t => t.name.startsWith('Space: ')); return click(space.x + 90, space.y + space.h / 2); }, '/one'));
    await check('end', 'a click in the page bar, not on the address', () => end(click(420, 26), '/one'));
    await check('end', 'a click in the address bar: it takes what is typed next', async () => {
      const done = await end(click(Math.round((240 + width) / 2), 26)); await b.play(typed('zq')); const typing = (await b.state()).keyTyped; await b.play([key('Escape'), key('Escape')]);
      return done !== true ? done : same(typing, 'zq'); });
    await check('end', 'a click on the field itself does not end it', async () => {
      await b.openField(spot); await b.play(typed('caret here'), 700); const f = await b.field(); await b.play(click(f.x + 20, f.y + f.h / 2)); const at = (await b.text())?.selected;
      await b.play(typed('Z')); const now = (await b.text())?.text; await b.play([key('Escape')]); return at?.[1] === 0 && at[0] > 0 && at[0] < 10 && same(now, 'caret here'.slice(0, at[0]) + 'Z' + 'caret here'.slice(at[0])) === true || {at, now}; });
    for (const [where, x, dy] of [["on the row's icon", 28, 0], ['on the row above the title', 120, -15], ["at the row's right edge", 226, 0]])
      await check('end', `a triple click ${where}: the field stays, all of the name selected`, async () => {
        await b.front(); await b.play(click(x, spot[1] + dy, 3), 700); const {selected, text} = (await b.text()) ?? {}; await b.play([key('Escape')], 700);
        return text?.length > 0 && selected?.[0] === 0 && selected[1] === text.length || {text, selected}; });
    await check('end', 'Return', () => end(key('Return'), '/one'));
    await check('end', 'Tab', () => end(key('Tab'), '/one'));
    await check('end', 'Escape: the old name stays', async () => {
      const before = await b.nameAt(spot); await b.openField(spot); await b.play([...typed('nope'), ...key('Escape')]);
      return !(await b.field()) && await b.nameAt(spot) === before && await b.pageHasKeys('/one') || 'not as before'; });
    await check('end', 'another app in front and back: the field stays and still types', async () => {
      await b.openField(spot); await b.play(typed('Here '), 60); await b.ask({op: 'away'}); await sleep(700);
      const away = await b.state(); const held = !!(await b.field()); await b.front(); await sleep(300); await b.play(typed('again')); const now = (await b.text())?.text;
      await b.play([key('Escape')]); if (away.active) return 'the other app did not come to the front'; return held && same(now, 'Here again'); });
    await check('end', 'a click in another window of the browser', async () => {
      const first = (await b.state()).window; await b.newTab(origin + '/other', {newWindow: true, background: false}); await sleep(1500);
      const other = (await b.state()).windows.find(w => w !== first);
      if (!other) return 'no second window';
      await b.ask({op: 'activate', window: first}); await sleep(500);
      const row = (await b.things(first)).find(t => t.role === 'AXRadioButton' && t.y < spot[1] && spot[1] < t.y + t.h);
      await b.play(click(row.x + 90, row.y + row.h / 2, 2, {window: first}), 400); await b.play(typed('Two windows'), 60);
      await b.play(click(700, 500, 1, {window: other}), 600);
      const things = await b.things(first); if (things.some(t => t.name === 'Tab name') || !things.some(t => t.name.includes('Two windows'))) return 'not ended or not saved';
      if (!(await b.state(other)).key) return 'the other window is not in front';
      await b.ask({op: 'activate', window: first}); await sleep(600); return await b.pageHasKeys('/one') || 'back in the first window, letters do not reach its page'; });
    await browser.quit();
  }

  if (groups.has('rows')) {
    browser = await new Browser().start({addresses: ['one', 'slow1', 'auto', 'grab', 'ticker'].map(p => `${origin}/${p}`)});
    const b = browser;
    const rename = async (row, name, path) => {
      await b.openField(row); await b.play(typed(name), 200); const now = (await b.text())?.text;
      if (now !== name) return `the field has ${JSON.stringify(now)}`;
      await b.play([key('Return')]); if (await b.field() || !(await b.row(name))) return 'not saved';
      return !path || await b.pageHasKeys(path) || 'letters do not reach the page';
    };
    const spots = {}; for (const [name, row] of Object.entries({slow: 'Page slow1', auto: 'Autofocus page', grab: 'Grabbing page', tick: 'Ticker page', today: 't0000s0', pin: 'p0002s0', folder: 'p0003s0'})) spots[name] = await b.point(row);
    await check('rows', 'a tab not in front whose page still loads', () => rename(spots.slow, 'Slow name', '/slow1'));
    await check('rows', 'a page with an autofocus field', () => rename(spots.auto, 'Auto name', '/auto'));
    await check('rows', 'a page that takes the focus by script every 100 ms', async () => {
      // A click in it first: a page may take the focus for a moment after one.
      await b.front(); await b.play(click(...spots.grab), 500); await b.play(click(700, 600), 100); const before = await b.page('/grab', 'tries');
      const done = await rename(spots.grab, 'Grab name', '/grab'); const tries = (await b.page('/grab', 'tries')) - before;
      return done !== true ? done : tries > 5 || `the page tried only ${tries} times`; });
    await check('rows', "the tab menu's Rename Tab…, then at once a click in the middle of the name: the caret is there", async () => {
      await b.front(); const [x, y] = spots.slow, name = await b.nameAt(spots.slow);
      await b.play([{type: 'rightdown', x, y, clicks: 1, after: 0}, {type: 'rightup', x, y, clicks: 1, after: 40}], 500);
      await b.ask({op: 'menu', path: ['Rename Tab…']}); await until('the field', () => b.text(), 2500); const f = await b.field();
      await b.play([...click(f.x + 25, f.y + f.h / 2), ...key('Z', 0, 40)], 200); const now = (await b.text())?.text; await b.play([key('Escape')], 600);
      return now?.length === name.length + 1 && now.replace('Z', '') === name && !now.startsWith('Z') || {name, now}; });
    await check('rows', 'a page given the focus thirty times, for longer than a name takes: nothing ends it, every letter goes in', async () => {
      await b.openField(spots.auto); const took = (await b.state()).pageTook; let want = '';
      for (let i = 0; i < 30; ++i) {
        // (a letter pressed in the few milliseconds the page has the keyboard is the page's)
        await b.focusPage('/auto'); await sleep(60); await until('the field to have the keyboard again', () => b.text());
        const letter = 'abcdefghij'[i % 10]; want += letter; await b.play([key(letter)], 20); }
      const now = (await b.text())?.text, times = (await b.state()).pageTook - took; await b.play([key('Escape')], 500); return times > 20 && same(now, want) === true || {now, want, times}; });
    await check('rows', 'a page brought to the front and given the focus from outside, ten times while a name is typed', async () => {
      await b.openField(spots.tick); const took = (await b.state()).pageTook; const typing = b.play(typed('Taken back', 130), 500);
      for (let i = 0; i < 10; ++i) { await b.focusPage('/ticker'); await sleep(110); }
      await typing; const now = await b.text(), times = (await b.state()).pageTook - took; await b.play([key('Return')]);
      return times === 0 ? 'the page never took the keyboard' : same(now?.text, 'Taken back') === true && same(await b.nameAt(spots.tick), 'Taken back') === true || {text: now?.text, times}; });
    await check('rows', 'a page whose title changes every 120 ms', () => rename(spots.tick, 'Tick name', '/ticker'));
    await check('rows', 'an unloaded Today tab', () => rename(spots.today, 'Today name'));
    await check('rows', 'an unloaded pin at the top level (its first click loads it)', () => rename(spots.pin, 'Pin name', '/pin3'));
    await check('rows', 'the same pin, loaded', () => rename(spots.pin, 'Pin again', '/pin3'));
    await check('rows', 'an unloaded pin in a folder', () => rename(spots.folder, 'Folder name', '/pin4'));
    await check('rows', 'the same folder pin, loaded', () => rename(spots.folder, 'Folder again', '/pin4'));
    await check('rows', "the tab menu's Rename Tab…, of a tab not in front", async () => {
      await b.front(); await b.play(click(...await b.point('Page one'))); const [x, y] = spots.auto;
      await b.play([{type: 'rightdown', x, y, clicks: 1, after: 0}, {type: 'rightup', x, y, clicks: 1, after: 40}], 500);
      const menu = await b.ask({op: 'menu', path: ['Rename Tab…']}); await until('the field', () => b.text());
      if (!(await b.text())) return {menu};
      await b.play([...typed('Menu name'), ...key('Return')]); return !!(await b.row('Menu name')) && await b.pageHasKeys('/one') || 'not saved, or the page in front has no keyboard'; });
    await browser.quit();
  }

  // The key that ends a rename is the field's until it is let go: a page must not get its repeats or its release (a held Return would send a form).
  if (groups.has('keys')) {
    browser = await new Browser().start({addresses: [origin + '/one']});
    const b = browser, spot = await b.point('Page one'), heard = () => b.page('/one', 'JSON.stringify([keys, ups])');
    for (const name of ['Return', 'Tab', 'Escape'])
      await check('keys', `${name} held down and let go: nothing of it reaches the page, the next one does`, async () => {
        await b.openField(spot); await b.play(typed('Held ' + name.toLowerCase()), 60); await b.page('/one', 'keys=ups=""');
        await b.play(held(name, 6), 400); if (await b.field()) return 'the field is still there'; const during = await heard();
        await b.play(typed('z')); const then = await heard(); if (name === 'Tab') return during === '["",""]' && then === '["z","z"]' || {during, then};
        await b.play([key(name)]); const next = await heard(), as = name === 'Return' ? 'Enter' : 'Escape';
        return during === '["",""]' && then === '["z","z"]' && next === JSON.stringify(['z' + as, 'z' + as]) || {during, then, next}; });
    await check('keys', 'Return held while another window comes to the front: forgotten, its release in the page later is the page\'s', async () => {
      const first = (await b.state()).window; await b.newTab(origin + '/other', {newWindow: true, background: false}); await sleep(1500); const other = (await b.state()).windows.find(w => w !== first);
      await b.ask({op: 'activate', window: first}); await sleep(500); await b.play(click(...spot, 2, {window: first}), 500); await b.play(typed('Forgets'), 60); const [down, up] = key('Return');
      await b.play([down], 200); await b.ask({op: 'activate', window: other}); await sleep(500); await b.ask({op: 'activate', window: first}); await sleep(500);
      await b.page('/one', 'keys=ups=""'); await b.play([{...down, repeat: true}, up]); return same(await heard(), '["Enter","Enter"]'); });
    await check('keys', 'a letter pressed before Return is let go reaches the page', async () => {
      await b.openField(spot); await b.play(typed('Rolled'), 60); await b.page('/one', 'keys=ups=""'); const [down, up] = key('Return');
      await b.play([down, ...key('z', 0, 60), up, ...key('q', 0, 60)]); return same(await heard(), '["zq","zq"]'); });
    await browser.quit();
  }

  // Clicks while a name is edited, in a folder in the person's own order and in one sorted by name: that one's rows are made again with the new name.
  if (groups.has('folders')) {
    for (const sorted of [false, true]) {
      browser = await new Browser().start({addresses: [origin + '/one'], spec: 'spaces=1,pins=12,folders=3,today=2,favorites=0,others=0,collapsed=50'});
      const b = browser, kind = sorted ? 'a folder sorted by name' : 'a folder in its own order';
      if (sorted) await check('folders', 'Sort, Name in the folder menu', async () => {
        const [x, y] = await b.point('f01s0', 'AXButton'); await b.front(); await b.play([{type: 'rightdown', x, y, clicks: 1, after: 0}, {type: 'rightup', x, y, clicks: 1, after: 40}], 600);
        const menu = await b.ask({op: 'menu', path: ['Sort', 'Name, A → Z']}); await sleep(900); return menu.picked || menu; });
      // The row's name is typed anew ("Zz…": under the rule it goes last), and then the press.
      const editing = async (row, name) => { const spot = await b.point(row); await b.play(click(...spot), 900); await b.openField(spot); await b.play(typed(name), 60); };
      await check('folders', `${kind}: another pin opens, the name is saved`, async () => {
        await editing('p0003s0', 'Zz one'); await b.play(click(...await b.point('p0006s0')), 1500);
        return !(await b.field()) && !!(await b.row('Zz one')) && await b.pageHasKeys('/pin7') || {name: !!(await b.row('Zz one')), keys: await b.page('/pin7', 'keys')}; });
      await check('folders', `${kind}: the header of a folder in it opens and shuts, the name is saved`, async () => {
        await editing('p0006s0', 'Zz two'); const header = async () => (await b.things()).find(t => t.role === 'AXButton' && t.name.includes('folder: f02s0')); const was = await header();
        await b.play(click(was.x + 90, was.y + was.h / 2), 900); const is = await header(); await b.play(click(is.x + 90, is.y + is.h / 2), 700);
        return !(await b.field()) && !!(await b.row('Zz two')) && was.name !== is.name || {was: was.name, is: is.name, name: !!(await b.row('Zz two'))}; });
      await check('folders', `${kind}: the pin's own button closes it, the name is saved`, async () => {
        await editing('p0009s0', 'Zz three'); const showed = await b.title();
        const f = await b.field(), row = (await b.things()).find(t => t.role === 'AXRadioButton' && t.x < 230 && t.y <= f.y && f.y < t.y + t.h); await b.play(click(row.x + row.w - 16, row.y + row.h / 2), 1500);
        return !(await b.field()) && !!(await b.row('Zz three')) && (await b.title()) !== showed || {name: !!(await b.row('Zz three')), showed}; });
      if (sorted) {
        await b.front(); const first = (await b.state()).window; await b.play(key('n', CMD), 2500); const other = (await b.state()).windows.find(w => w !== first);
        const rowIn = async (window, text) => (await b.things(window)).find(t => t.role === 'AXRadioButton' && t.x < 230 && t.w > 40 && t.name.includes(text)), at = r => [r.x + 90, r.y + r.h / 2];
        // The button is held down for 1.3 seconds, on `window`'s own row of the folder.
        const press = async (name, text, window) => {
          await b.ask({op: 'activate', window: first}); await sleep(600); const pin = await rowIn(first, 'Zz one') ?? await rowIn(first, 'Zz four'); await b.play(click(...at(pin), 1, {window: first}), 900);
          await b.play(click(...at(pin), 2, {window: first}), 500); await b.play(typed(name), 100); const row = await rowIn(window, text); if (!row) return {why: 'the folder does not show there'};
          const [down, up] = click(...at(row), 1, {window}); await b.play([down, {...up, after: 1300}], 1500, {holds: true});
          const title = (await b.things(window)).find(t => t.role === 'AXGroup' && t.name.endsWith(' - Crescent'))?.name, saved = !!(await rowIn(first, name)); return {title, saved};
        };
        await check('folders', 'a long press on another pin of the folder in the same window opens it, the name is saved', async () => {
          const got = await press('Zz four', 'Zz three', first); return got.saved && /pin10|Zz three/.test(got.title ?? '') || got; });
        await check('folders', 'the same folder in another window: a long press on another pin there opens it, the name is saved', async () => {
          const got = await press('Aa one', 'Zz two', other); return got.saved && /pin7|Zz two/.test(got.title ?? '') || got; });
      }
      await browser.quit();
    }
  }

  // A second window, another app, a list that is scrolled, full screen.
  if (groups.has('windows')) {
    browser = await new Browser().start({addresses: [origin + '/one', origin + '/two']});
    const b = browser, spot = await b.point('Page one');
    await b.front(); const first = (await b.state()).window; await b.newTab(origin + '/other', {newWindow: true, background: false}); await sleep(1500);
    const other = (await b.state()).windows.find(w => w !== first), to = async window => { await b.ask({op: 'activate', window}); await sleep(600); };
    const nameHere = async () => (await b.things(first)).find(t => t.role === 'AXRadioButton' && t.x < 230 && t.y <= spot[1] && spot[1] < t.y + t.h)?.name ?? '';
    const start = async name => { await to(first); await b.play(click(...spot, 2, {window: first}), 400); await b.play(typed(name), 100); };
    await check('windows', 'Cmd+T in the other window: that one stays in front with its command bar, the name is saved, and back in the first its page has the keyboard', async () => {
      if (!other) return 'no second window';
      await start('Left for'); await to(other); await b.play(key('t', CMD), 700); await b.play(typed('abc')); const bar = (await b.state(other)).keyText;
      await b.play([key('Escape'), key('Escape')], 700); const front = await b.state(other), back = await b.state(first), name = await nameHere(); await to(first);
      return front.key && !back.key && String(bar).startsWith('abc') && name.startsWith('Left for') && await b.pageHasKeys('/one') || {otherInFront: front.key, bar, name, page: await b.page('/one', 'keys')}; });
    await check('windows', 'the other window in front and back by Cmd+`: the field stays and still types', async () => {
      await start('Stay '); await to(other); await to(first); await b.play(typed('here')); const now = (await b.text())?.text; await b.play([key('Escape')]); return same(now, 'Stay here'); });
    await to(first);
    // From outside (an extension, a debugger): the page of the tab, and then another tab's, which comes up in the first window.
    for (const [which, path] of [["the tab's page", '/one'], ["another tab's page", '/two']])
      await check('windows', `${which} is given the focus while the window is in the background: the field still types on return`, async () => {
        await start('Back '); await to(other); const took = (await b.state()).pageTook; await b.focusPage(path); await sleep(700); const {key: came, pageTook} = await b.state(first); if (!came) await to(first);
        await b.play(typed('again')); const now = (await b.text())?.text, page = await b.page(path, 'keys'); await b.play([key('Return')]); const name = await nameHere(); await b.play(click(...spot, 1, {window: first}), 600);
        return pageTook === took ? 'the page never took the keyboard' : same(now, 'Back again') === true && name.startsWith('Back again') || {field: now, page, came, took: pageTook - took}; });
    await check('windows', 'a field scrolled away under the header: a click on the header where it lies ends it', async () => {
      await b.ask({op: 'frame', rect: '{{40, 300}, {1280, 560}}'}); await sleep(700); await b.front();
      const pin = await b.point('p0005s0'); await b.play(click(...pin), 700); await b.openField(await b.point('p0005s0')); await sleep(700); await b.play(typed('Under it'), 100);
      const space = (await b.things()).find(t => t.name.startsWith('Space: ')); let f = await b.field(); const want = space.y + space.h / 2;
      const turn = await b.ask({op: 'wheel', x: 120, y: 420, by: -Math.round(f.y + f.h / 2 - want)}); await sleep(900); f = await b.field();
      if (!f || Math.abs(f.y + f.h / 2 - want) > f.h) return {why: 'the field did not come under the header', turn, field: f, want};
      await b.play(click(100, f.y + f.h / 2), 500); const gone = !(await b.field()); return gone && !!(await b.row('Under it')) || 'the field is still there'; });
    await b.ask({op: 'frame', rect: '{{40, 140}, {1280, 900}}'}); await sleep(700);
    await check('windows', 'full screen: typing, and a click in empty sidebar and in the page end it', async () => {
      await b.ask({op: 'fullscreen', window: first}); await until('full screen', async () => (await b.state(first)).fullscreen, 8000); await sleep(1500);
      try {
        const row = (await b.row('Page two')) ?? (await b.row('Full')), at = [row.x + 90, row.y + row.h / 2], got = [];
        for (const [name, press] of [['Full page', click(900, 700)], ['Full empty', click(120, (await b.things()).filter(t => t.role === 'AXRadioButton' && t.x < 230 && t.h < 40).reduce((m, t) => Math.max(m, t.y + t.h), 0) + 16)]]) {
          await b.openField(at); await b.play(typed(name), 60); await b.play(press, 600); got.push(!(await b.field()), same(await b.nameAt(at), name), await b.pageHasKeys('/two'));
        }
        return got.every(x => x === true) || got;
      } finally { await b.ask({op: 'fullscreen', window: first}); await until('the window back', async () => !(await b.state(first)).fullscreen, 8000).catch(() => {}); await sleep(1200); } });
    await browser.quit();
  }

  // The main cases with the computer's own pointer: the window server decides what each press is for, which the posted events leave out (and a drag
  // posted inside the app selects nothing, in a page's text box either).
  if (groups.has('pointer') && options.pointer) {
    browser = await new Browser().start({addresses: [origin + '/one', origin + '/two']});
    const b = browser, spot = await b.point('Page one'), hand = async (...step) => { const {window} = await b.front(); await run(options.pointer, [String(b.pid), String(window), ...step.map(String)]); await sleep(500); };
    const did = async step => { const was = await b.state(); await step(); const is = await b.state(); return {zooms: is.zooms + is.fills - was.zooms - was.fills, viewPresses: is.viewPresses - was.viewPresses, barPresses: is.barPresses - was.barPresses}; };
    await check('pointer', 'a double click opens the field, zooms nothing, typed keys go in, a click in the page saves', async () => {
      const n = await did(() => hand('click', ...spot, 2)), open = await b.text(); await hand('keys', 'pointer'); const now = (await b.text())?.text;
      await hand('click', 520, 760, 1); return n.zooms === 0 && open?.selected[1] === open.text.length && same(now, 'pointer') === true && !(await b.field()) && same(await b.nameAt(spot), 'pointer') === true || {n, open: open?.text, now, name: await b.nameAt(spot)}; });
    await check('pointer', 'a drag in the field selects, one out of it over the page too, and neither ends it', async () => {
      await b.openField(spot); await sleep(700); await b.play(typed('drag me out'), 100); const f = await b.field(), y = f.y + f.h / 2, got = [];
      await hand('drag', f.x + 3, y, f.x + 40, y); got.push((await b.text())?.selected); await b.play([key('Right')]); await hand('drag', f.x + 3, y, 420, y + 30); got.push((await b.text())?.selected);
      await b.play([key('Escape')]); return got[0]?.[1] > 1 && got[1]?.[1] === 11 || got; });
    await check('pointer', 'a triple click selects the whole name', async () => { await hand('click', ...spot, 3); const {selected, text} = (await b.text()) ?? {}; await b.play([key('Escape')], 700); return text && selected[0] === 0 && selected[1] === text.length || {text, selected}; });
    await check('pointer', 'the hidden sidebar, shown from the window\'s edge: the same', async () => {
      await b.front(); await b.play(key('s', CMD), 1000); await hand('click', 3, 620, 1); await sleep(900);
      try {
        const row = await until('the row in the floating sidebar', async () => (await b.things()).find(t => t.role === 'AXRadioButton' && t.w > 40 && t.x < 60 && Math.abs(t.y + t.h / 2 - spot[1]) < 20));
        const n = await did(() => hand('click', row.x + 80, row.y + row.h / 2, 2)); await b.play(typed('floating')); const now = (await b.text())?.text; await hand('click', 760, 760, 1);
        return n.zooms === 0 && same(now, 'floating') === true && !(await b.field()) || {n, now};
      } finally { if (!(await b.nameAt(spot))) await b.play(key('s', CMD), 1000); } });
    await check('pointer', 'the name given there is saved', async () => { await b.front(); if ((await b.things()).find(t => t.name === 'Hide Sidebar') === undefined) await b.play(key('s', CMD), 1000); return same(await b.nameAt(spot), 'floating'); });
    await check('pointer', 'a click in empty sidebar saves; a double click there zooms once, and back', async () => {
      const low = [120, (await b.things()).filter(t => t.role === 'AXRadioButton' && t.x < 230 && t.h < 40).reduce((m, t) => Math.max(m, t.y + t.h), 0) + 14];
      await b.openField(spot); await b.play(typed('low'), 100); await hand('click', ...low, 1); const saved = !(await b.field()) && await b.nameAt(spot) === 'low'; await sleep(700);
      const n = await did(() => hand('click', ...low, 2)); await sleep(700); await b.play(click(...low, 2), 900); return saved && n.zooms === 1 || {saved, n}; });
    await browser.quit();
  }

  // The same in a light and a dark theme (Lumen, Eclipse), with pictures to look at.
  if (groups.has('look')) for (const [look, theme] of [['light', 'lumen'], ['dark', 'eclipse']]) {
    browser = await new Browser().start({addresses: [origin + '/one'], theme});
    const b = browser;
    for (const [kind, row] of [['a Today tab', 'Page one'], ['a pin at the top level', 'p0002s0'], ['a pin in a folder', 'p0003s0']])
      await check('look', `${look}: ${kind}`, async () => {
        const spot = await b.point(row), file = `${look}-${kind.split(' ').at(-1)}`; await b.openField(spot); await b.shot(`${file}-open`);
        await b.play(typed('New na')); await b.shot(`${file}-typed`); await b.play([...typed('me'), ...key('Return')]); return same(await b.nameAt(spot), 'New name'); });
    await browser.quit();
  }

  if (groups.has('commands')) {
    browser = await new Browser().start({addresses: ['one', 'two', 'three', 'four', 'five', 'six'].map(p => `${origin}/${p}`)});
    const b = browser;
    const typing = async (row, name) => { await b.openField(row); await b.play(typed(name), 60); };
    await check('commands', 'Cmd+D: saved, pinned, and the page has the keyboard', async () => {
      await typing('Page one', 'Pinned name'); await b.play(key('d', CMD), 900); const row = await b.row('Pinned name'), line = await b.row('New Tab', 'AXButton');
      return !(await b.field()) && row && row.y < line.y && await b.pageHasKeys('/one') || {row, line}; });
    await check('commands', 'Cmd+S: saved, the sidebar hides and comes back', async () => {
      await typing('Page two', 'Hidden name'); await b.play(key('s', CMD), 900); const hidden = !(await b.row('Hidden name')); await b.play(key('s', CMD), 900);
      return hidden && !(await b.field()) && !!(await b.row('Hidden name')) || {hidden}; });
    await check('commands', 'Cmd+T: saved, and the command bar has the keyboard', async () => {
      await typing('Page five', 'Bar name'); await b.play(key('t', CMD), 700); await b.play(typed('abc')); const in_page = await b.page('/five', 'keys'), bar = (await b.state()).keyTyped; await b.play([key('Escape'), key('Escape')], 500);
      return !(await b.field()) && !!(await b.row('Bar name')) && in_page === '' && bar === 'abc' || {in_page, bar}; });
    await check('commands', 'Cmd+W, then the tab reopened: the name is there', async () => {
      await typing('Page three', 'Closed name'); await b.play(key('w', CMD), 900); const gone = !(await b.row('Closed name')); await b.play(key('T', CMD), 1500);
      return gone && !!(await b.row('Closed name')) || {gone}; });
    await check('commands', 'Ctrl+2 to another Space and back: saved', async () => {
      await typing('Page four', 'Space name'); await b.play(key('2', CTRL), 1200); const left = !(await b.row('Space name')); await b.play(key('1', CTRL), 1200);
      return left && !(await b.field()) && !!(await b.row('Space name')) || {left}; });
    await check('commands', 'Cmd+Q, then started again: the name is there', async () => {
      await typing('Page six', 'Quit name'); const {profile, own} = b;
      await b.play([key('q', CMD), key('q', CMD, 400)], 0).catch(() => {});
      await until('the browser quits', () => { try { process.kill(b.pid, 0); return false; } catch { return true; } }, 20000);
      browser = await new Browser().start({profile, seed: false}); browser.before = own;
      return !!(await until('the row', () => browser.row('Quit name'), 8000)); });
    await browser.quit(); if (browser.before) await rm(browser.before, {recursive: true, force: true});
  }

  if (groups.has('zoom')) {
    browser = await new Browser().start({addresses: ['one', 'two', 'three'].map(p => `${origin}/${p}`)});
    const b = browser;
    // What the window did with its title bar's double click, and where the presses landed: on views, or on what it takes for its title bar.
    const acts = async (events, settle = 500, watch = false) => {
      await b.front(); const was = await b.state(); await b.play(events, settle, {watch}); const is = await b.state();
      return {...Object.fromEntries(['zooms', 'fills', 'minimizes', 'viewPresses', 'barPresses'].map(k => [k, is[k] - was[k]])), ...(watch ? {landed: is.landed} : {})};
    };
    const zooms = async (events, settle) => (await acts(events, settle)).zooms;
    // `landed`: what shows that the click did reach the row; every press has to be one on a view.
    const never = (name, point, landed) => check('zoom', `never: ${name}`, async () => {
      const did = await acts(click(...await point(), 2)), reached = landed ? await landed() : true; if (await b.field()) await b.play([key('Escape')]);
      return did.zooms === 0 && did.viewPresses === 2 && did.barPresses === 0 && !!reached || {...did, reached}; });
    const opened = () => b.text(), front = path => async () => (await b.pageHasKeys(path));
    for (const [name, point] of [['empty sidebar', async () => [120, (await b.things()).filter(t => t.role === 'AXRadioButton' && t.x < 230 && t.h < 40).reduce((m, t) => Math.max(m, t.y + t.h), 0) + 14]], ['the header beside the window buttons', async () => [170, 26]]])
      await check('zoom', `still: ${name}`, async () => { const n = await zooms(click(...await point(), 2), 900); await zooms(click(...await point(), 2), 900); return n === 1 || `zoomed ${n} times`; });
    // (the header beside the window buttons is AppKit's own title bar and follows the computer's setting: these are about the sidebar's empty space)
    await b.ask({op: 'frame', rect: '{{40, 60}, {1280, 1000}}'}); await sleep(700);
    const today = () => b.point('Page one'), below = async window => [120, (await b.things(window)).filter(t => t.role === 'AXRadioButton' && t.x < 230 && t.h < 40).reduce((m, t) => Math.max(m, t.y + t.h), 0) + 14];
    for (const [action, count] of [['Fill', 'fills'], ['Minimize', 'minimizes'], ['None', null]])
      await check('zoom', `System Settings "${{Fill: 'Fill', Minimize: 'Minimize', None: 'Do Nothing'}[action]}": the title bar does it, a row never`, async () => {
        await b.ask({op: 'titlebar', action});
        try {
          const row = await acts(click(...await today(), 2)); if (await b.field()) await b.play([key('Escape')]);
          const did = await acts(click(...await below(), 2), 1300); await b.ask({op: 'unminimize'}); await sleep(900);
          const of = d => ({zooms: d.zooms, fills: d.fills, minimizes: d.minimizes}), want = {zooms: 0, fills: 0, minimizes: 0, ...(count ? {[count]: 1} : {})};
          return row.viewPresses === 2 && did.barPresses === 2 && same(JSON.stringify(of(row)), JSON.stringify({zooms: 0, fills: 0, minimizes: 0})) === true && same(JSON.stringify(of(did)), JSON.stringify(want)) === true || {row, did};
        } finally { await b.ask({op: 'titlebar'}); if ((await b.state()).fills % 2) await b.ask({op: 'frame', rect: '{{40, 60}, {1280, 1000}}'}); } });
    await check('zoom', 'two windows: a first press in the other one makes no double click here, and leaves the next one alone', async () => {
      await b.ask({op: 'frame', rect: '{{40, 60}, {1280, 1000}}'}); await b.front(); const first = (await b.state()).window; await b.newTab(origin + '/other', {newWindow: true, background: false}); await sleep(1500);
      const other = (await b.state()).windows.find(w => w !== first); if (!other) return 'no second window';
      await b.ask({op: 'activate', window: first}); await sleep(500); const bar = await below(first); await b.play(click(...bar, 1, {window: first}), 700);  // (the last press here was on the title bar)
      const [a1, a2] = click(800, 500, 1, {window: other}), [, , c1, c2] = click(...bar, 2, {window: first}); const was = await b.state(first);
      await b.play([a1, a2, c1, c2], 900); const across = (await b.state(first)).zooms - was.zooms; await b.ask({op: 'activate', window: first}); await sleep(700);
      const row = click(...await b.point('Page two'), 1, {window: first}); await b.play(row, 700); const mid = (await b.state(first)).zooms;
      await b.play(click(...bar, 2, {window: first}), 900); const here = (await b.state(first)).zooms - mid; await b.play(click(...bar, 2, {window: first}), 900);
      return across === 0 && here === 1 || {across, here}; });
    await check('zoom', "never: a double click on the last tab's close button, whose first click takes the row away", async () => {
      await b.front(); await b.play(click(...await b.point('t0002s0')), 700);
      const row = await b.row('t0002s0'), did = await acts(click(212, row.y + row.h / 2, 2, {}, 260));
      return (await b.row('t0002s0')) ? 'the tab did not close' : did.zooms === 0 && did.viewPresses === 1 && did.barPresses === 1 || did; });
    await b.play([...click(...await b.point('Page two')), ...key('E', CMD)], 1200);  // a split view
    const split = (await b.things()).find(t => t.name.includes('Left view') && t.x < 230);
    await never('a Today tab', () => b.point('Page one'), opened);
    await never('a pin at the top level', () => b.point('p0002s0'), opened);
    await never('a pin in a folder', () => b.point('p0003s0'), opened);
    await never('a Favorites tile', () => b.point('p0000s0'), async () => { await sleep(700); return front('/pin1')(); });
    await b.play(click(...await b.point('Page one')), 700);
    if (split) await never('a split view', async () => [split.x + 40, split.y + split.h / 2], async () => !(await b.title()).startsWith('Page one'));
    else await check('zoom', 'never: a split view', async () => 'no split view was made');
    await never('a folder', () => b.point('Bench folder', 'AXButton'));
    await never('the New Tab row', () => b.point('New Tab', 'AXButton')); await b.play([key('Escape'), key('Escape')]);
    await never('On your other computers', () => b.point('On your other computers', 'AXButton'));
    const other = async () => (await b.things()).find(t => t.role === 'AXButton' && t.x < 230 && t.w > 100 && t.name.includes(', on Study Mac mini'));
    await sleep(600); if (!(await other())) await b.play(click(...await b.point('On your other computers', 'AXButton')), 900);
    await never("another computer's row", async () => { const row = await until('its row', other); return [row.x + 60, row.y + row.h / 2]; });
    if (await other()) await b.play(click(...await b.point('On your other computers', 'AXButton')), 600);
    await check('zoom', 'never: two new tabs, each double clicked where its row comes to stand while the list still grows for it', async () => {
      let n = 0; const seen = [];
      for (let i = 0; i < 2; ++i) {
        const last = (await b.things()).filter(t => t.role === 'AXRadioButton' && t.x < 230 && t.h < 40).reduce((m, t) => Math.max(m, t.y + t.h), 0);
        await b.newTab(`${origin}/new${i}`); const at = [90, last + 19], did = await acts(click(...at, 2, {}, 25, 15), 700, true), then = await until('the new row', async () => { const row = await b.ask({op: 'landed', x: at[0], y: at[1]}); return /new\d/.test(row.name) && row; }); n += did.zooms;
        seen.push({row: then.name, lists: did.landed.map(l => l.list), then: then.list, view: did.viewPresses});
        if (await b.field()) await b.play([key('Escape')]);
      }
      // Every press is where the new tab's row comes to stand and goes to a view, and at least one comes while the list is still shorter than it ends up.
      return n === 0 && seen.every(s => /new\d/.test(s.row) && s.view === 2) && seen.some(s => s.lists[0] < s.then) || {n, seen}; });
    await browser.quit();
  }
} finally {
  const failed = results.filter(r => !r.pass);
  console.log(`${results.length - failed.length} of ${results.length} checks pass`);
  if (options.out) await writeFile(options.out, JSON.stringify(results, null, 1) + '\n');
  if (browser?.pid) { try { process.kill(browser.pid, 0); await browser.quit(); } catch {} }
  server.closeAllConnections(); server.close(); await rm(work, {recursive: true, force: true});
  process.exitCode = failed.length || !results.length ? 1 : 0;
}
