// Live regression check: closing a pinned split view never closes one of its pages alone, whatever
// interrupts the close (crescent/split_close.cc and its hooks in the unload controller): quitting while the
// pages run their unload handlers, a quit or a window close that is cancelled after a page that would ask was left, and an
// answer to "Leave site?" that arrives after the page shows another document.
// What Reopen Closed Tab makes of it: a page kept by "Leave site?" is recorded when it does close; a tab reopened
// into a saved tab group cuts no split view; after a quit no second copy of the restored window opens, whatever has
// become of its pages since (a window the person closed still comes back); and after a crash the crashed window
// comes before an imported page.
// What is listed: nothing that is open, whether a split view was closed from Tab Search while pinned or its close
// was called off, and each page when it does close.
// And what a closed split view of two to four pages leaves behind: an extension with the "sessions" permission
// reads its pages from the recently closed list (which used to crash the browser) and restores one page or the
// whole split view; a private window leaves nothing.
// Synthetic pages on local test hosts and throwaway Profiles only. Commands are bound to spare keys in the test
// Profile and the keys are sent to the test browser through its loopback debugger, so no system input is used;
// a test extension builds the split view and reads the tabs. A split view of three or four pages, which no
// extension or key can make, is made by adding pages to a two-page one in the stopped test Profile's saved
// session. Headless; macOS only (the keys carry macOS key codes).
//   node tools/chromium-split-close-smoke.mjs [browser binary] [report] [case name filter]
import assert from 'node:assert/strict';
import {createServer} from 'node:http';
import {mkdir, mkdtemp, readdir, readFile, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {findTestBrowser, launchTestBrowser, onlyLocalHosts, removeAfterExit} from './chromium-test-process.mjs';

const browser = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] || 'build/chromium-split-close-result.json';
const filter = process.argv[4] || '';
const pause = ms => new Promise(r => setTimeout(r, ms));

// Pages report what their handlers do to /seen; the case reads it from `seen`.
const seen = [];
const server = createServer((request, response) => {
  const url = new URL(request.url, 'http://local');
  const page = url.pathname.slice(1);
  if (page === 'seen') {
    seen.push(url.search.slice(1));
    response.writeHead(204).end();
    return;
  }
  // "late" answers after a delay, so a navigation to it is under way for that long.
  setTimeout(() => {
    response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
    response.end(`<!doctype html><title>${page}</title><p>Synthetic split close fixture.</p>`);
    if (page === 'late') seen.push('answered=late');
  }, page === 'late' ? 400 : 0);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const {port} = server.address();
// A site of its own (so a renderer of its own) for each page.
const address = (page, site = page) => `http://${site}.test:${port}/${page}`;

// Close Tab, Pin Tab and Reopen Closed Tab (chrome_command_ids.h), Clear Today and Next Space
// (crescent/sidebar_commands.h), each on Ctrl+Shift and a function key: id, the key's name, its Windows key code
// (what the Profile saves) and its macOS key code.
const commands = {closeTab: [34015, 'F7', 118, 98], pin: [35013, 'F8', 119, 100],
  reopen: [34028, 'F9', 120, 101], clearToday: [2191, 'F10', 121, 109], nextSpace: [2153, 'F6', 117, 97]};
const bindings = Object.fromEntries(Object.values(commands).map(([id, , key]) =>
  [String(id), {key, modifiers: 2 | 4, priority: 'browser'}]));

// Two Spaces for a case that needs the Archive: a Profile with a Space registry has one.
const spaces = [{id: '6d6f6e6f-0000-4000-8000-000000000001', name: 'Home'},
  {id: '6d6f6e6f-0000-4000-8000-000000000002', name: 'Work'}];

// `crescent`: Crescent preferences the Profile starts with.
async function profileFolder(crescent) {
  const directory = await mkdtemp(resolve(tmpdir(), 'crescent-split-close-'));
  const extension = resolve(directory, 'tab-reader');
  await mkdir(extension);
  await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({manifest_version: 3,
    name: 'Synthetic tab reader', version: '1', permissions: ['tabs', 'sessions'],
    background: {service_worker: 'worker.js'}}));
  // The listener starts the worker again, with the next new tab, after a change to what the extension may see.
  await writeFile(resolve(extension, 'worker.js'),
    'chrome.tabs.onCreated.addListener(() => {});\nsetInterval(() => chrome.runtime.getPlatformInfo(), 10000);\n');
  const profile = resolve(directory, 'profile');
  await mkdir(resolve(profile, 'Default'), {recursive: true});
  await writeFile(resolve(profile, 'Local State'),
    JSON.stringify({crescent: {shortcut_overrides: {version: 2, bindings}}}));
  await writeFile(resolve(profile, 'Default/Preferences'), JSON.stringify({
    extensions: {ui: {developer_mode: true}},
    session: {restore_on_startup: 1},
    download: {default_directory: resolve(directory, 'downloads'), prompt_for_download: false},
    savefile: {default_directory: resolve(directory, 'downloads')},
    ...(crescent ? {crescent} : {}),
  }));
  return {directory, profile, extension};
}

// One running test browser on the folder's Profile; `addresses` as in launchTestBrowser.
async function start({profile, extension}, addresses) {
  const running = launchTestBrowser(browser, profile, extension, 'Default', ['--headless=new',
    '--force-renderer-accessibility',
    onlyLocalHosts(['MAP *.test 127.0.0.1']),
    // One config folder for all starts of a Profile: the first one moves the keys below from Local State into its keybindings.toml.
    `--crescent-config-dir=${resolve(profile, '../config')}`,
    // The saved session in clear text, so that a case can add pages to a split view.
    '--disable-features=MacAppCodeSignClone,DisableLoadExtensionCommandLineSwitch,EncryptSessionStorage'], addresses);
  try {
    // The file a run before this one left behind names a debugger that is gone.
    let socket;
    for (let i = 0; i < 300 && !socket; i++, await pause(100)) {
      const lines = await readFile(resolve(profile, 'DevToolsActivePort'), 'utf8').catch(() => '');
      const [debugPort, path] = lines.trim().split('\n');
      if (!path) continue;
      const candidate = new WebSocket(`ws://127.0.0.1:${debugPort}${path}`);
      if (await new Promise(ok => {candidate.onopen = () => ok(true); candidate.onerror = () => ok(false);}))
        socket = candidate;
    }
    assert.ok(socket, 'The test browser did not open its debugger: ' + running.output().slice(-2000));
    return {running, ...driver(socket, running), socket};
  } catch (error) {
    await running.stop();
    throw error;
  }
}

function driver(socket, running) {
  let next = 0;
  const pending = new Map(), sessions = new Map(), dialogs = [];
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
  const targets = async type => (await send('Target.getTargets', {filter: [{}]})).targetInfos.filter(t => t.type === type);
  const session = async targetId => {
    if (!sessions.has(targetId))
      sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
    return sessions.get(targetId);
  };
  const fatalLine = () =>
    running.output().split('\n').find(line => /FATAL|NOTREACHED/.test(line)) || 'no fatal line';
  const pathOf = url => {
    try { return new URL(url).pathname.slice(1); } catch { return ''; }
  };
  async function target(page) {
    for (let i = 0; i < 100; i++, await pause(100)) {
      const found = (await targets('page')).find(t => t.url.startsWith('http') && pathOf(t.url) === page);
      if (found) return found.targetId;
    }
    throw new Error('No page ' + page);
  }
  const evaluate = async (page, expression, userGesture = false) => {
    const result = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture},
      await session(await target(page)));
    assert.ok(!result.exceptionDetails, JSON.stringify(result.exceptionDetails));
    return result.result.value;
  };
  // The extension's worker is a debugger target before it has the extension APIs (evaluating then fails with
  // "chrome is not defined"), so it is waited for until it has them.
  async function worker(expression) {
    let ready, last;
    for (let i = 0; i < 100 && !ready; i++, await pause(100)) {
      const found = (await targets('service_worker')).find(t => t.url.endsWith('/worker.js'));
      if (!found) continue;
      try {
        const id = await session(found.targetId);
        const answer = await send('Runtime.evaluate', {returnByValue: true, expression:
          'typeof chrome === "object" && !!(chrome.tabs && chrome.windows && chrome.sessions)'}, id);
        if (answer.result.value === true) ready = id;
      } catch (error) {
        // A worker that stopped meanwhile: the next one is looked for.
        last = error.message;
        sessions.delete(found.targetId);
      }
    }
    assert.ok(ready, 'The tab reader extension did not start' + (last ? ': ' + last : ''));
    const result = await send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, ready);
    assert.ok(!result.exceptionDetails, JSON.stringify(result.exceptionDetails));
    return result.result.value;
  }
  // The Profile's tabs: page name, pinned, split view, unloaded and in front.
  const tabs = () => worker(`chrome.tabs.query({}).then(ts => ts.map(t => {
    const url = t.url || t.pendingUrl || '';
    return {id: t.id, window: t.windowId, page: url.startsWith('http') ? new URL(url).pathname.slice(1) : url,
      pinned: t.pinned, split: t.splitViewId, group: t.groupId, discarded: t.discarded, active: t.active};
  }))`);
  async function until(check, what, ms = 8000) {
    const deadline = Date.now() + ms;
    let last;
    for (;;) {
      try {
        last = await check();
        if (last) return last;
      } catch (error) { last = error.message; }
      if (Date.now() >= deadline) throw new Error(what + ' (last: ' + JSON.stringify(last) + ')');
      await pause(100);
    }
  }
  return {
    send, tabs, until, evaluate, target,
    async open(page, site) {
      await send('Target.createTarget', {url: address(page, site)});
      await until(() => evaluate(page, `document.readyState === 'complete'`), page + ' did not load');
    },
    // The browser's first tab, taken to a test page.
    async first(page, site) {
      const blank = await until(async () => (await targets('page')).find(t => t.url === 'about:blank'), 'No first tab');
      await send('Page.navigate', {url: address(page, site)}, await session(blank.targetId));
      await until(() => evaluate(page, `document.readyState === 'complete'`), page + ' did not load');
    },
    // Puts two open pages in a split view and shows it.
    async split(one, two) {
      await worker(`(async () => { const ts = await chrome.tabs.query({});
        const at = page => ts.find(t => new URL(t.url).pathname === '/' + page);
        await chrome.tabs.createSplit([at('${one}').id, at('${two}').id]);
        await chrome.tabs.update(at('${one}').id, {active: true}); })()`);
    },
    // Puts two open pages in a split view, shows it and pins it.
    async pinnedSplit(one, two) {
      await this.split(one, two);
      await this.press('pin', one);
      await until(async () => {
        const split = (await tabs()).filter(t => t.page === one || t.page === two);
        return split.length === 2 && split.every(t => t.pinned && t.split !== -1 && t.split === split[0].split);
      }, 'The split view was not pinned');
    },
    // Not awaited: the page that gets the key may be closed, or stopped by its own prompt, before it answers.
    async press(command, page) {
      const id = await session(await target(page));
      const [, key, windowsVirtualKeyCode, nativeVirtualKeyCode] = commands[command];
      for (const type of ['rawKeyDown', 'keyUp'])
        send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode, nativeVirtualKeyCode,
          key, code: key}, id).catch(() => {});
    },
    // A leave prompt only shows for a page the person has used.
    async protect(page) {
      await send('Page.enable', {}, await session(await target(page)));
      await evaluate(page, `window.onbeforeunload = e => {e.preventDefault(); e.returnValue = '';}; true`, true);
    },
    async prompted(page) {
      const id = await session(await target(page));
      return dialogs.includes(id);
    },
    async asked(page, what) {
      await until(() => this.prompted(page), what || `No leave prompt appeared on ${page}`).catch(async error => {
        throw new Error(error.message + ' ' + JSON.stringify(await tabs()));
      });
    },
    async answer(page, leave) {
      const id = await session(await target(page));
      dialogs.splice(dialogs.indexOf(id), 1);
      await send('Page.handleJavaScriptDialog', {accept: leave}, id);
      await pause(300);
    },
    worker,
    // Selects the pages in their window, the first one in front.
    async select(pages) {
      await worker(`(async () => { const ts = await chrome.tabs.query({});
        const at = ${JSON.stringify(pages)}.map(page => ts.find(t => new URL(t.url).pathname === '/' + page));
        await chrome.tabs.highlight({windowId: at[0].windowId, tabs: at.map(t => t.index)}); })()`);
    },
    // chrome.sessions, as the test extension calls it. A browser that dies meanwhile is named as such.
    async sessions(call) {
      const died = ({signal}) => new Error(`The browser exited (${signal}) during chrome.sessions.${call}: ` +
        fatalLine());
      return Promise.race([worker(`chrome.sessions.${call}`).catch(async error => {
        const ended = await Promise.race([running.exited, pause(2000)]);
        throw ended ? died(ended) : error;
      }), running.exited.then(ended => { throw died(ended); })]);
    },
    // `error`, or what to say instead if the browser has exited.
    async unlessDied(error) {
      const ended = await Promise.race([running.exited, pause(2000)]);
      return ended ? new Error(`The browser exited (${ended.signal}): ${fatalLine()} (${error.message})`) : error;
    },
    // The recently closed list, newest first: each entry's page, id and time.
    async recentlyClosed() {
      return (await this.sessions('getRecentlyClosed()')).map(({lastModified, tab, window}) => window ?
        {lastModified, window: window.tabs.map(t => new URL(t.url).pathname.slice(1))} :
        {lastModified, page: new URL(tab.url).pathname.slice(1), id: tab.sessionId});
    },
    // Lets the test extension into private windows, from the extensions page.
    async allowPrivate() {
      const extension = await worker('chrome.runtime.id');
      const page = await send('Target.createTarget', {url: 'chrome://extensions'});
      const id = await session(page.targetId);
      await until(async () => (await send('Runtime.evaluate',
        {expression: '!!chrome.developerPrivate', returnByValue: true}, id)).result.value, 'No extensions page');
      // (Loaded again, an unpacked extension stays on only in developer mode.)
      await send('Runtime.evaluate', {expression: `chrome.developerPrivate.updateProfileConfiguration(
        {inDeveloperMode: true}).then(() => chrome.developerPrivate.updateExtensionConfiguration(
        {extensionId: '${extension}', incognitoAccess: true}))`, awaitPromise: true}, id);
      // The extension is loaded again; a new tab starts its worker, if it did not.
      await until(async () => {
        await send('Target.createTarget', {url: 'about:blank'});
        await pause(500);
        return worker('chrome.extension.isAllowedIncognitoAccess()');
      }, 'No private access', 20000);
    },
    // Tab Search's "×" on the row of the split view that names `page`, in Tab Search opened as a tab, which
    // then closes.
    async closeInTabSearch(page) {
      // (In front: its list draws no rows while hidden.)
      const search = await send('Target.createTarget', {url: 'chrome://tab-search.top-chrome/'});
      const id = await session(search.targetId);
      const press = `(() => {
        // Its rows, however deep in the page's shadow roots.
        const all = (root, tag, found = []) => {
          for (const element of root.querySelectorAll('*')) {
            if (element.localName === tag) found.push(element);
            if (element.shadowRoot) all(element.shadowRoot, tag, found);
          }
          return found;
        };
        const rows = all(document, 'tab-search-split-item');
        // (Tab ids and times are BigInts, which JSON refuses.)
        const text = value => JSON.stringify(value, (_, v) => typeof v === 'bigint' ? String(v) : v);
        const row = rows.find(row => text(row.data).includes('/${page}"'));
        row?.shadowRoot.querySelector('#closeButton')?.click();
        return row ? true : JSON.stringify({rows: rows.length, visibility: document.visibilityState,
          tabs: all(document, 'tab-search-item').map(item => item.data?.tab?.title)});
      })()`;
      let found;
      await until(async () => {
        const answer = await send('Runtime.evaluate', {expression: press, returnByValue: true}, id);
        found = answer.exceptionDetails ? JSON.stringify(answer.exceptionDetails) : answer.result.value;
        return found === true;
      }, 'Tab Search has no row for the split view of ' + page).catch(error => {
        throw new Error(error.message + ' ' + found);
      });
      await pause(1000);
      await send('Target.closeTarget', {targetId: search.targetId});
    },
    // Closes a page as an extension does.
    async remove(page) {
      await worker(`chrome.tabs.query({}).then(ts => chrome.tabs.remove(
        ts.find(t => new URL(t.url || t.pendingUrl).pathname === '/${page}').id))`);
      await until(async () => !(await tabs()).some(t => t.page === page), page + ' did not close');
    },
    // Quit, as the menu does: pages that ask are asked, window by window. (Asking for the address also makes
    // an empty tab, kept behind the others.)
    quit() {
      send('Target.createTarget', {url: 'chrome://quit', background: true}).catch(() => {});
    },
    // Puts the page in front, so that a command pressed on it acts on it.
    async show(page) {
      const found = (await tabs()).find(t => t.page === page);
      await worker(`chrome.tabs.update(${found.id}, {active: true}).then(() => true)`);
      await until(async () => (await tabs()).find(t => t.page === page)?.active, page + ' did not come to the front');
    },
    // Every window is gone.
    async gone() {
      await until(async () => !(await targets('page')).length, 'The windows did not close', 20000);
    },
    // A crash: the browser is gone at once.
    async crash() {
      socket.close();
      await running.kill();
    },
    async stop() {
      socket.close();
      await running.stop();
    },
  };
}

