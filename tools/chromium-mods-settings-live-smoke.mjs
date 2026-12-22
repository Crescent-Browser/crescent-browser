// What a running browser says of its mods, and what `crescent mods add` may do with no grant, in an isolated packaged macOS development browser.
// node tools/chromium-mods-settings-live-smoke.mjs <packaged binary> [report]
//
//   listSaysWhatIsOn        `crescent mods list` gives each mod's state in the Profile: the mod that is on is "on", the other "off".
//   statusHasMods           config-status.json has `mods` with the same two entries.
//   editIsSeen              after a change to the mod that is on, both say it changed and is off (waited for after two different pauses).
//   addNeedsTheGrant        `crescent mods add` of a valid folder, with nothing allowed, exits 4, and nothing is put in quarantine or in mods/.
// Not reachable headless: the person's "Allow" for `mods add` (so no successful add runs here; mods_settings_smoke covers it), Settings > Mods and the turn-on
// prompt. Both are live checks by hand (docs/implementation-status.md).
//
// Rules of the run: the browser is always --headless=new. HOME, the data folder and the config folder are new temporary folders, removed at the end; no real
// Profile or default folder is read or written. The browser reaches this computer only. Only browsers this run started are ended. The mod is turned on by writing
// the engine's own record into the new Profile's preferences, as tools/chromium-mods-live-smoke.mjs does, and the control channel is switched on in its Local State.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, appendFile, mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(process.argv[3] || 'build/chromium-mods-settings-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-mods-settings-live-'));
const home = resolve(scratch, 'home');
const data = resolve(scratch, 'data');
const config = resolve(scratch, 'config');
await mkdir(home);
await mkdir(resolve(data, 'Default'), {recursive: true});
await mkdir(config);

const environment = () => {
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  return {...env, CRESCENT_USER_DATA_DIR: data, CRESCENT_CONFIG_DIR: config};
};
// The exit code and the JSON of one call of the tool.
async function crescent(...args) {
  let code = 0, out;
  try {
    out = (await exec(cli, [...args, '--json'], {env: environment(), timeout: 90000})).stdout;
  } catch (error) {
    code = error.code;
    out = error.stdout;
  }
  let json = null;
  try { json = JSON.parse(out); } catch {}
  return {code, json, out: String(out)};
}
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
const statesOfList = async () => {
  const {json, out} = await crescent('mods', 'list');
  assert.ok(json && Array.isArray(json.mods), 'mods list said ' + out.slice(0, 300));
  return Object.fromEntries(json.mods.map(mod => [mod.id ?? mod.folder, mod.profileState]));
};
const statusMods = async () => JSON.parse(await readFile(resolve(data, 'config-status.json'), 'utf8')).mods || [];

const ON = 'live.on', OFF = 'live.off';
const results = {}, failures = {};
async function check(name, body) {
  try { results[name] = await body(); } catch (error) { failures[name] = error.message; }
}

let browser = null;
try {
  for (const id of [ON, OFF]) assert.equal((await crescent('mods', 'new', id)).code, 0, 'mods new');
  const validated = await crescent('mods', 'validate', resolve(config, 'mods', ON));
  assert.match(validated.json.hash, /^[0-9a-f]{64}$/);
  await writeFile(resolve(data, 'Default', 'Preferences'), JSON.stringify({crescent: {mods: {[ON]: {on: true, approved: validated.json.hash}}}}));
  await writeFile(resolve(data, 'Local State'), JSON.stringify({crescent: {control: {enabled: true}}}));
  browser = launchTestBrowser(binary, data, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config], ['about:blank'], environment());

  await check('listSaysWhatIsOn', async () => await waitFor(async () => {
    const states = await statesOfList();
    return states[ON] === 'on' && states[OFF] === 'off' && states;
  }, 'mods list did not give the states'));
  await check('statusHasMods', async () => await waitFor(async () => {
    const mods = await statusMods();
    const on = mods.find(mod => mod.id === ON), off = mods.find(mod => mod.id === OFF);
    return on && off && on.state === 'on' && on.on === true && off.state === 'off' && off.on === false && mods;
  }, 'config-status.json did not have the mods'));
  await check('editIsSeen', async () => {
    await sleep(1500);
    await appendFile(resolve(config, 'mods', ON, 'panel.html'), '\n<!-- changed -->\n');
    const changed = async () => (await statesOfList())[ON] === 'changed' && (await statusMods()).some(mod => mod.id === ON && mod.state === 'changed' && mod.on === false);
    await waitFor(changed, 'the change was not seen');
    await sleep(5000);
    assert.ok(await changed(), 'the mod did not stay changed');
    return true;
  });
  await check('addNeedsTheGrant', async () => {
    const source = resolve(scratch, 'elsewhere');
    await mkdir(source);
    for (const file of ['manifest.json', 'panel.html', 'crescent-theme.js']) await writeFile(resolve(source, file), await readFile(resolve(config, 'mods', OFF, file)));
    // Nobody is there to answer the prompt: the request waits a minute and is then refused.
    const added = await crescent('mods', 'add', source);
    assert.equal(added.code, 4, 'mods add without a grant exited ' + added.code + ': ' + added.out.slice(0, 300));
    await sleep(2000);
    await assert.rejects(access(resolve(data, 'Crescent Sync', 'incoming')), 'something was put in quarantine');
    return {code: added.code};
  });
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  if (browser) await browser.stop().catch(() => {});
  await exec('chmod', ['-R', 'u+rwX', scratch]).catch(() => {});  // the copies of a mod are read-only
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

const names = ['listSaysWhatIsOn', 'statusHasMods', 'editIsSeen', 'addNeedsTheGrant'];
const pass = names.every(name => name in results) && Object.keys(failures).length === 0;
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({pass, failures, ...results}, null, 2));
if (pass) console.log('MODS_SETTINGS_LIVE_PASS');
else {
  console.error('MODS_SETTINGS_LIVE_FAIL ' + JSON.stringify(failures));
  process.exitCode = 1;
}
