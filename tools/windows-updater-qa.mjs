// Copyright 2026 Crescent Authors. MIT License.
// Windows only. The in-app update from one installed release to the next (docs/plans/in-app-updater.md, "Windows"), with real installers and everything else on this computer: a local server takes the place of the website
// and of GitHub, and the manifests are signed with a key made for the run. What it checks:
//   1. the browser finds the release, downloads and unpacks it while it runs, and changes nothing that is installed; a download with other bytes than the signed ones is thrown away;
//   2. Settings > About says so, and its button restarts into the new release within seconds, with the pages that were open;
//   3. a plain quit installs the update and opens nothing; so does a browser that was ended;
//   4. after Windows was shut down in between, the next start finds the update again, without another download;
//   5. a release whose every file has the same size as the installed one's is installed all the same (two releases often share Chromium's version);
//   6. shortcuts the person does not have are not made, and uninstalling takes a waiting update away too.
// It installs the development identity ("Crescent Dev") for the current user, without shortcuts, and removes it again; it refuses to start when one is installed. Nothing of an installed release ("Crescent") is touched.
// Both installers come from one build (target mini_installer) with other numbers in out/<folder>/crescent-version and crescent-update-build beside it: for example 0.1.90 and 90, then 0.1.91 and 91.
// The windows are real ones: start it on a desktop nobody uses, or with the person's leave.
// Usage: node tools/windows-updater-qa.mjs <older installer.exe> <its version> <newer installer.exe> <its version> <scratch folder>     (PYTHON: a Python 3 for tools/release/update_manifest.py)
import assert from 'node:assert/strict';
import {execFile, spawn} from 'node:child_process';
import {createReadStream, createWriteStream, existsSync, readdirSync, readFileSync, statSync, writeFileSync} from 'node:fs';
import {mkdir, mkdtemp, readFile, rm} from 'node:fs/promises';
import {createServer} from 'node:http';
import {homedir} from 'node:os';
import {join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {promisify} from 'node:util';
import {devtools} from './windows-cloud-qa-services.mjs';

const [olderArg, olderVersion, newerArg, newerVersion, scratchArg] = process.argv.slice(2);
if (process.platform !== 'win32' || !scratchArg) {
  console.error('Usage (Windows): node tools/windows-updater-qa.mjs <older installer.exe> <its version> <newer installer.exe> <its version> <scratch folder>');
  process.exit(2);
}
const older = resolve(olderArg), newer = resolve(newerArg);
await mkdir(resolve(scratchArg), {recursive: true});
const dir = await mkdtemp(join(resolve(scratchArg), 'updater-'));
const at = (...parts) => join(dir, ...parts);
const run = promisify(execFile);
const product = join(process.env.LOCALAPPDATA, 'Crescent Dev'), application = join(product, 'Application'), binary = join(application, 'chrome.exe');
const tools = resolve(import.meta.dirname, 'release');
const PAGE = 'data:text/html,<title>Left open</title>still here';

// ---- the website and GitHub ----

const installerName = `Crescent-Browser-v${newerVersion}-windows-x64.exe`, tag = 'desktop-v' + newerVersion;
const asked = {pointer: 0, manifest: 0, installer: 0};
let damaged = false, origin;
const server = createServer((request, response) => {
  if (request.url === '/releases.json') {
    asked.pointer++;
    return response.end(JSON.stringify({schemaVersion: 1, repository: 'Crescent-Browser/crescent-browser', release: {tag}, downloads: [{target: 'windows-x64', name: installerName}]}));
  }
  if (request.url === `/${installerName}.update.json`) { asked.manifest++; return response.end(readFileSync(at('update.json'))); }
  if (request.url === '/' + installerName) {
    asked.installer++;
    const size = statSync(newer).size;
    response.writeHead(200, {'content-type': 'application/octet-stream', 'content-length': size});
    if (damaged) { response.write(Buffer.from('ZM')); return createReadStream(newer, {start: 2}).pipe(response); }
    return createReadStream(newer).pipe(response);
  }
  response.writeHead(404).end();
});
async function sign() {
  const python = process.env.PYTHON ?? 'python';
  const env = {...process.env, CRESCENT_ED25519_BACKEND: 'node'};
  const {stdout} = await run(python, [join(tools, 'update_manifest.py'), 'keygen', '--output', at('key.pem'), '--key-id', 'qa-key'], {env});
  const key = stdout.match(/"publicKey":\s*"([^"]+)"/)[1];
  writeFileSync(at('keys.json'), JSON.stringify({schemaVersion: 1, keys: [{keyId: 'qa-key', status: 'active', publicKey: key}]}));
  const release = 'https://github.com/Crescent-Browser/crescent-browser/releases/';
  await run(python, [join(tools, 'update_manifest.py'), 'create', '--dmg', newer, '--version', newerVersion, '--build', newerVersion.split('.').at(-1), '--channel', 'stable', '--platform', 'windows', '--arch', 'x64',
    '--url', `${release}download/${tag}/${installerName}`, '--minimum-system-version', '10.0', '--release-notes', release + 'tag/' + tag, '--rollout', '1',
    '--key-id', 'qa-key', '--private-key', at('key.pem'), '--keys', at('keys.json'), '--output', at('update.json')], {env});
  return key;
}

