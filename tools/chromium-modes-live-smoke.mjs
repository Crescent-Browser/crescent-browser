// Modes, in an isolated packaged macOS development browser: what a real Profile, a real mod's line and real keys do with them.
// node tools/chromium-modes-live-smoke.mjs <packaged binary> [report]
//
// The layers and the refusals are in the core's crescent_config_modes test, and on, off, a crash between the two and the edits in the modes_smoke executable (Chromium's
// real base, a real file system and a real config service). This run is what those cannot reach: the keys of keybindings.toml, the preference a page of the browser
// reads, the lines the sidebar draws, a restart and Local State. The mode sets a setting a page can read (search suggestions), two it cannot (the tab size and the
// sidebar's side; they are checked only for never being written), asks for one it may not (the colour mode: the status says so), and hides a mod's line in a widget slot. Each name below is a check.
//   offAtTheStart         With modes/focus.toml there and nobody asking: no mode is on, the setting is the person's and the mod's line is listed.
//   keyTurnsItOn          The key bound to mode:focus: config-status.json says focus is on, a chrome://settings page reads the mode's value of the setting, and the line
//                         the mode hides is no longer listed.
//   restartKeepsItOn      Quit and start again on the same folders: the mode is on as before, and Local State says which.
//   commandTurnsItOff     The key bound to mode.off: the person's value and the line are back, and the status says no mode is on.
//   keyTogglesAnEdit      On again; the mode's file is edited while it is on (it no longer sets the setting): the person's value is back with the mode still on. The key
//                         then turns it off.
//   deletedFileTurnsOff   On again, the mode's file is deleted: the mode goes off by itself and the person's value and line are back.
//   nothingWasWritten     After the last quit the Profile's preferences hold the person's value and no value of the mode's, and settings.toml, layout.toml and
//                         keybindings.toml are byte for byte what they were.
// Not reachable here: the pill, the command bar's rows, Settings > Advanced > Mode, the "Set by the mode" line, and what the colour mode looks like (native views).
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a
// temporary folder for every run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only
// (ONLY_LOCAL_HOSTS). Only browsers this run started are ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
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
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-',
  resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(process.argv[3] || 'build/chromium-modes-live-result.json');
// The real path: the browser reports the folders it opened, and /var and /private/var are one folder.
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-modes-live-'));
const home = resolve(scratch, 'home');
const data = resolve(scratch, 'data');
const config = resolve(scratch, 'config');
await mkdir(home);
await mkdir(resolve(data, 'Default'), {recursive: true});
await mkdir(resolve(config, 'modes'), {recursive: true});

const MOD = 'live.widget';
const PREF = 'search.suggest_enabled';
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

const MODE = `title = "Focus"
[settings.appearance]
mode = "mono"
tab_size = "compact"
[settings.sidebar]
side = "right"
[settings.search]
suggestions = false
[widget.timer]
hidden = true
`;
// The same mode without the setting the page reads.
const EDITED = MODE.replace('[settings.search]\nsuggestions = false\n', '');
const OWN = {
  'settings.toml': '# the person\'s own\n',
  'layout.toml': `[widget.timer]\nslot = "sidebar.top"\nsource = "mod:${MOD}/main"\n`,
  'keybindings.toml': '[all]\n"Ctrl+Shift+F9" = "mode:focus"\n"Ctrl+Shift+F10" = "mode.off"\n',
};
const modeFile = resolve(config, 'modes', 'focus.toml');

const status = async () => JSON.parse(await readFile(resolve(data, 'config-status.json'), 'utf8'));
const lineCount = async () => ((await status()).mods || []).find(mod => mod.id === MOD)?.widgets?.length ?? 0;

let browser = null;
async function quit() {
  if (!browser) return;
  const gone = browser;
  browser = null;
  try { gone.cdp.close(); } catch {}
  await gone.child.stop().catch(() => {});
}
// A browser on the run's folders, with a tab to press keys on and a chrome://settings tab to read the setting from.
async function start() {
  await rm(resolve(data, 'DevToolsActivePort'), {force: true});
  const child = launchTestBrowser(binary, data, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config], ['about:blank'], environment());
  browser = {child, cdp: {close() {}}};
  const endpoint = await waitFor(async () => {
    const [port, path] = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && path && 'ws://127.0.0.1:' + port + path;
  }, 'No loopback debugger');
  const cdp = await connectCDP(endpoint);
  browser.cdp = cdp;
  const {send} = cdp;
  const targets = async () => (await send('Target.getTargets')).targetInfos;
  const blank = (await waitFor(async () => (await targets()).find(t => t.type === 'page' && t.url === 'about:blank'), 'No tab')).targetId;
  const {targetId: settings} = await send('Target.createTarget', {url: 'chrome://settings/', background: true});
  const sessions = new Map();
  const session = async targetId => {
    if (!sessions.has(targetId)) sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
    return sessions.get(targetId);
  };
  const evaluate = async (targetId, expression) => {
    try {
      const value = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true}, await session(targetId));
      if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 400));
      return value.result.value;
    } catch (error) {
      // A navigation into a chrome:// page swaps the tab's renderer, which ends the DevTools session of the tab.
      sessions.delete(targetId);
      throw error;
    }
  };
  browser.value = () => evaluate(settings, `new Promise(done => chrome.settingsPrivate.getPref(${JSON.stringify(PREF)}, pref => done(pref.value)))`);
  browser.press = async name => {
    const [windows, native] = name === 'F9' ? [120, 101] : [121, 109];
    await send('Target.activateTarget', {targetId: blank});
    for (const type of ['rawKeyDown', 'keyUp']) {
      await send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: windows, nativeVirtualKeyCode: native, key: name, code: name}, await session(blank));
    }
  };
  await waitFor(async () => typeof await browser.value() === 'boolean', 'the settings page does not read the preference');
  await waitFor(async () => (await status()).files.some(file => JSON.stringify(file).includes('keybindings.toml')), 'keybindings.toml is not read');
  await sleep(1500);  // the keys are applied on the UI thread after the file is read
}

