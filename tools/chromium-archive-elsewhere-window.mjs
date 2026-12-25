// Copyright 2026 Crescent Authors. MIT License.
// macOS only. A test browser in a window of its own whose section "On your other computers" is driven as a person drives it: the pointer on a row, its "×", the question, Undo (chromium-archive-elsewhere-qa.mjs,
// chromium-archive-elsewhere-hub-qa.mjs). The views are native, so it goes through cua-driver (accessibility for reading and pressing, the real pointer for resting on a row). It moves the pointer: one at a time.
import {execFile} from 'node:child_process';
import {readFile, readdir, rm} from 'node:fs/promises';
import {dirname, join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';

const run = promisify(execFile);
async function until(check, why, ms = 60000, step = 300) {
  const deadline = Date.now() + ms;
  for (;;) { const value = await check(); if (value) return value; if (Date.now() > deadline) throw Error('Timed out: ' + why); await pause(step); }
}

// `other`: what the computer that has the tabs is called.
export class AskingWindow {
  constructor({binary, profile, other, args, cua, pictures, scheme = 'light'}) { Object.assign(this, {binary, profile, other, args, cuaPath: cua ?? join(process.env.HOME, '.local/bin/cua-driver'), pictures, scheme}); }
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
