// The start page slot (pages.toml says which page a new tab opens), in an isolated packaged macOS development browser.
// node tools/chromium-start-page-live-smoke.mjs <packaged binary> [report]
//
//   noFileIsEmptyPage      with no pages.toml a new tab is Crescent's empty page, though the config folder has a page.
//   scheduledPageOpens     after pages.toml names the page, a new tab (still chrome://newtab to the browser) shows it, with no restart, at an address that ends with the
//                          mark; the empty-page tab already open stays. An entry for another day of the week opens nothing.
//   usedTabIsOrdinary      a click in such a tab: its own address becomes the page's, without the mark.
//   handOpenedIsOrdinary   the page opened by its address never says it is a new tab.
//   slowProgramNoWait      the page's program sleeps for 30 seconds: a new tab shows the page's document long before that.
//   offTheRecordEmpty      a new tab of an off-the-record context is not the person's page, nor a mod's.
//   modStartPageOpens      an entry `mod:<id>` of a mod that is on opens that mod's start page.
//   modGoneFallsBack       the mod's folder is removed: the tab that showed its page shows the empty page, and a new tab gets the next entry that can be shown.
//   removedFileIsEmptyPage pages.toml removed: a new tab is the empty page again.
//   restoredAsItWas        quit and start again: the used tab is the page at its own address; the unused one is a new tab and shows what the schedule says now, the empty
//                          page. (A headless run may restore nothing: the check then fails saying so.)
// Not reached here: a Private window of the browser's own (the off-the-record context of the DevTools protocol stands in), the tab that startup opens (`on = ["launch"]`),
// typing on the page, a scroll with a trackpad, a filler closed when its Space is left, an extension's new tab page, Settings > Pages, back and forward.
//
// Rules of the run: always --headless=new; HOME, the browser's data folder and the config folder are made new in a temporary folder and removed at the end; the browser
// reaches this computer only; only browsers this run started are ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, chmod, mkdir, mkdtemp, readFile, realpath, rm, stat, writeFile} from 'node:fs/promises';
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
const report = resolve(process.argv[3] || 'build/chromium-start-page-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-start-page-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const MOD = 'live.start';
const NAMES = ['noFileIsEmptyPage', 'scheduledPageOpens', 'usedTabIsOrdinary', 'handOpenedIsOrdinary', 'slowProgramNoWait', 'offTheRecordEmpty', 'modStartPageOpens', 'modGoneFallsBack', 'removedFileIsEmptyPage', 'restoredAsItWas'];
const EMPTY = 'chrome://crescent-start/?blank';
const PAGE = 'chrome://crescent-start/?page=morning';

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

async function makeProfile(name) {
  const path = resolve(scratch, name);
  const config = resolve(scratch, name + '-config');
  const page = resolve(config, 'pages/morning');
  await mkdir(resolve(path, 'Default'), {recursive: true});
  await mkdir(page, {recursive: true});
  await mkdir(resolve(config, 'scripts'), {recursive: true});
  await writeFile(resolve(config, 'settings.toml'), '[scripts]\ncontrol = true\n');
  await writeFile(resolve(page, 'page.toml'), 'v = 1\ntitle = "Morning"\n\n[[section]]\nid = "slow"\nkind = "script"\nrun = "slow"\n');
  await writeFile(resolve(config, 'scripts/slow'), `#!/bin/sh\ntouch "${resolve(scratch, name + '-ran')}"\nsleep 30\n`);
  await chmod(resolve(config, 'scripts/slow'), 0o755);
  await writeFile(resolve(path, 'Local State'), JSON.stringify({crescent: {programs: {allowed: true}}}));
  await writeFile(resolve(path, 'Default/Preferences'), JSON.stringify({session: {restore_on_startup: 1}}));
  return {name, path, config, page, schedule: resolve(config, 'pages.toml'), ran: resolve(scratch, name + '-ran')};
}

async function crescent(profile, ...args) {
  const result = await exec(cli, [...args, '--json'], {env: {...childEnvironment(), CRESCENT_USER_DATA_DIR: profile.path, CRESCENT_CONFIG_DIR: profile.config}});
  return JSON.parse(result.stdout);
}

// A start page mod made by the tool itself, turned on the way the engine keeps it.
async function addMod(profile) {
  const made = await crescent(profile, 'mods', 'new', MOD, '--kind', 'start_page');
  assert.equal(made.ok, true, 'mods new said ' + JSON.stringify(made).slice(0, 300));
  const source = resolve(profile.config, 'mods', MOD);
  const validated = await crescent(profile, 'mods', 'validate', source);
  assert.equal(validated.ok, true, 'mods validate said ' + JSON.stringify(validated).slice(0, 300));
  await writeFile(resolve(profile.path, 'Default/Preferences'), JSON.stringify({session: {restore_on_startup: 1}, crescent: {mods: {[MOD]: {on: true, approved: validated.hash}}}}));
}

const started = new Set();
async function start(profile) {
  await rm(resolve(profile.path, 'DevToolsActivePort'), {force: true});
  const child = launchTestBrowser(binary, profile.path, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + profile.config], ['about:blank'], childEnvironment());
  const browser = {child, cdp: null};
  started.add(browser);
  const endpoint = await waitFor(async () => {
    const [port, pathPart] = (await readFile(resolve(profile.path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && pathPart && 'ws://127.0.0.1:' + port + pathPart;
  }, 'No loopback debugger');
  browser.cdp = await connectCDP(endpoint);
  const {send} = browser.cdp;
  const sessions = new Map();
  browser.evaluate = async (targetId, expression) => {
    for (let attempt = 0; ; ++attempt) {
      try {
        if (!sessions.has(targetId)) sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
        const value = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true}, sessions.get(targetId));
        if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 400));
        return value.result.value;
      } catch (error) {
        if (attempt > 3 || !String(error.message).includes('Session with given id not found')) throw error;
        sessions.delete(targetId);
      }
    }
  };
  browser.targets = async () => (await send('Target.getTargets', {filter: [{}]})).targetInfos;
  browser.open = async url => (await send('Target.createTarget', {url})).targetId;
  // A new tab as the browser's own New Tab makes one: what its document says it is, once it is there.
  browser.newTab = async (context) => {
    const id = (await send('Target.createTarget', {url: 'chrome://newtab/', ...(context ? {browserContextId: context} : {})})).targetId;
    const address = await waitFor(async () => {
      const now = await browser.evaluate(id, `document.readyState === 'complete' && location.href`);
      return now && now !== 'about:blank' && now;
    }, 'The new tab showed nothing');
    // Without the mark and the waiting note, which hold secrets of the run.
    return {id, address: address.split('#')[0], marked: address.includes('#crescent-new-tab=')};
  };
  browser.ownAddress = async id => (await browser.targets()).find(t => t.targetId === id)?.url;
  browser.click = async id => {
    const {sessionId} = await send('Target.attachToTarget', {targetId: id, flatten: true});
    for (const type of ['mousePressed', 'mouseReleased']) await send('Input.dispatchMouseEvent', {type, x: 5, y: 5, button: 'left', clickCount: 1}, sessionId);
  };
  browser.address = async id => (await browser.evaluate(id, 'location.href')).split('#')[0];
  browser.close = id => send('Target.closeTarget', {targetId: id});
  return browser;
}

