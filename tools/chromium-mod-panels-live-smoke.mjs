// A mod's side panel in an isolated packaged macOS development browser.
// node tools/chromium-mod-panels-live-smoke.mjs <packaged binary> [report]
//
// The rules that need no browser are in mod_panels_smoke and the core's tests.
//   opensByItsKey          a panel mod made by `crescent mods new --kind panel` and turned on opens its panel by the key keybindings.toml binds to mods.panel.<id>;
//                          its page has Crescent's theme variables of the window; layout.toml's width is the panel page's width; the tab's page is narrower by the
//                          panel, its border and the space beside it.
//   closesByTheSameKey     the key closes it, and the page is as wide as before.
//   closeTwiceStaysClosed  mods.panel.close pressed twice at once leaves it closed (repeated with other waits between the two).
//   editsApplyAtOnce       with the panel open, another width in layout.toml is the panel page's width, and with the table taken away it has Chromium's own.
//   goesWithTheMod         with the panel open, the mod's files change (which turns it off): the panel goes by itself, the page is as wide as before, the key does
//                          nothing, and config-status.json says why for keybindings.toml and layout.toml.
//   opensAtStart           with open_at_start in layout.toml, a mod that was on when the browser started shows its panel with nobody asking.
//   opensItsPage           a mod made by `crescent mods new --kind page` and turned on: the key bound to mods.page.<id> opens its page in a tab, a second press from
//                          another tab goes to that tab and opens no other, and once the mod's files change (which turns it off) the key opens nothing.
//
// Not reached here (to be looked at in a window): the panel left and right of the page, the sidebar right, hidden and collapsed, a split of four, full screen, a
// narrow window, the panel below the window's buttons, and a Private window.
//
// Rules of the run: the browser is always --headless=new. HOME, the browser's data folder and the config folder are new temporary folders, removed at the end. The
// browser reaches this computer only. Only browsers this run started are ended. The mod is turned on as chromium-mods-live-smoke.mjs does it, and why is said there.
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
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(),
  'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(process.argv[3] || 'build/chromium-mod-panels-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-mod-panels-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const MOD = 'live.panel';
const COMMAND = 'mods.panel.' + MOD;
const WIDTH = 440;  // of the panel's page, not Chromium's own 360
const sha256 = bytes => createHash('sha256').update(bytes).digest();
const key = sha256(Buffer.concat([Buffer.from('crescent/mod-key/1'), Buffer.from([0]), Buffer.from(MOD)]));
const EXTENSION = [...sha256(key).subarray(0, 16)].map(b => 'abcdefghijklmnop'[b >> 4] + 'abcdefghijklmnop'[b & 15]).join('');
const PANEL_URL = `chrome-extension://${EXTENSION}/panel.html`;
const PAGE_URL = `chrome-extension://${EXTENSION}/page.html`;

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

async function makeProfile(name, layoutMore, kind = 'panel') {
  const path = resolve(scratch, name);
  const config = resolve(scratch, name + '-config');
  const data = resolve(path, 'Default');
  await mkdir(data, {recursive: true});
  await mkdir(config, {recursive: true});
  const crescent = async (...args) => JSON.parse((await exec(cli, [...args, '--json'],
    {env: {...environment(), CRESCENT_USER_DATA_DIR: path, CRESCENT_CONFIG_DIR: config}})).stdout);
  assert.equal((await crescent('mods', 'new', MOD, '--kind', kind)).ok, true);
  const source = resolve(config, 'mods', MOD);
  const validated = await crescent('mods', 'validate', source);
  assert.equal(validated.ok, true, JSON.stringify(validated).slice(0, 300));
  await writeFile(resolve(data, 'Preferences'), JSON.stringify({session: {restore_on_startup: 1}, crescent: {mods: {[MOD]: {on: true, approved: validated.hash}}}}));
  await writeFile(resolve(config, 'keybindings.toml'), `[all]\n"Ctrl+Shift+F9" = "${COMMAND}"\n"Ctrl+Shift+F10" = "mods.panel.close"\n"Ctrl+Shift+F11" = "mods.page.${MOD}"\n`);
  await writeFile(resolve(config, 'layout.toml'), `[panel.live]\nmod = "${MOD}"\nwidth = ${WIDTH}\n${layoutMore}`);
  return {path, config, source};
}

const started = new Set();
async function quit(browser) {
  if (!started.delete(browser)) return;
  try { await browser.cdp?.close(); } catch {}
  await browser.child.stop();
}

