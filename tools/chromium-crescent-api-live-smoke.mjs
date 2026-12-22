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
//
// The parts that act (the "chrome.crescent, the parts that act" section of docs/implementation-status.md):
//   actingOpensAndPins                  a mod with the permissions: tabs.open makes one tab, which the control channel lists in the Space asked for and tabs.list and
//                                       tabs.getSpace say the same of; another Space's tab is opened behind and the window stays; a folder the person made is in
//                                       folders.list; pins.add pins the tab into it, and `crescent pins list` and pins.list have that pin with that id and folder; adding it
//                                       again is refused with the sentence a number nothing has gets; and when a pinned page goes elsewhere, pins.list keeps saying the
//                                       saved address and not the page's.
//   actingRefusedAddresses              tabs.open refuses javascript:, file:, data:, chrome:, crescent: and extension addresses, ones with a user name, and too long ones, with "BAD_ARGUMENTS: ...", and the control
//                                       channel lists no tab more.
//   actingSwitches                      spaces.switch: getActive, the control channel's activeIn and onActiveChanged all say the other Space.
//   privateLeavesNoTrace                after chrome.windows.create({incognito: true}) from the mod's page (the DevTools targets show the page is there): tabs.list,
//                                       pins.list and the events are as before; every window and tab number given out meanwhile gets the answer of a number nothing has; and
//                                       tabs.open still opens in the normal window.
//   actingBound                         switching to the Space already shown counts nothing; a mod that goes on switching back and forth is refused with "LIMIT: ..." after 20
//                                       changes, still reads, and may act again 10 seconds on.
// Not reached here: a mod's own page in a Private or Guest window (a headless run cannot open one through the DevTools protocol that this browser lets in), the SuperBoost component
// (v0.2 rows 5 and 10 are not in this tree), the Windows build (mods are POSIX only for now), a second Profile's tabs (one Profile a run), the BUSY refusal while a blank
// split asks for its page, a window with its Create a Space panel open, a first visit to an imported Space, and who a change is recorded as made by (nothing outside the browser shows it).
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
import {createServer} from 'node:http';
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
const NAMES = ['holderCalls', 'holderEvents', 'noPermissionGetsNoSpaces', 'handLoadedExtensionRefused', 'noManifestWarning', 'handLoadedHasNoWarning',
  'actingOpensAndPins', 'actingRefusedAddresses', 'actingSwitches', 'privateLeavesNoTrace', 'actingBound'];
// The methods of the parts that act, with good arguments and the permission each needs.
const ACTING_CALLS = [
  ['tabs.read', 'tabs.list'], ['tabs.read', 'tabs.getSpace', 1], ['pins.read', 'pins.list'], ['folders.read', 'folders.list'],
  ['tabs.open', 'tabs.open', {url: 'http://127.0.0.1:9/'}], ['pins.write', 'pins.add', {tabId: 1}], ['spaces.switch', 'spaces.switch', '00000000-0000-4000-8000-000000000002']];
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
      targets: async () => (await send('Target.getTargets')).targetInfos,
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
          // A Private window, as a mod can ask Chromium for one.
          window.__private = url => chrome.windows.create({incognito: true, url}).then(made => made ? 'given' : 'not given');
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
          openPrivate: url => evaluateIn(targetId, `window.__private(${JSON.stringify(url)})`),
          shape: () => evaluateIn(targetId, `({crescent: typeof chrome.crescent, theme: typeof chrome.crescent.theme, spaces: typeof chrome.crescent.spaces,
            get: typeof chrome.crescent.theme.get, list: typeof chrome.crescent.spaces.list, getActive: typeof chrome.crescent.spaces.getActive,
            onChanged: typeof chrome.crescent.spaces.onChanged, onActiveChanged: typeof chrome.crescent.spaces.onActiveChanged,
            open: typeof chrome.crescent.tabs.open, add: typeof chrome.crescent.pins.add, folders: typeof chrome.crescent.folders.list, switchTo: typeof chrome.crescent.spaces.switch})`),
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

