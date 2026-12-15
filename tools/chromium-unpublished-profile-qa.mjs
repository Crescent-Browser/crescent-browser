// Live check: while an import hasn't published its new Profile, Previous / Next Space don't switch into it; once it is
// published they do. A synthetic browser data folder and throwaway Profiles; the real home is never read.
// macOS, with a window on screen. One step needs a person (or a UI driver): clicking "Import selected Profiles" in the
// sheet. While it waits, also look at Settings > Profiles and the sidebar's footer: the new Profile isn't listed. Use a
// packaged, ad-hoc signed copy (tools/package-macos-dev.py).
//   node tools/chromium-unpublished-profile-qa.mjs <browser binary> [report]
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {promisify} from 'node:util';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';

assert.equal(process.platform, 'darwin', 'macOS only');
const browser = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] || 'build/chromium-unpublished-profile-result.json';
const pause = ms => new Promise(r => setTimeout(r, ms));
// realpath: the importer rejects linked folders, and macOS /var is a link.
const scratch = await realpath(await mkdtemp(resolve(tmpdir(), 'crescent-unpublished-')));
const home = resolve(scratch, 'home'), profile = resolve(scratch, 'profile'), hold = resolve(scratch, 'hold');
const library = resolve(scratch, 'hold.dylib');
await promisify(execFile)('xcrun', ['clang', '-dynamiclib', '-o', library,
  resolve(dirname(fileURLToPath(import.meta.url)), 'mac-test-hold-bookmarks.c')]);
const source = resolve(home, 'Library/Application Support/Google/Chrome');
await mkdir(resolve(source, 'Default'), {recursive: true});
await writeFile(resolve(source, 'Local State'), JSON.stringify({profile: {info_cache: {Default: {name: 'Synthetic Chrome'}}}}));
await writeFile(resolve(source, 'Default/Preferences'), '{}');
await writeFile(resolve(source, 'Default/Bookmarks'), JSON.stringify({roots: {bookmark_bar: {type: 'folder', name: 'Bookmarks bar',
  children: [{type: 'url', name: 'Synthetic page', url: 'https://example.com/'}]}}}));
// Next and Previous Space (crescent/sidebar_commands.h) on Ctrl+Shift+F8 and F7: id, Windows key code, macOS key code.
const commands = {nextSpace: [2153, 119, 100], previousSpace: [2154, 118, 98]};
await mkdir(resolve(profile, 'Default'), {recursive: true});
await writeFile(resolve(profile, 'Local State'), JSON.stringify({crescent: {shortcut_overrides: {version: 2,
  bindings: Object.fromEntries(Object.values(commands).map(([id, key]) => [String(id), {key, modifiers: 2 | 4, priority: 'browser'}]))}}}));
await writeFile(resolve(profile, 'Default/Preferences'), JSON.stringify({
  download: {default_directory: resolve(scratch, 'downloads'), prompt_for_download: false}}));
await writeFile(hold, '');

Object.assign(process.env, {DYLD_INSERT_LIBRARIES: library, CRESCENT_TEST_HOLD: hold, CFFIXED_USER_HOME: home});
// --crescent-allow-welcome-tab: a page-level test that drives Welcome from a tab; the app moves such a tab to the setup window.
const running = launchTestBrowser(browser, profile, null, 'Default', ['--force-renderer-accessibility', '--crescent-allow-welcome-tab',
  '--disable-features=MacAppCodeSignClone', '--enable-features=CrescentBrowserImportPreview',
  `--crescent-import-source-root=${resolve(home, 'Library/Application Support')}`]);
for (const key of ['DYLD_INSERT_LIBRARIES', 'CRESCENT_TEST_HOLD', 'CFFIXED_USER_HOME']) delete process.env[key];
const report = {pass: false};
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
    const id = ++next, timer = setTimeout(() => {pending.delete(id); bad(new Error(method + ' timed out'));}, 20000);
    pending.set(id, {ok, bad, timer});
    socket.send(JSON.stringify({id, method, params, sessionId}));
  });
  const pages = async () => (await send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
  const session = async targetId => {
    if (!sessions.has(targetId)) sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
    return sessions.get(targetId);
  };
  const profiles = async () => new Set((await pages()).map(t => t.browserContextId)).size;
  const first = (await pages())[0];
  await send('Page.navigate', {url: 'chrome://crescent-welcome/'}, await session(first.targetId));
  await pause(2000);
  const opened = await send('Runtime.evaluate', {awaitPromise: true, returnByValue: true, expression: `new Promise(done => {
    const earlier = window.cr.webUIResponse;
    window.cr.webUIResponse = (id, ok, value) => {
      if (id === 'detect') chrome.send('openImport', ['open', 'chrome']);
      else if (id === 'open') { window.cr.webUIResponse = earlier; done(value); }
      else earlier(id, ok, value);
    };
    chrome.send('detectSources', ['detect']);
  })`}, await session(first.targetId));
  assert.equal(opened.result.value, 'opened', 'The import sheet did not open');
  console.log('Click "Import selected Profiles" in the import sheet.');
  for (let i = 0; i < 600 && !running.output().includes('CRESCENT_TEST_HOLD holding'); i++) await pause(500);
  assert.match(running.output(), /CRESCENT_TEST_HOLD holding/, 'The import was not started');
  const press = async command => {
    const [, windowsVirtualKeyCode, nativeVirtualKeyCode] = commands[command];
    const name = 'F' + (windowsVirtualKeyCode - 111);
    for (const type of ['rawKeyDown', 'keyUp'])
      send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode, nativeVirtualKeyCode, key: name, code: name},
        await session(first.targetId)).catch(() => {});
    await pause(2500);
  };
  // Published: its entry stops being ephemeral (the import writes that to disk as it publishes).
  const isPublished = async () => {
    const state = JSON.parse(await readFile(resolve(profile, 'Local State'), 'utf8'));
    return Object.values(state.profile?.info_cache || {}).some(p => p.name === 'Synthetic Chrome' && p.is_ephemeral === false);
  };
  assert.equal(await profiles(), 1);
  await press('previousSpace');
  await press('nextSpace');
  report.profilesOpenWhileUnpublished = await profiles();
  assert.equal(await isPublished(), false, 'The import was not held: its Profile was published during the check');
  assert.equal(report.profilesOpenWhileUnpublished, 1, 'Switched into a Profile the import had not published');
  await rm(hold);
  // Published, it can be switched to.
  let published = false;
  for (let i = 0; i < 120 && !published; i++, await pause(500)) published = await isPublished();
  assert.ok(published, 'The import did not publish its Profile');
  await pause(1500);
  // Both ways, as above: with two stops there is no wrapping, so only one of them leads to it.
  await press('previousSpace');
  await press('nextSpace');
  for (let i = 0; i < 40 && await profiles() < 2; i++) await pause(250);
  report.profilesOpenOncePublished = await profiles();
  assert.equal(report.profilesOpenOncePublished, 2, 'The published Profile could not be switched to');
  report.pass = true;
} catch (error) {
  report.error = error.message;
} finally {
  socket?.close();
  await running.stop();
  await rm(scratch, {recursive: true, force: true, maxRetries: 5});
}
await mkdir(dirname(resolve(reportPath)), {recursive: true});
await writeFile(reportPath, JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify(report, null, 2));
process.exitCode = report.pass ? 0 : 1;