async function start(profile) {
  await rm(resolve(profile.path, 'DevToolsActivePort'), {force: true});
  const child = launchTestBrowser(binary, profile.path, null, 'Default',
    ['--headless=new', ONLY_LOCAL_HOSTS, '--window-size=1400,900', '--crescent-config-dir=' + profile.config], ['about:blank'], environment());
  const browser = {child, cdp: null};
  started.add(browser);
  const endpoint = await waitFor(async () => {
    const [port, path] = (await readFile(resolve(profile.path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && path && 'ws://127.0.0.1:' + port + path;
  }, 'No loopback debugger');
  browser.cdp = await connectCDP(endpoint);
  const {send} = browser.cdp;
  const targets = async () => (await send('Target.getTargets', {filter: [{}]})).targetInfos;
  const sessions = new Map();
  const session = async targetId => {
    if (!sessions.has(targetId)) sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
    return sessions.get(targetId);
  };
  const evaluate = async (targetId, expression) => {
    const value = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true}, await session(targetId));
    if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 400));
    return value.result.value;
  };
  const tab = (await waitFor(async () => (await targets()).find(t => t.type === 'page' && t.url === 'about:blank'), 'No tab')).targetId;
  Object.assign(browser, {
    tab,
    pages: async () => (await targets()).filter(t => t.type === 'page' && t.url === PAGE_URL),
    front: targetId => send('Target.activateTarget', {targetId}),
    panel: async () => (await targets()).find(t => t.url === PANEL_URL),
    pageWidth: () => evaluate(tab, 'window.innerWidth'),
    evaluate,
    press: async (name = 'F9') => {
      const [windows, native] = {F9: [120, 101], F10: [121, 109], F11: [122, 103]}[name];
      for (const type of ['rawKeyDown', 'keyUp']) {
        await send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: windows, nativeVirtualKeyCode: native, key: name, code: name}, await session(tab));
      }
    },
    // The mod runs once its extension is there: its page opens.
    ready: (page = PANEL_URL) => waitFor(async () => {
      const {targetId} = await send('Target.createTarget', {url: page});
      try {
        await sleep(500);
        return await evaluate(targetId, `location.href === ${JSON.stringify(page)} && !!chrome.crescent`);
      } finally {
        await send('Target.closeTarget', {targetId});
        sessions.delete(targetId);
        await send('Target.activateTarget', {targetId: tab});
      }
    }, 'The mod did not start', 40000),
  });
  return browser;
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

// What the panel takes from the page: its own width, 9 of border on each side and 8 beside it; the page's frame may add a few.
const assertTaken = (before, after) => {
  const taken = before - after;
  assert.ok(taken >= WIDTH + 18 && taken <= WIDTH + 18 + 8 + 16, `the panel took ${taken} of the page (${before} to ${after})`);
  return taken;
};
const openPanel = async browser => {
  const before = await browser.pageWidth();
  await browser.press();
  // The page first: a panel that was open before may still be there, hidden.
  await waitFor(async () => (await browser.pageWidth()) <= before - WIDTH, 'The key opened no panel');
  const panel = await waitFor(() => browser.panel(), 'The panel has no page');
  await waitFor(async () => (await browser.evaluate(panel.targetId, 'window.innerWidth')) === WIDTH, `The panel's page is not ${WIDTH} wide`);
  return {before, panel};
};