const brief = all => JSON.stringify(all.map(({page, pinned, split, discarded}) => ({page, pinned, split, discarded})));

// The pages `names` are all there, pinned, in one split view.
async function wholePinnedSplit(tab, names, when) {
  const all = await tab.tabs();
  const split = names.map(name => all.find(t => t.page === name));
  assert.ok(split.every(t => t && t.pinned && t.split !== -1 && t.split === split[0].split) &&
    all.filter(t => t.pinned).length === names.length,
  `${when}: ${brief(all)}`);
  return split;
}
// Both pages unloaded: the split view closed and stayed pinned.
async function unloadedWhole(tab, names, when) {
  let all = [];
  await tab.until(async () => {
    all = await tab.tabs();
    return names.every(name => all.find(t => t.page === name)?.discarded);
  }, when + ': the split view did not unload', 10000).catch(error => {
    throw new Error(error.message + ' ' + brief(all));
  });
  await wholePinnedSplit(tab, names, when);
}

// Records what the page's handlers do, and keeps it busy for a while in each.
const slowHandlers = (page, {beforeunload = 0, pagehide = 0}) => `
  addEventListener('beforeunload', () => {
    navigator.sendBeacon('/seen?asked=${page}');
    for (const end = Date.now() + ${beforeunload}; Date.now() < end;) {}
  });
  addEventListener('pagehide', () => {
    navigator.sendBeacon('/seen?hidden=${page}');
    for (const end = Date.now() + ${pagehide}; Date.now() < end;) {}
  }); true`;

async function splitOfTwo(tab) {
  await tab.first('other');
  await tab.open('one');
  await tab.open('two');
  await tab.pinnedSplit('one', 'two');
}

// Quit while both pages of the closing split view run their unload handlers: they are not closed one by one,
// and the pinned split view is there after the restart.
async function quitWhileLeaving(folder, handlers, again) {
  let tab = await start(folder);
  try {
    await splitOfTwo(tab);
    for (const page of ['one', 'two']) await tab.evaluate(page, slowHandlers(page, handlers));
    seen.length = 0;
    await tab.press('closeTab', 'one');
    await tab.until(async () => ['one', 'two'].every(page => seen.includes('hidden=' + page)),
      'The pages did not start their unload handlers', 10000);
    tab.quit();
    if (again) await pause(100), tab.quit();
    await tab.gone();
  } finally {
    await tab.stop();
  }
  tab = await start(folder);
  try {
    await tab.until(async () => (await tab.tabs()).some(t => t.page === 'other'), 'The session did not come back');
    await pause(1500);
    await wholePinnedSplit(tab, ['one', 'two'], 'after the restart');
  } finally {
    await tab.stop();
  }
}