const SHAPE = {crescent: 'object', theme: 'object', spaces: 'object', get: 'function', list: 'function', getActive: 'function', onChanged: 'object', onActiveChanged: 'object',
  open: 'function', add: 'function', folders: 'function', switchTo: 'function'};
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
        assert.deepEqual(shape, SHAPE);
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
        for (const [permission, ...call] of ACTING_CALLS) {
          const refused = await page.call(...call);
          assert.ok(refused.error?.startsWith('PERMISSION(' + permission + '): '), call[0] + ' was not refused with PERMISSION(' + permission + '): ' + JSON.stringify(refused));
        }
        return {refused: ['spaces.list', 'spaces.getActive', ...ACTING_CALLS.map(c => c[1])], spacesEvents: 0};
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
        assert.deepEqual(shape, SHAPE,
          'chrome.crescent is not defined for an unpacked extension');
        const refusals = {};
        for (const call of [['theme.get'], ['spaces.list'], ['spaces.getActive'], ...ACTING_CALLS.map(([, ...rest]) => rest)]) {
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

  // ---- Run 4: a mod that is on and holds the permissions to act ----
  const acting = await makeModProfile('acting', ['spaces.read', 'spaces.switch', 'tabs.read', 'tabs.open', 'pins.read', 'pins.write', 'folders.read']);
  const server = createServer((request, response) => response.end('<!doctype html><title>' + request.url.slice(1) + '</title>' +
    // A page that goes elsewhere by itself, a while after it is opened.
    (request.url === '/moving' ? '<script>setTimeout(() => location.href = "/moved", 8000)</script>' : '')));
  await new Promise(done => server.listen(0, '127.0.0.1', done));
  server.unref();
  const address = name => 'http://127.0.0.1:' + server.address().port + '/' + name;
  {
    const browser = await start(acting);
    try {
      await whenRunning(browser);
      const page = await browser.openPage(EXTENSION, 'panel.html');
      const listed = async (kind) => {
        const answer = await crescent(acting, kind, 'list');
        assert.equal(answer.success, true, kind + ' list said ' + JSON.stringify(answer).slice(0, 300));
        return answer.data[kind] || [];
      };
      const ok = async (...call) => {
        const answer = await page.call(...call);
        assert.ok(!answer.error, call[0] + ' was refused: ' + answer.error);
        return answer.ok;
      };
      await check('actingOpensAndPins', async () => {
        assert.equal(await ok('spaces.getActive'), HOME_SPACE);
        const before = new Set((await listed('tabs')).map(t => t.id));
        const tabId = await ok('tabs.open', {url: address('first')});
        assert.equal(typeof tabId, 'number');
        const added = await waitFor(async () => (await listed('tabs')).filter(t => !before.has(t.id)).length === 1 && (await listed('tabs')).filter(t => !before.has(t.id)),
          'the control channel does not list the tab the mod opened');
        assert.equal(added[0].space, HOME_SPACE);
        const own = (await ok('tabs.list')).find(t => t.tabId === tabId);
        assert.deepEqual({spaceId: own?.spaceId, pinned: own?.pinned}, {spaceId: HOME_SPACE, pinned: false});
        assert.deepEqual(Object.keys(own).sort(), ['folderId', 'pinned', 'spaceId', 'split', 'tabId', 'windowId'], 'tabs.list gives more than a tab\'s place');
        assert.equal(await ok('tabs.getSpace', tabId), HOME_SPACE);
        const behind = await ok('tabs.open', {url: address('behind'), space: WORK_SPACE});
        assert.equal(await ok('tabs.getSpace', behind), WORK_SPACE);
        assert.equal(await ok('spaces.getActive'), HOME_SPACE, 'opening a tab in another Space switched the window');
        const made = await crescent(acting, 'folders', 'new', 'Reading', '--space', 'Home');
        assert.equal(made.success, true, 'folders new said ' + JSON.stringify(made).slice(0, 300));
        const folder = made.data.id;
        assert.deepEqual((await ok('folders.list')).find(f => f.id === folder), {id: folder, name: 'Reading', spaceId: HOME_SPACE, parentId: ''});
        const pin = await ok('pins.add', {tabId, folder});
        const control = await waitFor(async () => (await listed('pins')).find(p => p.id === pin), 'crescent pins list has no pin ' + pin);
        assert.deepEqual({space: control.space, folder: control.folder}, {space: HOME_SPACE, folder});
        const mine = (await ok('pins.list', {space: HOME_SPACE})).find(p => p.id === pin);
        assert.deepEqual({url: mine?.url, spaceId: mine?.spaceId, folderId: mine?.folderId, favorite: mine?.favorite}, {url: address('first'), spaceId: HOME_SPACE, folderId: folder, favorite: false});
        const again = (await page.call('pins.add', {tabId})).error;
        assert.ok(again?.startsWith('NOT_AVAILABLE: '), 'pinning a pin again was not refused: ' + JSON.stringify(again));
        assert.equal((await page.call('pins.add', {tabId: 987654})).error, again, 'a pinned tab is told apart from one that is not there');
        assert.equal((await ok('tabs.list')).find(t => t.tabId === tabId)?.pinned, true);
        const moving = await ok('tabs.open', {url: address('moving')});
        await sleep(2000);
        const moved = await ok('pins.add', {tabId: moving});
        await waitFor(async () => (await browser.targets()).some(t => t.type === 'page' && t.url === address('moved')), 'the pinned page did not go elsewhere, so nothing is proved');
        await sleep(3000);
        const saved = (await ok('pins.list')).find(p => p.id === moved);
        assert.equal(saved?.url, address('moving'), 'pins.list gives the live page, not what is saved with the pin');
        assert.ok(['moving', ''].includes(saved.title), 'pins.list gives the live title: ' + saved.title);
        return {tabId, pin, folder};
      });
      await check('actingRefusedAddresses', async () => {
        const before = (await listed('tabs')).length;
        const addresses = ['javascript:alert(1)', 'file:///etc/hosts', 'data:text/html,x', 'chrome://settings', 'crescent://library', 'chrome-extension://' + EXTENSION + '/panel.html',
          address('secret').replace('//', '//name:word@'), address('x'.repeat(70000))];
        for (const url of addresses) {
          const refused = await page.call('tabs.open', {url});
          assert.ok(refused.error?.startsWith('BAD_ARGUMENTS: '), url + ' was not refused: ' + JSON.stringify(refused));
        }
        await sleep(2000);
        assert.equal((await listed('tabs')).length, before, 'a refused address made a tab');
        return {refused: addresses.length};
      });
      await check('actingSwitches', async () => {
        const before = (await page.events()).length;
        await ok('spaces.switch', WORK_SPACE);
        await waitFor(async () => (await ok('spaces.getActive')) === WORK_SPACE, 'getActive did not become Work');
        const spaces = await listed('spaces');
        assert.ok(spaces.find(s => s.id === WORK_SPACE).activeIn.length > 0 && spaces.find(s => s.id === HOME_SPACE).activeIn.length === 0, 'the control channel says ' + JSON.stringify(spaces));
        await waitFor(async () => (await page.events()).slice(before).find(e => e.name === 'spaces.onActiveChanged' && e.spaceId === WORK_SPACE), 'onActiveChanged did not come');
        const missing = await page.call('spaces.switch', 'no-such-space');
        assert.ok(missing.error?.startsWith('NOT_AVAILABLE: '), JSON.stringify(missing));
        await ok('spaces.switch', HOME_SPACE);
        return {switched: true};
      });
      await check('privateLeavesNoTrace', async () => {
        const last = await ok('tabs.open', {url: address('before-private')});
        await sleep(2000);
        const before = {tabs: await ok('tabs.list'), pins: await ok('pins.list'), events: (await page.events()).length};
        const windows = new Set(before.tabs.map(t => t.windowId));
        await page.openPrivate(address('private-page'));
        await waitFor(async () => (await browser.targets()).some(t => t.type === 'page' && t.url === address('private-page')), 'no Private window was made, so nothing is proved');
        await sleep(3000);
        assert.deepEqual(await ok('tabs.list'), before.tabs, 'tabs.list changed when a Private window was made');
        assert.deepEqual(await ok('pins.list'), before.pins);
        assert.deepEqual((await page.events()).slice(before.events).filter(e => e.name.startsWith('spaces.')), [], 'a Spaces event came for a Private window');
        const after = await ok('tabs.open', {url: address('after-private')});
        assert.ok(windows.has((await ok('tabs.list')).find(t => t.tabId === after)?.windowId), 'tabs.open did not open in the normal window');
        assert.ok(after - last > 1, 'no number was given out between the two tabs: ' + last + ', ' + after);
        const noTab = (await page.call('tabs.getSpace', 987654)).error;
        const noWindow = (await page.call('spaces.getActive', 987654)).error;
        assert.ok(noTab?.startsWith('NOT_AVAILABLE: ') && noWindow?.startsWith('NOT_AVAILABLE: '));
        for (let id = last + 1; id < after; ++id) {
          assert.equal((await page.call('tabs.getSpace', id)).error, noTab, 'the number ' + id + ' is told apart as a tab');
          assert.equal((await page.call('spaces.getActive', id)).error, noWindow, 'the number ' + id + ' is told apart as a window');
          assert.equal((await page.call('tabs.list', {windowId: id})).error, noWindow);
        }
        assert.ok(!(await listed('tabs')).some(t => String(t.url || '').includes('private-page')));
        return {numbersProbed: after - last - 1};
      });
      await check('actingBound', async () => {
        await sleep(11000);  // past what the checks before have used
        const shown = await ok('spaces.getActive');
        for (let i = 0; i < 30; ++i) await ok('spaces.switch', shown);  // nothing changes, nothing is counted
        const spaces = [shown === HOME_SPACE ? WORK_SPACE : HOME_SPACE, shown];
        let done = 0;
        let refused;
        for (; done < 30; ++done) {
          const answer = await page.call('spaces.switch', spaces[done % 2]);
          if (answer.error) { refused = answer.error; break; }
        }
        assert.ok(refused?.startsWith('LIMIT: '), 'no limit after ' + done + ' changes: ' + refused);
        assert.equal(done, 20);
        assert.ok((await page.call('tabs.open', {url: address('over')})).error?.startsWith('LIMIT: '));
        await ok('tabs.list');
        await sleep(11000);
        await ok('spaces.switch', (await ok('spaces.getActive')) === HOME_SPACE ? WORK_SPACE : HOME_SPACE);
        return {allowed: done};
      });
    } finally {
      await quit(browser);
      server.closeAllConnections();
      server.close();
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
