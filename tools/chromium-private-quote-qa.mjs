// Live check: Copy URL as Quote in a private window stays on this Mac and out of clipboard history (an expiry), as Copy
// Clean URL there does; in a normal window neither is set. Synthetic pages and a throwaway Profile.
// macOS, with a window on screen: those options exist only on a real pasteboard, so the test browser gets a private,
// named one (tools/mac-test-pasteboard.m) and the Mac's clipboard is never read or written. Nothing is run unless that
// is in place. Quote copy needs the window in front; the script asks for that, and if macOS refuses, click the test
// window when it says so. Use a packaged, ad-hoc signed copy (tools/package-macos-dev.py).
//   node tools/chromium-private-quote-qa.mjs <browser binary> [report]
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {createServer} from 'node:http';
import {mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {promisify} from 'node:util';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';

assert.equal(process.platform, 'darwin', 'macOS only');
const run = promisify(execFile);
const browser = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] || 'build/chromium-private-quote-result.json';
const pause = ms => new Promise(r => setTimeout(r, ms));
const server = createServer((request, response) => {
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
  response.end(`<!doctype html><title>${request.url.slice(1)}</title><p id=t style="font:20px sans-serif">A synthetic sentence about heron number ${request.url.length}4821 beside the quiet canal.</p>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const {port} = server.address();

const directory = await mkdtemp(resolve(tmpdir(), 'crescent-private-quote-'));
const library = resolve(directory, 'test-pasteboard.dylib');
const log = resolve(directory, 'pasteboard.log');
const activate = resolve(directory, 'activate');
await run('xcrun', ['clang', '-dynamiclib', '-fobjc-arc', '-framework', 'AppKit', '-o', library,
  resolve(dirname(fileURLToPath(import.meta.url)), 'mac-test-pasteboard.m')]);
const changes = async () => (await run('osascript', ['-l', 'JavaScript', '-e',
  "ObjC.import('AppKit'); String($.NSPasteboard.generalPasteboard.changeCount)"])).stdout.trim();

// Command ids (crescent/sidebar_commands.h, chrome_command_ids.h) on Ctrl+Shift and a function key: id, Windows key
// code (what the Profile saves), macOS key code.
const commands = {privateWindow: [34001, 120, 101], quote: [2197, 119, 100], cleanURL: [2192, 118, 98]};
await mkdir(resolve(directory, 'Default'));
await writeFile(resolve(directory, 'Local State'), JSON.stringify({crescent: {shortcut_overrides: {version: 2,
  bindings: Object.fromEntries(Object.values(commands).map(([id, key]) => [String(id), {key, modifiers: 2 | 4, priority: 'browser'}]))}}}));
await writeFile(resolve(directory, 'Default/Preferences'), JSON.stringify({
  download: {default_directory: resolve(directory, 'downloads'), prompt_for_download: false}}));

const before = await changes();
Object.assign(process.env, {DYLD_INSERT_LIBRARIES: library, CRESCENT_TEST_PASTEBOARD: `org.test.crescent.${process.pid}`,
  CRESCENT_TEST_PASTEBOARD_LOG: log, CRESCENT_TEST_ACTIVATE: activate});
const running = launchTestBrowser(browser, directory, null, 'Default',
  ['--force-renderer-accessibility', '--disable-features=MacAppCodeSignClone,MacWebContentsOcclusion',
    '--disable-backgrounding-occluded-windows', '--disable-renderer-backgrounding', '--window-size=900,700']);
for (const key of ['DYLD_INSERT_LIBRARIES', 'CRESCENT_TEST_PASTEBOARD', 'CRESCENT_TEST_PASTEBOARD_LOG', 'CRESCENT_TEST_ACTIVATE']) delete process.env[key];
const report = {pass: false, checks: {}};
let socket;
try {
  let endpoint;
  for (let i = 0; i < 300 && !endpoint; i++, await pause(100)) {
    const lines = await readFile(resolve(directory, 'DevToolsActivePort'), 'utf8').catch(() => '');
    const [debugPort, path] = lines.trim().split('\n');
    if (path) endpoint = `ws://127.0.0.1:${debugPort}${path}`;
  }
  assert.ok(endpoint, 'The test browser did not open its debugger: ' + running.output().slice(-2000));
  assert.match(await readFile(log, 'utf8').catch(() => ''), /installed/, 'The test pasteboard did not load; refusing to copy anything');
  socket = new WebSocket(endpoint);
  await new Promise((ok, bad) => {socket.onopen = ok; socket.onerror = bad;});
  let next = 0;
  const pending = new Map(), sessions = new Map();
  socket.onmessage = event => {
    const message = JSON.parse(event.data), request = pending.get(message.id);
    if (!request) return;
    pending.delete(message.id); clearTimeout(request.timer);
    message.error ? request.bad(new Error(JSON.stringify(message.error))) : request.ok(message.result);
  };
  const send = (method, params = {}, sessionId) => new Promise((ok, bad) => {
    const id = ++next, timer = setTimeout(() => {pending.delete(id); bad(new Error(method + ' timed out'));}, 15000);
    pending.set(id, {ok, bad, timer});
    socket.send(JSON.stringify({id, method, params, sessionId}));
  });
  const pages = async () => (await send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
  const session = async targetId => {
    if (!sessions.has(targetId)) sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
    return sessions.get(targetId);
  };
  const value = async (targetId, expression) => (await send('Runtime.evaluate', {expression, returnByValue: true}, await session(targetId))).result.value;
  const press = async (command, targetId) => {
    const [, windowsVirtualKeyCode, nativeVirtualKeyCode] = commands[command];
    const name = 'F' + (windowsVirtualKeyCode - 111);
    for (const type of ['rawKeyDown', 'keyUp'])
      send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode, nativeVirtualKeyCode, key: name, code: name},
        await session(targetId)).catch(() => {});
  };
  async function go(targetId, name) {
    await send('Page.navigate', {url: `http://127.0.0.1:${port}/${name}`}, await session(targetId));
    for (let i = 0; i < 100; i++, await pause(100)) {
      if (await value(targetId, 'document.readyState + document.title').catch(() => '') === 'complete' + name) return;
    }
    throw new Error(name + ' did not load');
  }
  // Selects the start of the sentence with the pointer, as a person would, then copies; returns the pasteboard log.
  async function copy(command, targetId) {
    await writeFile(activate, String(Math.random()));
    await pause(700);
    await send('Page.bringToFront', {}, await session(targetId));
    const box = await value(targetId, `(() => { const r = document.createRange(), t = document.querySelector('#t').firstChild;
      r.setStart(t, 0); r.setEnd(t, 40); const c = r.getClientRects()[0]; return {x: c.left, y: c.top + c.height / 2, w: c.width}; })()`);
    const mouse = async (type, x) => send('Input.dispatchMouseEvent', {type, x, y: box.y, button: 'left',
      buttons: type === 'mouseReleased' ? 0 : 1, clickCount: 1}, await session(targetId));
    // Pressing inside an earlier selection would drag it instead of selecting again.
    await value(targetId, 'getSelection().removeAllRanges()');
    await pause(300);
    await mouse('mousePressed', box.x + 1);
    for (let i = 1; i <= 10; i++) await mouse('mouseMoved', box.x + 1 + box.w * i / 10);
    await mouse('mouseReleased', box.x + 1 + box.w);
    await pause(700);
    for (let attempt = 0; attempt < 3; attempt++) {
      await writeFile(log, '');
      await press(command, targetId);
      for (let i = 0; i < 40; i++, await pause(100)) {
        const text = await readFile(log, 'utf8');
        if (/ string public\.utf8-plain-text /.test(text)) { await pause(300); return readFile(log, 'utf8'); }
      }
      console.log('No copy yet: click the test browser window to bring it forward.');
      await writeFile(activate, String(Math.random()));
      await pause(3000);
    }
    throw new Error(command + ' wrote nothing (is the test window in front?)');
  }
  const kept = text => ({thisMacOnly: /prepare currentHostOnly=1/.test(text), expires: /expires in \d+ s/.test(text)});

  let tab;
  for (let i = 0; i < 100 && !tab; i++, await pause(100)) tab = (await pages()).find(t => t.url === 'about:blank');
  await go(tab.targetId, 'normal');
  let text = await copy('quote', tab.targetId);
  assert.match(text, /“A synthetic sentence.*#:~:text=/, 'The quote and its link were copied');
  report.checks.normalQuote = kept(text);
  assert.deepEqual(report.checks.normalQuote, {thisMacOnly: false, expires: false});

  const known = new Set((await pages()).map(t => t.browserContextId));
  await press('privateWindow', tab.targetId);
  let secret;
  for (let i = 0; i < 100 && !secret; i++, await pause(100)) secret = (await pages()).find(t => !known.has(t.browserContextId));
  assert.ok(secret, 'No private window opened');
  await go(secret.targetId, 'private');
  report.checks.privateCleanURL = kept(await copy('cleanURL', secret.targetId));
  assert.deepEqual(report.checks.privateCleanURL, {thisMacOnly: true, expires: true});
  text = await copy('quote', secret.targetId);
  assert.match(text, /“A synthetic sentence.*#:~:text=/, 'The quote and its link were copied');
  report.checks.privateQuote = kept(text);
  assert.deepEqual(report.checks.privateQuote, {thisMacOnly: true, expires: true}, 'A private quote left this Mac or entered history');
  report.pass = true;
} catch (error) {
  report.error = error.message;
} finally {
  socket?.close();
  await running.stop();
  server.closeAllConnections(); server.close();
  await rm(directory, {recursive: true, force: true, maxRetries: 5});
}
// The Mac's own clipboard was not written (a copy made by someone else during the run changes this too).
report.macClipboardChanges = {before, after: await changes()};
await mkdir(dirname(resolve(reportPath)), {recursive: true});
await writeFile(reportPath, JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify(report, null, 2));
process.exitCode = report.pass ? 0 : 1;