// Adds the tabs to the split view of `member` in the saved session of a stopped test browser: a record of the
// session file is its size, a command id (36: a tab's split view) and the command's data (the tab id, then at
// offset 8 the split view's 16-byte id and at 24 whether there is one).
async function addToSavedSplit(profile, member, tabs) {
  const directory = resolve(profile, 'Default/Sessions');
  const name = (await readdir(directory)).filter(n => n.startsWith('Session_')).sort().at(-1);
  const data = await readFile(resolve(directory, name));
  assert.equal(data.toString('latin1', 0, 4), 'SNSS', 'The saved session is not in clear text');
  let split;
  for (let at = 8; at + 3 <= data.length; at += 2 + data.readUInt16LE(at))
    if (data[at + 2] === 36 && data.readUInt16LE(at) === 33 && data.readInt32LE(at + 3) === member && data[at + 27])
      split = data.subarray(at + 11, at + 27);
  assert.ok(split, 'The saved session has no split view for the tab');
  const records = tabs.map(tab => {
    const record = Buffer.alloc(35);
    record.writeUInt16LE(33, 0);
    record[2] = 36;
    record.writeInt32LE(tab, 3);
    split.copy(record, 11);
    record[27] = 1;
    return record;
  });
  await writeFile(resolve(directory, name), Buffer.concat([data, ...records]));
}

// The pages are all there, in this order, side by side in one split view.
function inOneSplit(all, names) {
  const at = names.map(name => all.findIndex(t => t.page === name));
  return at.every((index, i) => index >= 0 && all[index].split !== -1 && all[index].split === all[at[0]].split &&
    index === at[0] + i) && all.filter(t => t.split === all[at[0]].split).length === names.length;
}

// A browser with a Today split view of `size` pages, all loaded, beside a pinned split view ("kept1", "kept2") and
// the Today pages "keep" and `after`.
async function todaySplit(folder, size, after = []) {
  const names = ['one', 'two', 'three', 'four'].slice(0, size);
  let tab = await start(folder);
  let ids;
  try {
    await tab.first('keep');
    for (const page of ['kept1', 'kept2', ...names, ...after]) await tab.open(page);
    await tab.pinnedSplit('kept1', 'kept2');
    await tab.split(names[0], names[1]);
    await tab.show('keep');
    const all = await tab.tabs();
    ids = names.map(name => all.find(t => t.page === name).id);
    tab.quit();
    await tab.gone();
  } finally {
    await tab.stop();
  }
  if (size > 2) await addToSavedSplit(folder.profile, ids[0], ids.slice(2));
  tab = await start(folder);
  try {
    await tab.until(async () => inOneSplit(await tab.tabs(), names), `No split view of ${size} pages after the restart`);
    for (const page of names) await tab.until(() => tab.evaluate(page, `document.readyState === 'complete'`),
      page + ' did not load');
    return {tab, names};
  } catch (error) {
    await tab.stop();
    throw error;
  }
}

// ... and that split view closed whole (Close Tab with it and a page of the pinned split view selected: the pinned
// one unloads, the Today one leaves as one item).
async function closedSplit(folder, size) {
  const {tab, names} = await todaySplit(folder, size);
  try {
    await tab.select([...names, 'kept1']);
    await tab.press('closeTab', names[0]);
    await tab.until(async () => !(await tab.tabs()).some(t => names.includes(t.page)), 'The split view did not close');
    return {tab, names};
  } catch (error) {
    await tab.stop();
    throw error;
  }
}

// The tabs `strip` are all there, in this order and together in one tab group of their own, with `names` among them
// one split view (none of them in one, when `split` is false).
function groupAsBefore(all, strip, names, split = true) {
  const at = strip.map(name => all.findIndex(t => t.page === name));
  const group = all[at[0]]?.group;
  return at.every((index, i) => index >= 0 && index === at[0] + i && all[index].group === group) && group !== -1 &&
    all.filter(t => t.group === group).length === strip.length &&
    (split ? inOneSplit(all, names) : names.every(name => all.find(t => t.page === name).split === -1));
}

// A split view of `size` pages inside a tab group (saved, as every group is), between "keep" and "last", which are
// in it too, and the Today page "beside" outside it.
async function splitInGroup(folder, size) {
  const {tab, names} = await todaySplit(folder, size, ['last', 'beside']);
  try {
    const strip = ['keep', ...names, 'last'];
    await group(tab, strip);
    await tab.until(async () => groupAsBefore(await tab.tabs(), strip, names), 'No tab group with the split view');
    // Long enough for the group to be saved.
    await pause(1500);
    return {tab, names, strip};
  } catch (error) {
    await tab.stop();
    throw error;
  }
}

// Puts the open pages into one new tab group.
async function group(tab, pages) {
  await tab.worker(`(async () => { const ts = await chrome.tabs.query({});
    await chrome.tabs.group({tabIds: ${JSON.stringify(pages)}.map(page =>
      ts.find(t => new URL(t.url).pathname === '/' + page).id)}); })()`);
}

async function closed(tab, pages, stay) {
  await tab.until(async () => {
    const open = (await tab.tabs()).map(t => t.page);
    return stay.every(n => open.includes(n)) && !pages.some(n => open.includes(n));
  }, 'The pages did not close');
  await pause(500);
}

// ... and the split view and "beside" closed together, with Close Tab on a selection of them; the group stays. The
// pages leave one after another from the split view's first, so that each leaves when those before it are gone
// (`reverse`: from its last).
async function closedOutOfGroup(folder, size, reverse = false) {
  const {tab, names, strip} = await splitInGroup(folder, size);
  try {
    for (const [turn, page] of (reverse ? [...names].reverse() : names).entries())
      await tab.evaluate(page, slowHandlers(page, {beforeunload: 1 + 400 * turn}));
    await tab.select([...names, 'beside']);
    await tab.press('closeTab', names[0]);
    await closed(tab, [...names, 'beside'], ['keep', 'last']);
    return {tab, names, strip};
  } catch (error) {
    await tab.stop();
    throw error;
  }
}

// Brings back the two newest closed items, one `press` each.
async function bringBackTwo(tab, press) {
  for (let item = 1; item <= 2; item++) {
    const before = (await tab.tabs()).length;
    await press();
    await tab.until(async () => (await tab.tabs()).length > before, `Item ${item} did not come back`);
    await pause(700);
  }
}

// After bringing the closed pages back with `again`, the group is as it was.
async function comesBackIntoGroup(tab, strip, names, again, split) {
  try {
    await again();
    await tab.until(async () => groupAsBefore(await tab.tabs(), strip, names, split),
      'The tab group is not as it was');
    await pause(1000);
    const all = await tab.tabs();
    assert.ok(groupAsBefore(all, strip, names, split), brief(all));
    assert.equal(all.find(t => t.page === 'beside').group, -1, JSON.stringify(all));
    assert.equal(new Set(all.map(t => t.page)).size, all.length, 'A page came back twice: ' + brief(all));
  } catch (error) {
    const said = await tab.unlessDied(error);
    if (said !== error) throw said;
    throw new Error(error.message + ' ' + JSON.stringify(await tab.tabs()));
  }
}

// Reopen Closed Tab, until every one of `pages` is open again.
async function reopenAll(tab, pages) {
  for (let press = 0; press < pages.length; press++) {
    const open = (await tab.tabs()).map(t => t.page);
    if (pages.every(n => open.includes(n))) return;
    await tab.press('reopen', 'keep');
    await tab.until(async () => (await tab.tabs()).length > open.length, `Press ${press + 1} brought nothing back`);
    await pause(700);
  }
}

