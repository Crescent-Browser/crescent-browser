// Copyright 2026 Crescent Authors. MIT License.
// Windows only. What the live checks of moves between two Profiles of one headless browser share (windows-row-move-qa.mjs, windows-space-move-qa.mjs): synthetic loopback pages, the browser started, quit and
// killed, its windows read and pressed through UI Automation (windows-uia-server.ps1: nothing moves the pointer, presses a real key or takes the focus) and its pages through the debugger.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createWriteStream, existsSync} from 'node:fs';
import {readFile, rm} from 'node:fs/promises';
import {createServer} from 'node:http';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {UiaServer} from './chromium-archive-elsewhere-window.mjs';
import {oneFeatureList, WINDOWS_OFFLINE} from './windows-archive-elsewhere-hub.mjs';
import {killTree, leftOver} from './windows-qa-processes.mjs';

const started = Date.now();
export const say = text => console.log(`[${((Date.now() - started) / 1000).toFixed(0).padStart(4)} s] ${text}`);

export async function until(look, why, ms = 30000, step = 200) {
  const deadline = Date.now() + ms;
  for (;;) {
    const value = await look();
    if (value) return value;
    if (Date.now() > deadline) throw Error('Timed out: ' + (typeof why === 'function' ? await why() : why));
    await pause(step);
  }
}

// Pages on 127.0.0.1, each called after its address, with a text area to type into.
export async function pageServer() {
  const server = createServer((request, response) => {
    const name = decodeURIComponent(request.url.slice(1));
    response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
    response.end(`<!doctype html><title>${name}</title><p>Synthetic page.</p><textarea id="t" rows="4" cols="40"></textarea>`);
  });
  await new Promise((ok, fail) => server.once('error', fail).listen(0, '127.0.0.1', ok));
  const origin = `http://127.0.0.1:${server.address().port}/`;
  return {origin, nameOf: url => url.startsWith(origin) ? url.slice(origin.length) : null, close: () => { server.close(); server.closeAllConnections(); }};
}

// A row of a sidebar is called after its page, with what else is said of it after a comma or a dash ("pin-one - Pinned"); a pin in a folder is "Open pin: soup". (A tab that came back after a start and is not loaded,
// or a page still loading, may be called by its address.)
export function isPageRow(element, name, origin) {
  const label = element.label ?? '';
  if (element.role !== 'TabItem') return false;
  const address = origin.slice('http://'.length) + name;
  return [name, address, 'Open pin: ' + name, 'Open pin: ' + address].some(start => label === start || label.startsWith(start + ',') || label.startsWith(start + ' - ') || label.startsWith(start + ' ('));
}

export const uia = {server: null, ask(request) { if (!this.server || this.server.gone) this.server = new UiaServer(); return this.server.ask(request); }, end() { this.server?.end(); this.server = null; }};

export const QUIT_MS = 150000;

// One browser on a data folder of the run. A check makes its own of it, with `dir`, `data`, `config`, `log`, `flags` and `name` (for what is said of it) set, and `windowIds` as it finds its windows.
export class TestBrowser {
  flag(what) { return join(this.flags, what); }

  // Starts the browser `binary` and takes its debugger. `qa`: what --crescent-row-move-qa says, as {step: true, slow: ms, ...}; a step's and `time`'s value is the file of that name in the flags folder.
  // `more`: switches after the ones every check starts with (the last --host-resolver-rules wins; the lists of --disable-features are made one).
  async launch(binary, qa = {}, more = []) {
    await rm(join(this.data, 'DevToolsActivePort'), {force: true});
    const parts = Object.entries(qa).map(([what, value]) => value === true ? `${what}:${this.flag(what)}` : `${what}:${value}`);
    for (const what of Object.keys(qa)) await rm(this.flag(what), {force: true});
    this.child = spawn(binary, oneFeatureList(['--user-data-dir=' + this.data, '--use-mock-keychain', '--headless=new', '--disable-gpu', '--window-size=1200,900', '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
      '--crescent-safe-browsing-proxy=off', '--disable-features=SystemNotifications', ...WINDOWS_OFFLINE, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--enable-logging=stderr',
      '--crescent-config-dir=' + this.config, '--crescent-import-source-root=' + join(this.dir, 'no other browsers'), ...(parts.length ? ['--crescent-row-move-qa=' + parts.join(',')] : []), ...more]),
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
  }
  slow(what, began, ms) { if (Date.now() - began > ms) say(`     (the ${what} of ${this.name} took ${Math.round((Date.now() - began) / 1000)} s)`); }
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

  // ---- what is there ----
  async windows() { return uia.ask({do: 'windows', pid: this.child.pid}); }
  async elements(window) { return uia.ask({do: 'elements', window, query: ''}).catch(() => []); }  // (a window that has just gone)
  async pages() { return (await this.cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page'); }

  // ---- what a person does ----
  async session(target) {
    if (!this.sessions.has(target.targetId)) this.sessions.set(target.targetId, (await this.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId);
    return this.sessions.get(target.targetId);
  }
  async evaluate(target, expression) {
    const answer = await this.cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true}, await this.session(target));
    return answer.result?.value;
  }
  // Keys, as the debugger presses them, into the text area of a loaded page.
  async keys(target, text) {
    const session = await this.session(target);
    await this.evaluate(target, "document.getElementById('t').focus()");
    for (const char of text) {
      const code = char === ' ' ? 32 : char.toUpperCase().charCodeAt(0);
      await this.cdp.send('Input.dispatchKeyEvent', {type: 'rawKeyDown', windowsVirtualKeyCode: code, key: char}, session);
      await this.cdp.send('Input.dispatchKeyEvent', {type: 'char', text: char, key: char}, session);
      await this.cdp.send('Input.dispatchKeyEvent', {type: 'keyUp', windowsVirtualKeyCode: code, key: char}, session);
    }
    await until(async () => (await this.textOf(target)).endsWith(text), 'the text was not typed');
  }
  async textOf(target) { return this.evaluate(target, "document.getElementById('t')?.value ?? ''"); }
  async invoke(name, role, windows, ms = 8000) {
    let refused = '';
    return until(async () => {
      for (const window of windows ?? (await this.windows()).map(w => w.id))
        if (await uia.ask({do: 'invoke', window, name, role}).then(() => true, error => { refused = error.message; return false; })) return window;
      return null;
    }, () => `“${name}” could not be pressed: ${refused}`, ms);
  }
  // The items of the menus that are open: what the windows that are not a Profile's show.
  async menuItems() {
    const own = Object.values(this.windowIds), out = [];
    for (const w of await this.windows()) if (!own.includes(w.id)) out.push(...(await this.elements(w.id)).filter(e => /^(MenuItem|CheckBox|RadioButton)$/.test(e.role)).map(e => ({window: w.id, label: e.label, role: e.role})));
    return out;
  }
  async item(test, what) {
    return until(async () => (await this.menuItems()).find(i => test(i.label)), async () => `the menu has no ${what}: ${(await this.menuItems()).map(i => i.label).join(', ')}`, 8000);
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

  // ---- a move under way ----
  async held(step) { await until(() => existsSync(this.flag(step)), `the move never stood at “${step}”`, 30000, 50); }
  async stepped(step, count = 1) {
    await until(async () => (await readFile(this.flag('time'), 'utf8').catch(() => '')).split('\n').filter(l => l.startsWith(step + ' ')).length >= count, `the move never came to “${step}”`, 30000, 50);
  }
}
