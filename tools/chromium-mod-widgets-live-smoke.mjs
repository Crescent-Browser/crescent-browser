// A mod's lines in the sidebar, in an isolated packaged macOS development browser: what a real mod's worker gets from chrome.crescent.widgets.
// node tools/chromium-mod-widgets-live-smoke.mjs <packaged binary> [report]
//
// What the sidebar holds is read from config-status.json (`mods[].widgets`, written from the same lines the sidebar draws; native views are not in the accessibility
// tree DevTools gives). The checks that need no browser are in crescent_config_mod_widgets and mod_api_smoke.
//   workerFillsItsLine      a mod made by `crescent mods new --kind sidebar_widget` and turned on: its worker's first set is listed.
//   setChangesTheLine       the worker sets a text and a badge: both are listed.
//   refusalsKeepTheLine     a widget the manifest does not declare, a text of 81 characters, a control character and a tone that is none: each is refused with
//                           BAD_ARGUMENTS and the line stays as it was.
//   emptyTakesItAway        an empty text and no badge: no line.
//   rateIsBounded           130 sets at once: the ones over 120 in 10 seconds are refused with LIMIT.
//   unplacedIsNotListed     with its `[widget]` table gone from layout.toml the line is not listed; with it back it is.
//   badAddressIsSaid        a second mod whose widget opens `https://[:::]/`, which Chromium cannot read: its entry has a problem that says so.
//   goneWhenOff             with a line listed, the mod's source changes, which turns it off: the line is gone.
// Not reachable headless: how the row looks, its place in the sidebar, the tooltip, keyboard and screen reader, a click (live checks by hand,
// docs/implementation-status.md).
//
// Rules of the run: the browser is always --headless=new. HOME, the data folder and the config folder are new temporary folders, removed at the end; no real
// Profile or default folder is read or written. The browser reaches this computer only. Only browsers this run started are ended. The mod is turned on by writing
// the engine's own record into the new Profile's preferences, as tools/chromium-mods-live-smoke.mjs does.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {execFile} from 'node:child_process';
import {access, appendFile, mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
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
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(process.argv[3] || 'build/chromium-mod-widgets-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-mod-widgets-live-'));
const home = resolve(scratch, 'home');
const data = resolve(scratch, 'data');
const config = resolve(scratch, 'config');
await mkdir(home);
await mkdir(resolve(data, 'Default'), {recursive: true});
await mkdir(config);

const MOD = 'live.widget', BAD = 'live.address';
const sha256 = bytes => createHash('sha256').update(bytes).digest();
// native/core/config/mods_state.cc: ModExtensionKey, ExtensionIdFromKey.
const key = sha256(Buffer.concat([Buffer.from('crescent/mod-key/1'), Buffer.from([0]), Buffer.from(MOD)]));
const EXTENSION = [...sha256(key).subarray(0, 16)].map(b => 'abcdefghijklmnop'[b >> 4] + 'abcdefghijklmnop'[b & 15]).join('');

const environment = () => {
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  return {...env, CRESCENT_USER_DATA_DIR: data, CRESCENT_CONFIG_DIR: config};
};
const crescent = async (...args) => JSON.parse((await exec(cli, [...args, '--json'], {env: environment(), timeout: 30000})).stdout);
async function waitFor(check, description, timeout = 30000) {
  const end = Date.now() + timeout;
  let last = '';
  do {
    try {
      const result = await check();
      if (result) return result;
    } catch (error) { last = error.message; }
    await sleep(200);
  } while (Date.now() < end);
  throw new Error(description + (last ? ' (' + last + ')' : ''));
}
// The mod's entry of config-status.json, and its lines.
const statusMod = async () => (JSON.parse(await readFile(resolve(data, 'config-status.json'), 'utf8')).mods || []).find(mod => mod.id === MOD);
const lines = async () => (await statusMod())?.widgets ?? [];
const linesAre = (expected, description) => waitFor(async () => {
  const mod = await statusMod();
  return mod && JSON.stringify(mod.widgets ?? []) === JSON.stringify(expected);
}, description);

const results = {}, failures = {};
async function check(name, body) {
  try { results[name] = await body(); } catch (error) { failures[name] = error.message; }
}

