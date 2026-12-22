// chrome.crescent, version 1, in an isolated packaged macOS development browser: what a real mod, and a real extension that is not a mod, get from the API.
// node tools/chromium-crescent-api-live-smoke.mjs <packaged binary> [report]
//
// The numbers are the live checks of docs/implementation-status.md (the "chrome.crescent, the base" section). The checks that need no browser are in the core's
// crescent_config_mod_api_gate test and in mod_api_smoke.
//   holderCalls                         a mod that is on and holds spaces.read, from a page of its own: chrome.crescent.theme.get() gives the look as a page gets it;
//                                       chrome.crescent.spaces.list() gives the Spaces with the ids `crescent spaces list` (the control channel, which reads the same
//                                       registry as the sidebar) gives, in the same order; spaces.getActive() gives one of those ids (and an id for a window
//                                       number that is not there is an error); every refusal is "<CODE>: ...".
//   holderEvents                        the same mod: after `crescent spaces switch Work` the active Space of the window is Work (getActive) and onActiveChanged came
//                                       with {windowId, spaceId}; theme.onChanged did not come, because the page's tab stays in its own Space;
//                                       after the theme's file is edited it came, with no argument, and theme.get() gives another look; after `crescent spaces new
//                                       Trips` onChanged came with the three Spaces and spaces.list has them.
//   noPermissionGetsNoSpaces            a mod that is on and does not hold spaces.read: theme.get works; spaces.list and spaces.getActive are refused with
//                                       "PERMISSION(spaces.read): ..."; no Spaces event reaches it while Spaces change, and theme.onChanged does.
//   handLoadedExtensionRefused          an unpacked extension loaded by hand, with the `crescent` permission: chrome.crescent is defined (theme, spaces), and every call
//                                       is refused with "NOT_AVAILABLE: Add this extension as a mod: put it in mods/"; no event reaches it.
//   noManifestWarning                   chrome://extensions shows no warning for the mod ("Unrecognized manifest key 'crescent'" and "Permission 'crescent' is unknown" are
//                                       gone; the staged copy's externally_connectable warning stays).
//   handLoadedHasNoWarning              and none for the extension loaded by hand ("Permission 'crescent' is unknown" is gone for it too).
// Not reached here: a mod in a Private or Guest window (a headless run cannot open one through the DevTools protocol that this browser lets in), the SuperBoost component
// (v0.2 rows 5 and 10 are not in this tree), the Windows build (mods are POSIX only for now).
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a
// temporary folder for every run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only
// (ONLY_LOCAL_HOSTS). Only browsers this run started are ended.
//
// How the mod is turned on, and how the extensions are listed, is as in tools/chromium-mods-live-smoke.mjs (a record `{on: true, approved: <hash>}` in the Profile's
// preferences, which is what the click in Crescent's window makes; chrome.developerPrivate of a chrome://extensions page).
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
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
const report = resolve(process.argv[3] || 'build/chromium-crescent-api-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-api-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const MOD = 'live.reader';
const NAMES = ['holderCalls', 'holderEvents', 'noPermissionGetsNoSpaces', 'handLoadedExtensionRefused', 'noManifestWarning', 'handLoadedHasNoWarning'];
const HOME_SPACE = '00000000-0000-4000-8000-000000000001';
const WORK_SPACE = '00000000-0000-4000-8000-000000000002';
const NOT_A_MOD = 'NOT_AVAILABLE: Add this extension as a mod: put it in mods/';

// ---- Mod ids, as the engine makes them (native/core/config/mods_state.cc: ModExtensionKey, ExtensionIdFromKey) ----
const sha256 = bytes => createHash('sha256').update(bytes).digest();
function extensionIdOf(modId) {
  const key = sha256(Buffer.concat([Buffer.from('crescent/mod-key/1'), Buffer.from([0]), Buffer.from(modId)]));
  return [...sha256(key).subarray(0, 16)].map(b => 'abcdefghijklmnop'[b >> 4] + 'abcdefghijklmnop'[b & 15]).join('');
}
const EXTENSION = extensionIdOf(MOD);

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

// A Profile of this run: the browser's data folder and the config folder. A theme of the person's own (Harbor, on Afterglow) is the Profile's, and one Space has Afterglow's look (an edit of the theme's file changes
// the variables), and the control channel is on, so the tool can make and switch Spaces, which is what the person does in the sidebar.
async function makeProfile(name, record = null) {
  const path = resolve(scratch, name);
  const config = resolve(scratch, name + '-config');
  await mkdir(resolve(path, 'Default'), {recursive: true});
  await mkdir(config, {recursive: true});
  await writeFile(resolve(config, 'settings.toml'), '[scripts]\ncontrol = true\n');
  // The Profile's theme. The Space Home has no colour of its own, which would win over the theme's; the Space Work has a look of its own.
  const theme = frame => writeFile(resolve(config, 'themes/harbor/crescent.toml'), `name = "Harbor"\nbase = "afterglow"\n\n[tokens]\nframe = "${frame}"\n`);
  await mkdir(resolve(config, 'themes/harbor'), {recursive: true});
  await theme('#102030');
  const profile = {name, path, config, dataFolder: resolve(path, 'Default'), staging: resolve(path, 'Default', 'Crescent Mods'),
    // What a person does to change their theme: an edit of its file, while the browser runs.
    editTheme: () => theme('#445566')};
  profile.writePreferences = async mods => writeFile(resolve(profile.dataFolder, 'Preferences'), JSON.stringify({
    session: {restore_on_startup: 1},
    crescent: {
      theme: {id: 'harbor'},
      workspace_registry: {version: 1, spaces: [
        {name: 'Home', id: HOME_SPACE},
        {name: 'Work', id: WORK_SPACE, color: '#cc6633', look: {theme: 'afterglow'}}]},
      ...(mods ? {mods} : {}),
    },
  }));
  await profile.writePreferences(null);
  return profile;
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

// A mod made by the tool itself, which holds `permissions` of chrome.crescent (the manifest is edited after `mods new`, as a person would edit it), turned on
// the way the engine keeps it.
async function makeModProfile(name, permissions) {
  const profile = await makeProfile(name);
  const made = await crescent(profile, 'mods', 'new', MOD);
  assert.equal(made.ok, true, 'mods new said ' + JSON.stringify(made).slice(0, 300));
  profile.source = resolve(profile.config, 'mods', MOD);
  const manifestPath = resolve(profile.source, 'manifest.json');
  const manifest = await readFile(manifestPath, 'utf8');
  const edited = manifest.replace(/"permissions": \[\]\n  \}\n\}\n$/, '"permissions": ' + JSON.stringify(permissions) + '\n  }\n}\n');
  if (permissions.length) assert.notEqual(edited, manifest, 'the mod\'s own permissions list was not found in the manifest');
  await writeFile(manifestPath, edited);
  const validated = await crescent(profile, 'mods', 'validate', profile.source);
  assert.equal(validated.ok, true, 'mods validate said ' + JSON.stringify(validated).slice(0, 300));
  assert.equal(validated.id, MOD);
  profile.hash = validated.hash;
  await profile.writePreferences({[MOD]: {on: true, approved: profile.hash}});
  return profile;
}

