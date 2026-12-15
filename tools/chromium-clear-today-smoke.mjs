// Live regression check: closing a page that asks "Leave site?" must not take the window with it. Clear Today
// (and Archive Tab on a Space's only page) first opens a New Tab to keep the window or the Space; the prompt then
// puts the closing page in front, and the cleanup of left-behind New Tabs must not take that New Tab.
// Synthetic pages and throwaway Profiles only. The commands are bound to spare keys in the test Profile and the
// keys are sent to the test browser through its loopback debugger, so no system input is used. Headless; macOS
// only (the keys carry macOS key codes).
//   node tools/chromium-clear-today-smoke.mjs [browser binary] [report]
import assert from 'node:assert/strict';
import {createServer} from 'node:http';
import {mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {findTestBrowser, launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const browser = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] || 'build/chromium-clear-today-result.json';
const pause = ms => new Promise(r => setTimeout(r, ms));
const server = createServer((request, response) => {
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
  response.end(`<!doctype html><title>${request.url.slice(1)}</title><p>Synthetic Clear Today fixture.</p>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const {port} = server.address();

// Command ids (crescent/sidebar_commands.h, chrome_command_ids.h), each on Ctrl+Shift and a function key:
// the key's name, its Windows key code (what the Profile saves) and its macOS key code.
const commands = {clearToday: [2191, 'F9', 120, 101], pin: [35013, 'F8', 119, 100],
  archiveTab: [34015, 'F7', 118, 98], secondSpace: [2161, 'F6', 117, 97]};
const bindings = Object.fromEntries(Object.values(commands).map(([id, , key]) =>
  [String(id), {key, modifiers: 2 | 4, priority: 'browser'}]));
const spaces = ['One', 'Two'].map((name, i) => ({id: `00000000-0000-4000-8000-00000000000${i + 1}`, name}));

async function withBrowser(twoSpaces, run) {
  const directory = await mkdtemp(resolve(tmpdir(), 'crescent-clear-today-'));
  await mkdir(resolve(directory, 'Default'));
  await writeFile(resolve(directory, 'Local State'),
    JSON.stringify({crescent: {shortcut_overrides: {version: 2, bindings}}}));
  await writeFile(resolve(directory, 'Default/Preferences'), JSON.stringify({
    download: {default_directory: resolve(directory, 'downloads'), prompt_for_download: false},
    ...(twoSpaces ? {crescent: {workspace_registry: {version: 1, spaces}}} : {}),
  }));
  // Without the code-sign clone: its cleanup helper outlives the browser and makes the Profile folder again.
  const running = launchTestBrowser(browser, directory, null, 'Default',
    ['--headless=new', '--force-renderer-accessibility', '--disable-features=MacAppCodeSignClone', ONLY_LOCAL_HOSTS]);
  let socket;
  try {
    let endpoint;
    for (let i = 0; i < 300 && !endpoint; i++, await pause(100)) {
      const lines = await readFile(resolve(directory, 'DevToolsActivePort'), 'utf8').catch(() => '');
      const [debugPort, path] = lines.trim().split('\n');
      if (path) endpoint = `ws://127.0.0.1:${debugPort}${path}`;
    }
    assert.ok(endpoint, 'The test browser did not open its debugger: ' + running.output().slice(-2000));
    socket = new WebSocket(endpoint);
    await new Promise((ok, bad) => {socket.onopen = ok; socket.onerror = bad;});
    await run(driver(socket));
  } finally {
    socket?.close();
    await running.stop();
    await rm(directory, {recursive: true, force: true, maxRetries: 5});
  }
}

function driver(socket) {
  let next = 0;
  const pending = new Map(), dialogs = [], sessions = new Map();
  socket.onmessage = event => {
    const message = JSON.parse(event.data);
    if (message.method === 'Page.javascriptDialogOpening' && message.params.type === 'beforeunload')
      dialogs.push(message.sessionId);
    const request = pending.get(message.id);
    if (!request) return;
    pending.delete(message.id);
    clearTimeout(request.timer);
    message.error ? request.bad(new Error(JSON.stringify(message.error))) : request.ok(message.result);
  };
  const send = (method, params = {}, sessionId) => new Promise((ok, bad) => {
    const id = ++next;
    const timer = setTimeout(() => {pending.delete(id); bad(new Error(method + ' timed out'));}, 15000);
    pending.set(id, {ok, bad, timer});
    socket.send(JSON.stringify({id, method, params, sessionId}));
  });
  const targets = async () => (await send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
  const name = url => url === 'chrome://crescent-start/?blank' ? 'empty' : url.startsWith('chrome://newtab') ? 'new' : url === 'about:blank' ? 'blank' : new URL(url).pathname.slice(1);
  const names = async () => (await targets()).map(t => name(t.url)).sort();
  async function session(targetId) {
    if (!sessions.has(targetId))
      sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
    return sessions.get(targetId);
  }
  // The window's pages are exactly these, and still are a second later (the cleanup runs as a posted task).
  async function expect(expected, when) {
    const wanted = JSON.stringify([...expected].sort());
    for (let i = 0; i < 50 && JSON.stringify(await names()) !== wanted; i++) await pause(100);
    await pause(1000);
    assert.equal(JSON.stringify(await names()), wanted, when);
  }
  async function loaded(targetId, page) {
    for (let i = 0; i < 100; i++, await pause(100)) {
      const result = await send('Runtime.evaluate', {returnByValue: true,
        expression: 'document.readyState + document.title'}, await session(targetId));
      if (result.result.value === 'complete' + page) return targetId;
    }
    throw new Error(page + ' did not load');
  }
  // `site` puts a page in a renderer of its own, so two pages can be asking at once.
  const url = (page, site = '127.0.0.1') => `http://${site}:${port}/${page}`;
  return {
    expect,
    // The browser's first tab, taken to a test page.
    async first(page) {
      let tab;
      for (let i = 0; i < 100 && !tab; i++, await pause(100)) tab = (await targets()).find(t => t.url === 'about:blank');
      await send('Page.navigate', {url: url(page)}, await session(tab.targetId));
      return loaded(tab.targetId, page);
    },
    async open(page, site) {
      return loaded((await send('Target.createTarget', {url: url(page, site)})).targetId, page);
    },
    // A leave prompt only shows for a page the person has used.
    async protect(targetId) {
      const id = await session(targetId);
      await send('Page.enable', {}, id);
      await send('Runtime.evaluate', {userGesture: true,
        expression: "window.onbeforeunload = e => {e.preventDefault(); e.returnValue = '';}"}, id);
    },
    // Not awaited: the page that gets the key may be closed, or stopped by its own prompt, before it answers.
    async press(command, targetId) {
      const id = await session(targetId);
      const [, key, windowsVirtualKeyCode, nativeVirtualKeyCode] = commands[command];
      for (const type of ['rawKeyDown', 'keyUp'])
        send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode, nativeVirtualKeyCode,
          key, code: key}, id).catch(() => {});
      await pause(500);
    },
    async asked(targetId) {
      const id = await session(targetId);
      for (let i = 0; i < 100 && !dialogs.includes(id); i++) await pause(100);
      assert.ok(dialogs.includes(id), 'No leave prompt appeared');
    },
    async answer(targetId, leave) {
      const id = await session(targetId);
      dialogs.splice(dialogs.indexOf(id), 1);
      await send('Page.handleJavaScriptDialog', {accept: leave}, id);
      await pause(500);
    },
    async inFront() {
      const shown = [];
      for (const target of await targets()) {
        const result = await send('Runtime.evaluate', {returnByValue: true, expression: 'document.visibilityState'},
          await session(target.targetId));
        if (result.result.value === 'visible') shown.push(name(target.url));
      }
      return shown;
    },
  };
}