const groupCases = [2, 3, 4].map(size => [
  `A split view of ${size} pages closed out of a saved tab group comes back with Reopen Closed Tab, in its order`,
  async folder => {
    const {tab, names, strip} = await closedOutOfGroup(folder, size);
    try {
      // Two items: the split view, and the page outside the group.
      await comesBackIntoGroup(tab, strip, names, () => bringBackTwo(tab, () => tab.press('reopen', 'keep')));
    } finally {
      await tab.stop();
    }
  }, {workspace_registry: {version: 1, spaces}}]).concat([
  ['A split view closed out of a saved tab group from its last page first comes back in its order', async folder => {
    const {tab, names, strip} = await closedOutOfGroup(folder, 3, true);
    try {
      await comesBackIntoGroup(tab, strip, names, () => bringBackTwo(tab, () => tab.press('reopen', 'keep')));
    } finally {
      await tab.stop();
    }
  }, {workspace_registry: {version: 1, spaces}}],
  ['Clear Today with a page of the tab group that stays: the split view closed out of it comes back in order',
    async folder => {
      const {tab, names, strip} = await splitInGroup(folder, 2);
      try {
        await tab.protect('keep');
        for (const [turn, page] of names.entries())
          await tab.evaluate(page, slowHandlers(page, {beforeunload: 1 + 400 * turn}));
        await tab.press('clearToday', 'keep');
        await tab.asked('keep');
        await tab.answer('keep', false);
        await closed(tab, [...names, 'last', 'beside'], ['keep']);
        await comesBackIntoGroup(tab, strip, names, () => reopenAll(tab, [...names, 'last', 'beside']));
      } finally {
        await tab.stop();
      }
    }, {workspace_registry: {version: 1, spaces}}],
  ['Tab Search closes a split view out of a tab group while only its second page asks: it comes back in order',
    async folder => {
      const {tab, names, strip} = await splitInGroup(folder, 2);
      try {
        await tab.protect('two');
        await tab.closeInTabSearch('one');
        await tab.asked('two');
        await closed(tab, ['one'], ['two']);
        await tab.answer('two', true);
        await closed(tab, names, ['keep', 'last', 'beside']);
        await comesBackIntoGroup(tab, strip, names, () => reopenAll(tab, names));
      } finally {
        await tab.stop();
      }
    }, {workspace_registry: {version: 1, spaces}}],
  ['A split view closed out of a tab group comes back in order past a split view made where it was',
    async folder => {
      const {tab, names} = await todaySplit(folder, 2, ['last', 'beside', 'out']);
      try {
        // "keep", "last", the split view and "beside" in one group, "out" after it.
        await tab.worker(`chrome.tabs.query({}).then(async ts => {
          const at = page => ts.find(t => new URL(t.url).pathname === '/' + page);
          await chrome.tabs.move(at('last').id, {index: at('one').index});
        })`);
        await group(tab, ['keep', 'last', ...names, 'beside']);
        await pause(1500);
        // With a page outside it selected too, the split view closes out of the group, by Chromium's own route.
        await tab.select([...names, 'out']);
        await tab.press('closeTab', names[0]);
        await closed(tab, [...names, 'out'], ['keep', 'last', 'beside']);
        // The place the split view closed from is now inside a split view.
        await tab.split('last', 'beside');
        await tab.until(async () => inOneSplit(await tab.tabs(), ['last', 'beside']), 'No split view there');
        await pause(500);
        await reopenAll(tab, [...names, 'out']).catch(async error => { throw await tab.unlessDied(error); });
        const want = ['keep', 'last', 'beside', ...names];
        await tab.until(async () => {
          const all = await tab.tabs();
          return groupAsBefore(all, want, names) && inOneSplit(all, ['last', 'beside']);
        }, 'The split view did not come back past the other').catch(async error => {
          throw await tab.unlessDied(new Error(error.message + ' ' + JSON.stringify(await tab.tabs().catch(() => []))));
        });
      } finally {
        await tab.stop();
      }
    }],
  ['A split view closed out of a saved tab group comes back through chrome.sessions.restore', async folder => {
    const {tab, names, strip} = await closedOutOfGroup(folder, 3);
    try {
      await comesBackIntoGroup(tab, strip, names, () => bringBackTwo(tab, () => tab.sessions('restore()')));
    } finally {
      await tab.stop();
    }
  }],
  ['A split view of two pages closed out of a saved tab group comes back through chrome.sessions.restore',
    async folder => {
      const {tab, names, strip} = await closedOutOfGroup(folder, 2);
      try {
        await comesBackIntoGroup(tab, strip, names, () => bringBackTwo(tab, () => tab.sessions('restore()')));
      } finally {
        await tab.stop();
      }
    }],
]).concat([['first', names => names], ['last', names => [...names].reverse()]].map(([which, order]) => [
  `Pages of a split view closed out of a saved tab group, restored one by one from the ${which}, keep their order`,
  async folder => {
    const {tab, names, strip} = await closedOutOfGroup(folder, 3);
    try {
      await comesBackIntoGroup(tab, strip, names, async () => {
        for (const name of [...order(names), 'beside']) {
          const entry = (await tab.recentlyClosed()).find(e => e.page === name);
          await tab.sessions(`restore('${entry.id}')`);
          await tab.until(async () => (await tab.tabs()).some(t => t.page === name), name + ' did not come back');
          await pause(700);
        }
      }, false);
    } finally {
      await tab.stop();
    }
  }]));

// The newest closed tabs in the list (a quit also leaves windows there) are the pages, each its own entry,
// closed at one time.
async function listsPages(tab, names, when) {
  const list = await tab.recentlyClosed();
  const first = list.filter(e => !e.window).slice(0, names.length);
  assert.deepEqual(first.map(e => e.page), names, `${when}: ${JSON.stringify(list)}`);
  assert.equal(new Set(first.map(e => e.id)).size, names.length, `${when}: ids ${JSON.stringify(list)}`);
  assert.ok(first[0].lastModified > 0 && first.every(e => e.lastModified === first[0].lastModified),
    `${when}: times ${JSON.stringify(list)}`);
  return first;
}

// Restores one listed page by its id: it comes back alone, and the others stay listed.
async function restoreAlone(tab, names, entry) {
  const others = async () => (await tab.tabs()).filter(t => names.includes(t.page) && t.page !== entry.page);
  const before = (await others()).length;
  const restored = await tab.sessions(`restore('${entry.id}')`);
  assert.equal(new URL(restored.tab.url || restored.tab.pendingUrl).pathname, '/' + entry.page);
  await tab.until(async () => (await tab.tabs()).some(t => t.page === entry.page), entry.page + ' did not come back');
  await pause(300);
  const page = (await tab.tabs()).filter(t => t.page === entry.page);
  assert.ok(page.length === 1 && page[0].split === -1, brief(await tab.tabs()));
  assert.equal((await others()).length, before, 'Another page came back too: ' + brief(await tab.tabs()));
}

const closedCases = [2, 3, 4].flatMap(size => [
  [`A closed split view of ${size} pages is listed page by page, and each can be restored alone`, async folder => {
    const {tab, names} = await closedSplit(folder, size);
    try {
      const listed = await listsPages(tab, names, 'after the close');
      // The second page first, so that the rest of the split view is on both sides of it.
      const order = [listed[1], ...listed.filter((_, i) => i !== 1)];
      for (const [done, entry] of order.entries()) {
        await restoreAlone(tab, names, entry);
        const left = (await tab.recentlyClosed()).filter(e => names.includes(e.page));
        assert.deepEqual(left.map(e => e.page), names.filter(n => !order.slice(0, done + 1).some(e => e.page === n)),
          'after restoring ' + entry.page);
        assert.ok(left.every(e => listed.some(was => was.page === e.page && was.id === e.id)), 'An id changed');
      }
    } finally {
      await tab.stop();
    }
  }],
  [`chrome.sessions.restore() brings back the whole closed split view of ${size} pages`, async folder => {
    const {tab, names} = await closedSplit(folder, size);
    try {
      await listsPages(tab, names, 'after the close');
      const restored = await tab.sessions('restore()');
      assert.equal(new URL(restored.tab.url || restored.tab.pendingUrl).pathname, '/' + names[0]);
      await tab.until(async () => inOneSplit(await tab.tabs(), names), 'The split view did not come back whole');
      assert.deepEqual((await tab.recentlyClosed()).filter(e => names.includes(e.page)), []);
    } finally {
      await tab.stop();
    }
  }],
]).concat([
  ['Reopen Closed Tab brings back a closed split view of four pages', async folder => {
    const {tab, names} = await closedSplit(folder, 4);
    try {
      await tab.show('keep');
      await tab.press('reopen', 'keep');
      await tab.until(async () => inOneSplit(await tab.tabs(), names), 'The split view did not come back whole');
      assert.deepEqual((await tab.recentlyClosed()).filter(e => names.includes(e.page)), []);
    } finally {
      await tab.stop();
    }
  }],
  ['Pages of a split view closed after its first pages came back get a split view of their own', async folder => {
    const {tab, names} = await todaySplit(folder, 4);
    try {
      // The last two pages are slow to leave, so the first two are recorded, and brought back, before them.
      for (const page of names.slice(2)) await tab.evaluate(page, slowHandlers(page, {beforeunload: 6000}));
      await tab.show('keep');
      await tab.press('clearToday', 'keep');
      await tab.until(async () => (await tab.recentlyClosed()).filter(e => names.slice(0, 2).includes(e.page)).length === 2,
        'The first two pages were not recorded');
      // Clear Today archives "keep" too and lists it as the newest: bring it back, then the split view's record.
      for (let press = 0; press < 2 && !(await tab.tabs()).some(t => t.page === names[0]); press++) {
        await tab.sessions('restore()');
        await pause(500);
      }
      await tab.until(async () => inOneSplit(await tab.tabs(), names.slice(0, 2)), 'The first two did not come back');
      assert.ok((await tab.tabs()).some(t => t.page === names[3]), 'The slow pages left before the first two came back');
      await tab.until(async () => {
        const open = (await tab.tabs()).map(t => t.page);
        return !open.includes(names[2]) && !open.includes(names[3]) &&
          (await tab.recentlyClosed()).filter(e => names.slice(2).includes(e.page)).length === 2;
      }, 'The last two pages were not closed and recorded', 30000);
      await tab.sessions('restore()');
      await tab.until(async () => inOneSplit(await tab.tabs(), names.slice(2)), 'The last two did not come back');
      const all = await tab.tabs();
      assert.ok(inOneSplit(all, names.slice(0, 2)), brief(all));
      assert.notEqual(all.find(t => t.page === names[0]).split, all.find(t => t.page === names[2]).split, brief(all));
    } finally {
      await tab.stop();
    }
  }],
  ['A closed split view is listed after a restart, and a page restored alone stays out of the list', async folder => {
    let {tab, names} = await closedSplit(folder, 3);
    // Quits, starts again and waits for the list (and for it to be saved again, so that what a case restores
    // next is recorded after it).
    const restart = async () => {
      tab.quit();
      await tab.gone();
      await tab.stop();
      tab = await start(folder);
      await tab.until(async () => (await tab.tabs()).some(t => t.page === 'keep'), 'The session did not come back');
      await tab.until(async () => (await tab.recentlyClosed()).some(e => names.includes(e.page)), 'No list');
      await pause(4000);
    };
    try {
      await restart();
      let left = names;
      // The last page, then the first: a split view of two, then a single tab, is left.
      for (const page of ['three', 'one']) {
        const listed = await listsPages(tab, left, 'after a restart');
        await restoreAlone(tab, left, listed.find(e => e.page === page));
        left = left.filter(name => name !== page);
        await pause(1000);
        await restart();
        assert.deepEqual((await tab.recentlyClosed()).filter(e => names.includes(e.page)).map(e => e.page), left,
          `${page} was restored, then after a restart`);
        await listsPages(tab, left, `after restoring ${page} and a restart`);
      }
    } finally {
      await tab.stop();
    }
  }],
  ['A split view closed in a private window is not listed', async folder => {
    const tab = await start(folder);
    try {
      await tab.first('keep');
      await tab.open('closed');
      await tab.worker(`chrome.tabs.query({}).then(ts => chrome.tabs.remove(
        ts.find(t => new URL(t.url).pathname === '/closed').id))`);
      await tab.allowPrivate();
      const names = ['private1', 'private2'];
      await tab.worker(`chrome.windows.create({incognito: true, url: ${JSON.stringify(
        [...names, 'private3', 'private4'].map(page => address(page)))}}).then(() => true)`);
      for (const page of [...names, 'private3']) await tab.until(
        () => tab.evaluate(page, `document.readyState === 'complete'`), page + ' did not load');
      await tab.split(...names);
      // With a page outside it selected too, a two-page split view closes by Chromium's own route.
      await tab.select([...names, 'private3']);
      await tab.press('closeTab', names[0]);
      await tab.until(async () => !(await tab.tabs()).some(t => [...names, 'private3'].includes(t.page)),
        'The private pages did not close');
      assert.deepEqual((await tab.recentlyClosed()).map(e => e.page), ['closed']);
    } finally {
      await tab.stop();
    }
  }],
]);