const started = new Set();
async function quit(browser) {
  if (browser.quit) return;
  browser.quit = true;
  try { await browser.cdp.close(); } catch {}
  await browser.child.stop();
  started.delete(browser);
}

// Starts a browser on the profile (headless, this computer only), opens a chrome://extensions page to ask it about extensions with, and can open a page of an
// extension, from which chrome.crescent is called.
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
    // A session on a target that survives the tab's renderer being swapped (a navigation into a chrome:// page ends the DevTools session of the tab).
    const attached = async (targetId, method, params) => {
      for (let attempt = 0; ; ++attempt) {
        try {
          browser.sessions ??= new Map();
          if (!browser.sessions.has(targetId)) browser.sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
          return await send(method, params, browser.sessions.get(targetId));
        } catch (error) {
          if (attempt > 3 || !String(error.message).includes('Session with given id not found')) throw error;
          browser.sessions.delete(targetId);
        }
      }
    };
    const evaluateIn = async (targetId, expression) => {
      const value = await attached(targetId, 'Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture: true});
      if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 400));
      return value.result.value;
    };
    const {targetId: extensionsPage} = await send('Target.createTarget', {url: 'chrome://extensions'});
    const evaluate = expression => evaluateIn(extensionsPage, expression);
    await waitFor(async () => evaluate(`location.href.startsWith('chrome://extensions') && !!(chrome.developerPrivate && chrome.developerPrivate.getExtensionsInfo)`),
      'chrome://extensions has no developerPrivate');
    Object.assign(browser, {
      evaluate,
      extensions: () => evaluate(`chrome.developerPrivate.getExtensionsInfo({includeDisabled: true, includeTerminated: true})
        .then(list => list.map(e => ({id: e.id, name: e.name, state: e.state, location: e.location, path: e.path || '',
          errorText: [...e.manifestErrors, ...e.runtimeErrors].slice(0, 50).map(x => String(x.message).slice(0, 300))})))`),
      // A page of the extension, in a tab, and a function that runs an expression in it. The page records the events it is sent from the start.
      openPage: async (id, path) => {
        const {targetId} = await send('Target.createTarget', {url: 'chrome-extension://' + id + '/' + path});
        await waitFor(async () => evaluateIn(targetId, `location.href.startsWith('chrome-extension://') && typeof chrome.crescent === 'object'`),
          'The page of ' + id + ' has no chrome.crescent', 30000);
        await evaluateIn(targetId, `(() => {
          window.__events = [];
          const c = chrome.crescent;
          // The event has no argument: the page counts them and asks theme.get() for the look of its own.
          c.theme.onChanged.addListener((...args) => {
            const entry = {name: 'theme.onChanged', argc: args.length};
            window.__events.push(entry);
            c.theme.get().then(look => { entry.accent = look.variables['--crescent-accent']; }, () => { entry.accent = null; });
          });
          c.spaces.onChanged.addListener(spaces => window.__events.push({name: 'spaces.onChanged', ids: spaces.map(s => s.id)}));
          c.spaces.onActiveChanged.addListener(change => window.__events.push({name: 'spaces.onActiveChanged', ...change}));
          window.__call = async (name, ...args) => {
            try {
              const [ns, method] = name.split('.');
              return {ok: await c[ns][method](...args)};
            } catch (error) { return {error: String(error.message)}; }
          };
          return true;
        })()`);
        return {
          call: (name, ...args) => evaluateIn(targetId, `window.__call(${JSON.stringify(name)}${args.map(a => ',' + JSON.stringify(a)).join('')})`),
          events: () => evaluateIn(targetId, 'window.__events.slice()'),
          shape: () => evaluateIn(targetId, `({crescent: typeof chrome.crescent, theme: typeof chrome.crescent.theme, spaces: typeof chrome.crescent.spaces,
            get: typeof chrome.crescent.theme.get, list: typeof chrome.crescent.spaces.list, getActive: typeof chrome.crescent.spaces.getActive,
            onChanged: typeof chrome.crescent.spaces.onChanged, onActiveChanged: typeof chrome.crescent.spaces.onActiveChanged})`),
        };
      },
    });
    return browser;
  } catch (error) {
    error.message += '\nbrowser output: ' + child.output().slice(-600);
    await quit(browser);
    throw error;
  }
}