// No pins: Clear Today over one plain and one protected page.
async function protectedToday(tab, leave) {
  await tab.first('plain');
  const page = await tab.open('protected');
  await tab.protect(page);
  await tab.press('clearToday', page);
  await tab.asked(page);
  await tab.expect(['empty', 'protected'], 'while the prompt is up the replacement New Tab stays');
  await tab.answer(page, leave);
  await tab.expect([leave ? 'empty' : 'protected'], leave ? 'Leave keeps the window, on the New Tab'
    : 'Cancel keeps the page, and the New Tab it left behind closes');
  assert.deepEqual(await tab.inFront(), [leave ? 'empty' : 'protected']);
}

// No pins: two protected pages, answered in the order they ask (the later tab closes first).
async function twoPrompts(tab, answers) {
  const one = await tab.first('one');
  const two = await tab.open('two', 'localhost');
  await tab.protect(one);
  await tab.protect(two);
  await tab.press('clearToday', two);
  for (const [page, leave] of [[two, answers[0]], [one, answers[1]]]) {
    await tab.asked(page);
    await tab.answer(page, leave);
  }
  const kept = ['two', 'one'].filter((_, i) => !answers[i]);
  await tab.expect(kept.length ? kept : ['empty'], 'only the pages kept by Cancel remain, or one New Tab');
}

