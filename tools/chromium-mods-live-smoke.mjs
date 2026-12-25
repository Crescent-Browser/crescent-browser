// Mods that are turned on, in an isolated packaged macOS development browser: what the engine and Chromium do with a real extension.
// node tools/chromium-mods-live-smoke.mjs <packaged binary> [report]
//
// The numbers are the live checks of docs/implementation-status.md (round 3). The checks that need no browser are in mods_load_test and mods_service_smoke.
//   loadsWithDeveloperModeOff           live checks 1, 2, 6: a mod that is on is installed, enabled, unpacked, from its copy in the Profile's `Crescent Mods`,
//                                       with developer mode off, the engine wrote `crescent.mods_installed` itself, and no post-load "not what was approved"
//                                       report took it down again.
//   restartKeepsItLoaded                live check 3: quit and start again on the same folders: the mod comes back enabled, with no error state, and once it
//                                       is enabled nothing unloads or loads it again.
//   developerModeToggledWhileRunning    live check 4: developer mode on, then off, while the mod runs: it stays enabled, with no unload on the way.
//   plainExtensionInStagingRefused      live check 7: an extension that is not a mod, copied into `Crescent Mods/<id>/<64 hex>` of a Profile no mod was ever
//                                       turned on in, is neither installed nor enabled with developer mode off and on; the same extension outside any
//                                       `Crescent Mods` folder, loaded the same way, is loaded (the control).
//   uninstallBySomeoneElseIsKept        live check 8: an uninstall of the mod's extension takes its id out of `crescent.mods_installed`, and the engine does not
//                                       load it again, neither at once nor after the next start. The extensions page's Remove asks for a click on a native
//                                       dialog, which a headless run cannot give, so the extension removes itself (chrome.management.uninstallSelf from a page
//                                       of its own): an uninstall the engine did not make, through the same ExtensionRegistrar path and observers.
//   editChangesTheMod                   the design of the round (no number in the list): a mod's source file changes while the browser runs: the extension is no
//                                       longer enabled, and the Profile's record is off with `changed` set to the new hash and `approved` kept.
//   removedByTheTool                    a mod that is on: `crescent mods remove` without --yes changes nothing; with it the folder is in
//                                       config-backups/, the extension is uninstalled, and the Profile has no record and no copy of it. The folder moved back is a mod
//                                       that is off.
// Not reachable here: 9 (a real refusal by Chromium needs a policy or an extension state this harness cannot make without a product change), 10 (the read-only
// copy removal on APFS/ext4 and the watcher on a deep or huge mods/ are about file systems and sizes, not about one packaged run), 11 (Windows).
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a
// temporary folder for every run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only
// (ONLY_LOCAL_HOSTS). Only browsers this run started are ended.
//
// Which API shows the extensions: chrome.developerPrivate of a chrome://extensions page (getExtensionsInfo, getProfileConfiguration, updateProfileConfiguration,
// onItemStateChanged). It is what that page itself uses, it shows state, location, path, disable reasons and errors in one answer, and it has the events.
// chrome.management is used only for the uninstall, from a page of the mod's own extension.
//
// Why the Profile's `crescent.mods` is written before the first start, and nothing else: a person turns a mod on in Crescent's own window, and that window is not
// there yet. What that click makes is the engine's own record, `{on: true, approved: <hash the person was shown>, grant: <hash of the permission set>}`, in the
// Profile's preferences (`crescent.mods`). It is the only thing that is Profile data and not the engine's: the engine reads it at its first start and does what
// a turned-on mod gets. `approved` is the hash `crescent mods validate` prints for the folder, which is what the person was shown. `grant` is only stored for a
// later row and nothing compares it, so it is left out. `crescent.mods_installed` (extension id -> mod id) is NOT written here: the engine remembers the id itself
// before it calls Chromium (RememberInstalled), and check 1 asserts that it did.
// The developer-mode preference is not written by hand either: Chromium keeps an integrity hash for it. The run that needs it on turns it on through the
// extensions API and restarts.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {execFile} from 'node:child_process';
import {access, appendFile, mkdir, mkdtemp, readdir, readFile, realpath, rename, rm, writeFile} from 'node:fs/promises';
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
const report = resolve(process.argv[3] || 'build/chromium-mods-live-result.json');
// The real path: the browser reports the folder it opened, and /var and /private/var are one folder.
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-mods-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const MOD = 'live.smoke';
const NAMES = ['loadsWithDeveloperModeOff', 'restartKeepsItLoaded', 'developerModeToggledWhileRunning',
  'plainExtensionInStagingRefused', 'uninstallBySomeoneElseIsKept', 'editChangesTheMod', 'removedByTheTool'];