// Opens new tabs until one shows `wanted`; the ones that do not are closed.
async function newTabShows(browser, wanted, description) {
  let seen;
  return waitFor(async () => {
    const tab = await browser.newTab();
    seen = tab.address;
    if (wanted(tab.address)) return tab;
    await browser.close(tab.id);
    await sleep(500);
    return null;
  }, description, 40000).catch(error => { throw new Error(error.message + ', the last one showed ' + seen); });
}

async function quit(browser) {
  if (!started.delete(browser)) return;
  try { browser.cdp?.close(); } catch {}
  await browser.child.stop();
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

const today = ['sun', 'mon', 'tue', 'wed', 'thu', 'fri', 'sat'][new Date().getDay()];
const otherDay = ['sun', 'mon', 'tue', 'wed', 'thu', 'fri', 'sat'][(new Date().getDay() + 3) % 7];

let usedTab;
try {
  const profile = await makeProfile('slot');
  await addMod(profile);
  const browser = await start(profile);
  try {
    await check('noFileIsEmptyPage', async () => {
      const tab = await browser.newTab();
      assert.equal(tab.address, EMPTY);
      return {address: tab.address};
    });
    await check('scheduledPageOpens', async () => {
      await writeFile(profile.schedule, `[[open]]\npage = "morning"\ndays = "${otherDay}"\n`);
      await sleep(8000);  // the file is noticed within a few seconds
      const none = await browser.newTab();
      assert.equal(none.address, EMPTY, 'an entry for another day opened');
      await writeFile(profile.schedule, `[[open]]\npage = "morning"\ndays = "${today}"\n\n[[open]]\npage = "morning"\n`);
      await sleep(8000);
      assert.equal(await browser.address(none.id), EMPTY, 'an open tab changed');  // before the next one: an unused tab goes when another opens
      const tab = await newTabShows(browser, a => a === PAGE, 'No new tab showed the page');
      const info = (await browser.targets()).find(t => t.targetId === tab.id);
      assert.equal(info.url, 'chrome://newtab/', 'the tab is a new tab to the browser');
      assert.equal(tab.marked, true, 'the address has no mark');
      usedTab = tab;
      assert.equal(await browser.evaluate(tab.id, `!!document.querySelector('script[src="/start.js"]')`), true, 'the page has no script that sends typing to the command bar');
      return {address: tab.address};
    });
    await check('usedTabIsOrdinary', async () => {
      assert.ok(usedTab, 'no tab showed the page');
      await browser.click(usedTab.id);
      await waitFor(async () => (await browser.ownAddress(usedTab.id)) === PAGE, 'The clicked tab still says it is a new tab');
      return {address: PAGE};
    });
    await check('handOpenedIsOrdinary', async () => {
      const id = await browser.open(PAGE);
      await sleep(2000);
      assert.equal(await browser.ownAddress(id), PAGE);
      await browser.close(id);
      return {address: PAGE};
    });
    await check('slowProgramNoWait', async () => {
      const before = Date.now();
      const tab = await browser.newTab();
      const took = Date.now() - before;
      assert.equal(tab.address, PAGE);
      assert.ok(took < 5000, 'a new tab took ' + took + ' ms');
      await waitFor(() => stat(profile.ran), 'the slow program never started, so the check says nothing');
      const during = Date.now();
      const second = await browser.newTab();
      assert.equal(second.address, PAGE);
      assert.ok(Date.now() - during < 5000, 'a new tab waited while the program ran');
      return {milliseconds: took};
    });
    await check('offTheRecordEmpty', async () => {
      const context = (await browser.cdp.send('Target.createBrowserContext', {})).browserContextId;
      try {
        const tab = await browser.newTab(context);
        assert.ok(!tab.address.includes('page=') && !tab.address.startsWith('chrome-extension://'), 'an off-the-record tab showed ' + tab.address);
        return {address: tab.address};
      } finally {
        await browser.cdp.send('Target.disposeBrowserContext', {browserContextId: context});
      }
    });
    let modTab;
    await check('modStartPageOpens', async () => {
      await writeFile(profile.schedule, `[[open]]\npage = "mod:${MOD}"\n\n[[open]]\npage = "morning"\n`);
      modTab = await newTabShows(browser, a => a.startsWith('chrome-extension://') && a.endsWith('/start.html'), 'No new tab showed the mod\'s start page');
      return {address: modTab.address.replace(/\/\/[a-p]{32}/, '//<mod>')};
    });
    await check('modGoneFallsBack', async () => {
      assert.ok(modTab, 'no tab showed the mod\'s page');
      await rm(resolve(profile.config, 'mods', MOD), {recursive: true, force: true});
      await waitFor(async () => (await browser.address(modTab.id)) === EMPTY, 'The tab of the mod\'s page did not become the empty page', 40000);
      const tab = await newTabShows(browser, a => a === PAGE, 'No new tab fell back to the page');
      return {address: tab.address};
    });
    await check('removedFileIsEmptyPage', async () => {
      await rm(profile.schedule);
      await newTabShows(browser, a => a === EMPTY, 'No new tab became the empty page');
      return {address: EMPTY};
    });
  } finally {
    await quit(browser);
  }
  await check('restoredAsItWas', async () => {
    // One unused tab of the page, saved with the used one.
    await writeFile(profile.schedule, `[[open]]\npage = "morning"\n`);
    let again = await start(profile);
    try {
      await newTabShows(again, a => a === PAGE, 'No new tab showed the page before the restart');
      await sleep(5000);  // past the session's own write
    } finally {
      await quit(again);
    }
    await rm(profile.schedule);
    again = await start(profile);
    try {
      const pages = await waitFor(async () => {
        const found = (await again.targets()).filter(t => t.type === 'page');
        return found.some(t => t.url === PAGE) && found.some(t => t.url === 'chrome://newtab/') && found;
      }, 'The session was not restored with the used and the unused tab');
      // The unused one asks the schedule again, which is gone: it is the empty page, or it went already, as an empty tab that is not in front does.
      const unused = pages.filter(t => t.url === 'chrome://newtab/');
      await sleep(2000);
      for (const tab of unused) {
        await waitFor(async () => !(await again.targets()).some(t => t.targetId === tab.targetId) || (await again.address(tab.targetId)) === EMPTY,
          'A restored new tab did not become the empty page');
      }
      return {address: PAGE};
    } finally {
      await quit(again);
    }
  });
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...started]) await quit(browser).catch(() => {});
  await exec('chmod', ['-R', 'u+rwX', scratch]).catch(() => {});  // the copies of a mod are read-only
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

for (const name of NAMES) if (!(name in results) && !(name in failures)) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('START_PAGE_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('START_PAGE_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
