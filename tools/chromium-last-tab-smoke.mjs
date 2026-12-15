// Close Tab in an isolated packaged macOS development browser. The shortcut
// commands use CDP function keys with native key codes, as in the Clear Today
// smoke. Headed cases invoke AppKit menus and Views controls in the test process.
// The assertions distinguish the page target, native window and URL.
// node tools/chromium-last-tab-smoke.mjs <packaged binary> [report] [case filter]
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {createServer} from 'node:http';
import {access, mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, onlyLocalHosts, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-',
  resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
const report = resolve(process.argv[3] || 'build/chromium-last-tab-result.json');
const filter = process.argv[4] || '';
const scratch = await mkdtemp(resolve(tmpdir(), 'crescent-last-tab-'));
const library = resolve(scratch, 'pasteboard.dylib');
const menuLibrary = resolve(scratch, 'menu.dylib');
const blank = 'chrome://crescent-start/?blank';
let overlapGate;
let slowResponse;
let startupResponse;
let imageGate;
const server = createServer((request, response) => {
  const name = new URL(request.url, 'http://127.0.0.1').pathname.slice(1);
  if (name === 'unfinished') {
    response.writeHead(200, {'content-type': 'text/html'}).end(
      '<!doctype html><title>unfinished</title>' + (imageGate ? '<img src="/imagegate">' : ''));
    return;
  }
  if (name === 'imagegate' && imageGate) {
    imageGate.response = response;
    return;
  }
  if (name === 'startupgate') {
    startupResponse = response;
    return;
  }
  if (name === 'router') {
    response.writeHead(200, {'content-type': 'text/html;charset=utf-8'}).end(`<!doctype html>
      <title>router</title><script>
        history.replaceState({route: 'home', revision: 1}, '', location.href);
      </script>`);
    return;
  }
  if (name === 'startup' || name === 'hashroute') {
    response.writeHead(200, {'content-type': 'text/html;charset=utf-8'}).end(`<!doctype html>
      <title>startup</title><button onclick="history.back()">Back</button><a href="#details">Details</a>
      <script>
        window.addEventListener('load', () => {
          const gate = new XMLHttpRequest();
          gate.open('GET', '/startupgate', false);
          gate.send();
          ${name === 'hashroute' ? "document.querySelector('a').click()" : "history.pushState({}, '', '#details')"};
        });
      </script>`);
    return;
  }
  if (name === 'slow') {
    slowResponse = response;
    return;
  }
  if (overlapGate && name === 'hold') {
    overlapGate.hold = response;
    return;
  }
  if (overlapGate?.holdSecond && name === 'second') {
    overlapGate.second = response;
    return;
  }
  if (overlapGate && name === 'first') overlapGate.first = true;
  if (!/^[a-z]+$/.test(name)) return response.writeHead(404).end();
  response.writeHead(200, {'content-type': 'text/html;charset=utf-8'});
  response.end('<!doctype html><title>' + name + '</title><h1>' + name + '</h1>');
});
const url = name => 'http://127.0.0.1:' + server.address().port + '/' + name;

const keys = {
  close: [34015, 'F7', 118, 98], window: [34012, 'F10', 121, 109],
  restore: [34028, 'F9', 120, 101], bar: [2150, 'F8', 119, 100],
  pin: [35013, 'F6', 117, 97], space: [2161, 'F5', 116, 96], clear: [2191, 'F4', 115, 118],
};
async function waitFor(check, description, timeout = 10000) {
  const end = Date.now() + timeout;
  let last;
  do {
    try {
      const result = await check();
      if (result) return result;
    } catch (error) { last = error.message; }
    await sleep(100);
  } while (Date.now() < end);
  throw new Error(description + (last ? ' (' + last + ')' : ''));
}

// `legacy` writes the retired "new tab page" and "Start Page shows" settings (0 Start Page, 1 Chromium's, 2 blank)
// into Preferences: no value of them may bring back a page with a logo or a search field.
async function profile(name, spaces, legacy) {
  const path = resolve(scratch, name);
  const downloads = resolve(path, 'downloads');
  await mkdir(resolve(path, 'Default'), {recursive: true});
  await mkdir(downloads);
  await writeFile(resolve(path, 'Local State'), JSON.stringify({crescent: {shortcut_overrides: {
    version: 2, bindings: Object.fromEntries(Object.values(keys).map(([id, , key]) =>
      [id, {key, priority: 'browser', modifiers: 2 | 4}]))}}}));
  await writeFile(resolve(path, 'Default/Preferences'), JSON.stringify({
    download: {default_directory: downloads, prompt_for_download: false},
    savefile: {default_directory: downloads}, session: {restore_on_startup: 1},
    extensions: {ui: {developer_mode: true}},
    crescent: {...(legacy === undefined ? {} : {new_tab_page: legacy, start_page_content: legacy}), ...(spaces ? {workspace_registry: {version: 1,
      spaces: ['Home', 'Work'].map((name, i) => ({name, id: '00000000-0000-4000-8000-00000000000' + (i + 1)}))}} : {})},
  }));
  return path;
}

async function start(path, addresses, extra = [], nativeMenu = false) {
  const dialogs = new Set();
  const navigations = [];
  const log = resolve(path, 'pasteboard.log');
  await writeFile(log, '');
  await rm(resolve(path, 'DevToolsActivePort'), {force: true});
  await rm(resolve(path, 'UIDevToolsActivePort'), {force: true});
  const child = launchTestBrowser(binary, path, resolve(scratch, 'reader'), 'Default', [
    ...(nativeMenu ? ['--lang=en-US'] : ['--headless=new']), '--force-renderer-accessibility', ONLY_LOCAL_HOSTS,
    '--disable-features=MacAppCodeSignClone,DisableLoadExtensionCommandLineSwitch', ...extra,
  ], addresses, {...process.env, DYLD_INSERT_LIBRARIES: nativeMenu ? library + ':' + menuLibrary : library,
    ...(nativeMenu && {CRESCENT_TEST_LAST_TAB_MENU: resolve(path, 'menu.request')}), CRESCENT_TEST_PASTEBOARD_LOG: log,
    CRESCENT_TEST_PASTEBOARD: 'crescent-last-tab-' + process.pid + '-' + Date.now()});
  let cdp;
  let pasteboardReady = false;
  try {
    await waitFor(async () => (await readFile(log, 'utf8')).split('\n').includes(child.pid + ' installed'),
      'Test pasteboard did not confirm installation for the browser process', 15000);
    pasteboardReady = true;
    const endpoint = await waitFor(async () => {
      const [port, pathPart] = (await readFile(resolve(path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      return /^\d+$/.test(port) && pathPart && 'ws://127.0.0.1:' + port + pathPart;
    }, 'No loopback debugger');
    const files = (await exec('lsof', ['-a', '-p', String(child.pid), '-d', 'txt', '-Fn'],
      {maxBuffer: 4 * 1024 * 1024})).stdout;
    assert.ok(files.includes(contents + '/Frameworks/libbase.dylib'), 'Packaged component was not loaded');
    assert.ok(!files.includes('/out/Crescent/'), 'Process loaded code from the compiler output');
    cdp = await connectCDP(endpoint, {onEvent(event) {
      if (event.method === 'Page.frameNavigated' && !event.params.frame.parentId)
        navigations.push({session: event.sessionId, url: event.params.frame.url});
      if (event.method === 'Page.frameStartedNavigating')
        navigations.push({session: event.sessionId, started: event.params.url});
      if (event.method === 'Page.javascriptDialogOpening' && event.params.type === 'beforeunload')
        dialogs.add(event.sessionId);
    }});
  } catch (error) {
    if (pasteboardReady) await child.stop();
    else await child.kill();
    throw error;
  }
  const {send} = cdp;
  const sessions = new Map();
  async function session(id) {
    if (!sessions.has(id)) sessions.set(id, (await send('Target.attachToTarget', {targetId: id, flatten: true})).sessionId);
    return sessions.get(id);
  }
  const targets = async type => (await send('Target.getTargets', {filter: [{}]})).targetInfos.filter(t => t.type === type);
  const find = async address => (await targets('page')).find(t => t.url === address)?.targetId;
  const page = address => waitFor(() => find(address), 'Missing page ' + address);
  async function evaluate(id, expression) {
    const value = await send('Runtime.evaluate', {expression, userGesture: true, returnByValue: true,
      awaitPromise: true}, await session(id));
    assert.ok(!value.exceptionDetails, JSON.stringify(value.exceptionDetails));
    return value.result.value;
  }
  const windowOf = async id => (await send('Browser.getWindowForTarget', {targetId: id})).windowId;
  async function expect(addresses) {
    const matches = async () => {
      const live = (await targets('page')).map(t => t.url).sort();
      assert.deepEqual(live, [...addresses].sort());
      return true;
    };
    await waitFor(matches, 'Wrong set of open pages, expected ' + addresses);
    await sleep(400); // Space filler cleanup runs as a posted task.
    assert.ok(await matches());
  }
  async function press(command, id) {
    const [, key, windowsVirtualKeyCode, nativeVirtualKeyCode] = keys[command];
    const sid = await session(id);
    for (const type of ['rawKeyDown', 'keyUp'])
      send('Input.dispatchKeyEvent', {type, key, code: key, modifiers: 10,
        windowsVirtualKeyCode, nativeVirtualKeyCode}, sid).catch(() => {});
  }
  async function reader(expression) {
    const worker = await waitFor(async () => {
      const target = (await targets('service_worker')).find(t => t.url.endsWith('/reader.js'));
      return target && await evaluate(target.targetId, "typeof chrome !== 'undefined' && !!chrome.tabs") && target;
    }, 'Test extension API unavailable');
    return evaluate(worker.targetId, expression);
  }
  // The empty page: the Space's gradient and nothing else (no logo, title, field, shortcut or notice, ever).
  const emptyPage = `(() => {
    const drawn = [...document.querySelectorAll('body *')].filter(e => e.tagName !== 'SCRIPT').map(e => e.tagName + '#' + e.id);
    const old = ['#page', '#head', '#mark', '#title', '#field', '#tiles', '#tile-list', '#notice'].filter(s => document.querySelector(s));
    return {ready: document.readyState === 'complete' && document.title === 'New Tab',
      text: document.body.innerText.trim(), drawn, old, images: document.images.length,
      gradient: getComputedStyle(document.documentElement).backgroundImage.startsWith('linear-gradient')};
  })()`;
  function assertEmpty(state, where) {
    assert.deepEqual({text: state.text, drawn: state.drawn, old: state.old, images: state.images, gradient: state.gradient},
      {text: '', drawn: [], old: [], images: 0, gradient: true}, 'Not the empty page: ' + where);
  }
  async function loadedBlank(id) {
    await waitFor(async () => (await evaluate(id, emptyPage)).ready, 'Blank appearance did not load');
    assertEmpty(await evaluate(id, emptyPage), id);
  }
  async function closeToBlank(id) {
    const window = await windowOf(id);
    await press('close', id);
    const filler = await waitFor(async () => (await targets('page')).find(t =>
      t.url === blank && t.targetId !== id)?.targetId, 'No replacement blank');
    assert.equal(await windowOf(filler), window);
    await loadedBlank(filler);
    return filler;
  }
  // Page CDP cannot type into a Views text field. UI DevTools addresses the
  // test window's native CommandBarField directly, without system keystrokes.
  async function withViews(action) {
    const port = await waitFor(async () => {
      const text = (await readFile(resolve(path, 'UIDevToolsActivePort'), 'utf8')).trim();
      return /^\d+$/.test(text) && Number(text) > 0 && Number(text) <= 65535 && text;
    }, 'No loopback Views debugger');
    const ui = await connectCDP('ws://127.0.0.1:' + port + '/0');
    try { return await action(ui); }
    finally { ui.close(); }
  }
  async function enterInBar(address) {
    await withViews(async ui => {
      function field(node) {
        if (node.attributes?.some((value, i, attrs) =>
          i % 2 === 0 && value === 'class' && attrs[i + 1] === 'CommandBarField')) return node.nodeId;
        for (const child of node.children || []) {
          const found = field(child);
          if (found) return found;
        }
      }
      const nodeId = await waitFor(async () => field((await ui.send('DOM.getDocument')).root),
        'Open Command Bar did not show a native command field');
      const key = event => ui.send('DOM.dispatchKeyEvent', {nodeId, event: {type: 'keyPressed', flags: 0, ...event}});
      for (const char of address)
        await key({keyCode: 0, code: 0, key: char.codePointAt(0), isChar: true});
      // DomCode::ENTER and DomKey::ENTER from ui/events/keycodes/dom.
      await key({keyCode: 13, code: 0x070028, key: (1 << 22) | 13, isChar: false});
    });
  }
  async function clickFavorite() {
    await withViews(async ui => {
      function tile(node, pinned = false) {
        const attrs = node.attributes || [];
        const cls = attrs[attrs.indexOf('class') + 1];
        if (pinned && cls === 'TabView') return node.nodeId;
        for (const child of node.children || []) {
          const found = tile(child, pinned || cls === 'PinnedTabContainerView');
          if (found) return found;
        }
      }
      const nodeId = await waitFor(async () => {
        const id = tile((await ui.send('DOM.getDocument')).root);
        if (!id) return false;
        // A reparented tile can appear in the tree before its first layout.
        const {boundsInScreen} = await ui.send('DOM.getNodeBoundsInScreen', {nodeId: id});
        return boundsInScreen.height === 44 && boundsInScreen.width > 0 && id;
      }, 'Expected a laid-out 44-point Favorite tile');
      for (const type of ['mousePressed', 'mouseReleased'])
        await ui.send('DOM.dispatchMouseEvent', {nodeId, event: {type, x: 8, y: 8, button: 'left', wheelDirection: 'none'}});
    });
  }
  async function menu(action) {
    const request = resolve(path, 'menu.request');
    await rm(request + '.result', {force: true});
    await writeFile(request, action, {flag: 'wx'});
    const result = await waitFor(() => readFile(request + '.result', 'utf8'), 'No native menu acknowledgement');
    assert.equal(result, 'invoked');
  }
  return {send, session, navigations, evaluate, page, find, menu, clickFavorite, targets, loadedBlank, assertEmpty, emptyPage, windowOf, expect, press, closeToBlank, reader, dialogs, enterInBar,
    readDownload: name => readFile(resolve(path, 'downloads', name), 'utf8'),
    async stop() { cdp.close(); await child.stop(); }};
}

// Check the committed history and the browser command that consumes it.
async function onlyEntry(b, target, tabId, address, {rendererAvailable = true} = {}) {
  const sid = await b.session(target);
  await waitFor(async () => {
    const history = await b.send('Page.getNavigationHistory', {}, sid);
    assert.deepEqual(history.entries.map(e => e.url), [address]);
    assert.equal(history.currentIndex, 0);
    if (rendererAvailable) assert.equal(await b.evaluate(target, 'history.length'), 1);
    return true;
  }, 'Expected exactly one committed entry ' + address);
  const error = await b.reader('chrome.tabs.goBack(' + tabId + ').then(() => null, e => e.message)');
  assert.equal(error, 'Cannot find a next page in history.', 'Back must be disabled');
}

const nativeBar = {nativeMenu: true,
  extra: ['--enable-ui-devtools=0', '--enable-features=ui-debug-tools-enable-synthetic-events']};

function heldNavigation(name, fromBar, run) {
  return [name, async (b, id) => {
    const filler = await b.closeToBlank(id);
    const tab = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
    try {
      if (fromBar) {
        await b.send('Target.activateTarget', {targetId: filler});
        await b.press('bar', filler);
        await b.enterInBar(url('slow'));
      } else {
        await b.reader('chrome.tabs.update(' + tab.id + ', {url:' + JSON.stringify(url('slow')) + '})');
      }
      const response = await waitFor(() => slowResponse, 'Destination never reached the loopback gate');
      await run(b, filler, tab, response);
    } finally {
      if (slowResponse && !slowResponse.writableEnded) slowResponse.end();
      slowResponse = undefined;
    }
  }, fromBar ? nativeBar : {}];
}
const currentTab = (b, id) => b.reader('chrome.tabs.get(' + id + ')');
const addSibling = (b, tab, active) => b.reader('chrome.tabs.create(' +
  JSON.stringify({windowId: tab.windowId, active, url: url('sibling')}) + ')');
async function commitSlow(b, filler, response) {
  response.writeHead(200, {'content-type': 'text/html'}).end('<title>slow</title>');
  await waitFor(() => b.evaluate(filler, "document.title === 'slow'"), 'Held document never committed');
}
async function returnToTab(b, tab) {
  await b.reader('chrome.tabs.update(' + tab.id + ', {active:true})');
  assert.equal((await currentTab(b, tab.id)).active, true);
}

const cases = [
  ['command bar replaces the blank', async (b, id) => {
    const filler = await b.closeToBlank(id);
    await b.expect([blank]);
    await b.send('Target.activateTarget', {targetId: filler});
    await b.press('bar', filler);
    await b.enterInBar(url('next'));
    await waitFor(() => b.evaluate(filler, "document.readyState === 'complete' && document.title === 'next'"),
      'Command-bar destination did not load in the original target');
    await b.expect([url('next')]);
    assert.equal(await b.page(url('next')), filler);
    await onlyEntry(b, filler, await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0].id)'), url('next'));
    const nextBlank = await b.closeToBlank(filler);
    await b.reader("chrome.bookmarks.create({parentId: '1', title: 'Last Tab Smoke Bookmark', url: " +
      JSON.stringify(url('bookmark')) + "})");
    await b.menu('bookmark');
    const bookmarked = await b.page(url('bookmark'));
    assert.equal(bookmarked, nextBlank);
    await onlyEntry(b, bookmarked, await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0].id)'), url('bookmark'));
  }, {nativeMenu: true, extra: ['--enable-ui-devtools=0', '--enable-features=ui-debug-tools-enable-synthetic-events']}],
  heldNavigation('command-bar navigation consumes the blank after switching tabs', true, async (b, filler, tab, response) => {
    const sibling = await addSibling(b, tab, true);
    assert.equal((await currentTab(b, sibling.id)).active, true);
    await commitSlow(b, filler, response);
    assert.equal((await currentTab(b, sibling.id)).active, true, 'A must commit in the background');
    await returnToTab(b, tab);
    await onlyEntry(b, filler, tab.id, url('slow'));
  }),
  heldNavigation('held navigation with pin', true, async (b, filler, tab, response) => {
    await b.press('pin', filler);
    await waitFor(async () => (await currentTab(b, tab.id)).pinned, 'Pin command did not take effect during the load');
    await commitSlow(b, filler, response);
    assert.equal((await currentTab(b, tab.id)).pinned, true);
    await onlyEntry(b, filler, tab.id, url('slow'));
  }),
  heldNavigation('held navigation with split', false, async (b, filler, tab, response) => {
    const sibling = await addSibling(b, tab, false);
    await b.reader('chrome.tabs.createSplit([' + tab.id + ',' + sibling.id + '])');
    const splitId = (await currentTab(b, tab.id)).splitViewId;
    assert.ok(Number.isInteger(splitId) && splitId >= 0);
    assert.equal((await currentTab(b, sibling.id)).splitViewId, splitId);
    await commitSlow(b, filler, response);
    assert.equal((await currentTab(b, tab.id)).splitViewId, splitId);
    await onlyEntry(b, filler, tab.id, url('slow'));
  }),
  heldNavigation('held navigation with error after switching tabs', false, async (b, filler, tab, response) => {
    const sibling = await addSibling(b, tab, true);
    assert.equal((await currentTab(b, sibling.id)).active, true);
    const listener = createServer();
    await new Promise((ok, bad) => { listener.once('error', bad); listener.listen(0, '127.0.0.1', ok); });
    const failed = 'http://127.0.0.1:' + listener.address().port + '/unreachable';
    await new Promise(ok => listener.close(ok));
    response.writeHead(302, {location: failed}).end();
    const sid = await b.session(filler);
    await waitFor(async () => (await b.send('Page.getFrameTree', {}, sid)).frameTree.frame.unreachableUrl === failed,
      'No committed network error document for the failed URL');
    assert.equal((await currentTab(b, sibling.id)).active, true);
    await returnToTab(b, tab);
    await onlyEntry(b, filler, tab.id, failed);
  }),
  ...['cancel', 'download'].map(outcome => heldNavigation('held navigation with ' + outcome, false,
    async (b, filler, tab, response) => {
      if (outcome === 'cancel') {
        // A 204 response cancels the navigation without committing a document.
        response.writeHead(204).end();
      } else {
        response.writeHead(200, {'content-type': 'application/octet-stream',
          'content-disposition': 'attachment; filename="fixture.txt"'}).end('synthetic download');
        await waitFor(async () => await b.readDownload('fixture.txt') === 'synthetic download',
          'Download did not finish in the disposable Profile');
      }
      await waitFor(async () => !(await currentTab(b, tab.id)).pendingUrl, 'Non-committing load remained pending');
      await b.loadedBlank(filler);
      await onlyEntry(b, filler, tab.id, blank);
      await b.press('close', filler);
      await b.expect([]);
      const records = await b.reader('chrome.sessions.getRecentlyClosed()');
      assert.deepEqual(records.map(e => e.tab?.url), [url('one')]);
    })),
  ['reopen restores the page in its window', async (b, id) => {
    const window = await b.windowOf(id);
    await b.press('restore', await b.closeToBlank(id));
    await b.expect([url('one')]);
    assert.equal(await b.windowOf(await b.page(url('one'))), window);
  }],
  ['second close and Recently Closed', async (b, id) => {
    const filler = await b.closeToBlank(id);
    const recent = () => b.reader('chrome.sessions.getRecentlyClosed().then(es => es.map(e => e.tab?.url ?? e.window.tabs.map(t => t.url)))');
    await waitFor(async () => (await recent()).includes(url('one')), 'No recent page');
    assert.deepEqual(await recent(), [url('one')]);
    await b.press('close', filler);
    await b.expect([]);
    assert.deepEqual(await b.reader('chrome.windows.getAll()'), []);
    assert.deepEqual(await recent(), [url('one')]);

  }],
  ...['no legacy setting', 'legacy Start Page setting', 'legacy Chromium page setting', 'legacy Blank page setting'].map((setting, index) => [
    'Home keeps the page behind it in Recently Closed (' + setting + ')', async (b, id) => {
    await b.send('Target.createTarget', {url: url('sibling'), background: true});
    await b.send('Target.activateTarget', {targetId: id});
    await b.menu('home');
    await b.page('chrome://newtab/');
    const sid = await b.session(id);
    const previous = await waitFor(async () => {
      const history = await b.send('Page.getNavigationHistory', {}, sid);
      return history.currentIndex === 1 && history;
    }, 'Home did not commit in the original tab');
    assert.equal(previous.currentIndex, 1);
    assert.equal(previous.entries.length, 2);
    assert.equal(previous.entries[0].url, url('one'));
    await b.press('close', id);
    await b.expect([url('sibling')]);
    const recent = await b.reader('chrome.sessions.getRecentlyClosed()');
    assert.ok(recent[0]?.tab, 'Home tab missing from Recently Closed');
    assert.equal(recent[0].tab.url, 'chrome://newtab/');
    const restored = await b.reader('chrome.sessions.restore(' + JSON.stringify(recent[0].tab.sessionId) + ')');
    await b.page('chrome://newtab/');
    await b.reader('chrome.tabs.goBack(' + restored.tab.id + ')');
    const real = await b.page(url('one'));
    const recovered = await waitFor(async () => {
      const history = await b.send('Page.getNavigationHistory', {}, await b.session(real));
      return history.currentIndex === 0 && history;
    }, 'Restored tab did not finish navigating Back');
    assert.equal(recovered.currentIndex, 0);
    assert.equal(recovered.entries.length, 2);
  }, {nativeMenu: true, legacy: index === 0 ? undefined : index - 1}]),
  ['sidebar Favorite selects its own page beside the generated blank', async (b, id) => {
    const filler = await b.closeToBlank(id);
    const empty = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
    const {targetId: favorite} = await b.send('Target.createTarget', {newWindow: true, url: url('favorite')});
    await waitFor(() => b.evaluate(favorite, "document.title === 'favorite'"), 'Favorite page did not load');
    await b.send('Target.activateTarget', {targetId: favorite});
    await b.menu('favorite');
    const pin = await waitFor(() => b.reader('chrome.tabs.query({pinned:true}).then(ts => ts[0])'),
      'Favorite command did not pin the page');
    await b.reader('chrome.tabs.move(' + pin.id + ', {index:0, windowId:' + empty.windowId + '})');
    await b.reader('chrome.tabs.update(' + empty.id + ', {active:true})');
    // Moving across windows preserves the Favorite metadata. Re-pin the tab
    // in the destination to put its tile back in the sidebar.
    const moved = await b.reader('chrome.tabs.update(' + pin.id + ', {pinned:true})');
    assert.ok(moved.pinned && !moved.active, 'Favorite must be a background pin before the click');
    await b.clickFavorite();
    await waitFor(() => b.reader('chrome.tabs.get(' + pin.id + ').then(t => t.active)'), 'Favorite click did not select its tab');
    await onlyEntry(b, favorite, pin.id, url('favorite'));
    assert.notEqual(favorite, filler);
    await waitFor(async () => !(await b.targets('page')).some(t => t.targetId === filler || t.url === blank),
      'Favorite left the generated blank open');
  }, {nativeMenu: true, extra: ['--enable-ui-devtools=0', '--enable-features=ui-debug-tools-enable-synthetic-events']}],
  ...['browser', 'extension', 'command bar then extension', 'held second response'].map(route => ['overlapping navigations preserve both commits and Back (' +
    route + ')', async (b, id) => {
    const filler = await b.closeToBlank(id);
    const tab = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
    const sid = await b.session(filler);
    await b.send('Page.enable', {}, sid);
    const {targetId: helper} = await b.send('Target.createTarget', {url: url('helper'), newWindow: true});
    await waitFor(() => b.evaluate(helper, "document.title === 'helper'"), 'Helper did not load');
    // Block the first destination's renderer on a loopback response. The
    // browser and the extension worker can still start the second navigation.
    overlapGate = {holdSecond: route === 'held second response'};
    try {
      await b.evaluate(helper, "setTimeout(() => {const x = new XMLHttpRequest(); x.open('GET', '/hold', false); x.send()}, 0); true");
      await waitFor(() => overlapGate.hold, 'First renderer did not reach its gate');
      const second = url('second').replace('127.0.0.1', 'second.test');
      const update = address => b.reader('chrome.tabs.update(' + tab.id + ', {url:' + JSON.stringify(address) + '})');
      // Chromium increments this browser-process histogram in ReadyToCommitNavigation.
      // A is the only new main-frame navigation in this isolated browser until B starts.
      const readyCount = async () => (await b.send('Browser.getHistogram',
        {name: 'Navigation.IsSameSiteInstance.MainFrame'})).histogram.count;
      const beforeA = await readyCount();
      if (route === 'command bar then extension') {
        await b.send('Target.activateTarget', {targetId: filler});
        await b.press('bar', filler);
        await b.enterInBar(url('first'));
      } else {
        await update(url('first'));
      }
      await waitFor(() => overlapGate.first, 'First navigation never received its response');
      await waitFor(async () => await readyCount() > beforeA, 'A did not reach the commit stage');
      // The protocol resolves Page.navigate at commit. Keep the request
      // outstanding until the first renderer can complete its commit.
      const secondRequest = route === 'extension' || route === 'command bar then extension'
        ? update(second) : b.send('Page.navigate', {url: second}, sid);
      secondRequest.catch(() => {}); // Observed below after releasing the gate.
      await waitFor(() => b.navigations.some(n => n.session === sid && n.started === second),
        'Second navigation did not begin while first renderer was blocked');
      assert.ok(!b.navigations.some(n => n.session === sid && n.url === url('first')), 'First page already committed');
      overlapGate.hold.end('release');
      if (overlapGate.holdSecond) {
        await waitFor(() => overlapGate.second, 'Second response did not reach its gate');
        await waitFor(() => b.navigations.some(n => n.session === sid && n.url === url('first')),
          'First page did not commit with B held');
        // Page script execution is suspended during the pending cross-site navigation.
        await onlyEntry(b, filler, tab.id, url('first'), {rendererAvailable: false});
        overlapGate.second.writeHead(200, {'content-type': 'text/html'}).end('<title>second</title>');
      }
      await secondRequest;
      assert.equal(await b.page(second), filler);
      await waitFor(() => b.evaluate(filler, "document.title === 'second'"), 'Second response did not load');
      await waitFor(() => b.navigations.some(n => n.session === sid && n.url === second), 'Second page did not commit');
      assert.deepEqual(b.navigations.filter(n => n.session === sid && n.url).map(n => n.url), [url('first'), second], 'both navigations committed');
      await waitFor(async () => {
        const history = await b.send('Page.getNavigationHistory', {}, sid);
        assert.deepEqual(history.entries.map(e => e.url), [url('first'), second]);
        assert.equal(history.currentIndex, 1);
        assert.equal(await b.evaluate(filler, 'history.length'), 2);
        return true;
      }, 'The renderer did not receive the pruned history length');
      if (route === 'extension' || route === 'command bar then extension') {
        // Extension updates are renderer-initiated. Chromium's toolbar Back
        // intervention can skip A when B starts before A can be activated.
        await b.evaluate(filler, 'history.back(); true');
      } else {
        await b.reader('chrome.tabs.goBack(' + tab.id + ')');
      }
      assert.equal(await b.page(url('first')), filler);
      assert.equal((await b.send('Page.getNavigationHistory', {}, sid)).currentIndex, 0);
      await b.evaluate(filler, 'history.forward(); true');
      await waitFor(() => b.evaluate(filler, "document.title === 'second'"), 'Forward did not return to B');
      await b.reader('chrome.tabs.remove(' + tab.id + ')');
      const closed = await waitFor(() => b.reader('chrome.sessions.getRecentlyClosed().then(es => es.find(e => e.tab?.url === ' +
        JSON.stringify(second) + ')?.tab)'), 'No Recently Closed record for B');
      await b.reader('chrome.sessions.restore(' + JSON.stringify(closed.sessionId) + ')');
      const restored = await b.page(second);
      assert.notEqual(restored, filler);
      const restoredHistory = await b.send('Page.getNavigationHistory', {}, await b.session(restored));
      assert.deepEqual(restoredHistory.entries.map(e => e.url), [url('first'), second]);
      assert.equal(restoredHistory.currentIndex, 1, 'Restored tab must have B selected');
    } finally {
      if (overlapGate.hold && !overlapGate.hold.writableEnded) overlapGate.hold.end('release');
      if (overlapGate.second && !overlapGate.second.writableEnded) overlapGate.second.end();
      overlapGate = undefined;
    }
  }, {nativeMenu: route === 'command bar then extension', extra: [...nativeBar.extra, '--process-per-site', onlyLocalHosts(['MAP second.test 127.0.0.1'])]}]),
  ['extension navigation consumes only the generated blank', async (b, id) => {
    const filler = await b.closeToBlank(id);
    const extensionTab = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
    await b.reader('chrome.tabs.update(' + extensionTab.id + ', {url:' + JSON.stringify(url('extension')) + '})');
    assert.equal(await b.page(url('extension')), filler);
    await onlyEntry(b, filler, extensionTab.id, url('extension'));

    // This identical URL was opened explicitly, so its own history survives.
    const {targetId: typed} = await b.send('Target.createTarget', {url: blank});
    await b.loadedBlank(typed);
    await b.send('Page.navigate', {url: url('forward')}, await b.session(typed));
    await b.page(url('forward'));
    const typedHistory = await b.send('Page.getNavigationHistory', {}, await b.session(typed));
    assert.deepEqual(typedHistory.entries.map(e => e.url), [blank, url('forward')]);
    await b.send('Page.navigateToHistoryEntry', {entryId: typedHistory.entries[0].id}, await b.session(typed));
    await b.loadedBlank(typed);
    await b.press('close', typed);
    await b.expect([url('extension')]);
    const recent = await b.reader('chrome.sessions.getRecentlyClosed()');
    assert.equal(recent[0].tab.url, blank);
  }],
  ...[true, false].map(leave => ['beforeunload ' + (leave ? 'Leave' : 'Cancel'), async (b, id) => {
    const sid = await b.session(id);
    await b.send('Page.enable', {}, sid);
    await b.evaluate(id, "window.onbeforeunload = e => {e.preventDefault(); e.returnValue = '';}; true");
    await b.press('close', id);
    await waitFor(() => b.dialogs.has(sid), 'No beforeunload prompt');
    await b.expect([url('one'), blank]);
    await b.send('Page.handleJavaScriptDialog', {accept: leave}, sid);
    await b.expect([leave ? blank : url('one')]);
  }]),
  ['two windows, explicit close window', async (b, id) => {
    const {targetId} = await b.send('Target.createTarget', {newWindow: true, url: url('two')});
    assert.notEqual(await b.windowOf(id), await b.windowOf(targetId));
    const filler = await b.closeToBlank(targetId);
    await b.expect([url('one'), blank]);
    await b.press('window', filler);
    await b.expect([url('one')]);
  }],
  ['closing a Today tab selects its surviving sibling', async (b, id) => {
    const {targetId} = await b.send('Target.createTarget', {url: url('two')});
    await b.page(url('two'));
    await b.press('close', targetId);
    await b.expect([url('one')]);
    assert.equal(await b.page(url('one')), id);
    assert.equal(await b.evaluate(id, 'document.visibilityState'), 'visible');
  }],
  ...[undefined, 0, 1, 2].map(legacy => ['an ordinary new tab is the empty page and removes the last-page blank (legacy setting ' + legacy + ')', async (b, id) => {
    await b.closeToBlank(id);
    const {targetId} = await b.send('Target.createTarget', {url: 'chrome://newtab/'});
    await b.expect(['chrome://newtab/']);
    assert.equal(await b.page('chrome://newtab/'), targetId);
    await waitFor(async () => (await b.evaluate(targetId, 'location.href')).startsWith('chrome://crescent-start/'),
      'The new tab did not load the empty page');
    await b.loadedBlank(targetId);
    assert.ok(!/^chrome:\/\/new-tab-page/.test(await b.evaluate(targetId, 'location.href')), 'Chromium\'s page loaded');
  }, {legacy}]),
  ['the old Start Page can never be drawn, however the page is reached or told to look', async (b, id) => {
    const colors = {top: '#112233', bottom: '#223344', text: '#ffffff', panel: '#111111', line: '#222222', placeholder: '#333333', accent: '#444444'};
    const everything = {title: 'Home', mode: 'spectrum', blank: false, barWidth: 720, fraction: 0.28, tilesLabel: 'Favorites',
      notice: {title: 'Private window', body: 'What this window keeps'}, look: {colors, radius: 12, chamfer: true, dark: false}};
    const infos = [undefined, {}, {blank: true}, {...everything}, {...everything, blank: true, look: {colors, dark: true}},
      {title: '<img src=x onerror=1>', look: {colors: {top: 'red'}}}];
    for (const address of ['chrome://crescent-start/', 'chrome://crescent-start/?blank', 'chrome://crescent-start/?mono',
        'chrome://crescent-start/?title=Home&notice=1', 'chrome://crescent-start/#field']) {
      const {targetId} = await b.send('Target.createTarget', {url: address});
      try {
        await waitFor(async () => (await b.evaluate(targetId, b.emptyPage)).ready, 'Empty page did not load: ' + address);
        for (const info of infos) {
          await b.evaluate(targetId, 'window.cr.webUIListenerCallback("start-page-changed", ' + JSON.stringify(info ?? null) + '); true');
          // The Space's colours may come, but nothing else shows.
          b.assertEmpty(await b.evaluate(targetId, b.emptyPage), address + ' ' + JSON.stringify(info));
        }
        // The page never carries its old markup or code, so nothing can bring it back.
        const source = await b.evaluate(targetId, 'document.documentElement.outerHTML');
        for (const word of ['id="field"', 'id="mark"', 'id="title"', 'id="tiles"', 'id="notice"', 'Search or Enter URL'])
          assert.ok(!source.includes(word), 'Old Start Page markup: ' + word);
      } finally { await b.send('Target.closeTarget', {targetId}).catch(() => {}); }
    }
  }],
  ['pin remains when Today closes', async (b, id) => {
    await b.press('pin', id);
    await waitFor(() => b.reader('chrome.tabs.query({pinned:true}).then(ts => ts.length === 1)'), 'Tab was not pinned');
    const {targetId} = await b.send('Target.createTarget', {url: url('two')});
    await b.press('close', targetId);
    await b.expect([url('one')]);
    await b.press('close', id);
    await waitFor(() => b.reader('chrome.tabs.query({pinned:true}).then(ts => ts.length === 1 && ts[0].discarded)'), 'Last pin did not unload');
    const filler = await b.page(blank);
    await b.loadedBlank(filler);
    // Use this empty Space for another Today tab, then close that tab. The
    // saved pin should still be discarded, even with no other open page.
    await b.send('Page.navigate', {url: url('later')}, await b.session(filler));
    const empty = await b.closeToBlank(await b.page(url('later')));
    const pins = await b.reader('chrome.tabs.query({pinned:true})');
    assert.equal(pins.length, 1);
    assert.ok(pins[0].discarded && !pins[0].active);
    // A second Close Tab closes this empty window without selecting a pin.
    const windowId = pins[0].windowId;
    await b.send('Target.createTarget', {newWindow: true, url: url('otherwindow')});
    await b.send('Target.activateTarget', {targetId: empty});
    await b.press('close', empty);
    await waitFor(() => b.reader('chrome.windows.getAll().then(ws => ws.every(w => w.id !== ' +
      windowId + '))'), 'Second Close Tab did not close the empty window');
  }],
  ...['incognito', 'guest'].map(mode => ['Clear Today in a ' + mode + ' window leaves the empty page, with no notice', async (b, id) => {
    await b.press('clear', id);
    const replacement = await b.page('chrome://newtab/');
    await b.loadedBlank(replacement);
  }, {extra: ['--' + mode]}]),
  ['closing the last page in another Space leaves it blank', async (b, id) => {
    await b.press('space', id);
    const filler = await b.page('chrome://newtab/');
    await b.send('Page.navigate', {url: url('two')}, await b.session(filler));
    await b.press('close', await b.page(url('two')));
    await b.expect([url('one'), blank]);
    await b.loadedBlank(await b.page(blank));
  }, {spaces: true}],
  ...['close', 'clear'].map(command => [command + ' Today selects a loaded pin past a discarded pin', async (b, id) => {
    await b.press('pin', id);
    await waitFor(() => b.reader('chrome.tabs.query({pinned:true}).then(ts => ts.length === 1)'), 'First pin missing');
    const second = await b.reader('chrome.tabs.create({url:' + JSON.stringify(url('dormant')) + '})');
    const dormant = await b.page(url('dormant'));
    await waitFor(() => b.evaluate(dormant, "document.readyState === 'complete' && document.title === 'dormant'"),
      'The second page did not commit before pinning');
    await b.press('pin', dormant);
    await waitFor(async () => (await currentTab(b, second.id)).pinned, 'Second pin missing');
    await b.press('close', dormant);
    const dormantPin = () => b.reader('chrome.tabs.query({pinned:true}).then(ts => ts.find(t => t.url === ' +
      JSON.stringify(url('dormant')) + '))');
    await waitFor(async () => (await dormantPin())?.discarded, 'Second pin did not unload');
    await b.reader('chrome.tabs.create({url:' + JSON.stringify(url('today')) + '})');
    const today = await b.page(url('today'));
    await waitFor(() => b.evaluate(today, "document.title === 'today'"), 'Today page did not commit');
    await b.press(command, today);
    await waitFor(() => b.reader('chrome.tabs.query({active:true}).then(ts => ts[0].url === ' +
      JSON.stringify(url('one')) + ')'), 'Loaded pin did not become active');
    assert.ok((await dormantPin()).discarded);
  }]),
  ['closing Today selects a loaded Favorite from another Space', async (b, id) => {
    await b.send('Target.activateTarget', {targetId: id});
    await b.menu('favorite');
    const favorite = await waitFor(() => b.reader('chrome.tabs.query({pinned:true}).then(ts => ts[0])'),
      'Favorite command did not pin the page');
    await b.press('space', id);
    const space = await b.page('chrome://newtab/');
    await b.send('Page.navigate', {url: url('today')}, await b.session(space));
    await b.press('close', await b.page(url('today')));
    await b.expect([url('one')]);
    assert.ok((await currentTab(b, favorite.id)).active);
  }, {spaces: true, nativeMenu: true}],
  ['blank Space stays empty while its theme is delayed', async (b, id) => {
    const filler = await b.closeToBlank(id);
    const sid = await b.session(filler);
    await b.send('Page.enable', {}, sid);
    await b.send('Page.addScriptToEvaluateOnNewDocument', {source: `
      window.cr = {};
      Object.defineProperty(window.cr, 'webUIResponse', {
        set() {}, get() { return () => { window.themeHeld = true; }; }
      });
      Object.defineProperty(window.cr, 'webUIListenerCallback', {
        set() {}, get() { return () => {}; }
      });`}, sid);
    await b.send('Page.reload', {}, sid);
    await waitFor(() => b.evaluate(filler, 'window.themeHeld'), 'The page did not ask for its theme');
    await b.loadedBlank(filler);
  }],
  ['script closes its own tab beside a page and alone', async (b, id) => {
    async function child() {
      await b.evaluate(id, "window.open(" + JSON.stringify(url('child')) + ", '_blank'); true");
      const child = await b.page(url('child'));
      assert.equal(await b.windowOf(child), await b.windowOf(id));
      return child;
    }
    await b.evaluate(await child(), 'setTimeout(() => window.close(), 0); true');
    await b.expect([url('one')]);
    const last = await child();
    await b.send('Target.activateTarget', {targetId: id});
    await b.press('close', id);
    await b.expect([url('child')]);
    const window = await b.windowOf(last);
    await b.evaluate(last, 'setTimeout(() => window.close(), 0); true');
    await b.expect([blank]);
    const empty = await b.page(blank);
    assert.equal(await b.windowOf(empty), window);

    await b.send('Page.navigate', {url: url('extension')}, await b.session(empty));
    await b.page(url('extension'));
    const tab = await b.reader('chrome.tabs.query({active: true}).then(ts => ts[0])');
    assert.equal(tab.url, url('extension'));
    await b.reader('chrome.tabs.remove(' + tab.id + ')');
    await b.expect([blank]);
    assert.equal(await b.windowOf(await b.page(blank)), window);
  }],
  ['private window closes', async (b, id) => {
    await b.press('close', id);
    await b.expect([]);
  }, {extra: ['--incognito']}],
  ['popup closes', async (b, id) => {
    await b.evaluate(id, "window.open(" + JSON.stringify(url('pop')) + ", '_blank', 'popup,width=500,height=500'); true");
    const pop = await b.page(url('pop'));
    assert.notEqual(await b.windowOf(id), await b.windowOf(pop));
    const popups = await b.reader("chrome.windows.getAll({populate:true}).then(ws => ws.filter(w => w.type === 'popup'))");
    assert.equal(popups.length, 1);
    assert.equal(popups[0].tabs[0].url, url('pop'));
    await b.send('Target.activateTarget', {targetId: pop});
    await b.menu('popup');
    await b.expect([url('one')]);
    assert.equal((await b.reader('chrome.windows.getAll()')).some(w => w.id === popups[0].id), false);
  }, {nativeMenu: true}],
  ['discarded background blank prunes after reactivation', async (b, id) => {
    const original = await b.closeToBlank(id);
    const tab = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
    // Leave the marked blank in its own Space while another tab takes focus.
    await b.press('space', original);
    const sibling = await b.page('chrome://newtab/');
    await b.send('Page.navigate', {url: url('sibling')}, await b.session(sibling));
    await b.page(url('sibling'));
    assert.equal((await currentTab(b, tab.id)).active, false);
    await b.send('Target.detachFromTarget', {sessionId: await b.session(original)});
    const discarded = await b.reader('chrome.tabs.discard(' + tab.id + ')');
    assert.equal(discarded.discarded, true);
    await returnToTab(b, discarded);
    const replacement = await b.page(blank);
    assert.notEqual(replacement, original, 'Discard must replace the WebContents');
    await b.loadedBlank(replacement);
    await b.reader('chrome.tabs.update(' + discarded.id + ', {url:' + JSON.stringify(url('returned')) + '})');
    assert.equal(await b.page(url('returned')), replacement);
    await onlyEntry(b, replacement, discarded.id, url('returned'));
  }, {spaces: true}],
  ['discard rechecks a copied mixed history before reload', async (b, id) => {
    const filler = await b.closeToBlank(id);
    const tab = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
    const sid = await b.session(filler);
    imageGate = {};
    try {
      await b.reader('chrome.tabs.update(' + tab.id + ', {url:' + JSON.stringify(url('unfinished')) + '})');
      await waitFor(() => imageGate.response, 'Image never reached the load gate');
      const mixed = await b.send('Page.getNavigationHistory', {}, sid);
      assert.deepEqual(mixed.entries.map(e => e.url), [blank, url('unfinished')]);
      assert.equal(mixed.currentIndex, 1);
      await addSibling(b, tab, true);
      await b.send('Target.detachFromTarget', {sessionId: sid});
      const cold = await b.reader('chrome.tabs.discard(' + tab.id + ')');
      assert.equal(cold.discarded, true);
      const back = await b.reader('chrome.tabs.goBack(' + cold.id + ').then(() => null, e => e.message)');
      assert.equal(back, 'Cannot find a next page in history.');
      assert.equal((await currentTab(b, cold.id)).discarded, true);
      await b.reader('chrome.tabs.remove(' + cold.id + ')');
    } finally {
      if (imageGate.response) imageGate.response.end();
      imageGate = undefined;
    }
    const closed = await b.reader('chrome.sessions.getRecentlyClosed().then(es => es[0].tab)');
    assert.equal(closed.url, url('unfinished'));
    const restored = await b.reader('chrome.sessions.restore(' + JSON.stringify(closed.sessionId) + ')');
    await onlyEntry(b, await b.page(url('unfinished')), restored.tab.id, url('unfinished'));
  }],
  ['command bar router replaceState keeps its state and has no Back entry', async (b, id) => {
    const filler = await b.closeToBlank(id);
    const tab = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
    await b.send('Target.activateTarget', {targetId: filler});
    await b.press('bar', filler);
    await b.enterInBar(url('router'));
    assert.equal(await b.page(url('router')), filler);
    await waitFor(() => b.evaluate(filler, "document.readyState === 'complete' && history.state?.route === 'home'"),
      'Same-URL router initialization did not complete');
    await onlyEntry(b, filler, tab.id, url('router'));
    assert.deepEqual(await b.evaluate(filler, 'history.state'), {route: 'home', revision: 1});
  }, nativeBar],
  ...['pushState', 'hash change'].map(change => ['startup ' + change + ' keeps browser and page Back in sync', async (b, id) => {
    const destination = url(change === 'pushState' ? 'startup' : 'hashroute');
    const filler = await b.closeToBlank(id);
    const sid = await b.session(filler);
    await b.send('Page.enable', {}, sid);
    const tab = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
    try {
      await b.reader('chrome.tabs.update(' + tab.id + ', {url:' + JSON.stringify(destination) + '})');
      await waitFor(() => startupResponse && b.navigations.some(n => n.session === sid && n.url === destination),
        'Startup script did not reach its gate in the committed destination');
      startupResponse.end('release');
      const details = destination + '#details';
      await b.page(details);
      const state = await b.send('Page.getNavigationHistory', {}, sid);
      const urls = state.entries.map(e => e.url);
      assert.deepEqual(urls.slice(-2), [destination, details]);
      async function historyAt(index) {
        await waitFor(async () => {
          const history = await b.send('Page.getNavigationHistory', {}, sid);
          assert.deepEqual(history.entries.map(e => e.url), urls);
          assert.equal(history.currentIndex, index);
          assert.equal(await b.evaluate(filler, 'history.length'), urls.length);
          return true;
        }, 'Browser and renderer must agree at index ' + index);
      }
      await historyAt(urls.length - 1);
      await b.evaluate(filler, "document.querySelector('button').click(); true");
      await b.page(destination);
      await historyAt(urls.length - 2);
      assert.deepEqual(urls, [blank, destination, details], 'Adding a startup history entry must cancel pruning');
    } finally {
      if (startupResponse && !startupResponse.writableEnded) startupResponse.end();
      startupResponse = undefined;
    }
  }]),
  ['duplicate of a generated blank prunes its own entry', async (b, id) => {
    const original = await b.closeToBlank(id);
    const tab = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
    const copy = await b.reader('chrome.tabs.duplicate(' + tab.id + ')');
    assert.notEqual(copy.id, tab.id);
    const target = await waitFor(async () => (await b.targets('page')).find(t =>
      t.targetId !== original && t.url === blank)?.targetId, 'Duplicate did not load the marked blank');
    await b.loadedBlank(target);
    await b.reader('chrome.tabs.update(' + copy.id + ', {url:' + JSON.stringify(url('duplicate')) + '})');
    assert.equal(await b.page(url('duplicate')), target);
    await onlyEntry(b, target, copy.id, url('duplicate'));
  }],
  ['restart restores just the blank window', async (b, id) => {
    await b.closeToBlank(id);
    await b.expect([blank]);
  }, {restart: true}],
];

const results = [];
try {
  await exec('xcrun', ['clang', '-dynamiclib', '-fobjc-arc', '-framework', 'AppKit', '-o', library,
    fileURLToPath(new URL('mac-test-pasteboard.m', import.meta.url))]);
  await exec('xcrun', ['clang', '-dynamiclib', '-fobjc-arc', '-framework', 'AppKit', '-o', menuLibrary,
    fileURLToPath(new URL('mac-test-last-tab-menu.m', import.meta.url))]);
  const extension = resolve(scratch, 'reader');
  await mkdir(extension);
  await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'Test tab reader',
    version: '1', permissions: ['tabs', 'sessions', 'bookmarks'], background: {service_worker: 'reader.js'}}));
  await writeFile(resolve(extension, 'reader.js'), 'chrome.tabs.onCreated.addListener(() => {});\nsetInterval(() => chrome.runtime.getPlatformInfo(), 10000);\n');
  await new Promise((ok, bad) => { server.once('error', bad); server.listen(0, '127.0.0.1', ok); });
  for (const [name, run, options = {}] of cases.filter(([name]) => name.includes(filter))) {
    const path = await profile(String(results.length), options.spaces, options.legacy);
    let b;
    try {
      b = await start(path, [url('one')], options.extra, options.nativeMenu);
      // A newly advertised target may still have only its initial empty document.
      const first = await b.page(url('one'));
      await waitFor(() => b.evaluate(first, "document.readyState === 'complete' && document.title === 'one'"), 'Initial page did not commit');
      await run(b, first);
      if (options.restart) {
        await b.stop();
        b = undefined;
        b = await start(path, []);
        await b.expect([blank]);
        assert.equal((await b.reader('chrome.windows.getAll()')).length, 1);
        const restored = await b.page(blank);
        await b.loadedBlank(restored);
        const tab = await b.reader('chrome.tabs.query({active: true}).then(ts => ts[0])');
        await b.reader('chrome.tabs.update(' + tab.id + ', {url:' + JSON.stringify(url('afterrestart')) + '})');
        assert.equal(await b.page(url('afterrestart')), restored);
        await onlyEntry(b, restored, tab.id, url('afterrestart'));
        await b.stop();
        b = undefined;
        b = await start(path, []);
        await b.expect([url('afterrestart')]);
        const diskTab = await b.reader('chrome.tabs.query({active:true}).then(ts => ts[0])');
        await onlyEntry(b, await b.page(url('afterrestart')), diskTab.id, url('afterrestart'));
      }
      results.push({name, pass: true});
    } catch (error) { results.push({name, pass: false, error: error.message}); }
    finally { await b?.stop(); }
    console.log(JSON.stringify(results.at(-1)));
  }
} finally {
  server.closeAllConnections();
  server.close();
  await rm(scratch, {recursive: true, force: true, maxRetries: 5});
}
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify(results, null, 2) + '\n');
process.exitCode = results.length && results.every(r => r.pass) ? 0 : 1;