// The browser quits and starts again on the folder's Profile, and its pages are back.
async function restart(tab, folder, pages, addresses) {
  tab.quit();
  await tab.gone();
  await tab.stop();
  const next = await start(folder, addresses);
  try {
    await next.until(async () => {
      const open = (await next.tabs()).map(t => t.page);
      return pages.every(page => open.includes(page));
    }, 'The session did not come back', 15000);
    // A pin may come back unloaded; the other pages load.
    for (const page of pages) if (!(await next.tabs()).find(t => t.page === page).pinned)
      await next.until(() => next.evaluate(page, `document.readyState === 'complete'`), page + ' did not load');
    // The closed tabs are read (asking starts it).
    await next.until(async () => (await next.recentlyClosed()).length, 'No recently closed list');
    await pause(1000);
    return next;
  } catch (error) {
    await next.stop();
    throw error;
  }
}
// The windows' pages, each window sorted: what is open where.
async function windows(tab) {
  const found = new Map();
  for (const t of await tab.tabs()) found.set(t.window, [...(found.get(t.window) || []), t.page]);
  return [...found.values()].map(pages => pages.sort());
}
// How often each of `pages` is in the recently closed list as a closed tab (a split view lists its pages so). The
// window a quit left there is not counted.
async function listedTimes(tab, pages) {
  const listed = (await tab.recentlyClosed()).filter(entry => !entry.window).map(entry => entry.page);
  return Object.fromEntries(pages.map(page => [page, listed.filter(p => p === page).length]));
}
const isNewTab = t => /^chrome:\/\/(newtab|new-tab-page|crescent-start)\b/.test(t.page);

// A page of a split view closing by Chromium's own route says "stay": it is not part of what was closed, and its
// later close is recorded.
const refusedCases = [2, 3].map(size => [
  `A page kept by "Leave site?" while its split view of ${size} pages closes is recorded when it closes`,
  async folder => {
    const {tab, names} = await todaySplit(folder, size, ['beside']);
    try {
      const stays = names[1];
      await tab.protect(stays);
      // With a page outside it selected too, the split view closes by Chromium's own route.
      await tab.select([...names, 'beside']);
      await tab.press('closeTab', names[0]);
      await tab.asked(stays);
      await tab.answer(stays, false);
      await tab.until(async () => {
        const open = (await tab.tabs()).map(t => t.page);
        return open.includes(stays) && !names.some(n => n !== stays && open.includes(n)) && !open.includes('beside');
      }, 'The other pages did not close');
      await pause(500);
      assert.deepEqual(await listedTimes(tab, names), Object.fromEntries(names.map(n => [n, n === stays ? 0 : 1])),
        'after the refused close: ' + JSON.stringify(await tab.recentlyClosed()));
      // Browsed on, then closed for good.
      await tab.show(stays);
      await tab.press('closeTab', stays);
      await tab.asked(stays);
      await tab.answer(stays, true);
      await tab.until(async () => !(await tab.tabs()).some(t => t.page === stays), stays + ' did not close');
      await pause(500);
      const list = await tab.recentlyClosed();
      assert.deepEqual(await listedTimes(tab, names), Object.fromEntries(names.map(n => [n, 1])),
        'after the second close: ' + JSON.stringify(list));
      assert.equal(list.find(e => !e.window).page, stays, 'The newest closed tab: ' + JSON.stringify(list));
    } finally {
      await tab.stop();
    }
  }]).concat([
  ['Clear Today on a split view with a page that stays: every page is recorded once, when it closes', async folder => {
    const {tab, names} = await todaySplit(folder, 3);
    try {
      await tab.protect('two');
      await tab.show('keep');
      await tab.press('clearToday', 'keep');
      await tab.asked('two');
      await tab.answer('two', false);
      await tab.until(async () => {
        const open = (await tab.tabs()).map(t => t.page);
        return open.includes('two') && !['one', 'three', 'keep'].some(n => open.includes(n));
      }, 'The other pages did not close');
      await pause(500);
      assert.deepEqual(await listedTimes(tab, names), {one: 1, two: 0, three: 1},
        'after the refused close: ' + JSON.stringify(await tab.recentlyClosed()));
      // Cleared again, and left this time.
      await tab.show('two');
      await tab.press('clearToday', 'two');
      await tab.asked('two');
      await tab.answer('two', true);
      await tab.until(async () => !(await tab.tabs()).some(t => t.page === 'two'), 'two did not close');
      await pause(500);
      assert.deepEqual(await listedTimes(tab, names), {one: 1, two: 1, three: 1},
        JSON.stringify(await tab.recentlyClosed()));
    } finally {
      await tab.stop();
    }
  }, {workspace_registry: {version: 1, spaces}}],
  ['A tab reopened into a saved tab group goes past a split view made where it was', async folder => {
    const tab = await start(folder);
    try {
      await tab.first('keep');
      for (const page of ['left', 'gone', 'right']) await tab.open(page);
      await tab.worker(`(async () => { const ts = await chrome.tabs.query({});
        const at = page => ts.find(t => new URL(t.url).pathname === '/' + page).id;
        await chrome.tabs.group({tabIds: [at('left'), at('gone'), at('right')]}); })()`);
      await pause(1500);
      await tab.worker(`chrome.tabs.query({}).then(ts => chrome.tabs.remove(
        ts.find(t => new URL(t.url).pathname === '/gone').id))`);
      await tab.split('left', 'right');
      await tab.until(async () => inOneSplit(await tab.tabs(), ['left', 'right']), 'No split view');
      await pause(500);
      await tab.press('reopen', 'keep');
      await tab.until(async () => (await tab.tabs()).some(t => t.page === 'gone'), 'The tab did not come back');
      await pause(1000);
      const all = await tab.tabs();
      assert.ok(inOneSplit(all, ['left', 'right']), 'The split view was cut: ' + JSON.stringify(all));
      const group = all.find(t => t.page === 'left').group;
      assert.ok(group !== -1 && all.find(t => t.page === 'gone').group === group, JSON.stringify(all));
    } finally {
      await tab.stop();
    }
  }],
]);