// ---- the installed browser ----

const folders = () => existsSync(product) ? readdirSync(product).filter(name => name.startsWith('.CrescentUpdate-')) : [];
function installed() {
  if (!existsSync(application)) return null;
  const version = readdirSync(application).filter(name => /^\d+(\.\d+){3}$/.test(name) && existsSync(join(application, name, 'chrome.dll')));
  assert.equal(version.length, 1, 'version folders: ' + version);
  return {release: readFileSync(join(application, version[0], 'crescent-version'), 'utf8').trim(), setup: join(application, version[0], 'Installer', 'setup.exe')};
}
async function install(installer) {
  writeFileSync(at('prefs.json'), JSON.stringify({distribution: {do_not_create_any_shortcuts: true, do_not_launch_chrome: true}}));  // (setup deletes it)
  const started = Date.now();
  await run(installer, ['--installer-data=' + at('prefs.json'), '--do-not-launch-chrome', '--verbose-logging']);
  return Math.round((Date.now() - started) / 1000);
}
// The processes that run from the installed files and the staging folders: [{id, path}].
async function processes() {
  const {stdout} = await run('powershell.exe', ['-NoProfile', '-Command', `Get-Process | Where-Object { $_.Path -like '${product.replaceAll("'", "''")}\\*' } | ForEach-Object { "$($_.Id)|$($_.Path)" }`]);
  return stdout.split(/\r?\n/).filter(Boolean).map(line => ({id: Number(line.slice(0, line.indexOf('|'))), path: line.slice(line.indexOf('|') + 1)}));
}
const browsers = async () => (await processes()).filter(one => one.path.toLowerCase() === binary.toLowerCase());
const end = async list => { for (const one of list) await run('taskkill', ['/PID', String(one.id), '/F']).catch(() => {}); };

const data = at('data'), portFile = join(data, 'DevToolsActivePort');
let key, browser;
const switches = () => ['--user-data-dir=' + data, '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--disable-background-networking', '--disable-component-update', '--media-router=0',
  '--disable-features=MediaRouter,DialMediaRouteProvider', '--no-proxy-server', '--crescent-safe-browsing-proxy=off', '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1', '--remote-debugging-port=0',
  '--remote-debugging-address=127.0.0.1', '--enable-logging', '--log-level=1', '--crescent-update-test', `--crescent-update-pointer-url=${origin}/releases.json`, '--crescent-update-test-key=qa-key:' + key];

