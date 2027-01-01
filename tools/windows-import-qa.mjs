// Copyright 2026 Crescent Authors. MIT License.
// Windows only. Welcome's Import step on a PC, in real browsers and with made-up data: never the person's own browsers (--crescent-import-source-root points at the run's folder, and nothing else is looked at).
// What it checks:
//   1. the browsers are found in the folders a PC keeps them in: Chrome and Edge under Local, Arc in its package folder;
//   2. "Chrome" is this build itself, RUNNING on a data folder of its own with open tabs and bookmarks (it holds its files as Chrome does): the page says so and lists the rest; once it has quit, Back and Review
//      again list its open tabs too. The others are the repository's fixtures;
//   3. no saved passwords are offered and no macOS word is on the page;
//   4. the chosen Profiles come across: bookmarks, their folder and the open tabs are in the new Profile's preferences;
//   5. the running browser goes on during the reading, and its files are as they were;
//   6. the browser quits and starts again with the Profiles there.
// Usage: node tools/windows-import-qa.mjs <chrome.exe> <scratch folder>
import {execFile, spawn} from 'node:child_process';
import {createHash} from 'node:crypto';
import {createServer} from 'node:http';
import {access, mkdir, mkdtemp, readdir, readFile, rm, writeFile} from 'node:fs/promises';
import {dirname, join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {fileURLToPath} from 'node:url';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {FAKE_ACCOUNT, startFakeAccounts} from './welcome-fake-accounts.mjs';

if (process.platform !== 'win32' || !process.argv[2] || !process.argv[3]) {
  console.error('Usage (Windows): node tools/windows-import-qa.mjs <chrome.exe> <scratch folder>');
  process.exit(2);
}
const repository = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const binary = resolve(process.argv[2]);
await access(binary);
await mkdir(resolve(process.argv[3]), {recursive: true});
const dir = await mkdtemp(join(resolve(process.argv[3]), 'import-qa-'));
const at = (...parts) => join(dir, ...parts);
const root = at('root');
const run = promisify(execFile);
const failures = [];
function check(name, pass, detail) {
  console.log(`${pass ? 'PASS' : 'FAIL'} ${name}${pass || detail === undefined ? '' : ': ' + JSON.stringify(detail).slice(0, 1500)}`);
  if (!pass) failures.push(name);
}

const chromeFolder = join(root, 'Local', 'Google', 'Chrome', 'User Data');
async function fixture(name, folder, rename = n => n) {
  const snapshot = JSON.parse(await readFile(join(repository, `fixtures/import/${name}-snapshot.json`), 'utf8'));
  await mkdir(folder, {recursive: true});
  const names = snapshot.profiles.map(p => rename(p.name));
  await writeFile(join(folder, 'Local State'), JSON.stringify({profile: {info_cache: Object.fromEntries(snapshot.profiles.map((p, i) => [p.key, {name: names[i]}]))}}));
  if (snapshot.arc) await writeFile(join(folder, 'StorableSidebar.json'), JSON.stringify(snapshot.arc));
  for (const profile of snapshot.profiles) {
    await mkdir(join(folder, profile.key), {recursive: true});
    await writeFile(join(folder, profile.key, 'Preferences'), '{}');
    if (profile.bookmarks) await writeFile(join(folder, profile.key, 'Bookmarks'), JSON.stringify(profile.bookmarks));
  }
  return names;
}

// Pages for the source's tabs, with an icon each.
const icon = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==', 'base64');
const pages = createServer((request, response) => {
  if (request.url.endsWith('.png')) return response.writeHead(200, {'content-type': 'image/png'}).end(icon);
  response.writeHead(200, {'content-type': 'text/html'}).end(`<title>Page ${request.url.slice(1)}</title><link rel="icon" href="/i.png"><h1>${request.url}</h1>`);
});
await new Promise(done => pages.listen(0, '127.0.0.1', done));
const site = `http://127.0.0.1:${pages.address().port}`;
const accounts = await startFakeAccounts({providers: ['google', 'microsoft']});

function start(name, data, ...more) {
  const child = spawn(binary, [`--user-data-dir=${data}`, '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--disable-background-networking', '--disable-component-update',
    '--media-router=0', '--disable-features=MediaRouter,DialMediaRouteProvider,SystemNotifications', '--crescent-safe-browsing-proxy=off', '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost',
    '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', ...more], {stdio: 'ignore', env: {...process.env, CRESCENT_CONFIG_DIR: at(name + '-config')}});
  child.data = data;
  child.exited = new Promise(done => { child.once('exit', done); child.once('error', done); });
  return child;
}
const running = child => child && child.exitCode === null && child.signalCode === null;
async function port(child) {
  for (let i = 0; i < 300; i++) {
    try { const [found] = (await readFile(join(child.data, 'DevToolsActivePort'), 'utf8')).split('\n'); if (/^\d+$/.test(found)) return found; } catch {}
    await pause(200);
  }
  throw new Error('the browser did not start');
}
async function browserOf(child) {
  const version = await (await fetch(`http://127.0.0.1:${await port(child)}/json/version`)).json();
  return connectCDP(version.webSocketDebuggerUrl);
}
const targets = async child => (await (await fetch(`http://127.0.0.1:${await port(child)}/json/list`)).json()).filter(t => t.type === 'page');
async function quit(child) {
  if (!running(child)) return true;
  const browser = await browserOf(child);
  browser.send('Browser.close').catch(() => {});
  const gone = await Promise.race([child.exited.then(() => true), pause(30000, false)]);
  browser.close();
  if (!gone) await run('taskkill', ['/pid', String(child.pid), '/t', '/f']).catch(() => {});
  await rm(join(child.data, 'DevToolsActivePort'), {force: true});
  return gone;
}
const digest = async file => { try { return createHash('sha256').update(await readFile(file)).digest('hex'); } catch (e) { return e.code; } };

let source, crescent;
try {
  const arcNames = await fixture('arc', join(root, 'Local', 'Packages', 'TheBrowserCompany.Arc_madeup00000000', 'LocalCache', 'Local', 'Arc'));
  const edgeFolder = join(root, 'Local', 'Microsoft', 'Edge', 'User Data');
  const edgeNames = await fixture('chrome', edgeFolder, n => 'Edge ' + n);

  // The running source.
  await mkdir(join(chromeFolder, 'Default'), {recursive: true});
  await writeFile(join(chromeFolder, 'Default', 'Preferences'), JSON.stringify({profile: {name: 'Running one'}, crescent: {onboarding: {completed: true}}}));
  const bookmark = (id, name) => ({id: String(id), guid: `00000000-0000-4000-8000-0000000000${id}`, name, type: 'url', url: `${site}/${name}`, date_added: '13300000000000000'});
  await writeFile(join(chromeFolder, 'Default', 'Bookmarks'), JSON.stringify({version: 1, roots: {
    bookmark_bar: {id: '1', name: 'Bookmarks bar', type: 'folder', children: [bookmark(10, 'alpha'), {id: '11', name: 'Reading ü', type: 'folder', children: [bookmark(12, 'beta'), bookmark(13, 'gamma')]}]},
    other: {id: '2', name: 'Other bookmarks', type: 'folder', children: [bookmark(14, 'delta')]}, synced: {id: '3', name: 'Mobile bookmarks', type: 'folder', children: []}}}));
  source = start('source', chromeFolder);
  // (Not on the command line: such links open in Little Crescent, which no session keeps.)
  const sourceBrowser = await browserOf(source);
  for (const name of ['one', 'two', 'three']) await sourceBrowser.send('Target.createTarget', {url: `${site}/${name}`});
  sourceBrowser.close();
  for (let i = 0; i < 100 && (await targets(source).catch(() => [])).filter(t => t.url.startsWith(site)).length < 3; i++) await pause(200);
  await pause(15000);  // (its session, icons and preferences are written)
  const sessions = join(chromeFolder, 'Default', 'Sessions');
  console.log('     the running source has: ' + (await readdir(sessions).catch(e => [e.code])).join(', '));
  const bookmarksBefore = await digest(join(chromeFolder, 'Default', 'Bookmarks'));

  crescent = start('crescent', at('crescent-data'), `--crescent-accounts-origin=${accounts.origin}`, `--crescent-import-source-root=${root}`, '--crescent-allow-welcome-tab', '--window-size=1280,900', 'about:blank');
  const browser = await browserOf(crescent);
  await browser.send('Target.createTarget', {url: 'chrome://crescent-welcome/'});
  let target;
  for (let i = 0; i < 100 && !target; i++) { target = (await targets(crescent)).find(t => t.url.startsWith('chrome://crescent-welcome')); await pause(200); }
  if (!target) throw new Error('Welcome did not open');
  const page = await connectCDP(target.webSocketDebuggerUrl);
  await page.send('Runtime.enable');
  await page.send('Page.enable');
  const evaluate = async expression => {
    const {result, exceptionDetails} = await page.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true});
    if (exceptionDetails) throw new Error(`${expression}: ${exceptionDetails.exception?.description}`);
    return result.value;
  };
  const waitFor = async (expression, timeout = 20000) => { for (let t = 0; t < timeout; t += 100) { if (await evaluate(expression)) return true; await pause(100); } return false; };
  const shot = async name => { await pause(400); const {data} = await page.send('Page.captureScreenshot', {format: 'png'}); await writeFile(at(name + '.png'), Buffer.from(data, 'base64')); };

  await waitFor(`document.body.dataset.ready === 'true'`);
  if (await evaluate(`!!document.getElementById('setup-open-email') && document.getElementById('setup-email').hidden`)) await evaluate(`document.getElementById('setup-open-email').click()`);
  await evaluate(`(() => { document.getElementById('setup-email-address').value = ${JSON.stringify(FAKE_ACCOUNT.email)}; document.getElementById('setup-password').value = ${JSON.stringify(FAKE_ACCOUNT.password)};
    document.getElementById('setup-email').requestSubmit(); })()`);
  check('signing in reaches "How will you use Crescent?"', await waitFor(`window.crescentWelcome.step === 9`));
  await evaluate(`document.getElementById('use-local').click()`);
  check('Import is the next step', await waitFor(`window.crescentWelcome.step === 2 && document.querySelectorAll('#sources [data-source]').length > 0`));
  const found = await evaluate(`[...document.querySelectorAll('#sources [data-source]')].filter(b => b.dataset.found === 'true').map(b => b.dataset.source).sort()`);
  check('Arc, Chrome and Edge are found in a PC’s folders', found.join() === 'arc,chrome,edge', found);
  await shot('1-sources');
  await evaluate(`document.querySelectorAll('#sources [data-source][data-found="true"][aria-checked="false"]').forEach(b => b.click())`);
  const macWords = `(document.querySelector('.step:not([hidden])').innerText.match(/\\bMac\\b|macOS|Keychain|Library\\/Application/g) || [])`;
  check('no macOS word on the sources page', (await evaluate(macWords)).length === 0, await evaluate(macWords));
  const press = async (key, code) => {
    const event = {key, code: key, windowsVirtualKeyCode: code};
    await page.send('Input.dispatchKeyEvent', {type: 'rawKeyDown', ...event});
    if (key === 'Enter') await page.send('Input.dispatchKeyEvent', {type: 'char', text: '\r', ...event});
    await page.send('Input.dispatchKeyEvent', {type: 'keyUp', ...event});
  };
  const reviewed = async () => {
    await press('Enter', 13);
    return await waitFor(`window.crescentWelcome.step === 3`) && await waitFor(`!document.getElementById('start-import').disabled`, 60000);
  };
  const summary = async () => (await evaluate('window.crescentWelcome.previews')).map(p => ({id: p.id, error: p.error, heldNote: p.heldNote, profiles: (p.profiles || []).map(x => ({name: x.name, items: x.items, spaces: x.spaces, extensions: x.extensions}))}));
  check('the review page opens and the previews are read', await reviewed());
  const previews = await summary();
  await writeFile(at('previews.json'), JSON.stringify(await evaluate('window.crescentWelcome.previews'), null, 1));
  console.log('     previews: ' + JSON.stringify(previews));
  const names = id => (previews.find(p => p.id === id)?.profiles || []).map(x => x.name).sort().join('|');
  check('Arc’s and Edge’s Profiles are listed', names('arc') === [...arcNames].sort().join('|') && names('edge') === [...edgeNames].sort().join('|'), previews);
  check('the running browser’s Profile is listed with what is in it', (previews.find(p => p.id === 'chrome')?.profiles || []).length === 1 && !previews.find(p => p.id === 'chrome').error, previews);
  const review = await evaluate(`document.getElementById('review').innerText`);
  await writeFile(at('review.txt'), review);
  check('no saved passwords are offered', await evaluate(`document.querySelectorAll('#review input[data-passwords]').length`) === 0 && !/password/i.test(review), review.slice(0, 800));
  check('no macOS word on the review page', (await evaluate(macWords)).length === 0, await evaluate(macWords));
  await shot('2-review');
  check('the page says that Chrome is open and what to do', /Chrome is open, so .* Quit it/.test(review), review.slice(0, 1200));
  check('the source’s bookmarks file is as it was and the browser still runs', await digest(join(chromeFolder, 'Default', 'Bookmarks')) === bookmarksBefore && running(source));
  // As the page says: quit it, go back and review again.
  check('the source quits when asked', await quit(source));
  await press('Escape', 27);
  await waitFor(`window.crescentWelcome.step === 2`);
  check('reviewed again once Chrome has quit', await reviewed());
  const chromeNow = (await summary()).find(p => p.id === 'chrome');
  console.log('     Chrome after it quit: ' + JSON.stringify(chromeNow));
  check('its open tabs are listed now, and nothing is said about files in use', !chromeNow.heldNote && chromeNow.profiles[0].items >= previews.find(p => p.id === 'chrome').profiles[0].items + 3, chromeNow);
  await shot('2-review-again');
  const tokens = await evaluate(`[...document.querySelectorAll('#review input[data-token]')].filter(b => b.checked).map(b => b.dataset.token)`);
  check('all five Profiles are chosen', tokens.length === 5, tokens);
  await evaluate(`document.getElementById('start-import').click()`);
  await waitFor(`window.crescentWelcome.step === 4`);
  await shot('3-progress');
  check('every chosen Profile is imported and Welcome goes on', await waitFor(`window.crescentWelcome.step > 4`, 240000), await evaluate(`document.getElementById('progress').innerText`));
  await shot('4-after');
  await pause(12000);  // (preferences are written within ten seconds)

  const imported = async () => {
    const out = {};
    for (const folder of (await readdir(at('crescent-data'))).filter(f => f === 'Default' || f.startsWith('Profile '))) {
      try { out[folder] = JSON.parse(await readFile(at('crescent-data', folder, 'Preferences'), 'utf8')); } catch {}
    }
    return out;
  };
  // Each imported Profile's library, by the source Profile it came from.
  const libraries = async () => Object.fromEntries(Object.values(await imported()).map(p => p.crescent?.imported_library).filter(Boolean).map(l => [l.source_token, l]));
  const same = (a, b) => JSON.stringify([...a].sort()) === JSON.stringify([...b].sort());
  const kept = await libraries();
  check('each chosen Profile is in a Profile of its own', same(Object.keys(kept), tokens), {tokens, kept: Object.keys(kept)});
  const nodes = Object.values(kept).find(l => l.source_browser === 'Chrome')?.nodes ?? [];
  const byId = new Map(nodes.map(n => [n.id, n]));
  const path = n => n ? [...path(byId.get(n.parent_id)), n.title] : [];
  for (const [name, folders] of [['alpha', 'Bookmarks bar'], ['beta', 'Bookmarks bar/Reading ü'], ['gamma', 'Bookmarks bar/Reading ü'], ['delta', 'Other bookmarks']]) {
    const found = nodes.filter(n => n.url === `${site}/${name}`);
    check(`the bookmark "${name}" came across once, in ${folders}`, found.length === 1 && found[0].category === 'bookmark' && path(byId.get(found[0].parent_id)).join('/') === folders, found);
  }
  const openTabs = nodes.filter(n => n.category === 'today').map(n => n.url);
  check('its open tabs came across as open tabs, each once', ['one', 'two', 'three'].every(name => openTabs.filter(url => url === `${site}/${name}`).length === 1), openTabs);
  browser.close(); page.close();
  check('the browser quits when asked', await quit(crescent));
  crescent = start('crescent', at('crescent-data'), `--crescent-accounts-origin=${accounts.origin}`, `--crescent-import-source-root=${root}`, 'about:blank');
  await port(crescent);
  await pause(8000);
  const again = await libraries();
  check('started again, it has the same Profiles with the same pages', running(crescent) && same(Object.keys(again), tokens) && tokens.every(t => same(again[t].nodes.map(n => n.id), kept[t].nodes.map(n => n.id))), Object.keys(again));
  await quit(crescent);
} catch (error) {
  check('the run', false, String(error.stack || error));
} finally {
  for (const child of [crescent, source]) if (running(child)) await run('taskkill', ['/pid', String(child.pid), '/t', '/f']).catch(() => {});
  pages.close();
  await accounts.close?.();
}
console.log(`Run folder: ${dir}`);
console.log(failures.length ? `WINDOWS_IMPORT_QA_FAIL ${failures.length}` : 'WINDOWS_IMPORT_QA_PASS');
process.exit(failures.length ? 1 : 0);