// Reopen Closed Tab after a quit or a crash, in a window with an Archive.
const reopenCases = [
  ['After a quit, Reopen Closed Tab opens no second window, also with another Space\'s tab archived since',
    async folder => {
      let tab = await start(folder);
      try {
        await tab.first('one');
        await tab.press('nextSpace', 'one');
        await pause(800);
        await tab.open('two');
        await pause(500);
        tab = await restart(tab, folder, ['one', 'two']);
        await tab.worker(`chrome.tabs.query({}).then(ts => chrome.tabs.remove(
          ts.find(t => new URL(t.url).pathname === '/two').id))`);
        await tab.show('one');
        await pause(800);
        await tab.press('reopen', 'one');
        await pause(2500);
        const all = await windows(tab);
        assert.ok(all.length === 1 && all[0].filter(p => p === 'one').length === 1 && !all[0].includes('two'),
          'After the press: ' + JSON.stringify(all));
      } finally {
        await tab.stop();
      }
    }, {workspace_registry: {version: 1, spaces}}],
  ['After a quit with a New Tab page, closing it and reopening opens no second window', async folder => {
    let tab = await start(folder);
    try {
      await tab.first('one');
      await tab.press('pin', 'one');
      await tab.until(async () => (await tab.tabs()).find(t => t.page === 'one')?.pinned, 'one was not pinned');
      await tab.worker(`chrome.tabs.create({}).then(() => true)`);
      await pause(1500);
      // Nothing on the command line: a start that opens a page of its own drops the restored New Tab page.
      tab = await restart(tab, folder, ['one'], []);
      await tab.until(async () => (await tab.tabs()).some(isNewTab), 'The New Tab page did not come back');
      await tab.worker(`chrome.tabs.query({}).then(ts => chrome.tabs.remove(ts.filter(t =>
        /^chrome:/.test(t.url || t.pendingUrl || '')).map(t => t.id)))`);
      await tab.show('one');
      await pause(800);
      await tab.press('reopen', 'one');
      await pause(2500);
      const all = await windows(tab);
      assert.ok(all.length === 1 && all[0].filter(p => p === 'one').length === 1, 'After the press: ' +
        JSON.stringify(all));
    } finally {
      await tab.stop();
    }
  }, {workspace_registry: {version: 1, spaces}}],
  ['After Clear Today and a quit, the first press brings back the cleared tab, in the one window', async folder => {
    let tab = await start(folder);
    try {
      await tab.first('one');
      await tab.press('pin', 'one');
      await tab.until(async () => (await tab.tabs()).find(t => t.page === 'one')?.pinned, 'one was not pinned');
      await tab.open('two');
      await tab.press('clearToday', 'two');
      await tab.until(async () => !(await tab.tabs()).some(t => t.page === 'two'), 'Today was not cleared');
      await pause(1500);
      tab = await restart(tab, folder, ['one']);
      await tab.show('one');
      await pause(500);
      await tab.press('reopen', 'one');
      await tab.until(async () => (await tab.tabs()).some(t => t.page === 'two'), 'two did not come back');
      await pause(1500);
      const all = await windows(tab);
      assert.ok(all.length === 1 && all[0].filter(p => p === 'one').length === 1 && all[0].includes('two'),
        'After the press: ' + JSON.stringify(all));
    } finally {
      await tab.stop();
    }
  }, {workspace_registry: {version: 1, spaces}}],
  ...[false, true].map(restarted => [
    `A window the person closed comes back with Reopen Closed Tab${restarted ? ', also after a quit' : ''}`,
    async folder => {
      let tab = await start(folder);
      try {
        await tab.first('one');
        await tab.worker(`chrome.windows.create({url: ${JSON.stringify([address('two'), address('three')])}})
          .then(() => true)`);
        for (const page of ['two', 'three']) await tab.until(
          () => tab.evaluate(page, `document.readyState === 'complete'`), page + ' did not load');
        await pause(800);
        await tab.worker(`chrome.tabs.query({}).then(ts => chrome.windows.remove(
          ts.find(t => new URL(t.url).pathname === '/two').windowId))`);
        await tab.until(async () => (await windows(tab)).length === 1, 'The window did not close');
        await pause(1000);
        if (restarted) tab = await restart(tab, folder, ['one']);
        await tab.show('one');
        await tab.press('reopen', 'one');
        await tab.until(async () => (await windows(tab)).some(w => w.join() === 'three,two'),
          'The window did not come back');
        assert.equal((await windows(tab)).length, 2);
      } finally {
        await tab.stop();
      }
    }, {workspace_registry: {version: 1, spaces}}]),
  ['After a crash, Reopen Closed Tab brings back the crashed window before an imported page', async folder => {
    let tab = await start(folder);
    try {
      await tab.first('one');
      await tab.open('two');
      // The session reaches the file.
      await pause(6000);
      await tab.crash();
      // A headless browser records no running state of its own: say what a crash leaves, so that the next start
      // restores nothing by itself.
      const preferences = resolve(folder.profile, 'Default/Preferences');
      const saved = JSON.parse(await readFile(preferences, 'utf8'));
      saved.profile = {...saved.profile, exit_type: 'Crashed'};
      await writeFile(preferences, JSON.stringify(saved));
      tab = await start(folder);
      await tab.until(async () => (await tab.recentlyClosed()).some(e => e.window?.includes('two')),
        'The crashed window is not in the recently closed list', 20000);
      const before = (await tab.tabs()).map(t => t.page);
      assert.ok(!before.includes('one'), 'The crashed window came back by itself: ' + JSON.stringify(before));
      await tab.open('after');
      await pause(800);
      await tab.press('reopen', 'after');
      await tab.until(async () => (await tab.tabs()).some(t => ['one', 'imported'].includes(t.page)),
        'Nothing came back');
      await pause(1000);
      const open = (await tab.tabs()).map(t => t.page);
      assert.ok(open.includes('one') && open.includes('two') && !open.includes('imported'),
        'After the press: ' + JSON.stringify(open));
    } finally {
      await tab.stop();
    }
  }, () => ({workspace_registry: {version: 1, spaces}, imported_archive: [{
    id: '6d6f6e6f-0000-4000-8000-0000000000aa', url: address('imported'), title: 'Imported fixture',
    space: spaces[0].id, reason: 'manual', closedMs: Date.now() - 60000}]})],
];

// The newest closed entry is `page` alone, not a split view with `other` in it.
async function onlyNewestComesBack(tab, page, other) {
  await tab.sessions('restore()');
  await tab.until(async () => (await tab.tabs()).some(t => t.page === page), page + ' did not come back');
  await pause(800);
  const open = (await tab.tabs()).map(t => t.page);
  assert.ok(!open.includes(other), `${other} came back with ${page}: ` + JSON.stringify(open));
}

// What the Archive holds is what really closed: a split view is recorded as its pages close, so that a page that
// stayed is not listed, and is recorded when it does close, at the address it has then.
const recordedCases = [
  ['A pinned split view closed from Tab Search lists nothing, and is listed whole when it is archived later',
    async folder => {
      let tab = await start(folder);
      try {
        await splitOfTwo(tab);
        // Pins come back unloaded.
        tab = await restart(tab, folder, ['other', 'one', 'two']);
        await tab.show('other');
        await tab.closeInTabSearch('one');
        await wholePinnedSplit(tab, ['one', 'two'], 'after Tab Search');
        assert.deepEqual(await listedTimes(tab, ['one', 'two']), {one: 0, two: 0},
          'after Tab Search: ' + JSON.stringify(await tab.recentlyClosed()));
        // Browsed on, moved to Today and cleared.
        await tab.show('one');
        await tab.until(() => tab.evaluate('one', `document.readyState === 'complete'`), 'one did not load');
        await tab.evaluate('one', `location.assign('${address('later', 'one')}'); true`);
        await tab.until(() => tab.evaluate('later', `document.readyState === 'complete'`), 'one did not move on');
        await tab.press('pin', 'later');
        await tab.until(async () => !(await tab.tabs()).some(t => ['later', 'two'].includes(t.page) && t.pinned),
          'The split view was not unpinned');
        await tab.show('other');
        await tab.press('clearToday', 'other');
        await tab.until(async () => !(await tab.tabs()).some(t => ['later', 'two'].includes(t.page)),
          'Today was not cleared');
        await pause(800);
        const list = await tab.recentlyClosed();
        assert.deepEqual(await listedTimes(tab, ['one', 'later', 'two']), {one: 0, later: 1, two: 1},
          JSON.stringify(list));
        const entry = list.find(e => e.page === 'later');
        const restored = await tab.sessions(`restore('${entry.id}')`);
        assert.equal(restored.tab.pinned, false, 'It came back as a pin: ' + JSON.stringify(restored));
      } finally {
        await tab.stop();
      }
    }, {workspace_registry: {version: 1, spaces}}],
  ['Clear Today while a split view\'s own close asks, and the page stays: nothing open is listed, and the ' +
    'later close is', async folder => {
    const {tab, names} = await todaySplit(folder, 2);
    try {
      await tab.protect('two');
      // With a page of the pinned split view selected too, the Today one closes as one item.
      await tab.select([...names, 'kept1']);
      await tab.press('closeTab', 'one');
      await tab.asked('two');
      await tab.show('keep');
      await tab.press('clearToday', 'keep');
      await tab.until(async () => !(await tab.tabs()).some(t => t.page === 'keep'), 'Today was not cleared');
      await tab.answer('two', false);
      await pause(800);
      assert.deepEqual((await tab.tabs()).filter(t => names.includes(t.page)).map(t => t.page).sort(), names);
      assert.deepEqual(await listedTimes(tab, names), {one: 0, two: 0},
        'open pages are listed: ' + JSON.stringify(await tab.recentlyClosed()));
      await tab.evaluate('one', `location.assign('${address('later', 'one')}'); true`);
      await tab.until(() => tab.evaluate('later', `document.readyState === 'complete'`), 'one did not move on');
      await tab.remove('later');
      await pause(800);
      assert.deepEqual(await listedTimes(tab, ['one', 'later', 'two']), {one: 0, later: 1, two: 0},
        'after the later close: ' + JSON.stringify(await tab.recentlyClosed()));
    } finally {
      await tab.stop();
    }
  }, {workspace_registry: {version: 1, spaces}}],
  ['A split view\'s own close that is called off leaves its pages to be recorded one by one', async folder => {
    const {tab, names} = await todaySplit(folder, 3);
    try {
      await tab.protect('three');
      await tab.select([...names, 'kept1']);
      await tab.press('closeTab', 'one');
      await tab.asked('three');
      // Clear Today asks the history for the split view too, while its own close is under way.
      await tab.show('keep');
      await tab.press('clearToday', 'keep');
      await tab.until(async () => !(await tab.tabs()).some(t => t.page === 'keep'), 'Today was not cleared');
      await tab.answer('three', false);
      await pause(800);
      assert.deepEqual(await listedTimes(tab, names), {one: 0, two: 0, three: 0},
        'open pages are listed: ' + JSON.stringify(await tab.recentlyClosed()));
      await tab.remove('one');
      await pause(500);
      await tab.remove('two');
      await pause(800);
      assert.deepEqual(await listedTimes(tab, names), {one: 1, two: 1, three: 0},
        JSON.stringify(await tab.recentlyClosed()));
      await onlyNewestComesBack(tab, 'two', 'one');
    } finally {
      await tab.stop();
    }
  }, {workspace_registry: {version: 1, spaces}}],
  ['A window close cancelled after a split page agreed to leave: it is not listed, and is recorded on its own ' +
    'when it closes', async folder => {
    const {tab} = await todaySplit(folder, 2);
    try {
      // A pin that asks, which Clear Today leaves alone.
      await tab.show('kept1');
      await tab.until(() => tab.evaluate('kept1', `document.readyState === 'complete'`), 'kept1 did not load');
      await tab.protect('kept1');
      await tab.show('keep');
      await tab.protect('two');
      await tab.press('clearToday', 'keep');
      await tab.asked('two');
      await tab.until(async () => !(await tab.tabs()).some(t => t.page === 'one'), 'one did not close');
      await tab.worker(`chrome.windows.getCurrent().then(w => { chrome.windows.remove(w.id).catch(() => {}); })`);
      await pause(1000);
      await tab.answer('two', true);
      await tab.asked('kept1');
      await tab.answer('kept1', false);
      await pause(800);
      assert.ok((await tab.tabs()).some(t => t.page === 'two'), 'two did not stay: ' + brief(await tab.tabs()));
      assert.deepEqual(await listedTimes(tab, ['one', 'two']), {one: 1, two: 0},
        JSON.stringify(await tab.recentlyClosed()));
      await tab.evaluate('two', `window.onbeforeunload = null; location.assign('${address('later', 'two')}'); true`);
      await tab.until(() => tab.evaluate('later', `document.readyState === 'complete'`), 'two did not move on');
      await tab.remove('later');
      await pause(800);
      assert.deepEqual(await listedTimes(tab, ['one', 'two', 'later']), {one: 1, two: 0, later: 1},
        JSON.stringify(await tab.recentlyClosed()));
      await onlyNewestComesBack(tab, 'later', 'one');
    } finally {
      await tab.stop();
    }
  }, {workspace_registry: {version: 1, spaces}}],
];