async function until(look, why, ms = 60000, every = 100) {
  const deadline = Date.now() + ms;
  for (;;) {
    const found = await look();
    if (found) return found;
    if (Date.now() > deadline) throw Error(typeof why === 'function' ? await why() : why);
    await pause(every);
  }
}
// Whatever browser runs with the data folder now, started by this check or by the update.
async function connect(ms = 60000) {
  const text = await until(() => readFile(portFile, 'utf8').then(text => text.includes('\n') && text, () => ''), 'no browser came up', ms, 30);
  const [port, path] = text.trim().split('\n');
  browser = await until(() => devtools(`ws://127.0.0.1:${Number(port)}${path.trim()}`).catch(() => null), 'the browser does not answer', 20000, 50);
  return Date.now();
}
async function start(...more) {
  await rm(portFile, {force: true});
  const child = spawn(binary, [...switches(), ...more], {stdio: ['ignore', 'pipe', 'pipe'], env: {...process.env, CRESCENT_CONFIG_DIR: at('config')}});
  const log = createWriteStream(at('browser-output.txt'), {flags: 'a'});
  child.stdout.pipe(log, {end: false});
  child.stderr.pipe(log, {end: false});
  await connect();
}
const pages = async () => (await browser.send('Target.getTargets')).targetInfos.filter(target => target.type === 'page');
// Everything Settings > About shows, through its shadow roots; and its Relaunch button.
let about;
async function inAbout(expression) {
  if (!about) {
    const open = (await pages()).find(target => target.url.startsWith('chrome://settings/help'));
    const targetId = open?.targetId ?? (await browser.send('Target.createTarget', {url: 'chrome://settings/help'})).targetId;
    about = (await browser.send('Target.attachToTarget', {targetId, flatten: true})).sessionId;
  }
  const answer = await browser.send('Runtime.evaluate', {returnByValue: true, userGesture: true, expression: `(() => {
    const all = [], walk = root => { for (const one of root.querySelectorAll('*')) { all.push(one); if (one.shadowRoot) walk(one.shadowRoot); } };
    walk(document);
    const shown = all.filter(one => one.checkVisibility?.());
    const text = shown.filter(one => ![...one.childNodes].some(child => child.nodeType === 1)).map(one => one.textContent.trim()).filter(Boolean).join(' | ');
    return ${expression};
  })()`}, about);
  return answer.result?.value;
}
const aboutSays = (wanted, ms) => until(async () => (await inAbout('text').catch(() => ''))?.includes(wanted), async () => `About does not say "${wanted}": ${(await inAbout('text').catch(String))?.slice(0, 1500)}`, ms);
const ready = 'Nearly up to date! Relaunch';  // (Chromium's own words for an update that waits; its button asks the updater)
async function quit() {
  const going = browser.send('Browser.close').catch(() => {});
  await until(async () => !(await browsers()).length, 'the browser did not quit', 30000);
  await going;
  browser.close();
  about = undefined;
}
const helperEnds = () => until(async () => !(await processes()).length, async () => 'still running: ' + JSON.stringify(await processes()), 60000);

async function check(name, body) {
  const started = Date.now();
  await body();
  console.log(`PASS ${name} (${((Date.now() - started) / 1000).toFixed(1)} s)`);
}
const shortcuts = () => [join(homedir(), 'Desktop'), join(process.env.APPDATA, 'Microsoft', 'Windows', 'Start Menu', 'Programs')].filter(existsSync).flatMap(folder => readdirSync(folder).filter(name => /^Crescent Dev/.test(name)));