async function pinned(tab, leave) {
  const pin = await tab.first('pin');
  await tab.press('pin', pin);
  const page = await tab.open('protected');
  await tab.protect(page);
  await tab.press('clearToday', page);
  await tab.asked(page);
  await tab.expect(['pin', 'protected'], 'a pin keeps the window, so no New Tab is opened');
  await tab.answer(page, leave);
  await tab.expect(leave ? ['pin'] : ['pin', 'protected'], leave ? 'Leave keeps the pin' : 'Cancel keeps the page');
}

// Archive Tab on the second Space's only page: its New Tab keeps the window in that Space.
async function secondSpace(tab, leave) {
  const home = await tab.first('home');
  await tab.press('secondSpace', home);
  await tab.expect(['home', 'new'], 'the empty second Space shows a New Tab');
  const page = await tab.open('protected');
  await tab.expect(['home', 'protected'], 'the left-behind New Tab closes');
  await tab.protect(page);
  await tab.press('archiveTab', page);
  await tab.asked(page);
  await tab.expect(['home', 'empty', 'protected'], 'while the prompt is up the Space keeps its New Tab');
  await tab.answer(page, leave);
  await tab.expect(['home', leave ? 'empty' : 'protected'], leave ? 'Leave stays in the Space, on the New Tab'
    : 'Cancel keeps the page, and the New Tab it left behind closes');
  assert.deepEqual(await tab.inFront(), [leave ? 'empty' : 'protected']);
}

const cases = [
  ['Clear Today, prompt, Leave; the New Tab then closes once another tab is opened', false, async tab => {
    await protectedToday(tab, true);
    await tab.open('later');
    await tab.expect(['later'], 'a left-behind New Tab still closes');
  }],
  ['Clear Today, prompt, Cancel', false, tab => protectedToday(tab, false)],
  ['Clear Today, no prompt', false, async tab => {
    await tab.first('plain');
    const page = await tab.open('other');
    await tab.press('clearToday', page);
    await tab.expect(['empty'], 'one New Tab replaces the pages');
  }],
  ['Clear Today, two prompts, Leave and Leave', false, tab => twoPrompts(tab, [true, true])],
  ['Clear Today, two prompts, Leave then Cancel', false, tab => twoPrompts(tab, [true, false])],
  ['Clear Today, two prompts, Cancel then Leave', false, tab => twoPrompts(tab, [false, true])],
  ['Clear Today, two prompts, Cancel and Cancel', false, tab => twoPrompts(tab, [false, false])],
  ['Clear Today with a pin, Leave', false, tab => pinned(tab, true)],
  ['Clear Today with a pin, Cancel', false, tab => pinned(tab, false)],
  ["Archive Tab on a Space's only page, Leave", true, tab => secondSpace(tab, true)],
  ["Archive Tab on a Space's only page, Cancel", true, tab => secondSpace(tab, false)],
];
const results = [];
try {
  for (const [check, twoSpaces, run] of cases) {
    try {
      await withBrowser(twoSpaces, run);
      results.push({check, pass: true});
    } catch (error) {
      results.push({check, pass: false, error: String(error.message || error)});
    }
    console.log(JSON.stringify(results.at(-1)));
  }
} finally {
  server.close();
}
const pass = results.length === cases.length && results.every(r => r.pass);
await mkdir(dirname(resolve(reportPath)), {recursive: true});
await writeFile(reportPath, JSON.stringify({pass, checks: results}, null, 2) + '\n');
console.log(pass ? 'CLEAR_TODAY_PROMPT_PASS' : 'CLEAR_TODAY_PROMPT_FAIL');
process.exitCode = pass ? 0 : 1;
