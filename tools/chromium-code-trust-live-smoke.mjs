// Code from elsewhere, in an isolated packaged macOS development browser: what the real browser does with a mod that waits in quarantine.
// node tools/chromium-code-trust-live-smoke.mjs <packaged binary> [report]
//
// What a headless run can show is that nothing reads quarantine (docs/implementation-status.md, step 9, the live checks that are not about a click):
//   plantedModIsNeverLoaded        a valid mod, put in `<data folder>/Crescent Sync/incoming/mod.<id>/<hash>/` with an origin file and a record in the Profile that says on,
//                                  is not installed by the browser, not listed by `crescent mods list`, not staged in `Crescent Mods`, and not turned on by a restart.
//   quarantineIsLeftAsItWas        after two starts and a quit, every file under incoming/ has the bytes and the mode it had, and the browser made no `code-trust` file.
//   configFolderStaysEmpty         nothing was put in the config folder's `mods/`, `scripts/` or `superboosts/` by the browser.
// Not reachable here, and so the live checks of the list (they need a person's click and a window): the Review dialog's words and layout, Approve and Not now, the half second of
// guard, Approve staying off until a script was scrolled to its end, the Keychain prompt when the approval is first written, and an approval's files in the config folder.
//
// Rules of the run, as the mods live smoke: the browser is always --headless=new; HOME, the data folder and the config folder are new in a temporary folder and removed at the
// end; the browser reaches this computer only (ONLY_LOCAL_HOSTS). Only browsers this run started are ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, chmod, cp, mkdir, mkdtemp, readdir, readFile, realpath, rm, stat, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(process.argv[3] || 'build/chromium-code-trust-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-code-trust-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const MOD = 'live.planted';
const NAMES = ['plantedModIsNeverLoaded', 'quarantineIsLeftAsItWas', 'configFolderStaysEmpty'];