async function main() {
  assert.ok(!existsSync(application), `"Crescent Dev" is installed here already (${application}): this check would take its place`);
  assert.deepEqual(shortcuts(), [], 'shortcuts of "Crescent Dev"');
  assert.equal(statSync(older).size, statSync(newer).size, 'the two installers are to be of one size (see 5.)');

  await check('the older release is installed', async () => {
    key = await sign();
    await new Promise(done => server.listen(0, '127.0.0.1', done));
    origin = `http://127.0.0.1:${server.address().port}`;
    console.log(`     by its own installer, in ${await install(older)} s`);
    assert.equal(installed()?.release, olderVersion);
  });

  await check('a download with other bytes than the signed ones is thrown away', async () => {
    damaged = true;
    await start('about:blank');
    await aboutSays('failed its safety checks', 120000);
    assert.deepEqual(folders(), [], 'something was staged');
    damaged = false;
    await quit();
    assert.equal(installed().release, olderVersion);
  });

  await check('the release is downloaded and unpacked while the browser runs, and nothing installed changes', async () => {
    const before = {...asked};
    const from = Date.now();
    await start(PAGE);
    await aboutSays(olderVersion + ' · Chromium ', 20000);
    await aboutSays(ready, 300000);
    console.log(`     ready ${((Date.now() - from) / 1000).toFixed(1)} s after the browser was started`);
    assert.equal(asked.installer, before.installer + 1);
    assert.equal(installed().release, olderVersion);
    assert.equal(folders().length, 1);
    assert.ok((await processes()).some(one => one.path.includes('.CrescentUpdate-') && one.path.endsWith('setup.exe')), 'nothing waits for the browser to quit');
  });

  await check('About\'s button restarts into the new release, with the pages that were open', async () => {
    const was = new Set((await browsers()).map(one => one.id));
    await rm(portFile, {force: true});
    const pressed = Date.now();
    await inAbout("(() => { const button = shown.find(one => one.id === 'relaunch'); button.click(); return true; })()");
    browser.close();
    about = undefined;
    const back = await connect(60000);
    console.log(`     the new browser answers ${((back - pressed) / 1000).toFixed(1)} s after the click`);
    assert.ok((await browsers()).every(one => !was.has(one.id)), 'the old browser still runs');
    assert.equal(installed().release, newerVersion);
    await until(async () => (await pages()).some(target => target.title === 'Left open'), async () => 'the page that was open is not back: ' + JSON.stringify((await pages()).map(target => target.url)), 20000);
    await aboutSays(newerVersion + ' · Chromium ', 20000);
    await aboutSays('Crescent is up to date', 20000);
    assert.ok(back - pressed < 15000, 'the restart took longer than 15 seconds');
    assert.deepEqual(shortcuts(), [], 'the update made shortcuts');
  });

  await check('what the update left behind is removed a little later', async () => {
    await until(() => !folders().length, () => 'still there: ' + folders(), 90000);
    await quit();
  });

  await check('a plain quit installs the update and opens nothing', async () => {
    await install(older);
    assert.equal(installed().release, olderVersion, 'an installer that is run by hand puts its release in place of the other one');
    await start('about:blank');
    await aboutSays(ready, 300000);
    await quit();
    await until(() => { try { return installed()?.release === newerVersion; } catch { return false; } }, 'the update was not installed', 60000);
    await helperEnds();
    await pause(3000);
    assert.deepEqual(await browsers(), [], 'a browser was opened');
  });

  await check('after a shutdown of Windows the next start finds the update again, and it is installed even when the browser is ended', async () => {
    await install(older);
    await start('about:blank');
    await aboutSays(ready, 300000);
    const downloads = asked.installer;
    // As at a shutdown: what waits ends first here, or it would install.
    browser.close();
    about = undefined;
    const all = await processes();
    await end(all.filter(one => one.path.endsWith('setup.exe')));
    await end(all.filter(one => !one.path.endsWith('setup.exe')));
    await helperEnds();
    assert.equal(installed().release, olderVersion);
    await pause(2000);
    const from = Date.now();
    await start('about:blank');
    await aboutSays(ready, 20000);
    console.log(`     offered again ${((Date.now() - from) / 1000).toFixed(1)} s after the start`);
    await pause(3000);
    assert.equal(asked.installer, downloads, 'it was downloaded again');
    browser.close();
    about = undefined;
    await end(await browsers());
    await until(() => { try { return installed()?.release === newerVersion; } catch { return false; } }, 'the update was not installed', 60000);
    await helperEnds();
  });

  await check('uninstalling removes the browser and an update that waits', async () => {
    await install(older);
    await start('about:blank');
    await aboutSays(ready, 300000);
    const {setup} = installed();
    browser.close();
    about = undefined;
    await run(setup, ['--uninstall', '--force-uninstall', '--verbose-logging']).catch(() => {});  // (its exit code is its own)
    // (A development build's setup.exe cannot remove its own folder while it runs: Windows holds the libraries beside it.)
    await until(async () => !existsSync(binary) && !folders().length, async () => `left: ${existsSync(product) ? readdirSync(product) : ''}; running: ${JSON.stringify(await processes())}`, 60000);
  });
}

let failed;
try {
  await main();
  console.log('WINDOWS_UPDATER_PASS');
} catch (error) {
  failed = error;
  console.error(`FAILED: ${error.stack}\nWhat it left to look at: ${dir}`);
} finally {
  server.close();
  server.closeAllConnections();
  await end(await processes().catch(() => []));
  if (existsSync(application)) {
    await pause(1000);
    try { await run(installed().setup, ['--uninstall', '--force-uninstall']).catch(() => {}); } catch {}
  }
  await pause(3000);
  for (const name of folders()) await rm(join(product, name), {recursive: true, force: true}).catch(() => {});
  if (existsSync(binary)) console.error(`STILL INSTALLED: ${application}`);
  else await rm(application, {recursive: true, force: true}).catch(() => {});
  if (!failed) await rm(dir, {recursive: true, force: true, maxRetries: 5, retryDelay: 1000}).catch(() => {});
}
process.exit(failed ? 1 : 0);