// ---- Mod ids, as the engine makes them (native/core/config/mods_state.cc: ModExtensionKey, ExtensionIdFromKey) ----
const sha256 = bytes => createHash('sha256').update(bytes).digest();
function extensionIdOf(modId) {
  const key = sha256(Buffer.concat([Buffer.from('crescent/mod-key/1'), Buffer.from([0]), Buffer.from(modId)]));
  return [...sha256(key).subarray(0, 16)].map(b => 'abcdefghijklmnop'[b >> 4] + 'abcdefghijklmnop'[b & 15]).join('');
}
const EXTENSION = extensionIdOf(MOD);

// ---- Small helpers ----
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

// A check the harness cannot drive (as opposed to one the browser failed).
class NotRun extends Error {}

const childEnvironment = () => {
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  return env;
};

// A Profile of this run: the browser's data folder, the config folder, and the sources of the mods.
async function makeProfile(name) {
  const path = resolve(scratch, name);
  const config = resolve(scratch, name + '-config');
  await mkdir(resolve(path, 'Default'), {recursive: true});
  await mkdir(config, {recursive: true});
  return {name, path, config, dataFolder: resolve(path, 'Default'), staging: resolve(path, 'Default', 'Crescent Mods')};
}

// The tool takes the browser's data folder and the config folder from the environment, and --json goes after the verb. A call that fails says what the tool printed.
async function crescent(profile, ...args) {
  let result;
  try {
    result = await exec(cli, [...args, '--json'], {env: {...childEnvironment(), CRESCENT_USER_DATA_DIR: profile.path, CRESCENT_CONFIG_DIR: profile.config}});
  } catch (error) {
    throw new Error('crescent ' + args.join(' ') + ' exited ' + error.code + ': ' + String(error.stdout || error.stderr || error.message).trim().slice(-400));
  }
  try {
    return JSON.parse(result.stdout);
  } catch {
    throw new Error('crescent ' + args.join(' ') + ' printed no JSON: ' + String(result.stdout).trim().slice(-400));
  }
}

// A mod made by the tool itself, in the profile's config folder, and turned on the way the engine keeps it (see the top of this file).
async function makeModProfile(name) {
  const profile = await makeProfile(name);
  const made = await crescent(profile, 'mods', 'new', MOD);
  assert.equal(made.ok, true, 'mods new said ' + JSON.stringify(made).slice(0, 300));
  profile.source = resolve(profile.config, 'mods', MOD);
  assert.equal(made.folder, profile.source);
  const validated = await crescent(profile, 'mods', 'validate', profile.source);
  assert.equal(validated.ok, true, 'mods validate said ' + JSON.stringify(validated).slice(0, 300));
  assert.equal(validated.id, MOD);
  assert.match(validated.hash, /^[0-9a-f]{64}$/);
  profile.hash = validated.hash;
  profile.staged = resolve(profile.staging, MOD, profile.hash);
  await writeFile(resolve(profile.dataFolder, 'Preferences'), JSON.stringify({
    session: {restore_on_startup: 1},
    crescent: {mods: {[MOD]: {on: true, approved: profile.hash}}},
  }));
  return profile;
}

async function preferences(profile) { return JSON.parse(await readFile(resolve(profile.dataFolder, 'Preferences'), 'utf8')); }
// Developer mode is a protected setting: Chromium keeps it in Secure Preferences, with a checksum (a value put in Preferences by hand is dropped at the start).
const developerModeOnDisk = async profile =>
  JSON.parse(await readFile(resolve(profile.dataFolder, 'Secure Preferences'), 'utf8').catch(() => '{}')).extensions?.ui?.developer_mode === true;
