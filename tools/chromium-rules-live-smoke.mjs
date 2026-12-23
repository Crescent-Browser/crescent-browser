// Copyright 2026 Crescent Authors. MIT License.
// rules.toml in an isolated packaged macOS development browser: what a person sees it do.
// node tools/chromium-rules-live-smoke.mjs <packaged binary> [report]
//
// The rules that need no browser are in rules_file_smoke and the core's tests.
//   withoutRulesAPinStays   with no rules.toml, the key bound to tab.toggle_pin pins the tab in the Space it is in, in no folder (`crescent pins list`).
//   pinGoesToItsFolder      with `pin_to = "Work/Reviews"` written while the browser runs, the same key puts a matching page into that folder of Work, and the window
//                           stays in Home.
//   missingFolderStays      with a folder that is not there, the pin stays where it was made, and config-status.json names the folder.
//   shiftClickOpensPeek     the control for the next one: a Shift-click on a link adds no tab, because it opens in Peek.
//   peekKeptOff             with `peek = false` for the page, the same Shift-click adds a tab (`crescent tabs list`).
//   archiveByRule           with an hour of the archive's clock a second (--crescent-qa-archive-hour-seconds=1, not in an official build), a tab whose rule says "12h"
//                           is archived and a tab whose rule says "never" is not.
// Not reached here (to be looked at in a window): a link from another app going to a rule's Space (nothing but the system can send one), Keep Loaded and its menu row,
// the notice after a pin goes to another Space, Peek from a pin's link and from a link that opens a new tab, Settings > Links and its button, and a Private window.
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a
// temporary folder for every run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only
// (ONLY_LOCAL_HOSTS). Only browsers this run started are ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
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
const report = resolve(process.argv[3] || 'build/chromium-rules-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-rules-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const HOME_SPACE = '00000000-0000-4000-8000-000000000001';
const WORK_SPACE = '00000000-0000-4000-8000-000000000002';

// Every path is a page with one link that fills it.
const server = createServer((request, response) => {
  response.setHeader('content-type', 'text/html');
  response.end(`<!doctype html><title>${request.url.slice(1)}</title><a href="/linked" style="position:fixed;inset:0">link</a>`);
});
await new Promise(done => server.listen(0, '127.0.0.1', done));
const address = path => `http://127.0.0.1:${server.address().port}/${path}`;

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

const environment = () => {
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  return env;
};

const profile = {path: resolve(scratch, 'data'), config: resolve(scratch, 'config')};
await mkdir(resolve(profile.path, 'Default'), {recursive: true});
await mkdir(profile.config, {recursive: true});
await writeFile(resolve(profile.config, 'settings.toml'), '[scripts]\ncontrol = true\n');
await writeFile(resolve(profile.config, 'keybindings.toml'), '[all]\n"Ctrl+Shift+F9" = "tab.toggle_pin"\n');
await writeFile(resolve(profile.path, 'Default', 'Preferences'), JSON.stringify({
  session: {restore_on_startup: 1},
  crescent: {workspace_registry: {version: 1, spaces: [{name: 'Home', id: HOME_SPACE}, {name: 'Work', id: WORK_SPACE}]}},
}));
const rules = text => writeFile(resolve(profile.config, 'rules.toml'), text);

async function crescent(...args) {
  const {stdout} = await exec(cli, [...args, '--json'], {env: {...environment(), CRESCENT_USER_DATA_DIR: profile.path, CRESCENT_CONFIG_DIR: profile.config}});
  return JSON.parse(stdout);
}
const listed = async what => (await crescent(what, 'list')).data[what];
const statusSays = async text => (await readFile(resolve(profile.path, 'config-status.json'), 'utf8')).includes(text);

let browser = null;
async function quit() {
  if (!browser) return;
  const old = browser;
  browser = null;
  try { await old.cdp?.close(); } catch {}
  await old.child.stop();
}

async function start(extra = []) {
  await rm(resolve(profile.path, 'DevToolsActivePort'), {force: true});
  const child = launchTestBrowser(binary, profile.path, null, 'Default',
    ['--headless=new', ONLY_LOCAL_HOSTS, '--window-size=1400,900', '--crescent-config-dir=' + profile.config, ...extra], ['about:blank'], environment());
  browser = {child, cdp: null};
  const endpoint = await waitFor(async () => {
    const [port, path] = (await readFile(resolve(profile.path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && path && 'ws://127.0.0.1:' + port + path;
  }, 'No loopback debugger');
  browser.cdp = await connectCDP(endpoint);
  const {send} = browser.cdp;
  const sessions = new Map();
  const session = async targetId => {
    if (!sessions.has(targetId)) sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
    return sessions.get(targetId);
  };
  Object.assign(browser, {
    // A new tab in front, loaded.
    open: async path => {
      const {targetId} = await send('Target.createTarget', {url: address(path)});
      await send('Target.activateTarget', {targetId});
      await waitFor(async () => (await send('Runtime.evaluate', {expression: `document.title === ${JSON.stringify(path)}`, returnByValue: true},
        await session(targetId))).result.value, path + ' did not load');
      await sleep(500);
      return targetId;
    },
    pinKey: async targetId => {
      for (const type of ['rawKeyDown', 'keyUp']) {
        await send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: 120, nativeVirtualKeyCode: 101, key: 'F9', code: 'F9'}, await session(targetId));
      }
    },
    shiftClick: async targetId => {
      for (const type of ['mousePressed', 'mouseReleased']) {
        await send('Input.dispatchMouseEvent', {type, x: 200, y: 200, button: 'left', clickCount: 1, modifiers: 8}, await session(targetId));
      }
    },
  });
}

// The control channel gives no address to a caller that was not asked for `tabs.read`, so a tab or a pin is known by the id that was not there before.
const ids = async what => new Set((await listed(what)).map(item => item.id));
const newest = async (what, before) => (await listed(what)).filter(item => !before.has(item.id));
// Opens `path` in front, presses the pin key and gives the one pin that was made, once `wanted` says it is where it should be.
async function pinned(path, wanted = () => true) {
  const before = await ids('pins');
  const tab = await browser.open(path);
  await browser.pinKey(tab);
  return waitFor(async () => {
    const made = await newest('pins', before);
    return made.length === 1 && wanted(made[0]) && made[0];
  }, 'no pin of ' + path + ' where it should be');
}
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
  await start();
  await sleep(2000);
  await check('withoutRulesAPinStays', async () => {
    const pin = await pinned('plain');
    assert.deepEqual({space: pin.space, folder: pin.folder || ''}, {space: HOME_SPACE, folder: ''});
    return pin;
  });
  const made = await crescent('folders', 'new', 'Reviews', '--space', 'Work');
  assert.equal(made.success, true, JSON.stringify(made).slice(0, 300));
  await check('pinGoesToItsFolder', async () => {
    await rules('[rule.reviews]\ncontains = "/review"\npin_to = "Work/Reviews"\n');
    await sleep(2000);
    const pin = await pinned('review', made => made.space === WORK_SPACE);
    assert.equal(pin.folder, made.data.id);
    const spaces = await listed('spaces');
    assert.ok(spaces.find(s => s.id === HOME_SPACE).activeIn.length > 0, 'the window left Home: ' + JSON.stringify(spaces));
    return pin;
  });
  await check('missingFolderStays', async () => {
    await rules('[rule.reviews]\ncontains = "/missing"\npin_to = "Work/Nowhere"\n');
    await waitFor(() => statusSays('Work has no folder Nowhere'), 'config-status.json does not name the folder');
    const pin = await pinned('missing');
    assert.deepEqual({space: pin.space, folder: pin.folder || ''}, {space: HOME_SPACE, folder: ''});
    return pin;
  });
  const shiftClicked = async path => {
    const tab = await browser.open(path);
    const before = (await listed('tabs')).length;
    await browser.shiftClick(tab);
    await sleep(3000);
    return (await listed('tabs')).length - before;
  };
  await rules('');
  await sleep(2000);
  await check('shiftClickOpensPeek', async () => {
    assert.equal(await shiftClicked('peeking'), 0, 'a Shift-click added a tab with no rule: the next check would prove nothing');
    return true;
  });
  await quit();
  await rules('[rule.quiet]\ncontains = "/nopeek"\npeek = false\n');
  await start();
  await sleep(2000);
  await check('peekKeptOff', async () => {
    const added = await shiftClicked('nopeek');
    assert.equal(added, 1, 'the Shift-click added ' + added + ' tabs');
    return true;
  });
  await quit();
  await rules('[rule.short]\ncontains = "/short"\narchive_after = "12h"\n[rule.long]\ncontains = "/long"\narchive_after = "never"\n');
  await start(['--crescent-qa-archive-hour-seconds=1']);
  await sleep(2000);
  await check('archiveByRule', async () => {
    const opened = async path => {
      const before = await ids('tabs');
      await browser.open(path);
      const made = await newest('tabs', before);
      assert.equal(made.length, 1, path + ' is not one new tab');
      return made[0].id;
    };
    const long = await opened('long');
    const short = await opened('short');
    await opened('front');
    const has = async id => (await ids('tabs')).has(id);
    await sleep(3000);
    assert.ok(await has(short), 'archived before its time');
    await waitFor(async () => !(await has(short)), 'the tab of the 12h rule was not archived', 30000);
    assert.ok(await has(long), 'the tab of the "never" rule was archived');
    return true;
  });
} catch (error) {
  failures.run = error.message + (browser ? '\nbrowser output: ' + browser.child.output().slice(-600) : '');
} finally {
  await quit();
  server.close();
  await mkdir(dirname(report), {recursive: true});
  await writeFile(report, JSON.stringify({results, failures}, null, 2) + '\n');
  await rm(scratch, {recursive: true, force: true});
}
console.log(JSON.stringify({results, failures}, null, 2));
process.exit(Object.keys(failures).length ? 1 : 0);
