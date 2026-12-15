// Live check: Reopen Closed Tab brings a closed window back with its split of three or four pages. Synthetic pages and a
// throwaway Profile, with a window on screen. One step needs a person (or a UI driver), as only the tab menu adds a page
// to a split: the script pairs two pages, then waits while the others are added with Add to Split View.
//   node tools/chromium-split-reopen-qa.mjs <browser binary> [3|4] [report]
import assert from 'node:assert/strict';
import {createServer} from 'node:http';
import {mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';

const browser = await findTestBrowser(process.argv[2]);
const count = Number(process.argv[3] || 3);
assert.ok(count === 3 || count === 4, 'Three or four pages');
const reportPath = process.argv[4] || 'build/chromium-split-reopen-result.json';
const pause = ms => new Promise(r => setTimeout(r, ms));
const server = createServer((request, response) => {
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
  response.end(`<!doctype html><title>${request.url.slice(1)}</title><h1>${request.url.slice(1)}</h1>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const {port} = server.address();

const directory = await mkdtemp(resolve(tmpdir(), 'crescent-split-reopen-'));
const extension = resolve(directory, 'tab-reader');
await mkdir(extension);
await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'Synthetic tab reader', version: '1',
  permissions: ['tabs'], background: {service_worker: 'worker.js'}}));
await writeFile(resolve(extension, 'worker.js'), 'setInterval(() => chrome.runtime.getPlatformInfo(), 10000);\n');
// Close Window and Reopen Closed Tab (chrome_command_ids.h) on Ctrl+Shift+F8 and F7: id, Windows key code, macOS key code.
const commands = {closeWindow: [34012, 119, 100], reopen: [34028, 118, 98]};
await mkdir(resolve(directory, 'profile/Default'), {recursive: true});
await writeFile(resolve(directory, 'profile/Local State'), JSON.stringify({crescent: {shortcut_overrides: {version: 2,
  bindings: Object.fromEntries(Object.values(commands).map(([id, key]) => [String(id), {key, modifiers: 2 | 4, priority: 'browser'}]))}}}));
await writeFile(resolve(directory, 'profile/Default/Preferences'), JSON.stringify({extensions: {ui: {developer_mode: true}},
  download: {default_directory: resolve(directory, 'downloads'), prompt_for_download: false}}));

const profile = resolve(directory, 'profile');
const running = launchTestBrowser(browser, profile, extension, 'Default', ['--force-renderer-accessibility',
  '--disable-features=MacAppCodeSignClone,DisableLoadExtensionCommandLineSwitch', '--window-size=1200,800']);
const report = {pass: false, pages: count};
let socket;
try {
  let endpoint;
  for (let i = 0; i < 300 && !endpoint; i++, await pause(100)) {
    const lines = await readFile(resolve(profile, 'DevToolsActivePort'), 'utf8').catch(() => '');
    const [debugPort, path] = lines.trim().split('\n');
    if (path) endpoint = `ws://127.0.0.1:${debugPort}${path}`;
  }
  assert.ok(endpoint, 'The test browser did not open its debugger: ' + running.output().slice(-2000));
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
  const targets = async type => (await send('Target.getTargets', {filter: [{}]})).targetInfos.filter(t => t.type === type);
  const session = async targetId => {
    if (!sessions.has(targetId)) sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
    return sessions.get(targetId);
  };
  async function worker(expression) {
    let target;
    for (let i = 0; i < 100 && !target; i++, await pause(100)) target = (await targets('service_worker')).find(t => t.url.endsWith('/worker.js'));
    assert.ok(target, 'The tab reader extension did not start');
    const result = await send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, await session(target.targetId));
    assert.ok(!result.exceptionDetails, JSON.stringify(result.exceptionDetails));
    return result.result.value;
  }
  const tabs = () => worker(`chrome.tabs.query({}).then(ts => ts.map(t => ({window: t.windowId, index: t.index, split: t.splitViewId,
    page: new URL(t.url || t.pendingUrl).pathname.slice(1)})))`);
  // The pages of each split, in strip order.
  const splits = async () => Object.values((await tabs()).filter(t => t.split !== -1)
    .reduce((all, t) => ({...all, [t.split]: [...(all[t.split] || []), t.page]}), {}));
  const press = async (command, page) => {
    const [, windowsVirtualKeyCode, nativeVirtualKeyCode] = commands[command];
    const target = (await targets('page')).find(t => t.url.endsWith('/' + page));
    const name = 'F' + (windowsVirtualKeyCode - 111);
    for (const type of ['rawKeyDown', 'keyUp'])
      send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode, nativeVirtualKeyCode, key: name, code: name},
        await session(target.targetId)).catch(() => {});
  };

  const names = ['one', 'two', 'three', 'four'].slice(0, count);
  let first;
  for (let i = 0; i < 100 && !first; i++, await pause(100)) first = (await targets('page')).find(t => t.url === 'about:blank');
  await send('Page.navigate', {url: `http://127.0.0.1:${port}/one`}, await session(first.targetId));
  for (const name of names.slice(1)) {await send('Target.createTarget', {url: `http://127.0.0.1:${port}/${name}`}); await pause(500);}
  await pause(1000);
  await worker(`(async () => { const ts = await chrome.tabs.query({}); const at = page => ts.find(t => t.url.endsWith('/' + page));
    await chrome.tabs.createSplit([at('one').id, at('two').id]); await chrome.tabs.update(at('one').id, {active: true}); })()`);
  console.log(`Add ${names.slice(2).map(n => `"${n}"`).join(' and ')} to the split: right-click the tab in the sidebar, Add to Split View.`);
  let built = [];
  for (let i = 0; i < 600 && !(built.length === 1 && built[0].length === count); i++, await pause(500)) built = await splits();
  assert.ok(built.length === 1 && built[0].length === count, 'The split was not completed: ' + JSON.stringify(built));
  report.before = built;

  await send('Target.createTarget', {url: `http://127.0.0.1:${port}/other`, newWindow: true});
  await pause(2000);
  await press('closeWindow', built[0][0]);
  for (let i = 0; i < 100 && (await tabs()).length !== 1; i++) await pause(100);
  assert.equal((await tabs()).length, 1, 'The split window did not close');
  await press('reopen', 'other');
  for (let i = 0; i < 100 && (await tabs()).length !== count + 1; i++) await pause(100);
  await pause(2000);
  report.after = await splits();
  assert.deepEqual(report.after, built, 'The reopened window lost its split');
  report.pass = true;
} catch (error) {
  report.error = error.message;
} finally {
  socket?.close();
  await running.stop();
  server.closeAllConnections(); server.close();
  await rm(directory, {recursive: true, force: true, maxRetries: 5});
}
await mkdir(dirname(resolve(reportPath)), {recursive: true});
await writeFile(reportPath, JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify(report, null, 2));
process.exitCode = report.pass ? 0 : 1;
