// Theme variables on the start page, in an isolated packaged macOS development browser.
// Run A (the Profile's theme is Afterglow, two Spaces with colours of their own): the page has every variable of the lock file, theme.css is the same
// for both Spaces and holds no colour of either, the page's gradient is the variables' page colours, two Spaces show different colours, and after a
// switch Home -> Work -> Home the page the window shows carries Home's colours (its accent and page top).
// Each page is read while its Space is shown. A start page of a Space the window is not showing was observed to be no DevTools target (a packaged run listed
// only the shown Space's page, and attaching to Home's old id said "No target with given id found"; after the switch back, a start page with a new id).
// What the code says: `SwitchSpace` (patch 0006) only selects a tab of the Space and discards nothing, but a Space's empty state (an untouched Start Page: one
// history entry, not a pin, not in a split; `IsSpaceFiller`) is closed with no record by `CloseLeftFillers` as soon as another tab of its Space is not the
// one shown, and a Space with no awake tab gets a new Start Page when it is shown. So Home's page, an untouched one in a Space that has another tab, is gone
// while Work is shown and a new one stands in when Home is (the code reading; the packaged trace shows the same). The smoke never reads a hidden Space's page, and for the switch asserts what the window shows
// afterwards, whether or not that is the same document: it takes no "no reload" mark across a switch (run B's live edit does, on a page that stays shown).
// Each tab the run opens has an address of its own (/plain?n=1, /plain?n=2, ...), so a tab is found by the address it was opened with and never mistaken for
// the browser's first. A page counts as ready when the browser's own variables are on it (all 39 set on :root, and the scheme), not when any value is.
// The checks that need no browser are in the theme_css_smoke executable and the core's crescent_config_theme_css test.
// node tools/chromium-theme-css-smoke.mjs <packaged binary> [report]
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {createServer} from 'node:http';
import {access, mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const here = dirname(fileURLToPath(import.meta.url));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-',
  resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(process.argv[3] || 'build/chromium-theme-css-result.json');
const scratch = await mkdtemp(resolve(tmpdir(), 'crescent-theme-css-'));
const startPage = 'chrome://crescent-start/?blank';

// The names the page must carry: the lines of the names lock.
const lock = (await readFile(resolve(here, '../native/core/config/theme_css_names.lock'), 'utf8'))
  .split('\n').filter(l => l.startsWith('--crescent-')).map(l => l.split(' ')[0]);
assert.equal(lock.length, 39, 'The names lock changed: update this smoke with it');

const server = createServer((request, response) =>
  response.writeHead(200, {'content-type': 'text/html;charset=utf-8'}).end('<!doctype html><title>plain</title><h1>plain</h1>'));
await new Promise(r => server.listen(0, '127.0.0.1', r));
const plain = 'http://127.0.0.1:' + server.address().port + '/plain';
// The address of the browser's first tab is n=0; each tab the run opens takes the next number.
let tabNumber = 0;
const nextPlain = () => plain + '?n=' + ++tabNumber;

async function waitFor(check, description, timeout = 15000) {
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

// Two Spaces with different colours (they apply when the Profile's theme is Afterglow) and the theme the run names.
async function makeProfile(name, themeId, homeUsesHarbor) {
  const path = resolve(scratch, name);
  const config = resolve(scratch, name + '-config');
  await mkdir(resolve(path, 'Default'), {recursive: true});
  await mkdir(resolve(config, 'themes/harbor'), {recursive: true});
  await writeFile(resolve(config, 'settings.toml'), '[scripts]\ncontrol = true\n');
  await writeFile(resolve(config, 'themes/harbor/crescent.toml'),
    'name = "Harbor"\nbase = "afterglow"\n\n[tokens]\npanel_radius = 17\n');
  await writeFile(resolve(path, 'Default/Preferences'), JSON.stringify({
    session: {restore_on_startup: 1},
    crescent: {
      theme: {id: themeId},  // explicit: the default theme is Prism, which has no use for a Space's colours
      workspace_registry: {version: 1, spaces: [
        {name: 'Home', id: '00000000-0000-4000-8000-000000000001', color: '#3366cc', ...(homeUsesHarbor ? {look: {theme: 'harbor'}} : {})},
        {name: 'Work', id: '00000000-0000-4000-8000-000000000002', color: '#cc6633'}]},
    },
  }));
  return {path, config};
}

async function run(name, themeId, homeUsesHarbor, body) {
  const {path, config} = await makeProfile(name, themeId, homeUsesHarbor);
  const child = launchTestBrowser(binary, path, resolve(scratch, 'reader'), 'Default', [
    '--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config], [plain + '?n=0']);
  let cdp;
  try {
    const endpoint = await waitFor(async () => {
      const [port, pathPart] = (await readFile(resolve(path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      return /^\d+$/.test(port) && pathPart && 'ws://127.0.0.1:' + port + pathPart;
    }, 'No loopback debugger');
    cdp = await connectCDP(endpoint);
    const {send} = cdp;
    const sessions = new Map();
    const session = async id => {
      if (!sessions.has(id)) sessions.set(id, (await send('Target.attachToTarget', {targetId: id, flatten: true})).sessionId);
      return sessions.get(id);
    };
    // A navigation into chrome://crescent-start swaps the tab's renderer, which ends the DevTools session of the tab ("Session with given id not found").
    // Anything sent on a page's session drops the cached one and attaches again, once, when that is what it hears.
    const onPage = async (id, method, params) => {
      try {
        return await send(method, params, await session(id));
      } catch (error) {
        if (!String(error.message).includes('Session with given id not found')) throw error;
        sessions.delete(id);
        return send(method, params, await session(id));
      }
    };
    const pages = async () => (await send('Target.getTargets', {filter: [{}]})).targetInfos.filter(t => t.type === 'page');
    const evaluate = async (id, expression) => {
      const value = await onPage(id, 'Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true});
      assert.ok(!value.exceptionDetails, JSON.stringify(value.exceptionDetails));
      return value.result.value;
    };
    // The tool takes the browser's data folder from the environment (there is no option for it), and --json goes after the verb. A call that fails says
    // what the tool printed, so a wrong call shows at once and not as a timeout.
    const crescent = async (...args) => {
      let result;
      try {
        result = await exec(cli, [...args, '--json'], {env: {...process.env, CRESCENT_USER_DATA_DIR: path}});
      } catch (error) {
        throw new Error('crescent ' + args.join(' ') + ' exited ' + error.code + ': ' + String(error.stderr || error.stdout || error.message).trim().slice(-400));
      }
      try {
        return JSON.parse(result.stdout);
      } catch {
        throw new Error('crescent ' + args.join(' ') + ' printed no JSON: ' + String(result.stdout).trim().slice(-400));
      }
    };
    await waitFor(async () => {
      const status = await crescent('status');
      if (!status.success) throw new Error('status said ' + JSON.stringify(status).slice(0, 300));
      return true;
    }, 'The control channel did not come up');
    // The page's variables, read from :root, and a number that stays the same across a reload (a script-set mark).
    const read = id => evaluate(id, `(() => {
      window.__themeMark ??= Math.random();
      const root = getComputedStyle(document.documentElement);
      const names = ${JSON.stringify(lock)};
      // How many of the names the browser has set on :root itself (the fixed stylesheet sets none inline), and the scheme only the browser's variables set.
      const live = names.filter(n => document.documentElement.style.getPropertyValue(n) !== '').length;
      return {mark: window.__themeMark, visible: document.visibilityState === 'visible', scheme: document.documentElement.dataset.crescentScheme, live,
        values: Object.fromEntries(names.map(n => [n, root.getPropertyValue(n).trim()])),
        background: getComputedStyle(document.documentElement).backgroundImage,
        themeCss: [...document.styleSheets].filter(s => (s.href || '').endsWith('/theme.css'))
          .map(s => [...s.cssRules].map(r => r.cssText).join('\\n')).join('\\n')};
    })()`);
    // A tab of the given Space showing the empty start page, found by the address it was opened with. In the front window the Space is switched to first, so
    // the tab is made in it; with `window: 'new'` the tab opens in a new window, in that Space, with no switch. Ready when the browser's own variables are on it.
    async function startPageIn(space, {window} = {}) {
      if (!window) await crescent('spaces', 'switch', space);
      const address = nextPlain();
      const opened = await crescent('tabs', 'open', address, '--space', space, ...(window ? ['--window', window] : []));
      assert.ok(opened.success, JSON.stringify(opened));
      const target = await waitFor(async () => (await pages()).find(t => t.url === address)?.targetId, 'No tab in ' + space + ' at ' + address);
      await onPage(target, 'Page.navigate', {url: startPage});
      await waitFor(async () => (await pages()).find(t => t.targetId === target && t.url === startPage),
        'The start page did not load in ' + space);
      await waitFor(async () => {
        const state = await read(target);
        return state.live === lock.length && ['light', 'dark'].includes(state.scheme);
      }, 'The browser did not send its variables to the page in ' + space);
      return {target, window: opened.data.window};
    }
    // The browser's first tab (n=0), closed so that a Space's start page is its only tab: a start page that is not a Space's only tab is closed as an empty
    // filler once its Space is left (CloseLeftFillers), and then no start page is shown when the Space comes back.
    const closeFirstTab = async () => {
      const firstAddress = plain + '?n=0';
      const first = (await pages()).find(t => t.url === firstAddress);
      if (first) await send('Target.closeTarget', {targetId: first.targetId});
      await waitFor(async () => !(await pages()).some(t => t.url === firstAddress), 'The first tab did not close');
    };
    await body({read, startPageIn, crescent, config, waitFor, evaluate, pages, closeFirstTab});
  } finally {
    cdp?.close?.();
    await child.stop();
  }
}

const results = {};
try {
  await run('afterglow', 'afterglow', false, async ({read, startPageIn, crescent, waitFor, pages, closeFirstTab}) => {
    const {target: home} = await startPageIn('Home');
    await closeFirstTab();
    const first = await read(home);
    for (const name of lock) assert.ok(first.values[name] !== '', 'Missing on the page: ' + name);
    assert.equal(first.live, lock.length, 'Not every variable is the browser\'s');
    assert.ok(['light', 'dark'].includes(first.scheme), 'No scheme: ' + first.scheme);
    // The page's own gradient is drawn from the page colours.
    assert.ok(first.background.startsWith('linear-gradient'), first.background);
    results.names = lock.length;
    // theme.css is the same text for every Space and carries no colour of one: the page's own are in the variables set on :root, not in a file.
    assert.ok(first.themeCss.includes('--crescent-page-top'), 'theme.css is not linked');
    assert.ok(!first.themeCss.includes('#3366cc') && !first.themeCss.includes('#cc6633'), 'theme.css carries a Space colour');
    assert.ok(first.themeCss.includes('rgb(11, 12, 18)') || first.themeCss.includes('#0b0c12'), 'theme.css is not the fixed default look');

    const {target: work} = await startPageIn('Work');
    const second = await read(work);
    assert.notEqual(second.values['--crescent-page-top'], first.values['--crescent-page-top'], 'Spaces show the same page colour');
    assert.notEqual(second.values['--crescent-accent'], first.values['--crescent-accent'], 'Spaces show the same accent');
    assert.notEqual(second.background, first.background, 'the two start pages paint the same gradient');
    results.spacesDiffer = true;
    assert.equal(second.themeCss, first.themeCss, 'theme.css differs between Spaces');
    results.fixedStylesheet = true;

    // Back to Home: the page the window shows is Home's, with Home's accent and page top. Whether it is the page that was open before or one the switch made
    // is not asked (see the top of this file: Home's page is not there to be read while Work is shown). Each page read is a shown one.
    await crescent('spaces', 'switch', 'Work');
    await crescent('spaces', 'switch', 'Home');
    const shownPage = async () => {
      for (const page of await pages()) {
        if (page.url !== startPage) continue;
        const state = await read(page.targetId).catch(() => null);
        if (state?.visible && state.live === lock.length) return state;
      }
    };
    const after = await waitFor(async () => {
      const state = await shownPage();
      return state?.values['--crescent-accent'] === first.values['--crescent-accent'] && state;
    }, 'After Work and back to Home, the page shown does not carry Home\'s accent');
    assert.equal(after.values['--crescent-page-top'], first.values['--crescent-page-top'], 'Home does not show its own page top after the switch');
    assert.notEqual(after.values['--crescent-accent'], second.values['--crescent-accent'], 'Home shows Work\'s accent');
    results.spaceSwitch = true;
  });

  await run('user-theme', 'afterglow', true, async ({read, startPageIn, config, waitFor}) => {
    const harbor = radius => writeFile(resolve(config, 'themes/harbor/crescent.toml'),
      `name = "Harbor"\nbase = "afterglow"\n\n[tokens]\npanel_radius = ${radius}\n`);
    const {target: home, window: homeWindow} = await startPageIn('Home');
    // Work's page is in a second window, made through the tool (`tabs open --window new`, which asked for nothing): that window is in front, and Home's is not.
    // Each window shows the Space its page is in, so neither page is one of a hidden Space; no Space is switched after this point.
    const {target: work, window: workWindow} = await startPageIn('Work', {window: 'new'});
    assert.ok(homeWindow && workWindow && homeWindow !== workWindow, 'The two start pages are in the same window: ' + homeWindow + ' ' + workWindow);
    results.windows = 2;
    const first = await waitFor(async () => {
      const state = await read(home);
      return state.values['--crescent-panel-radius'] === '17px' && state;
    }, 'Home\'s page does not show Harbor\'s radius');
    const other = await read(work);
    // What a theme built on a base reports is the rules it is built on (docs/manual/themes.md, "Theme variables").
    assert.equal(first.values['--crescent-theme'], '"afterglow"');
    assert.notEqual(other.values['--crescent-panel-radius'], '17px', 'Work follows the Profile, not Home\'s theme');
    for (const radius of [24, 17]) {
      await harbor(radius);
      const changed = await waitFor(async () => {
        const state = await read(home);
        return state.values['--crescent-panel-radius'] === radius + 'px' && state;
      }, 'Home\'s page, not in front, did not follow the edit to ' + radius);
      assert.equal(changed.mark, first.mark, 'the page was reloaded');
      const still = await read(work);
      assert.equal(still.values['--crescent-panel-radius'], other.values['--crescent-panel-radius'], 'Work\'s page changed with Home\'s theme');
      assert.equal(still.mark, other.mark);
    }
    results.liveEdit = true;
  });
  await mkdir(dirname(report), {recursive: true});
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2) + '\n');
  console.log('THEME_CSS_LIVE_PASS ' + JSON.stringify(results));
} catch (error) {
  await mkdir(dirname(report), {recursive: true});
  await writeFile(report, JSON.stringify({pass: false, error: String(error.stack || error), ...results}, null, 2) + '\n');
  console.error(error);
  process.exitCode = 1;
} finally {
  server.close();
  await rm(scratch, {recursive: true, force: true});
}
