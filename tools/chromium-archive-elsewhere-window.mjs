// Copyright 2026 Crescent Authors. MIT License.
// macOS and Windows (Windows: WindowsAskingWindow, at the end). A test browser in a window of its own whose section "On your other computers" is driven as a person drives it: the pointer on a row, its "×", the question, Undo (chromium-archive-elsewhere-qa.mjs,
// chromium-archive-elsewhere-hub-qa.mjs). The views are native, so it goes through cua-driver (accessibility for reading and pressing, the real pointer for resting on a row). It moves the pointer: one at a time.
// Windows: the browser runs headless and is driven through UI Automation (windows-uia-server.ps1). Nothing moves the pointer or takes the keyboard from the person at the computer; a row's "×" is brought by giving the
// row the keyboard, as resting the pointer on it cannot be done without the real pointer.
import {execFile, spawn} from 'node:child_process';
import {readFile, readdir, rm} from 'node:fs/promises';
import {dirname, join} from 'node:path';
import {createInterface} from 'node:readline';
import {fileURLToPath} from 'node:url';
import {setTimeout as pause} from 'node:timers/promises';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {oneFeatureList, quitByDebugger, WINDOWS_OFFLINE} from './windows-archive-elsewhere-hub.mjs';
import {killTree, leftOver} from './windows-qa-processes.mjs';

const run = promisify(execFile);
async function until(check, why, ms = 60000, step = 300) {
  const deadline = Date.now() + ms;
  for (;;) { const value = await check(); if (value) return value; if (Date.now() > deadline) throw Error('Timed out: ' + why); await pause(step); }
}

