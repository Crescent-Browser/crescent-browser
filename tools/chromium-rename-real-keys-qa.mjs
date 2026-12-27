// Copyright 2026 Crescent Authors. MIT License.
// Renaming a tab in its sidebar row, with a person's key presses and clicks: NSEvents posted inside a throwaway browser by
// tools/mac-test-real-events.m. On a Mac whose screen is free (the test browser comes to the front; use neither mouse nor keyboard meanwhile):
//   node tools/chromium-rename-real-keys-qa.mjs --app "<ad-hoc signed test app>" [--only type,end,rows,look,commands,zoom] [--shots <folder>] [--out <file.json>]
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
  app: {type: 'string'}, only: {type: 'string', default: 'type,end,rows,look,commands,zoom'}, shots: {type: 'string'}, out: {type: 'string'},
  // A program that brings a window to the front, given the process and the window, for when another app took it (a script over ssh may not).
  front: {type: 'string'}, picture: {type: 'string'},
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
const box = '<textarea id=t style="width:480px;height:120px"></textarea><script>window.keys="";addEventListener("keydown",e=>keys+=e.key)</script>';
const pages = {
  '/auto': ['Autofocus page', '<script>t.focus()</script>'],
  '/grab': ['Grabbing page', '<script>setInterval(()=>{window.focus();t.blur();t.focus()},100)</script>'],
  '/ticker': ['Ticker page', '<script>let n=0;setInterval(()=>document.title="Ticker page "+(++n),120)</script>'],
};
const server = createServer(async (request, response) => {
  const path = request.url.split('?')[0];
  if (path === '/favicon.ico') { response.writeHead(204).end(); return; }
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
  9: 25, 7: 26, 8: 28, 0: 29, o: 31, u: 32, i: 34, p: 35, l: 37, j: 38, k: 40, n: 45, m: 46, ' ': 49};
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
const typed = (text, after = 30) => [...text].flatMap(letter => key(letter, 0, after));
function click(x, y, clicks = 1, more = {}, gap = 90, hold = 40) {
  const events = [];
  for (let n = 1; n <= clicks; ++n) events.push({type: 'down', x, y, clicks: n, after: n === 1 ? 0 : gap, ...more}, {type: 'up', x, y, clicks: n, after: hold, ...more});
  return events;
}

// --- The browser -----------------------------------------------------------
class Browser {
  async start({profile, addresses = [], seed = true, theme}) {
    browser = this;  // (one whose start fails is ended too)
    if (profile) await rm(join(profile, 'DevToolsActivePort'), {force: true});  // (the last run's)
    this.own = await mkdtemp('/tmp/crescent-real-keys-');  // (a unix socket's path is short)
    this.profile = profile ?? join(this.own, 'profile');
    this.socket = join(this.own, 's');
    if (theme) { await mkdir(join(this.profile, 'Default'), {recursive: true}); await writeFile(join(this.profile, 'Default', 'Preferences'), JSON.stringify({crescent: {theme: {id: theme}}})); }
    const pins = [1, 2, 3, 4, 5, 6, 7, 8].map(n => `${origin}/pin${n}`).join(',');
    await run('/usr/bin/open', ['-n', '-a', resolve(options.app),
      '--env', `DYLD_INSERT_LIBRARIES=${library}:${pasteboard}`, '--env', `CRESCENT_TEST_EVENTS=${this.socket}`,
      '--env', 'CRESCENT_TEST_PASTEBOARD=crescent-real-keys', '--env', `CRESCENT_TEST_PASTEBOARD_LOG=${join(this.own, 'pasteboard.log')}`,
      '--args', `--user-data-dir=${this.profile}`, '--profile-directory=Default', `--crescent-config-dir=${join(this.own, 'config')}`, '--use-mock-keychain',
      '--no-first-run', '--no-default-browser-check', '--disable-background-networking', '--crescent-safe-browsing-proxy=off',
      '--disable-features=MacAppCodeSignClone,SystemNotifications', '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
      ...(seed ? [`--crescent-qa-pin-urls=${pins}`, '--crescent-sidebar-bench=spaces=2,pins=30,folders=4,today=6,favorites=2,others=2,collapsed=50'] : []), ...addresses]);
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
      socket.on('error', fail); socket.setTimeout(15000, () => { socket.destroy(); fail(new Error('the browser does not answer: ' + command.op)); });
      socket.on('data', data => { text += data; if (text.endsWith('\n')) { socket.end(); done(JSON.parse(text)); } });
      socket.write(JSON.stringify(command) + '\n');
    });
  }
  state(window) { return this.ask({op: 'state', window}); }
  async things(window) { return (await this.ask({op: 'things', window})).things; }
  async play(events, settle = 350) { await sleep((await this.ask({op: 'play', events: events.flat()})).ms + settle); }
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
    const lost = (await browser.state().catch(() => ({}))).lost ?? 0;
    try { const got = await body(); pass = got === true; if (!pass) note = typeof got === 'string' ? got : JSON.stringify(got); } catch (error) { note = error.message; }
    // Another go only when another program took the screen in between.
    if (!pass) {
      const interrupted = (await browser.ask({op: 'state'}).catch(() => ({}))).lost > lost;
      await browser.shot(`failed-${group}-${results.length}`);
      const rows = (await browser.things().catch(() => [])).filter(t => t.role === 'AXRadioButton' && t.x < 230).map(t => `${Math.round(t.y)} ${t.name.slice(0, 24)}`).join(' | ');
      notes.push(note + ` [${rows}]` + (interrupted ? ' (another program came to the front)' : ''));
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
    await check('end', 'a click in the address bar', () => end(click(Math.round((240 + width) / 2), 26)).then(async done => { await b.play([key('Escape'), key('Escape')]); return done; }));
    await check('end', 'a click on the field itself does not end it', async () => {
      await b.openField(spot); const f = await b.field(); await b.play(click(f.x + 20, f.y + f.h / 2)); const still = !!(await b.text()); await b.play([key('Escape')]); return still || 'the field is gone'; });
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
      const things = await b.things(first); return !things.some(t => t.name === 'Tab name') && things.some(t => t.name.includes('Two windows')) || 'not ended or not saved'; });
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
    await check('rows', 'a page that takes the focus by script every 100 ms', () => rename(spots.grab, 'Grab name', '/grab'));
    await check('rows', 'a page whose title changes every 120 ms', () => rename(spots.tick, 'Tick name', '/ticker'));
    await check('rows', 'an unloaded Today tab', () => rename(spots.today, 'Today name'));
    await check('rows', 'an unloaded pin at the top level (its first click loads it)', () => rename(spots.pin, 'Pin name', '/pin3'));
    await check('rows', 'the same pin, loaded', () => rename(spots.pin, 'Pin again', '/pin3'));
    await check('rows', 'an unloaded pin in a folder', () => rename(spots.folder, 'Folder name', '/pin4'));
    await check('rows', 'the same folder pin, loaded', () => rename(spots.folder, 'Folder again', '/pin4'));
    await check('rows', "the tab menu's Rename Tab…, of a tab not in front", async () => {
      await b.front(); await b.play(click(...await b.point('Page one'))); const [x, y] = spots.auto;
      await b.play([{type: 'rightdown', x, y, clicks: 1, after: 0}, {type: 'rightup', x, y, clicks: 1, after: 40}], 500);
      const menu = await b.ask({op: 'menu', title: 'Rename Tab…'}); await sleep(700);
      if (!(await b.text())) return {menu};
      await b.play([...typed('Menu name'), ...key('Return')]); return !!(await b.row('Menu name')) && await b.pageHasKeys('/one') || 'not saved, or the page in front has no keyboard'; });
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
      await typing('Page five', 'Bar name'); await b.play(key('t', CMD), 700); await b.play(typed('abc')); const in_page = await b.page('/five', 'keys'); await b.play([key('Escape'), key('Escape')], 500);
      return !(await b.field()) && !!(await b.row('Bar name')) && !String(in_page).includes('abc') || {in_page}; });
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
    const zooms = async (events, settle = 500) => { await b.front(); const before = (await b.state()).zooms; await b.play(events, settle); return (await b.state()).zooms - before; };
    const never = (name, point) => check('zoom', `never: ${name}`, async () => { const n = await zooms(click(...await point(), 2)); if (await b.field()) await b.play([key('Escape')]); return n === 0 || `zoomed ${n} times`; });
    for (const [name, point] of [['empty sidebar', async () => [120, (await b.things()).filter(t => t.role === 'AXRadioButton' && t.x < 230 && t.h < 40).reduce((m, t) => Math.max(m, t.y + t.h), 0) + 14]], ['the header beside the window buttons', async () => [170, 26]]])
      await check('zoom', `still: ${name}`, async () => { const n = await zooms(click(...await point(), 2), 900); await zooms(click(...await point(), 2), 900); return n === 1 || `zoomed ${n} times`; });
    await check('zoom', "never: a double click on the last tab's close button, whose first click takes the row away", async () => {
      await b.front(); await b.play(click(...await b.point('t0002s0')), 700);
      const row = await b.row('t0002s0'), n = await zooms(click(212, row.y + row.h / 2, 2, {}, 260));
      return (await b.row('t0002s0')) ? 'the tab did not close' : n === 0 || `zoomed ${n} times`; });
    await b.play([...click(...await b.point('Page two')), ...key('E', CMD)], 1200);  // a split view
    const split = (await b.things()).find(t => t.name.includes('Left view') && t.x < 230);
    await never('a Today tab', () => b.point('Page one'));
    await never('a pin at the top level', () => b.point('p0002s0'));
    await never('a pin in a folder', () => b.point('p0003s0'));
    await never('a Favorites tile', () => b.point('p0000s0'));
    if (split) await never('a split view', async () => [split.x + 40, split.y + split.h / 2]);
    else await check('zoom', 'never: a split view', async () => 'no split view was made');
    await never('a folder', () => b.point('Bench folder', 'AXButton'));
    await never('the New Tab row', () => b.point('New Tab', 'AXButton')); await b.play([key('Escape'), key('Escape')]);
    await never('On your other computers', () => b.point('On your other computers', 'AXButton'));
    const other = async () => (await b.things()).find(t => t.role === 'AXButton' && t.x < 230 && t.w > 100 && t.name.includes(', on Study Mac mini'));
    await sleep(600); if (!(await other())) await b.play(click(...await b.point('On your other computers', 'AXButton')), 900);
    await never("another computer's row", async () => { const row = await until('its row', other); return [row.x + 60, row.y + row.h / 2]; });
    if (await other()) await b.play(click(...await b.point('On your other computers', 'AXButton')), 600);
    await check('zoom', 'never: three tabs, each double clicked while its row is new', async () => {
      let n = 0;
      for (let i = 0; i < 3; ++i) {
        const last = (await b.things()).filter(t => t.role === 'AXRadioButton' && t.x < 230 && t.h < 40).reduce((m, t) => Math.max(m, t.y + t.h), 0);
        await b.newTab(`${origin}/new${i}`); n += await zooms(click(90, last + 19, 2, {}, 25, 15), 300);
        if (await b.field()) await b.play([key('Escape')]);
      }
      return n === 0 || `zoomed ${n} times`; });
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