const KNOWN_WARNINGS = [
  "'externally_connectable' specifies neither 'matches' nor 'ids'",
];
const find = (list, id) => list.find(e => e.id === id);
async function whenRunning(browser) {
  await waitFor(async () => (find(await browser.extensions(), EXTENSION) || {}).state === 'ENABLED', 'The mod did not become enabled', 40000);
  await sleep(6000);  // past a false "not what was approved" report, which would take it down again
  const mod = find(await browser.extensions(), EXTENSION);
  assert.equal(mod?.state, 'ENABLED', 'The mod is not enabled after it settled');
  return mod;
}
const warnings = mod => mod.errorText.filter(text => !KNOWN_WARNINGS.some(known => text.startsWith(known)));

const results = {};
const failures = {};
async function check(name, body) {
  try {
    results[name] = await body();
  } catch (error) {
    failures[name] = error.message;
  }
}

try {
  // ---- Run 1: a mod that is on and holds spaces.read ----
  const holder = await makeModProfile('holder', ['spaces.read']);
  {
    const browser = await start(holder);
    try {
      const mod = await whenRunning(browser);
      const page = await browser.openPage(EXTENSION, 'panel.html');
      await check('holderCalls', async () => {
        const shape = await page.shape();
        assert.deepEqual(shape, {crescent: 'object', theme: 'object', spaces: 'object', get: 'function', list: 'function', getActive: 'function', onChanged: 'object', onActiveChanged: 'object'});
        const look = await page.call('theme.get');
        assert.ok(look.ok, 'theme.get was refused: ' + JSON.stringify(look));
        assert.equal(typeof look.ok.version, 'number');
        assert.ok(['light', 'dark'].includes(look.ok.scheme), 'scheme ' + look.ok.scheme);
        for (const name of ['--crescent-accent', '--crescent-page-top', '--crescent-frame']) assert.match(look.ok.variables[name] || '', /\S/, name + ' is missing from the look');
        const listed = await page.call('spaces.list');
        assert.ok(listed.ok, 'spaces.list was refused: ' + JSON.stringify(listed));
        // The control channel reads the same registry as the sidebar.
        const control = await crescent(holder, 'spaces', 'list');
        assert.equal(control.success, true, 'spaces list said ' + JSON.stringify(control).slice(0, 300));
        const controlIds = (control.data?.spaces || []).map(s => s.id);
        assert.deepEqual(listed.ok.map(s => s.id), [HOME_SPACE, WORK_SPACE]);
        assert.deepEqual(listed.ok.map(s => s.id), controlIds, 'chrome.crescent and the control channel list different Spaces');
        assert.deepEqual(listed.ok.map(s => s.name), ['Home', 'Work']);
        for (const space of listed.ok) assert.deepEqual(Object.keys(space).sort(), ['icon', 'id', 'name', 'profile']);
        const active = await page.call('spaces.getActive');
        assert.ok(active.ok === HOME_SPACE || active.ok === WORK_SPACE, 'getActive gave ' + JSON.stringify(active));
        const missing = await page.call('spaces.getActive', 987654);
        assert.ok(missing.error?.startsWith('NOT_AVAILABLE: '), 'a window that is not there was not an error: ' + JSON.stringify(missing));
        const wrong = await page.call('spaces.getActive', 'one');
        assert.ok(wrong.error, 'a window that is not a number was not refused: ' + JSON.stringify(wrong));
        return {accent: look.ok.variables['--crescent-accent'], scheme: look.ok.scheme, spaces: listed.ok.length, active: active.ok};
      });
      await check('holderEvents', async () => {
        const before = (await page.events()).length;
        const other = (await page.call('spaces.getActive')).ok === HOME_SPACE ? 'Work' : 'Home';
        const otherId = other === 'Work' ? WORK_SPACE : HOME_SPACE;
        const switched = await crescent(holder, 'spaces', 'switch', other);
        assert.equal(switched.success, true, 'spaces switch said ' + JSON.stringify(switched).slice(0, 300));
        await waitFor(async () => (await page.call('spaces.getActive')).ok === otherId, 'getActive did not become ' + other, 15000);
        const changed = await waitFor(async () => (await page.events()).slice(before).find(e => e.name === 'spaces.onActiveChanged' && e.spaceId === otherId),
          'onActiveChanged did not come after the switch to ' + other, 15000);
        assert.equal(typeof changed.windowId, 'number');
        // The page is in a tab, and the tab stays in its own Space: the window showing another one is no change of the page's look, and nothing is said.
        await sleep(3000);
        const look = (await page.call('theme.get')).ok;
        assert.deepEqual((await page.events()).slice(before).filter(e => e.name === 'theme.onChanged'), [], 'theme.onChanged came though the look of the page is the same');
        await holder.editTheme();
        const theme = await waitFor(async () => (await page.events()).slice(before).find(e => e.name === 'theme.onChanged' && typeof e.accent === 'string'),
          'theme.onChanged did not come after the theme was edited, or theme.get() after it gave no look', 15000);
        assert.equal(theme.argc, 0, 'theme.onChanged carried an argument');
        const now = (await page.call('theme.get')).ok;
        assert.notEqual(now.variables['--crescent-frame'], look.variables['--crescent-frame'], 'theme.get() gives the same look after the theme was edited');
        const made = await crescent(holder, 'spaces', 'new', 'Trips');
        assert.equal(made.success, true, 'spaces new said ' + JSON.stringify(made).slice(0, 300));
        const listEvent = await waitFor(async () => (await page.events()).find(e => e.name === 'spaces.onChanged' && e.ids.length === 3),
          'spaces.onChanged did not come with three Spaces', 15000);
        const listed = (await page.call('spaces.list')).ok;
        assert.deepEqual(listed.map(s => s.id), listEvent.ids, 'the event\'s list is not the list spaces.list gives');
        return {switchedTo: other, windowId: changed.windowId, frames: [look.variables['--crescent-frame'], now.variables['--crescent-frame']], spacesAfterNew: listEvent.ids.length};
      });
      await check('noManifestWarning', async () => {
        const unknown = warnings(find(await browser.extensions(), EXTENSION) || mod);
        assert.deepEqual(unknown, [], 'chrome://extensions shows warnings for the mod: ' + JSON.stringify(unknown));
        return {warnings: 0};
      });
    } finally {
      await quit(browser);
    }
  }

  // ---- Run 2: a mod that is on and holds no permission of chrome.crescent ----
  const bare = await makeModProfile('bare', []);
  {
    const browser = await start(bare);
    try {
      await whenRunning(browser);
      const page = await browser.openPage(EXTENSION, 'panel.html');
      await check('noPermissionGetsNoSpaces', async () => {
        const look = await page.call('theme.get');
        assert.ok(look.ok?.variables, 'theme.get needs no permission and was refused: ' + JSON.stringify(look));
        for (const call of [['spaces.list'], ['spaces.getActive']]) {
          const refused = await page.call(...call);
          // The contract: "CODE: sentence", and "PERMISSION(permission): sentence" for a missing permission, read by the pattern the core publishes.
          const parsed = /^([A-Z_]+)(?:\(([a-z.]+)\))?: /.exec(refused.error ?? '');
          assert.ok(parsed && parsed[1] === 'PERMISSION' && parsed[2] === 'spaces.read', call[0] + ' was not refused with PERMISSION(spaces.read): ' + JSON.stringify(refused));
        }
        const other = await crescent(bare, 'spaces', 'switch', 'Work');
        assert.equal(other.success, true, 'spaces switch said ' + JSON.stringify(other).slice(0, 300));
        await crescent(bare, 'spaces', 'new', 'Trips');
        await bare.editTheme();
        // The theme event comes (it needs no permission); give the Spaces events as long to come as that took, and a little more.
        await waitFor(async () => (await page.events()).some(e => e.name === 'theme.onChanged'), 'theme.onChanged did not come to a mod that needs no permission for it', 15000);
        await sleep(4000);
        const spacesEvents = (await page.events()).filter(e => e.name.startsWith('spaces.'));
        assert.deepEqual(spacesEvents, [], 'a mod without spaces.read was sent Spaces events: ' + JSON.stringify(spacesEvents));
        return {refused: ['spaces.list', 'spaces.getActive'], spacesEvents: 0};
      });
    } finally {
      await quit(browser);
    }
  }

  // ---- Run 3: an unpacked extension loaded by hand, which has the crescent permission and is not a mod ----
  {
    const hand = await makeProfile('hand');
    const folder = resolve(scratch, 'hand-extension');
    await mkdir(folder);
    await writeFile(resolve(folder, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'Loaded by hand', version: '1.0', permissions: ['crescent']}));
    await writeFile(resolve(folder, 'page.html'), '<!doctype html><title>by hand</title><p>by hand');
    const browser = await start(hand, folder);
    try {
      const extension = await waitFor(async () => (await browser.extensions()).find(e => e.location === 'UNPACKED' && e.state === 'ENABLED'),
        'The extension loaded by hand did not load', 40000);
      const page = await browser.openPage(extension.id, 'page.html');
      await check('handLoadedExtensionRefused', async () => {
        const shape = await page.shape();
        assert.deepEqual(shape, {crescent: 'object', theme: 'object', spaces: 'object', get: 'function', list: 'function', getActive: 'function', onChanged: 'object', onActiveChanged: 'object'},
          'chrome.crescent is not defined for an unpacked extension');
        const refusals = {};
        for (const call of [['theme.get'], ['spaces.list'], ['spaces.getActive']]) {
          const refused = await page.call(...call);
          assert.equal(refused.error, NOT_A_MOD, call[0] + ' was not refused with the plan\'s sentence: ' + JSON.stringify(refused));
          refusals[call[0]] = refused.error;
        }
        await crescent(hand, 'spaces', 'new', 'Trips');
        await sleep(4000);
        assert.deepEqual(await page.events(), [], 'an extension that is not a mod was sent an event');
        return {refusals, events: 0};
      });
      await check('handLoadedHasNoWarning', async () => {
        const list = await browser.extensions();
        const own = find(list, extension.id);
        const unknown = warnings(own);
        assert.deepEqual(unknown, [], 'chrome://extensions shows warnings for the extension loaded by hand: ' + JSON.stringify(unknown));
        assert.ok(!own.errorText.some(text => text.includes("Permission 'crescent' is unknown")), 'the crescent permission is unknown');
        return {warnings: 0};
      });
    } finally {
      await quit(browser);
    }
  }
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...started]) await quit(browser).catch(() => {});
  await exec('chmod', ['-R', 'u+rwX', scratch]).catch(() => {});  // the copies of a mod are read-only
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

const missing = NAMES.filter(name => !(name in results) && !(name in failures));
for (const name of missing) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('CRESCENT_API_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('CRESCENT_API_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