// `other`: what the computer that has the tabs is called.
class MacAskingWindow {
  constructor({binary, profile, other, args, cua, pictures, scheme = 'light'}) { Object.assign(this, {binary, profile, other, args, cuaPath: cua ?? join(process.env.HOME ?? '', '.local/bin/cua-driver'), pictures, scheme}); }
  async cua(tool, args) {
    const {stdout} = await run(this.cuaPath, ['call', tool, JSON.stringify(args)], {maxBuffer: 1 << 26}).catch(e => ({stdout: e.stdout ?? ''}));
    try { return JSON.parse(stdout); } catch { return {}; }
  }
  async start(...addresses) {
    await rm(join(this.profile, 'DevToolsActivePort'), {force: true});
    const app = dirname(dirname(dirname(this.binary)));
    await run('/usr/bin/open', ['-g', '-n', app, '--args', `--user-data-dir=${this.profile}`, '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
      '--disable-background-networking', '--crescent-safe-browsing-proxy=off', '--disable-features=MacAppCodeSignClone,SystemNotifications', ...this.args, ...addresses]);
    this.pid = Number(await until(async () => (await run('/usr/bin/pgrep', ['-f', `MacOS/Crescent Browser --user-data-dir=${this.profile} `]).catch(() => ({stdout: ''}))).stdout.split('\n')[0], 'the browser runs'));
    this.id = (await until(async () => (await this.cua('list_windows', {pid: this.pid})).windows?.find(w => w.layer === 0 && w.bounds.height > 300), 'it has a window', 60000)).window_id;
    await this.cua('set_window_frame', {pid: this.pid, window_id: this.id, x: 60, y: 40, width: 980, height: 740});
  }
  async stop() {
    if (!this.pid) return;
    const {pid} = this;
    this.pid = 0;
    try { process.kill(pid, 'SIGTERM'); } catch {}
    await until(() => { try { process.kill(pid, 0); return false; } catch { return true; } }, 'it ended', 20000).catch(() => { try { process.kill(pid, 'SIGKILL'); } catch {} });
  }
  async elements(query, id = this.id) { return (await this.cua('get_window_state', {pid: this.pid, window_id: id, query, include_screenshot: false, max_elements: 2000, full_output: true})).elements ?? []; }
  async seen(text, id) { return (await this.elements(text, id)).find(e => [e.label, e.title, e.name, e.description].some(t => (t ?? '').includes(text))); }
  waitFor(text, ms = 30000) { return until(() => this.seen(text), `it shows “${text}”`, ms, 400); }
  // Presses what is called so (a token of an earlier reading is refused by then).
  async press(name, id = this.id, more = {}) {
    const done = await this.cua('run_steps', {pid: this.pid, window_id: id, steps: [{tool: 'click', args: {name, ...more}}]});
    if (!done.ok) throw Error(`“${name}” could not be pressed: ${JSON.stringify(done).slice(0, 200)}`);
  }
  file(name) { return join(this.pictures, `${name}-${this.scheme}.png`); }
  // The window's own picture, whatever is over it.
  picture(name) { return this.cua('get_window_state', {pid: this.pid, window_id: this.id, include_accessibility_tree: false, screenshot_out_file: this.file(name)}); }
  // The window with its other windows (the question) where they are over it: each one's own picture, put together (needs Python with Pillow; without it the window alone).
  async screen(name) {
    const list = (await this.cua('list_windows', {pid: this.pid})).windows.filter(w => w.is_on_screen && w.bounds.height > 40), main = list.find(w => w.window_id === this.id);
    await this.picture(name);
    for (const w of list) {
      if (w === main) continue;
      const part = this.file('part');
      await this.cua('get_window_state', {pid: this.pid, window_id: w.window_id, include_accessibility_tree: false, screenshot_out_file: part});
      await run('python3', ['-c', `import sys
from PIL import Image
a, b, x, y, w, h = sys.argv[1], sys.argv[2], *map(float, sys.argv[3:])
base, part = Image.open(a).convert('RGBA'), Image.open(b).convert('RGBA').resize((int(w), int(h)))
base.alpha_composite(part, (max(0, int(x)), max(0, int(y))))
base.save(a)`, this.file(name), part, ...[w.bounds.x - main.bounds.x, w.bounds.y - main.bounds.y, w.bounds.width, w.bounds.height].map(String)]).catch(() => {});
      await rm(part, {force: true});
    }
  }
  front() { return this.cua('bring_to_front', {pid: this.pid, window_id: this.id}); }
  point(x, y) { return this.cua('move_cursor', {x, y, scope: 'desktop', delivery_mode: 'foreground'}); }
  async open(where = 'On ' + this.other) { await this.waitFor(where, 90000); await this.press(where); }
  cross(title) { return `Archive “${title}” on ${this.other}`; }
  row(title) { return this.seen(`${title}, on ${this.other}`); }
  // The pointer rests on the row of that page: its "×".
  async hover(title) {
    await this.front();
    for (let attempt = 0; ; attempt++) {  // (the list may be made anew, and the row move, while the pointer is on its way)
      const {frame: f} = await this.waitFor(`${title}, on ${this.other}`);
      await this.point(f.x + 40, f.y + 10); await pause(150); await this.point(f.x + 60, f.y + 12);
      try { return await until(() => this.seen(this.cross(title)), 'the × is there', 3000, 200); } catch (error) { if (attempt >= 3) throw error; await this.point(f.x + 500, f.y); }
    }
  }
  async question() {
    for (const w of (await this.cua('list_windows', {pid: this.pid})).windows ?? []) if (w.window_id !== this.id && w.bounds.height > 60 && await this.seen('Archiving it closes', w.window_id)) return w;
    return null;
  }
  // The row's menu, open: what is in it.
  async menuOf(title) {
    await this.waitFor(`${title}, on ${this.other}`);
    await this.front();
    const shown = await this.cua('run_steps', {pid: this.pid, window_id: this.id, steps: [{tool: 'right_click', args: {name: `${title}, on ${this.other}`}}]});
    if (!shown.ok) throw Error('the menu could not be opened');
    return until(async () => {
      const menu = (await this.cua('list_windows', {pid: this.pid})).windows?.find(w => w.layer === 101);
      if (!menu) return null;
      this.menu = menu.window_id;
      const items = [];
      for (const e of (await this.elements('', this.menu)).slice(1)) { if (e.role !== 'AXMenuItem') break; items.push(e.label ?? e.title); }
      return items.length ? items : null;
    }, 'the menu is open', 10000);
  }
  async choose(item, button) {
    await this.press(item, this.menu, {role: 'AXMenuItem'});
    const question = await until(() => this.question(), 'the question is there', 10000);
    await this.press(button, question.window_id, {role: 'AXButton'});
    await until(async () => !(await this.question()), 'the question went', 10000);
  }
  async scrollList(title, notches) {
    await this.front();
    await this.cua('run_steps', {pid: this.pid, window_id: this.id, steps: [{tool: 'scroll', args: {name: `${title}, on ${this.other}`, direction: 'down', amount: notches, delivery_mode: 'foreground'}}]});
    await pause(1200);
  }
  // A page of its own, in the background, through the debugger; and the Archive in its Library.
  async openTab(url) {
    const [port, path] = (await readFile(join(this.profile, 'DevToolsActivePort'), 'utf8')).trim().split('\n'), cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
    await cdp.send('Target.createTarget', {url, background: true});
    cdp.close();
  }
  async archive() { await this.press('Library'); await this.waitFor('Archived Tabs'); if (!(await this.seen('Filter Archived Tabs'))) await this.press('Archived Tabs'); await this.waitFor('Filter Archived Tabs'); }
  // The "×", and then that button of the question; without one the question is left open and returned.
  async ask(title, button) {
    await this.hover(title);
    await this.press(this.cross(title));
    const question = await until(() => this.question(), 'the question is there', 10000);
    if (!button) return question;
    await this.press(button, question.window_id, {role: 'AXButton'});
    await until(async () => !(await this.question()), 'the question went', 10000);
  }
  // The pages in the Archive that no tab here ever was: what was archived on the other computer is listed there.
  async listedInArchive() {
    const out = [];
    for (const name of await readdir(this.profile)) out.push(...(JSON.parse(await readFile(join(this.profile, name, 'Preferences'), 'utf8').catch(() => '{}'))?.crescent?.imported_archive ?? []));
    return out;
  }
}