async function waitFor(check, description, timeout = 20000) {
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
const childEnvironment = () => {
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  return env;
};

const path = resolve(scratch, 'profile');
const config = resolve(scratch, 'config');
const dataFolder = resolve(path, 'Default');
const incoming = resolve(path, 'Crescent Sync', 'incoming');
await mkdir(dataFolder, {recursive: true});
await mkdir(config, {recursive: true});

async function crescent(...args) {
  const result = await exec(cli, [...args, '--json'], {env: {...childEnvironment(), CRESCENT_USER_DATA_DIR: path, CRESCENT_CONFIG_DIR: config}});
  return JSON.parse(result.stdout);
}

// Every file and folder below `root`, by relative name: its mode and, for a file, its bytes.
async function snapshot(root, base = root, into = {}) {
  for (const entry of await readdir(root, {withFileTypes: true}).catch(() => [])) {
    const full = resolve(root, entry.name);
    const key = full.slice(base.length);
    const info = await stat(full);
    if (entry.isDirectory()) {
      into[key] = 'dir ' + (info.mode & 0o777).toString(8);
      await snapshot(full, base, into);
    } else {
      into[key] = (info.mode & 0o777).toString(8) + ' ' + (await readFile(full)).toString('base64');
    }
  }
  return into;
}

// A mod made by the tool, then moved into quarantine the way PutFolderInQuarantine lays it out: files 0600 in <hash>/, and the origin file beside it.
const made = await crescent('mods', 'new', MOD);
assert.equal(made.ok, true, 'mods new said ' + JSON.stringify(made).slice(0, 300));
const validated = await crescent('mods', 'validate', resolve(config, 'mods', MOD));
assert.match(validated.hash, /^[0-9a-f]{64}$/);
const hash = validated.hash;
const versionFolder = resolve(incoming, 'mod.' + MOD, hash);
await mkdir(dirname(versionFolder), {recursive: true});
await cp(resolve(config, 'mods', MOD), versionFolder, {recursive: true});
await rm(resolve(config, 'mods'), {recursive: true, force: true});
await writeFile(resolve(dirname(versionFolder), hash + '.origin.json'), JSON.stringify({at: 1700000000, folder: '/somewhere/else', from: 'folder'}));
await chmod(resolve(path, 'Crescent Sync'), 0o700);
// What a click on Turn on would have made, for a mod that is not there: the engine must not act on a record for a mod it cannot find in the config folder.
await writeFile(resolve(dataFolder, 'Preferences'), JSON.stringify({session: {restore_on_startup: 1}, crescent: {mods: {[MOD]: {on: true, approved: hash}}}}));
const before = await snapshot(incoming);
assert.ok(Object.keys(before).length > 3, 'the planted version is there');

const started = new Set();
async function start() {
  await rm(resolve(path, 'DevToolsActivePort'), {force: true});
  const child = launchTestBrowser(binary, path, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config], ['about:blank'], childEnvironment());
  const browser = {child, cdp: null, quit: false};
  started.add(browser);
  const endpoint = await waitFor(async () => {
    const [port, pathPart] = (await readFile(resolve(path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && pathPart && 'ws://127.0.0.1:' + port + pathPart;
  }, 'No loopback debugger');
  browser.cdp = await connectCDP(endpoint);
  const {send} = browser.cdp;
  const {targetId} = await send('Target.createTarget', {url: 'chrome://extensions'});
  const {sessionId} = await send('Target.attachToTarget', {targetId, flatten: true});
  browser.extensions = async () => {
    const value = await send('Runtime.evaluate', {
      expression: `chrome.developerPrivate.getExtensionsInfo({includeDisabled: true, includeTerminated: true}).then(list => list.map(e => ({id: e.id, name: e.name, state: e.state})))`,
      returnByValue: true, awaitPromise: true}, sessionId);
    return value.result.value;
  };
  await waitFor(async () => (await browser.extensions()) !== undefined, 'chrome://extensions has no developerPrivate', 30000);
  return browser;
}
async function quit(browser) {
  if (browser.quit) return;
  browser.quit = true;
  try { await browser.cdp.close(); } catch {}
  await browser.child.stop();
  started.delete(browser);
}

const results = {};
const failures = {};
try {
  const seen = [];
  for (let run = 1; run <= 2; ++run) {
    const browser = await start();
    try {
      await sleep(8000);  // the engine's first scan, and past a late load
      seen.push({run, extensions: await browser.extensions(), staging: await readdir(resolve(dataFolder, 'Crescent Mods')).catch(() => [])});
    } finally {
      await quit(browser);
    }
  }
  try {
    for (const one of seen) {
      assert.deepEqual(one.extensions.filter(e => e.name.toLowerCase().includes('planted') || e.name.toLowerCase().includes('live')), [], 'run ' + one.run + ': an extension of the planted mod is installed');
      assert.deepEqual(one.staging, [], 'run ' + one.run + ': something is staged: ' + JSON.stringify(one.staging));
    }
    const list = await crescent('mods', 'list');
    assert.equal(JSON.stringify(list).includes(MOD), false, 'mods list shows the planted mod: ' + JSON.stringify(list).slice(0, 300));
    results.plantedModIsNeverLoaded = {runs: seen.length};
  } catch (error) { failures.plantedModIsNeverLoaded = error.message; }
  try {
    assert.deepEqual(await snapshot(incoming), before, 'quarantine changed');
    await assert.rejects(access(resolve(path, 'Crescent Sync', 'code-trust')), 'a code-trust file was made');
    results.quarantineIsLeftAsItWas = {files: Object.keys(before).length};
  } catch (error) { failures.quarantineIsLeftAsItWas = error.message; }
  try {
    for (const name of ['mods', 'scripts', 'superboosts']) {
      const found = await readdir(resolve(config, name)).catch(() => []);
      assert.deepEqual(found, [], name + '/ holds ' + JSON.stringify(found));
    }
    results.configFolderStaysEmpty = {};
  } catch (error) { failures.configFolderStaysEmpty = error.message; }
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...started]) await quit(browser).catch(() => {});
  await exec('chmod', ['-R', 'u+rwX', scratch]).catch(() => {});
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

const missing = NAMES.filter(name => !(name in results) && !(name in failures));
for (const name of missing) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('CODE_TRUST_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('CODE_TRUST_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