// After a quit, a window that session restore brought back does not come back a second time, whatever has become
// of its pages since.
const restoredWindowCases = [1, 2].map(restarts => [
  `After ${restarts === 1 ? 'a quit' : 'two quits'}, a window whose Today tabs have all been closed since does ` +
    'not come back', async folder => {
    let tab = await start(folder);
    try {
      await tab.first('one');
      await tab.press('pin', 'one');
      await tab.until(async () => (await tab.tabs()).find(t => t.page === 'one')?.pinned, 'one was not pinned');
      await tab.press('nextSpace', 'one');
      await pause(800);
      await tab.open('two');
      await pause(500);
      for (let i = 0; i < restarts; i++) tab = await restart(tab, folder, ['one', 'two']);
      await tab.remove('two');
      await tab.show('one');
      await pause(800);
      // Each press in a Space with nothing archived does nothing.
      for (let press = 0; press <= restarts; press++) {
        await tab.press('reopen', 'one');
        await pause(2000);
        const all = await windows(tab);
        assert.ok(all.length === 1 && all[0].filter(p => p === 'one').length === 1 && !all[0].includes('two'),
          `After press ${press + 1}: ` + JSON.stringify(all));
      }
      assert.deepEqual(await listedTimes(tab, ['two']), {two: 1}, JSON.stringify(await tab.recentlyClosed()));
    } finally {
      await tab.stop();
    }
  }, {workspace_registry: {version: 1, spaces}}]);

// Reopen Closed Tab on a split view that is partly open: the missing pages join the open one into the split view it
// was, in its order. Where the open page can no longer join (another split view, window or Space), they come back as a
// split view of their own. No page twice, and nothing of them stays listed.
const withArchive = {workspace_registry: {version: 1, spaces}};

// Brings back with Reopen Closed Tab from `keep` until `names` are open, then checks `expected` and that no record of
// them is left.
async function rejoins(tab, names, presses, expected) {
  for (let press = 0; press < presses; press++) {
    const open = (await tab.tabs()).length;
    await tab.show('keep');
    await tab.press('reopen', 'keep');
    await tab.until(async () => (await tab.tabs()).length > open, `Press ${press + 1} brought nothing back`);
    await pause(900);
  }
  await tab.until(async () => expected(await tab.tabs()), 'Not rejoined: ' + names.join()).catch(async error => {
    throw new Error(error.message + ' ' + brief(await tab.tabs()));
  });
  const all = await tab.tabs();
  assert.ok(expected(all), brief(all));
  // (The blank tabs a restart leaves are not among them.)
  for (const name of names)
    assert.ok(all.filter(t => t.page === name).length <= 1, 'A page is open twice: ' + brief(all));
  assert.deepEqual(await listedTimes(tab, names), Object.fromEntries(names.map(n => [n, 0])),
    'Still listed: ' + JSON.stringify(await tab.recentlyClosed()));
}

// `one` and `two` are a split view of their own, whichever is first.
function pairedAlone(all, one, two) {
  const [a, b] = [one, two].map(name => all.find(t => t.page === name));
  return a && b && a.split !== -1 && a.split === b.split && all.filter(t => t.split === a.split).length === 2;
}

// The pages `gone`, closed out of a Today split view of `size` pages.
async function pageOutOfSplit(folder, size, ...gone) {
  const {tab, names} = await todaySplit(folder, size);
  try {
    for (const page of gone) {
      await tab.remove(page);
      await pause(700);
    }
    return {tab, names};
  } catch (error) {
    await tab.stop();
    throw error;
  }
}

const rejoinCases = [
  ...[2, 3, 4].map(size => [`A page closed out of a split view of ${size} comes back into it with Reopen Closed Tab`,
    async folder => {
      const {tab, names} = await pageOutOfSplit(folder, size, 'two');
      try {
        await rejoins(tab, names, 1, all => inOneSplit(all, names));
      } finally {
        await tab.stop();
      }
    }, withArchive]),
  ['Pages closed one by one out of a split view of three come back into it, each in its place', async folder => {
    const {tab, names} = await pageOutOfSplit(folder, 3, 'two', 'three');
    try {
      await rejoins(tab, names, 2, all => inOneSplit(all, names));
    } finally {
      await tab.stop();
    }
  }, withArchive],
  ['A page brought back alone from a closed split view is joined by the others', async folder => {
    const {tab, names} = await closedSplit(folder, 3);
    try {
      await restoreAlone(tab, names, (await listsPages(tab, names, 'after the close'))[1]);
      await rejoins(tab, names, 1, all => inOneSplit(all, names));
    } finally {
      await tab.stop();
    }
  }, withArchive],
  // A page that closed after the others had left its split view held no note of it, and one that closed when only two were left named
  // only those two: bringing a page back alone could leave records that no longer name it, so that Reopen Closed Tab restored what was
  // left as tabs of their own. Every page now keeps the longest note of the split view (a pair, and a split view of three, with each
  // of its pages brought back alone).
  ...[[2, ['first', 'second']], [3, ['first', 'second', 'third']]].flatMap(([size, which]) => which.map((name, alone) =>
    [`The pages left over when the ${name} page of a split view of ${size} is brought back alone rejoin it`, async folder => {
      const {tab, names} = await closedSplit(folder, size);
      try {
        await restoreAlone(tab, names, (await listsPages(tab, names, 'after the close'))[alone]);
        await rejoins(tab, names, 1, all => inOneSplit(all, names));
      } finally {
        await tab.stop();
      }
    }, withArchive])),
  ['With its open page in another split view, the missing pages come back as a split view of their own',
    async folder => {
      const {tab, names} = await closedSplit(folder, 3);
      try {
        await restoreAlone(tab, names, (await listsPages(tab, names, 'after the close'))[0]);
        await tab.split('one', 'keep');
        await pause(700);
        await rejoins(tab, names, 1, all => pairedAlone(all, 'one', 'keep') && inOneSplit(all, ['two', 'three']));
      } finally {
        await tab.stop();
      }
    }, withArchive],
  ['With its open page in another window, the missing pages come back as a split view of their own', async folder => {
    const {tab, names} = await closedSplit(folder, 3);
    try {
      await restoreAlone(tab, names, (await listsPages(tab, names, 'after the close'))[0]);
      await tab.worker(`chrome.tabs.query({}).then(ts => chrome.windows.create(
        {tabId: ts.find(t => new URL(t.url).pathname === '/one').id}))`);
      await tab.until(async () => (await windows(tab)).length === 2, 'No second window');
      await pause(700);
      await rejoins(tab, names, 1, all => inOneSplit(all, ['two', 'three']) &&
        all.find(t => t.page === 'one').split === -1 &&
        all.find(t => t.page === 'two').window === all.find(t => t.page === 'keep').window &&
        all.find(t => t.page === 'one').window !== all.find(t => t.page === 'keep').window);
    } finally {
      await tab.stop();
    }
  }, withArchive],
  ['With one missing page and its partner in another window, it comes back as a tab', async folder => {
    const {tab, names} = await pageOutOfSplit(folder, 2, 'two');
    try {
      await tab.worker(`chrome.tabs.query({}).then(ts => chrome.windows.create(
        {tabId: ts.find(t => new URL(t.url).pathname === '/one').id}))`);
      await tab.until(async () => (await windows(tab)).length === 2, 'No second window');
      await pause(700);
      await rejoins(tab, ['two'], 1, all => all.find(t => t.page === 'two')?.split === -1 &&
        all.find(t => t.page === 'two').window === all.find(t => t.page === 'keep').window);
    } finally {
      await tab.stop();
    }
  }, withArchive],
  ['After a crash while "Leave site?" is up, Reopen Closed Tab joins the missing pages to the one that stayed',
    async folder => {
      let tab = (await todaySplit(folder, 3, ['beside'])).tab;
      try {
        await tab.protect('three');
        // With a page outside it selected too, the split view closes by Chromium's own route: a page that stays
        // does not keep the others open.
        await tab.select(['one', 'two', 'three', 'beside']);
        await tab.press('closeTab', 'one');
        await tab.asked('three');
        await tab.until(async () => !(await tab.tabs()).some(t => ['one', 'two'].includes(t.page)),
          'The other pages did not close');
        // The session and the closed tabs reach their files.
        await pause(7000);
        await tab.crash();
        tab = await start(folder);
        await tab.until(async () => (await tab.tabs()).some(t => t.page === 'three') &&
          (await tab.recentlyClosed()).length, 'The session did not come back', 20000);
        await pause(1500);
        const before = (await tab.tabs()).map(t => t.page);
        assert.ok(!before.includes('one') && !before.includes('two'), 'Came back by itself: ' + before);
        await rejoins(tab, ['one', 'two', 'three'], 1, all => inOneSplit(all, ['one', 'two', 'three']));
      } finally {
        await tab.stop();
      }
    }, withArchive],
];