// UI Automation, asked line by line.
export class UiaServer {
  constructor() {
    this.child = spawn('powershell', ['-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', fileURLToPath(new URL('./windows-uia-server.ps1', import.meta.url))], {stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true});
    this.waiting = new Map();
    this.next = 0;
    createInterface({input: this.child.stdout}).on('line', line => { let answer; try { answer = JSON.parse(line); } catch { return; } this.waiting.get(answer.id)?.(answer); this.waiting.delete(answer.id); });
    this.child.on('exit', () => { for (const done of this.waiting.values()) done({error: 'the UI Automation helper ended'}); this.waiting.clear(); this.gone = true; });
  }
  ask(request) {
    return new Promise((done, fail) => {
      const id = ++this.next, timer = setTimeout(() => { this.waiting.delete(id); fail(Error('UI Automation did not answer: ' + request.do)); }, 60000);
      this.waiting.set(id, answer => { clearTimeout(timer); if (answer.error) fail(Error(answer.error)); else done(answer.value); });
      this.child.stdin.write(JSON.stringify({id, ...request}) + '\n');
    });
  }
  end() { this.child.stdin.end(); this.child.kill(); }
}

const KEYS = {escape: 27, return: 13};

class WindowsAskingWindow extends MacAskingWindow {
  get uia() { if (!this.server || this.server.gone) this.server = new UiaServer(); return this.server; }
  async windows() { return (await this.uia.ask({do: 'windows', pid: this.pid})).map(w => ({window_id: w.id, title: w.title, bounds: {x: w.x, y: w.y, width: w.width, height: w.height}})); }
  async cua(tool, args) {
    if (tool === 'press_key') return this.uia.ask({do: 'key', window: args.window_id, vk: KEYS[args.key]});
    throw Error('not on Windows: ' + tool);
  }
  async start(...addresses) {
    await rm(join(this.profile, 'DevToolsActivePort'), {force: true});
    this.child = spawn(this.binary, oneFeatureList([`--user-data-dir=${this.profile}`, '--headless=new', '--disable-gpu', '--window-size=1000,760', '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
      '--disable-background-networking', '--crescent-safe-browsing-proxy=off', '--disable-features=SystemNotifications', ...WINDOWS_OFFLINE, ...this.args, 'about:blank']), {stdio: 'ignore'});
    this.pid = this.child.pid;
    this.id = (await until(async () => (await this.windows()).find(w => w.bounds.height > 300 && / - Crescent/.test(w.title)), 'it has a window', 60000)).window_id;
    // (a web link on the command line would open in a Quick Window there, Settings > Links: it is opened as a tab of the window)
    for (const address of addresses) if (address !== 'about:blank') await this.navigate(address);
  }
  async navigate(url) {
    const cdp = await until(async () => { const [port, path] = (await readFile(join(this.profile, 'DevToolsActivePort'), 'utf8').catch(() => '')).trim().split('\n'); return path && connectCDP(`ws://127.0.0.1:${port}${path}`).catch(() => null); }, 'the debugger answers');
    await cdp.send('Target.createTarget', {url});
    cdp.close();
  }
  async stop() {
    if (!this.pid) return;
    const child = this.child;
    this.pid = 0;
    await quitByDebugger(child, this.profile, 30000);
    if ((await leftOver(this.profile, 10000)).length) await killTree(child, this.profile);
    this.server?.end();
    this.server = null;
  }
  async elements(query, id = this.id) { return this.uia.ask({do: 'elements', window: id, query}).catch(error => { this.unread = error.message; return []; }); }  // (a window that has just gone)
  async waitFor(text, ms = 30000) {
    try { return await super.waitFor(text, ms); } catch (error) {
      // (what the window has instead, for the log)
      console.log('     window:', JSON.stringify({windows: (await this.windows()).map(w => w.title), unread: this.unread, named: (await this.elements('')).map(e => e.label).filter(label => /Study Mac|computers|tabs, |Archiv/.test(label ?? '')).slice(0, 20)}));
      throw error;
    }
  }
  async press(name, id = this.id, more = {}) {
    const role = more.role?.replace(/^AX/, '');
    if (id !== this.id && role !== 'MenuItem') await pause(800);  // (a question just shown takes no press for half a second, so that none is made unawares: views' input protection)
    await until(() => this.uia.ask({do: 'invoke', window: id, name, role}).then(() => true, error => { this.refused = error.message; return false; }), `“${name}” can be pressed`, 3000).catch(error => { throw Error(`${error.message}: ${this.refused}`); });
  }
  picture() {}  // No pictures: Windows draws nothing of a headless browser's hidden window (PrintWindow gives black).
  screen() {}
  front() {}   // (nothing is brought to the front)
  point() {}   // (nor is the pointer moved)
  async hover(title) {
    const row = `${title}, on ${this.other}`;
    for (let attempt = 0; ; attempt++) {
      await this.waitFor(row);
      await this.uia.ask({do: 'focus', window: this.id, name: row}).catch(() => {});
      try { return await until(() => this.seen(this.cross(title)), 'the × is there', 3000, 200); } catch (error) { if (attempt >= 3) throw error; await this.uia.ask({do: 'focus', window: this.id, name: 'Library'}).catch(() => {}); }
    }
  }
  // (the question is a window of its own, which has no size while hidden, and the browser's tree holds its content too: its own window first, as a key has to go there)
  async question() {
    const all = await this.windows();
    let found = null;
    for (const w of [...all.filter(w => w.window_id !== this.id), ...all.filter(w => w.window_id === this.id)]) if (await this.seen('Archiving it closes', w.window_id)) { found = w; break; }
    return found;
  }
  async menuOf(title) {
    const row = `${title}, on ${this.other}`;
    await this.waitFor(row);
    // (the click is a message with a place in the window: a row past the end of what the list shows is scrolled to first, as the keyboard going to it does)
    await this.uia.ask({do: 'focus', window: this.id, name: row}).catch(() => {});
    await pause(300);
    await this.uia.ask({do: 'rightclick', window: this.id, name: row});
    return until(async () => {
      for (const w of await this.windows()) {
        if (w.window_id === this.id) continue;
        const items = (await this.elements('', w.window_id)).filter(e => e.role === 'MenuItem').map(e => e.label);
        if (items.length) {
          this.menu = w.window_id;
          this.items = items;
          return items;
        }
      }
      return null;
    }, 'the menu is open', 10000);
  }
  async choose(item, button) {
    try { await super.choose(item, button); } catch (error) {
      // (a menu left open would take the next right click for itself)
      if ((await this.windows()).some(w => w.window_id === this.menu)) for (const window of [this.menu, this.id]) await this.uia.ask({do: 'key', window, vk: KEYS.escape}).catch(() => {});
      throw Error(`${error.message} (the menu had: ${this.items?.join(', ')})`);
    }
  }
  // (A wheel message posted to a hidden window scrolls nothing: the list is scrolled by the keyboard going to its last row, and the keyboard is then taken off it, so that nothing holds the list there.)
  async scrollList() {
    const last = (await this.elements(`, on ${this.other}`)).filter(e => e.frame).sort((a, b) => b.frame.y - a.frame.y)[0];
    await this.uia.ask({do: 'focus', window: this.id, name: last.label});
    await pause(600);
    await this.uia.ask({do: 'focus', window: this.id, name: 'Library'});
    await pause(1200);
  }
}

export const AskingWindow = process.platform === 'win32' ? WindowsAskingWindow : MacAskingWindow;