let browser = null, cdp = null;
try {
  await crescent('mods', 'new', MOD, '--kind', 'sidebar_widget');
  const validated = await crescent('mods', 'validate', resolve(config, 'mods', MOD));
  assert.match(validated.hash, /^[0-9a-f]{64}$/);
  const placed = `[widget.timer]\nslot = "sidebar.top"\nsource = "mod:${MOD}/main"\n`;
  await writeFile(resolve(config, 'layout.toml'), placed);
  await crescent('mods', 'new', BAD, '--kind', 'sidebar_widget');
  const manifestPath = resolve(config, 'mods', BAD, 'manifest.json');
  const manifest = JSON.parse(await readFile(manifestPath, 'utf8'));
  manifest.crescent.entries.sidebar_widget[0].on_click = {open: 'https://[:::]/'};
  await writeFile(manifestPath, JSON.stringify(manifest, null, 2));
  const validatedBad = await crescent('mods', 'validate', resolve(config, 'mods', BAD));
  assert.match(validatedBad.hash, /^[0-9a-f]{64}$/);
  await writeFile(resolve(data, 'Default', 'Preferences'), JSON.stringify({crescent: {mods: {
    [MOD]: {on: true, approved: validated.hash}, [BAD]: {on: true, approved: validatedBad.hash}}}}));
  browser = launchTestBrowser(binary, data, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config], ['about:blank'], environment());
  const endpoint = await waitFor(async () => {
    const [port, path] = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && path && 'ws://127.0.0.1:' + port + path;
  }, 'No loopback debugger');
  cdp = await connectCDP(endpoint);
  const {send} = cdp;
  // Runs an expression in the mod's worker. Attaching keeps it awake for the length of the call.
  let session = null;
  const inWorker = async expression => {
    for (let attempt = 0; ; ++attempt) {
      try {
        if (!session) {
          const target = await waitFor(async () => (await send('Target.getTargets')).targetInfos
            .find(info => info.type === 'service_worker' && info.url.startsWith('chrome-extension://' + EXTENSION + '/')), 'the mod has no worker');
          session = (await send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
        }
        const value = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true}, session);
        if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 400));
        return value.result.value;
      } catch (error) {
        session = null;
        if (attempt > 2) throw error;
        await sleep(500);
      }
    }
  };
  const set = (id, content) => inWorker(`chrome.crescent.widgets.set(${JSON.stringify(id)}, ${JSON.stringify(content)}).then(() => 'ok', error => error.message)`);
  const shown = [{id: 'main', text: '24:59', badge: '3'}];

  await check('workerFillsItsLine', async () => {
    await linesAre([{id: 'main', text: 'Widget', badge: ''}], 'the worker\'s first line is not listed');
    return true;
  });
  await check('setChangesTheLine', async () => {
    assert.equal(await set('main', {text: '24:59', badge: '3', tooltip: 'Focus', tone: 'accent'}), 'ok');
    await linesAre(shown, 'the new line is not listed');
    return true;
  });
  await check('refusalsKeepTheLine', async () => {
    const said = [];
    for (const [id, content] of [['other', {text: 'a'}], ['main', {text: 'a'.repeat(81)}], ['main', {text: 'a\nb'}], ['main', {text: 'a', tone: 'red'}]]) {
      said.push(await set(id, content));
      assert.match(said.at(-1), /^BAD_ARGUMENTS: /);
    }
    await sleep(7000);
    assert.deepEqual(await lines(), shown);
    return said;
  });
  await check('emptyTakesItAway', async () => {
    assert.equal(await set('main', {text: ''}), 'ok');
    await linesAre([], 'the line stayed');
    return true;
  });
  await check('rateIsBounded', async () => {
    await sleep(10500);
    const said = await inWorker(`Promise.all(Array.from({length: 130}, (_, i) => chrome.crescent.widgets.set('main', {text: 'n' + i}).then(() => 'ok', error => error.message)))`);
    assert.equal(said.filter(answer => answer === 'ok').length, 120, 'accepted');
    assert.equal(said.filter(answer => answer.startsWith('LIMIT: ')).length, 10, 'refused');
    return true;
  });
  await check('unplacedIsNotListed', async () => {
    await waitFor(async () => (await lines()).length === 1, 'there is no line to unplace');
    await writeFile(resolve(config, 'layout.toml'), '');
    await linesAre([], 'a line that is not placed is listed');
    await writeFile(resolve(config, 'layout.toml'), placed);
    await waitFor(async () => (await lines()).length === 1, 'the placed line did not come back');
    return true;
  });
  await check('badAddressIsSaid', async () => await waitFor(async () => {
    const mod = (JSON.parse(await readFile(resolve(data, 'config-status.json'), 'utf8')).mods || []).find(entry => entry.id === BAD);
    return mod?.problems.find(problem => problem.includes('cannot be read'));
  }, 'no problem says the address cannot be read'));
  await check('goneWhenOff', async () => {
    await waitFor(async () => (await lines()).length === 1, 'there is no line to take away');
    await appendFile(resolve(config, 'mods', MOD, 'worker.js'), '\n// changed\n');
    await waitFor(async () => {
      const mod = await statusMod();
      return mod && mod.on === false && !mod.widgets;
    }, 'the line stayed after the mod was turned off');
    return true;
  });
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  try { cdp?.close(); } catch {}
  if (browser) await browser.stop().catch(() => {});
  await exec('chmod', ['-R', 'u+rwX', scratch]).catch(() => {});  // the copies of a mod are read-only
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

const names = ['workerFillsItsLine', 'setChangesTheLine', 'refusalsKeepTheLine', 'emptyTakesItAway', 'rateIsBounded', 'unplacedIsNotListed', 'badAddressIsSaid', 'goneWhenOff'];
const pass = names.every(name => name in results) && Object.keys(failures).length === 0;
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({pass, failures, ...results}, null, 2));
if (pass) console.log('MOD_WIDGETS_LIVE_PASS');
else {
  console.error('MOD_WIDGETS_LIVE_FAIL ' + JSON.stringify(failures));
  process.exitCode = 1;
}