try {
  const one = await makeProfile('key', '');
  {
    const browser = await start(one);
    try {
      await browser.ready();
      await sleep(1500);  // the config service is told which panels are on, and reads keybindings.toml again
      await check('opensByItsKey', async () => {
        const {before, panel} = await openPanel(browser);
        const look = await waitFor(() => browser.evaluate(panel.targetId, `chrome.crescent.theme.get().then(look => {
          const root = document.documentElement;
          const set = root.style.getPropertyValue('--crescent-panel');
          return set && set === look.variables['--crescent-panel'] && getComputedStyle(document.body).backgroundColor !== 'rgba(0, 0, 0, 0)' && look.variables['--crescent-panel'];
        })`), 'The panel does not have the window\'s colours');
        return {panelColour: look, taken: assertTaken(before, await browser.pageWidth())};
      });
      await check('closesByTheSameKey', async () => {
        const open = await browser.pageWidth();
        await browser.press();
        await waitFor(async () => assertTaken(await browser.pageWidth(), open), 'The page did not get its width back');
        await sleep(1000);  // to the end of the animation: a press while the panel is closing is dropped
        return {width: await browser.pageWidth()};
      });
      await check('closeTwiceStaysClosed', async () => {
        for (const wait of [0, 30, 120]) {
          const {before} = await openPanel(browser);
          await browser.press('F10');
          await sleep(wait);
          await browser.press('F10');
          await sleep(1500);
          assert.equal(await browser.pageWidth(), before, `the panel came back after two closes ${wait} ms apart`);
        }
        return {width: await browser.pageWidth()};
      });
      await check('editsApplyAtOnce', async () => {
        const {panel} = await openPanel(browser);
        const layout = resolve(one.config, 'layout.toml');
        const width = () => browser.evaluate(panel.targetId, 'window.innerWidth');
        await writeFile(layout, `[panel.live]\nmod = "${MOD}"\nwidth = 520\n`);
        await waitFor(async () => (await width()) === 520, 'The open panel did not take the new width');
        await writeFile(layout, '');
        await waitFor(async () => (await width()) === 360, 'The open panel kept the width of a table that is gone');
        await browser.press('F10');
        await waitFor(async () => (await browser.pageWidth()) > 1000, 'The panel did not close');
        await sleep(1000);
        await writeFile(layout, `[panel.live]\nmod = "${MOD}"\nwidth = ${WIDTH}\n`);
        await sleep(1500);
        return {width: await browser.pageWidth()};
      });
      await check('goesWithTheMod', async () => {
        const {before} = await openPanel(browser);
        await appendFile(resolve(one.source, 'panel.html'), '<!-- changed -->\n');
        await waitFor(async () => !(await browser.panel()), 'The panel stayed after its mod was turned off', 40000);
        await waitFor(async () => (await browser.pageWidth()) === before, 'The page did not get its width back');
        const why = `the mod ${MOD} is not on with a panel`;
        await waitFor(async () => {
          const files = JSON.parse(await readFile(resolve(one.path, 'config-status.json'), 'utf8')).files;
          const said = name => files.find(f => f.name === name)?.warnings?.some(w => w.includes(why));
          return said('keybindings.toml') && said('layout.toml');
        }, 'config-status.json does not say why the key and the entry do nothing');
        await browser.press();
        await sleep(2000);
        assert.equal(await browser.panel(), undefined, 'the key opened a panel of a mod that is off');
        assert.equal(await browser.pageWidth(), before);
        return {width: before};
      });
    } finally {
      await quit(browser);
    }
  }
  const two = await makeProfile('start', 'open_at_start = true\n');
  {
    const browser = await start(two);
    try {
      await check('opensAtStart', async () => {
        const panel = await waitFor(() => browser.panel(), 'No panel was opened at start', 40000);
        await waitFor(async () => (await browser.evaluate(panel.targetId, 'window.innerWidth')) === WIDTH, `The panel's page is not ${WIDTH} wide`);
        return {url: panel.url};
      });
    } finally {
      await quit(browser);
    }
  }
  const three = await makeProfile('page', '', 'page');
  {
    const browser = await start(three);
    try {
      await browser.ready(PAGE_URL);
      await sleep(1500);  // as above
      await check('opensItsPage', async () => {
        assert.equal((await browser.pages()).length, 0, 'the page is open before the key');
        await browser.press('F11');
        const [opened] = await waitFor(async () => { const pages = await browser.pages(); return pages.length && pages; }, 'The key opened no page');
        const seen = () => browser.evaluate(opened.targetId, 'document.visibilityState');
        await waitFor(async () => (await seen()) === 'visible', 'The page is not in front');
        await browser.front(browser.tab);
        await waitFor(async () => (await seen()) === 'hidden', 'The other tab did not come to the front');
        await browser.press('F11');
        await waitFor(async () => (await seen()) === 'visible', 'The key did not go to the tab that has the page');
        await sleep(1000);
        assert.deepEqual((await browser.pages()).map(t => t.targetId), [opened.targetId], 'the key opened the page again');
        await appendFile(resolve(three.source, 'page.html'), '<!-- changed -->\n');
        const why = `the mod ${MOD} is not on with a page`;
        await waitFor(async () => {
          const files = JSON.parse(await readFile(resolve(three.path, 'config-status.json'), 'utf8')).files;
          return files.find(f => f.name === 'keybindings.toml')?.warnings?.some(w => w.includes(why));
        }, 'config-status.json does not say why the key does nothing', 40000);
        await browser.press('F11');
        await sleep(2000);
        assert.equal((await browser.pages()).length, 0, 'a page of a mod that is off is open');
        return {url: opened.url};
      });
    } finally {
      await quit(browser);
    }
  }
} finally {
  for (const browser of [...started]) await quit(browser);
  await exec('chmod', ['-R', 'u+rwX', scratch]).catch(() => {});  // the copies of a mod are read-only
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({results, failures}, null, 2) + '\n');
console.log(JSON.stringify({results, failures}, null, 2));
process.exitCode = Object.keys(failures).length || Object.keys(results).length !== 7 ? 1 : 0;