// A page that closes itself (window.close()) takes no page alone out of a pinned split view: the split view closes as
// one, as when the person closes a page of it. A Today split view's page still closes alone.
const ownCloseCases = [
  ['A page of a pinned split view that closes itself leaves the split view pinned and whole', async folder => {
    const tab = await start(folder);
    try {
      await splitOfTwo(tab);
      await tab.show('one');
      await tab.evaluate('one', 'setTimeout(() => window.close(), 50); true', true);
      await pause(1500);
      await unloadedWhole(tab, ['one', 'two'], 'after window.close()');
      assert.deepEqual(await listedTimes(tab, ['one', 'two']), {one: 0, two: 0},
        JSON.stringify(await tab.recentlyClosed()));
    } finally {
      await tab.stop();
    }
  }],
  ['A pinned split view page that closes itself unloads, and the other page, which would ask, stays loaded', async folder => {
    const tab = await start(folder);
    try {
      await splitOfTwo(tab);
      await tab.show('one');
      await tab.protect('two');
      await tab.evaluate('one', 'setTimeout(() => window.close(), 50); true', true);
      await tab.until(async () => (await tab.tabs()).find(t => t.page === 'one').discarded, 'one did not unload');
      await pause(700);
      await wholePinnedSplit(tab, ['one', 'two'], 'after window.close()');
      assert.ok(!(await tab.tabs()).find(t => t.page === 'two').discarded && !await tab.prompted('two'), brief(await tab.tabs()));
    } finally {
      await tab.stop();
    }
  }],
  ['A Today split view page that closes itself closes alone, as before', async folder => {
    const {tab} = await todaySplit(folder, 3);
    try {
      await tab.show('two');
      await tab.evaluate('two', 'setTimeout(() => window.close(), 50); true', true);
      await tab.until(async () => !(await tab.tabs()).some(t => t.page === 'two'), 'two did not close');
      await pause(700);
      assert.ok(inOneSplit(await tab.tabs(), ['one', 'three']), brief(await tab.tabs()));
    } finally {
      await tab.stop();
    }
  }],
];

const cases = [
  ['Closing the last pinned split leaves both pins unloaded on a blank Space', async folder => {
    const tab = await start(folder);
    try {
      await tab.first('one');
      await tab.open('two');
      await tab.pinnedSplit('one', 'two');
      await tab.press('closeTab', 'one');
      await unloadedWhole(tab, ['one', 'two'], 'after closing the last split');
      const open = (await tab.tabs()).filter(t => !t.discarded);
      assert.deepEqual(open.map(t => [t.page, t.active]), [['chrome://crescent-start/?blank', true]]);
    } finally {
      await tab.stop();
    }
  }],
  ['Quit while both pages run their unload handlers keeps the pinned split view', folder =>
    quitWhileLeaving(folder, {beforeunload: 300, pagehide: 1500}, false)],
  ['Quit asked twice while both pages run their unload handlers keeps it', folder =>
    quitWhileLeaving(folder, {beforeunload: 300, pagehide: 1500}, true)],
  ['A quit cancelled while both pages run their unload handlers leaves the split view whole', async folder => {
    const tab = await start(folder);
    try {
      await splitOfTwo(tab);
      for (const page of ['one', 'two']) await tab.evaluate(page, slowHandlers(page, {beforeunload: 100, pagehide: 800}));
      await tab.protect('other');
      seen.length = 0;
      await tab.press('closeTab', 'one');
      await tab.until(async () => ['one', 'two'].every(page => seen.includes('hidden=' + page)),
        'The pages did not start their unload handlers', 10000);
      tab.quit();
      await tab.asked('other');
      // Their reports are in by now.
      await pause(2500);
      await tab.answer('other', false);
      // The close asked before the quit finishes: both unload, and both stay pinned.
      await unloadedWhole(tab, ['one', 'two'], 'after the cancelled quit');
    } finally {
      await tab.stop();
    }
  }],
  // By the Close Tab key a page that would ask is asked in silence and stays loaded (crescent/residency_policy.h StaysWhenClosed); only the window's own close asks it aloud.
  ...['quit', 'window close'].map(kind => [`Close Tab leaves a split page that would ask, and a cancelled ${kind} leaves it too`,
    async folder => {
      const tab = await start(folder);
      const left = async when => {
        await tab.until(async () => (await tab.tabs()).find(t => t.page === 'two').discarded, 'The other page did not unload ' + when);
        await pause(700);
        await wholePinnedSplit(tab, ['one', 'two'], when);
        const all = await tab.tabs();
        assert.ok(!all.find(t => t.page === 'one').discarded && all.find(t => t.page === 'other').active, when + ' ' + brief(all));
        assert.ok(!await tab.prompted('one'), 'It asked ' + when);
      };
      try {
        await splitOfTwo(tab);
        await tab.protect('one');
        await tab.press('closeTab', 'one');
        await left('after the first close');
        if (kind === 'quit') tab.quit();
        else await tab.worker(`chrome.windows.getCurrent().then(w => { chrome.windows.remove(w.id).catch(() => {}); })`);
        await tab.asked('one', 'The ' + kind + ' did not ask');
        await tab.answer('one', false);
        await wholePinnedSplit(tab, ['one', 'two'], `after the cancelled ${kind}`);
        await tab.show('one');
        await tab.until(() => tab.evaluate('two', `document.readyState === 'complete'`), 'two did not load again');
        await tab.press('closeTab', 'one');
        await left('after the second close');
      } finally {
        await tab.stop();
      }
    }]),
  ['A late "leave" from the document a page showed before does not close the new page', async folder => {
    // The page is asked by its split view's close while a navigation of it commits: the navigation was begun
    // by another page, whose renderer receives the new document and is busy, so the old document's question is
    // answered after the new one is in the tab. The timing is retried when the answer came first instead.
    const attempts = [];
    for (let attempt = 0; attempt < 6; attempt++) {
      const fresh = await profileFolder();
      const tab = await start(fresh);
      try {
        await tab.first('opener', 'b');
        await tab.evaluate('opener', `window.child = window.open('${address('one', 'a')}', 'asked'); true`, true);
        await tab.until(() => tab.evaluate('one', `document.readyState === 'complete'`), 'one did not load');
        await tab.open('two', 'd');
        await tab.pinnedSplit('one', 'two');
        // Quick for the navigation's own question, slow for the close's.
        await tab.evaluate('one', `let asked = 0; addEventListener('beforeunload', () => {
          navigator.sendBeacon('/seen?asked=' + ++asked);
          if (asked > 1) for (const end = Date.now() + 800; Date.now() < end;) {} }); true`);
        seen.length = 0;
        // The navigation is answered after 400 ms; the opener's renderer, where the new document goes, is busy
        // before that and for a while after, so the document is committed late, while the old one still runs its
        // handler. (Not awaited, and no timer: a page behind others runs its timers late.)
        tab.evaluate('opener', `child.location = '${address('late', 'b')}';
          for (const end = Date.now() + ${1000 + attempt * 50}; Date.now() < end;) {} true`).catch(() => {});
        await tab.until(async () => seen.includes('answered=late'), 'The navigation did not reach the server');
        await pause(150);
        await tab.press('closeTab', 'two');
        await pause(3500);
        const all = await tab.tabs();
        const late = all.find(t => t.page === 'late'), two = all.find(t => t.page === 'two');
        const asked = seen.filter(s => s.startsWith('asked=')).length;
        attempts.push({asked, tabs: all.map(({page, pinned, split, discarded}) => ({page, pinned, split, discarded}))});
        // The close went through before the navigation could commit, or the navigation committed before the
        // close asked: try again with another timing.
        if (asked < 2 || (all.find(t => t.page !== 'two' && t.pinned)?.discarded && two?.discarded)) continue;
        await wholePinnedSplit(tab, ['late', 'two'], 'after the late answer ' + JSON.stringify(attempts));
        assert.ok(late && !late.discarded && !two.discarded, 'A page was unloaded: ' + JSON.stringify(attempts));
        // The close was called off, and the next one runs.
        await tab.press('closeTab', 'two');
        await unloadedWhole(tab, ['late', 'two'], 'after the second close');
        return;
      } finally {
        await tab.stop();
        await removeAfterExit(fresh.directory);
      }
    }
    assert.fail('The navigation never committed before the answer: ' + JSON.stringify(attempts));
  }],
  ...closedCases,
  ...refusedCases,
  ...groupCases,
  ...reopenCases,
  ...recordedCases,
  ...restoredWindowCases,
  ...rejoinCases,
  ...ownCloseCases,
];

const results = [];
const wanted = cases.filter(([check]) => check.includes(filter));
try {
  for (const [check, run, crescent] of wanted) {
    const folder = await profileFolder(typeof crescent === 'function' ? crescent() : crescent);
    try {
      await run(folder);
      results.push({check, pass: true});
    } catch (error) {
      results.push({check, pass: false, error: String(error.message || error)});
    } finally {
      const removed = await removeAfterExit(folder.directory);
      if (!removed.removed) results.at(-1).cleanup = removed.error;
    }
    console.log(JSON.stringify(results.at(-1)));
  }
} finally {
  server.closeAllConnections();
  server.close();
}
const pass = results.length === wanted.length && wanted.length > 0 && results.every(r => r.pass);
await mkdir(dirname(resolve(reportPath)), {recursive: true});
await writeFile(reportPath, JSON.stringify({pass, expected: wanted.length, passed: results.filter(r => r.pass).length,
  checks: results}, null, 2) + '\n');
console.log(`${results.filter(r => r.pass).length}/${wanted.length} cases passed`);
console.log(pass ? 'SPLIT_CLOSE_LIVE_PASS' : 'SPLIT_CLOSE_LIVE_FAIL');
process.exitCode = pass ? 0 : 1;