// The file is written when the browser quits (or some seconds after a change), so a read waits for what it expects.
const preferencesWhen = (profile, accept, description) => waitFor(async () => {
  const prefs = await preferences(profile);
  return accept(prefs) ? prefs : false;
}, description, 15000);

const started = new Set();
async function quit(browser) {
  if (browser.quit) return;
  browser.quit = true;
  try { await browser.cdp.close(); } catch {}
  await browser.child.stop();
  started.delete(browser);
}

// Starts a browser on the profile (headless, this computer only), and opens a chrome://extensions page to ask it about extensions with.
// `load`: what --load-extension gets. The page also records every onItemStateChanged event from the moment it is open, so a test can say what was loaded
// and unloaded after that (a load that happened before the page was open is not seen; each test says what that costs it).
async function start(profile, load = null) {
  await rm(resolve(profile.path, 'DevToolsActivePort'), {force: true});
  const child = launchTestBrowser(binary, profile.path, load, 'Default',
    ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + profile.config], ['about:blank'], childEnvironment());
  const browser = {child, profile, cdp: null, quit: false};
  started.add(browser);
  try {
    const endpoint = await waitFor(async () => {
      const [port, pathPart] = (await readFile(resolve(profile.path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      return /^\d+$/.test(port) && pathPart && 'ws://127.0.0.1:' + port + pathPart;
    }, 'No loopback debugger');
    browser.cdp = await connectCDP(endpoint);
    const {send} = browser.cdp;
    const {targetId} = await send('Target.createTarget', {url: 'chrome://extensions'});
    let sessionId = null;
    const page = async (method, params) => {
      for (let attempt = 0; ; ++attempt) {
        try {
          sessionId ??= (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId;
          return await send(method, params, sessionId);
        } catch (error) {
          // A navigation into a chrome:// page swaps the tab's renderer, which ends the DevTools session of the tab.
          if (attempt > 3 || !String(error.message).includes('Session with given id not found')) throw error;
          sessionId = null;
        }
      }
    };
    const evaluate = async (expression, userGesture = false) => {
      const value = await page('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture});
      // The message is made only when there is an exception: JSON.stringify(undefined) has no slice.
      if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 400));
      return value.result.value;
    };
    await waitFor(async () => evaluate(`location.href.startsWith('chrome://extensions') && !!(chrome.developerPrivate && chrome.developerPrivate.getExtensionsInfo)`),
      'chrome://extensions has no developerPrivate');
    await evaluate(`(() => {
      if (window.__smoke) return true;
      const api = chrome.developerPrivate;
      const events = [];
      api.onItemStateChanged.addListener(e => events.push({type: e.event_type, id: e.item_id}));
      window.__smoke = {events};
      return true;
    })()`);
    Object.assign(browser, {
      evaluate,
      extensions: () => evaluate(`chrome.developerPrivate.getExtensionsInfo({includeDisabled: true, includeTerminated: true})
        .then(list => list.map(e => ({id: e.id, name: e.name, state: e.state, location: e.location, path: e.path || '',
          disableReasons: Object.entries(e.disableReasons).filter(([, v]) => v === true).map(([k]) => k),
          errors: e.runtimeErrors.length + e.manifestErrors.length,
          errorText: [...e.manifestErrors, ...e.runtimeErrors].slice(0, 50).map(x => String(x.message).slice(0, 300) + (x.source ? ' (' + String(x.source).slice(0, 120) + ')' : ''))})))`),
      developerMode: () => evaluate('chrome.developerPrivate.getProfileConfiguration().then(c => c.inDeveloperMode)'),
      setDeveloperMode: async on => {
        await evaluate(`chrome.developerPrivate.updateProfileConfiguration({inDeveloperMode: ${on}}).then(() => true)`);
        await waitFor(async () => (await browser.developerMode()) === on, 'developer mode did not become ' + on);
      },
      events: () => evaluate('window.__smoke.events.slice()'),
      // The extension removes itself from a page of its own (chrome.management.uninstallSelf asks nothing when told not to). It is an uninstall the engine
      // did not make, through the same path as the extensions page's Remove: ExtensionRegistrar::UninstallExtension and its observers.
      uninstallSelf: async (id, pagePath) => {
        const {targetId: own} = await send('Target.createTarget', {url: 'chrome-extension://' + id + '/' + pagePath});
        const {sessionId: ownSession} = await send('Target.attachToTarget', {targetId: own, flatten: true});
        const ready = await waitFor(async () => (await send('Runtime.evaluate', {expression: `location.href.startsWith('chrome-extension://') && !!chrome.management`,
          returnByValue: true}, ownSession)).result.value, 'The mod\'s page did not open');
        // The page goes away with the extension, so the call is started and not waited for.
        await send('Runtime.evaluate', {expression: `chrome.management.uninstallSelf({showConfirmDialog: false}); true`, returnByValue: true}, ownSession);
        return ready;
      },
    });
    return browser;
  } catch (error) {
    error.message += '\nbrowser output: ' + child.output().slice(-600);
    await quit(browser);
    throw error;
  }
}

// The one warning that stays: the staged copy lists nobody in externally_connectable, on purpose. The two the `crescent` key and permission caused before
// chrome.crescent was registered (0008 patch) are gone, and one coming back fails this check.
const KNOWN_WARNINGS = [
  "'externally_connectable' specifies neither 'matches' nor 'ids'",
];
const find = (list, id) => list.find(e => e.id === id);
// The mod's extension is in the list, enabled, unpacked, from the folder given, with nothing wrong with it.
async function assertRunning(browser, folder, what) {
  const list = await browser.extensions();
  const mod = find(list, EXTENSION);
  assert.ok(mod, what + ': the mod\'s extension is not installed; the browser has ' + JSON.stringify(list.map(e => e.id)));
  assert.equal(mod.state, 'ENABLED', what + ': state ' + mod.state + ' ' + JSON.stringify(mod.disableReasons));
  assert.equal(mod.location, 'UNPACKED', what + ': location');
  assert.equal(await realpath(mod.path), await realpath(folder), what + ': path');
  assert.deepEqual(mod.disableReasons, [], what + ': disable reasons');
  // Chromium records the staged manifest's warnings when developer mode is on or the mod is reloaded. One is known: the staged copy lists nobody in
  // externally_connectable on purpose. Anything else fails, the `crescent` key and permission included.
  const unknown = mod.errorText.filter(text => !KNOWN_WARNINGS.some(known => text.startsWith(known)));
  assert.deepEqual(unknown, [], what + ': errors ' + JSON.stringify(mod.errorText));
  return mod;
}
const settle = ms => sleep(ms);

const results = {};
const failures = {};
const notRun = {};
async function check(name, body) {
  try {
    results[name] = await body();
  } catch (error) {
    (error instanceof NotRun ? notRun : failures)[name] = error.message;
  }
}
// The part of a check that can only be read after the browser has quit (the preferences file is complete then).
async function amend(name, body) {
  if (!(name in results)) return;
  try {
    results[name] = {...results[name], ...await body(results[name])};
  } catch (error) {
    delete results[name];
    failures[name] = error.message;
  }
}

try {
  // ---- Run 1: a mod that is on, developer mode off (checks 1 and 3 of the list) ----
  const one = await makeModProfile('mod');
  {
    const browser = await start(one);
    try {
      await check('loadsWithDeveloperModeOff', async () => {
        assert.equal(await browser.developerMode(), false, 'a new Profile starts with developer mode on');
        await waitFor(async () => (find(await browser.extensions(), EXTENSION) || {}).state === 'ENABLED', 'The mod did not become enabled', 40000);
        // A false "not what was approved" report comes after the load, from the copy read back, and takes the mod down again. Wait past it.
        await settle(6000);
        const mod = await assertRunning(browser, one.staged, 'after the load');
        assert.equal(await realpath(dirname(dirname(mod.path))), await realpath(one.staging), 'path is not in the Profile\'s Crescent Mods folder');
        await access(resolve(one.staged, 'manifest.json'));
        const events = (await browser.events()).filter(e => e.id === EXTENSION);
        assert.ok(!events.some(e => e.type === 'UNINSTALLED'), 'The mod was uninstalled after the page opened: ' + JSON.stringify(events));
        return {path: mod.path, location: mod.location, events: events.map(e => e.type)};
      });
      await check('developerModeToggledWhileRunning', async () => {
        const samples = [];
        for (const on of [true, false]) {
          await browser.setDeveloperMode(on);
          for (let i = 0; i < 8; ++i) {
            const mod = await assertRunning(browser, one.staged, 'developer mode ' + (on ? 'on' : 'off'));
            samples.push(on + ':' + mod.state);
            await sleep(500);
          }
        }
        const unloads = (await browser.events()).filter(e => e.id === EXTENSION && (e.type === 'UNLOADED' || e.type === 'UNINSTALLED'));
        assert.deepEqual(unloads, [], 'The mod was unloaded while developer mode changed');
        return {samples: samples.length, unloads: unloads.length};
      });
    } finally {
      await quit(browser);
    }
  }
  await amend('loadsWithDeveloperModeOff', async () => {
    const prefs = await preferencesWhen(one, p => p.crescent?.mods_installed?.[EXTENSION], 'The engine did not write crescent.mods_installed');
    assert.equal(prefs.crescent.mods_installed[EXTENSION], MOD);
    const record = prefs.crescent.mods?.[MOD];
    assert.equal(record?.on, true, 'The record is not on after the load: ' + JSON.stringify(record));
    assert.equal(record.approved, one.hash);
    assert.ok(!record.changed, 'The record says the mod changed: ' + JSON.stringify(record));
    return {installedByEngine: true, record};
  });

  // ---- Run 2: the same folders again (check 2), then an uninstall by someone else (check 5) ----
  let uninstalled = false;
  {
    const browser = await start(one);
    try {
      await check('restartKeepsItLoaded', async () => {
        await waitFor(async () => (find(await browser.extensions(), EXTENSION) || {}).state === 'ENABLED', 'The mod is not enabled after the restart', 40000);
        await settle(6000);
        const mod = await assertRunning(browser, one.staged, 'after the restart');
        // The page is open soon after the start, so the engine's load may have happened before it. What it can see: from the first load seen on, nothing
        // unloads or loads the mod; with no load seen, nothing happens at all in the six seconds.
        const events = (await browser.events()).filter(e => e.id === EXTENSION).map(e => e.type);
        const loads = events.filter(t => t === 'LOADED').length;
        assert.ok(loads <= 1, 'The mod was loaded more than once: ' + JSON.stringify(events));
        const first = events.indexOf('LOADED');
        const afterLoad = events.slice(first < 0 ? 0 : first + 1);
        assert.ok(!afterLoad.some(t => t === 'UNLOADED' || t === 'UNINSTALLED' || t === 'LOADED'), 'The mod was unloaded or loaded again after it ran: ' + JSON.stringify(events));
        return {path: mod.path, events};
      });
      await check('uninstallBySomeoneElseIsKept', async () => {
        // The extensions page's Remove (chrome.management.uninstall, developerPrivate.removeMultipleExtensions) asks on a native dialog that only a click
        // answers, so the extension removes itself from one of its pages instead.
        const page = (await readdir(one.staged)).find(name => name.endsWith('.html'));
        assert.ok(page, 'The staged mod has no page to open');
        await browser.uninstallSelf(EXTENSION, page);
        await waitFor(async () => !find(await browser.extensions(), EXTENSION), 'The mod was not uninstalled', 15000);
        uninstalled = true;
        // A rescan the engine must not read as an on-state change: a file written with the bytes it has.
        await writeFile(resolve(one.source, 'manifest.json'), await readFile(resolve(one.source, 'manifest.json')));
        await settle(10000);
        const list = await browser.extensions();
        assert.ok(!find(list, EXTENSION), 'The engine loaded the mod again after the uninstall');
        const events = (await browser.events()).filter(e => e.id === EXTENSION).map(e => e.type);
        assert.ok(!events.slice(events.lastIndexOf('UNINSTALLED') < 0 ? events.length : events.lastIndexOf('UNINSTALLED') + 1).includes('LOADED'),
          'The mod was loaded after it was uninstalled: ' + JSON.stringify(events));
        return {eventsDuringRun: events};
      });
    } finally {
      await quit(browser);
    }
  }
  if (uninstalled) {
    await amend('uninstallBySomeoneElseIsKept', async () => {
      const prefs = await preferencesWhen(one, p => !p.crescent?.mods_installed?.[EXTENSION], 'crescent.mods_installed still has the id after the uninstall');
      const record = prefs.crescent.mods?.[MOD] ?? null;
      // What the engine does with the record is reported, and then checked against the one thing that must hold: it does not load the mod on the next start.
      const browser = await start(one);
      try {
        await settle(12000);
        const list = await browser.extensions();
        assert.ok(!find(list, EXTENSION), 'The engine loaded the mod again at the next start (record ' + JSON.stringify(record) + ')');
        const events = (await browser.events()).filter(e => e.id === EXTENSION).map(e => e.type);
        assert.ok(!events.includes('LOADED'), 'The mod was loaded at the next start: ' + JSON.stringify(events));
      } finally {
        await quit(browser);
      }
      return {installedKeepsId: false, recordAfterUninstall: record, enginesNextStart: 'does not load it (record ' + (record ? 'on=' + record.on : 'removed') + ')'};
    });
  }

  // ---- Run 3: a file of the mod's source changes while it runs ----
  const edit = await makeModProfile('edit');
  {
    const browser = await start(edit);
    try {
      await check('editChangesTheMod', async () => {
        await waitFor(async () => (find(await browser.extensions(), EXTENSION) || {}).state === 'ENABLED', 'The mod did not become enabled', 40000);
        await settle(3000);
        await appendFile(resolve(edit.source, 'panel.html'), '\n<!-- changed by the live smoke -->\n');
        const now = await crescent(edit, 'mods', 'validate', edit.source);
        assert.ok(now.hash !== edit.hash, 'The edit did not change the content hash');
        edit.changedHash = now.hash;
        // The engine looks again a moment after the config folder changes (every 10 s at most on macOS, where the folder is read for a stamp).
        const after = await waitFor(async () => {
          const mod = find(await browser.extensions(), EXTENSION);
          return !mod || mod.state !== 'ENABLED' ? {present: !!mod, state: mod ? mod.state : 'gone'} : false;
        }, 'The mod is still enabled 60 s after its source changed', 60000);
        return {extensionAfterEdit: after};
      });
    } finally {
      await quit(browser);
    }
  }
  await amend('editChangesTheMod', async () => {
    const prefs = await preferencesWhen(edit, p => p.crescent?.mods?.[MOD]?.changed, 'The record has no changed hash');
    const record = prefs.crescent.mods[MOD];
    assert.equal(record.on, false, 'The record is still on: ' + JSON.stringify(record));
    assert.equal(record.approved, edit.hash, 'approved was not kept');
    assert.equal(record.changed, edit.changedHash, 'changed is not the new hash');
    return {record};
  });

  // ---- One more run: the tool moves the mod's folder away while it runs ----
  const gone = await makeModProfile('remove');
  {
    const browser = await start(gone);
    try {
      await check('removedByTheTool', async () => {
        await waitFor(async () => (find(await browser.extensions(), EXTENSION) || {}).state === 'ENABLED', 'The mod did not become enabled', 40000);
        await settle(3000);
        await assert.rejects(() => crescent(gone, 'mods', 'remove', MOD), /exited 1: [\s\S]*Nothing was moved/);
        await access(resolve(gone.source, 'manifest.json'));
        const removed = await crescent(gone, 'mods', 'remove', MOD, '--yes');
        await access(resolve(removed.movedTo, 'manifest.json'));
        await waitFor(async () => !find(await browser.extensions(), EXTENSION), 'The mod is still installed 60 s after its folder was moved', 60000);
        await waitFor(async () => !(await access(gone.staged).then(() => true, () => false)), 'The copy of the mod is still in the Profile');
        await rename(removed.movedTo, gone.source);
        await sleep(15000);  // the engine looks again every 10 s at most
        assert.ok(!find(await browser.extensions(), EXTENSION), 'A mod that was moved back came on by itself');
        return {movedTo: removed.movedTo};
      });
    } finally {
      await quit(browser);
    }
  }
  await amend('removedByTheTool', async () => {
    const record = (await preferences(gone)).crescent?.mods?.[MOD];
    assert.ok(!record?.on, 'The record is on: ' + JSON.stringify(record));
    return {record: record ?? null};
  });

  // ---- Runs 4 and 5: a plain extension in a staging folder, with developer mode off and on (check 7) ----
  const plainManifest = JSON.stringify({manifest_version: 3, name: 'Plain', version: '1.0'});
  const putPlain = async parent => {
    const folder = resolve(parent, 'plain.extension', sha256(Buffer.from('plain')).toString('hex'));
    await mkdir(folder, {recursive: true});
    await writeFile(resolve(folder, 'manifest.json'), plainManifest);
    return folder;
  };
  const refused = async (profile, developerMode) => {
    const staged = await putPlain(profile.staging);
    const control = await putPlain(resolve(scratch, 'control-' + profile.name));
    const browser = await start(profile, staged + ',' + control);
    try {
      // The control is loaded the same way: when it is not, the flag did nothing and "not loaded" would show nothing.
      await waitFor(async () => (await browser.extensions()).some(e => e.location === 'UNPACKED'), 'The control extension was not loaded', 40000);
      await settle(5000);
      assert.equal(await browser.developerMode(), developerMode, 'developer mode is not ' + (developerMode ? 'on' : 'off'));
      const list = await browser.extensions();
      const loaded = [];
      for (const e of list) if (e.path && await realpath(e.path).catch(() => '') === await realpath(control)) loaded.push(e);
      assert.equal(loaded.length, 1, 'The control was not loaded: ' + JSON.stringify(list));
      assert.equal(loaded[0].state, 'ENABLED', 'The control is not enabled');
      for (const e of list) {
        assert.ok(!e.path || !(await realpath(e.path).catch(() => '')).startsWith(await realpath(profile.staging)),
          'An extension from Crescent Mods is installed: ' + JSON.stringify(e));
      }
      // The engine owns Crescent Mods: a folder there that is not a mod's live copy may be swept away. Either way it was not installed.
      const keptOnDisk = await access(staged).then(() => true, () => false);
      return {installed: false, keptOnDisk, controlLoaded: true, controlState: loaded[0].state};
    } finally {
      await quit(browser);
    }
  };
  await check('plainExtensionInStagingRefused', async () => {
    const off = await makeProfile('plain-off');
    const withDeveloperModeOff = await refused(off, false);
    assert.ok(!(await preferences(off)).crescent?.mods_installed || Object.keys((await preferences(off)).crescent.mods_installed).length === 0,
      'The engine remembered an extension that is not a mod');
    // Developer mode is turned on through the extensions API in its own run, then the Profile is started again with the extension in place. The browser writes
    // the change some seconds after it is made (more on a busy computer), so that run is quit only once the file has it: a slow close cannot lose it.
    const on = await makeProfile('plain-on');
    const first = await start(on);
    try {
      await first.setDeveloperMode(true);
      await waitFor(async () => await developerModeOnDisk(on), 'Developer mode was not written', 45000);
    } finally { await quit(first); }
    await waitFor(async () => await developerModeOnDisk(on), 'Developer mode was not kept', 15000);
    const withDeveloperModeOn = await refused(on, true);
    return {developerModeOff: withDeveloperModeOff, developerModeOn: withDeveloperModeOn,
      note: 'In the developer-mode-on Profile a browser had been started once, with no mod and no extension, to turn developer mode on.'};
  });
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...started]) await quit(browser).catch(() => {});
  await exec('chmod', ['-R', 'u+rwX', scratch]).catch(() => {});  // the copies of a mod are read-only
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

const missing = NAMES.filter(name => !(name in results) && !(name in failures) && !(name in notRun));
for (const name of missing) failures[name] = 'did not run (an earlier step failed)';
const complete = NAMES.every(name => name in results);
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0 && complete) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('MODS_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  const failed = Object.keys(failures).length > 0;
  await writeFile(report, JSON.stringify({pass: false, failures, notRun, ...results}, null, 2));
  console.error((failed ? 'MODS_LIVE_FAIL ' : 'MODS_LIVE_INCOMPLETE ') + JSON.stringify({failures, notRun}));
  process.exitCode = failed ? 1 : 2;
}