// What shows of a mode: the status, the preference a page reads and the mod's line.
const shows = (on, value, lines, description) => waitFor(async () => {
  const mode = (await status()).mode;
  return (mode?.on === true) === on && (!on || mode.selected === 'focus') && await browser.value() === value && await lineCount() === lines;
}, description);
const isOn = description => shows(true, false, 0, description);
const isOff = description => shows(false, true, 1, description);
const localState = async () => JSON.parse(await readFile(resolve(data, 'Local State'), 'utf8')).crescent?.mode?.active ?? '';

const results = {}, failures = {};
async function check(name, body) {
  try { results[name] = await body(); } catch (error) { failures[name] = error.message; }
}

try {
  for (const [name, text] of Object.entries(OWN)) await writeFile(resolve(config, name), text);
  await writeFile(modeFile, MODE);
  await crescent('mods', 'new', MOD, '--kind', 'sidebar_widget');
  const validated = await crescent('mods', 'validate', resolve(config, 'mods', MOD));
  assert.match(validated.hash, /^[0-9a-f]{64}$/);
  await writeFile(resolve(data, 'Default', 'Preferences'), JSON.stringify({
    search: {suggest_enabled: true},
    crescent: {mods: {[MOD]: {on: true, approved: validated.hash}}},
  }));
  await start();

  await check('offAtTheStart', async () => {
    await isOff('a mode is on, or the line is not there');
    return true;
  });
  await check('keyTurnsItOn', async () => {
    await browser.press('F9');
    await isOn('mode:focus did not turn Focus on');
    const file = (await status()).files.find(each => each.name === 'modes/focus.toml');
    assert.match(JSON.stringify(file), /settings\.appearance\.mode: a mode cannot set this/);
    return (await status()).mode;
  });
  await check('restartKeepsItOn', async () => {
    await quit();
    assert.equal(await localState(), 'focus');
    await start();
    await isOn('Focus is not on after a restart');
    return true;
  });
  await check('commandTurnsItOff', async () => {
    await browser.press('F10');
    await isOff('mode.off did not give the person\'s own back');
    return true;
  });
  await check('keyTogglesAnEdit', async () => {
    await browser.press('F9');
    await isOn('Focus did not come on again');
    await writeFile(modeFile, EDITED);
    await shows(true, true, 0, 'an edit of the mode did not apply while it was on');
    await browser.press('F9');
    await isOff('the same key did not turn Focus off');
    await writeFile(modeFile, MODE);
    await sleep(1500);
    return true;
  });
  await check('deletedFileTurnsOff', async () => {
    await browser.press('F9');
    await isOn('Focus did not come on again');
    await rm(modeFile);
    await isOff('a deleted mode stayed on');
    return (await status()).mode ?? null;
  });
  await check('nothingWasWritten', async () => {
    await quit();
    const prefs = JSON.parse(await readFile(resolve(data, 'Default', 'Preferences'), 'utf8'));
    assert.notEqual(prefs.search?.suggest_enabled, false, 'the mode\'s value is in the preferences');
    assert.equal(prefs.crescent?.appearance?.mode, undefined, 'the colour mode was written');
    assert.equal(prefs.crescent?.appearance?.tab_scale, undefined, 'the tab size was written');
    assert.equal(prefs.crescent?.appearance?.sidebar_side, undefined, 'the sidebar side was written');
    for (const [name, text] of Object.entries(OWN)) assert.equal(await readFile(resolve(config, name), 'utf8'), text, name + ' changed');
    assert.equal(await localState(), '');
    return true;
  });
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  await quit();
  await exec('chmod', ['-R', 'u+rwX', scratch]).catch(() => {});  // the copies of a mod are read-only
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

const names = ['offAtTheStart', 'keyTurnsItOn', 'restartKeepsItOn', 'commandTurnsItOff', 'keyTogglesAnEdit', 'deletedFileTurnsOff', 'nothingWasWritten'];
const pass = names.every(name => name in results) && Object.keys(failures).length === 0;
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({pass, failures, ...results}, null, 2));
if (pass) console.log('MODES_LIVE_PASS');
else {
  console.error('MODES_LIVE_FAIL ' + JSON.stringify(failures));
  process.exitCode = 1;
}
