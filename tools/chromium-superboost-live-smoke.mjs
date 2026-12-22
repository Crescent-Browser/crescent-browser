// SuperBoost CSS in an isolated packaged macOS development browser: what Chromium's own script loader and a real page do with the CSS of the boosts in the config
// folder's superboosts/ (v0.2 step 6, PR 5).
// node tools/chromium-superboost-live-smoke.mjs <packaged binary> [report]
//
// The numbers are the live checks of docs/implementation-status.md (SuperBoost CSS). The checks that need no browser are in superboost_smoke (the engine, the scripts, the
// folders) and the ctest crescent_config_superboost_plan (the rules).
//   cssBeforeTheFirstScript    1: a page of a registered boost has the boost's CSS before its own first script runs (the stylesheet is registered with Chromium and
//                              injected at document start), on every load after the registration is in (the first loads may come before it, so the check retries and
//                              reports how many it took).
//   strictCspStillGetsCss      2: a page whose Content-Security-Policy allows no inline style (`style-src 'none'`) is styled by the boost (a stylesheet of an extension is
//                              not the page's), while the page's own inline style is blocked (the control).
//   switchingOffTakesCssOff    3: `enabled = false` in boost.toml, with the page left open and not reloaded, takes the boost's CSS and the theme variables off it
//                              (the page's own marker is the same one throughout, so there was no reload); turning it on again puts them back, still with no reload.
//   editChangesOpenPage        4: an edit of style.css changes an open page's CSS, with no reload, and the old stylesheet is gone (one rule at a time on the page).
//   variablesOnlyWhereBoosted  5: a tab a boost is for has `--crescent-*` variables (user-origin CSS, key crescent-theme) and a tab no boost is for has none; a page of the
//                              same site outside the boost's `paths` has none either.
//   pathsAreAppliedPerTab      6: a boost with `paths` styles a page in its scope (by the browser, after the page committed), not one outside it, and a page that moves
//                              out of the scope by a same-document navigation loses the CSS.
//   restoredTabGetsCss         7: a tab restored at start from the last session, loaded before or after the scripts were registered, has the CSS and the variables.
//   framesAreReconciled        8: a boost with `frames = "all"` styles a frame inside a page as well as the page (for a boost with paths, by the frame's own address), and
//                              switching it off, and on again, with nothing reloaded, takes the CSS off, and puts it back on, in the frame too.
//   eightyFramesLoseCss        9: a page with 80 frames, all loading at once, of a registered boost with `frames = "all"`: switching the boost off takes the CSS off the
//                              page and every frame. A stylesheet put on twice while a document loads (by Chromium and by the browser) would stay once here.
//   offWhileLoading           10: a boost switched off while a page of its site is still coming in (the server holds the rest back, for longer each round) is off the page
//                              once it is loaded, and stays off. A removal that waits for the page is dropped by Chromium when the extension's scripts change.
//   textDocumentIsNotStyled   11: a text/plain page of a registered boost's site, which Chromium gives the stylesheet like any page, is not styled a few seconds after it
//                              loaded, and stays so when the boost is switched off and on.
// Not reachable here: a change of a Space's look while the page is open (the replacement of the theme sheet needs a window the person changes; the plan's rules for it are
// in the ctest), a private window (needs a window), a page that moves out of a scope as the request for CSS reaches it (races: the
// plan's rules for them are in the ctest and the smoke), the Web Store (this run reaches no other host), `frames = "all"` in a frame of another site (checked by hand), and Windows, where the folder watch does not see an edit
// until the next start.
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a
// temporary folder for every run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only
// (ONLY_LOCAL_HOSTS, with *.test mapped to the server of this run). Only browsers this run started are ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {createServer} from 'node:http';
import {access, mkdir, mkdtemp, readdir, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, onlyLocalHosts} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
// The extension's manifest is where the browser loads it from: chrome::DIR_RESOURCES, which on macOS is the Resources folder of the Chromium framework (not the outer
// app's, where nothing is put), under "crescent_superboost" (BUILD.gn crescent_superboost_extension). Without it nothing below can pass, and the reason is not a mystery.
const frameworks = resolve(contents, 'Frameworks');
const framework = (await readdir(frameworks)).find(name => name.endsWith('.framework') && name.includes('Framework'));
assert.ok(framework, 'No Chromium framework in ' + frameworks);
await access(resolve(frameworks, framework, 'Resources/crescent_superboost/manifest.json'));
const report = resolve(process.argv[3] || 'build/chromium-superboost-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-superboost-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const NAMES = ['cssBeforeTheFirstScript', 'strictCspStillGetsCss', 'switchingOffTakesCssOff', 'editChangesOpenPage', 'variablesOnlyWhereBoosted', 'pathsAreAppliedPerTab',
  'restoredTabGetsCss', 'framesAreReconciled', 'eightyFramesLoseCss', 'offWhileLoading', 'textDocumentIsNotStyled'];

// ---- The pages of this run ----
// Every page is written to say, for the test, what it had at its first script (in the head: before the parser has made a body) and a marker that is new at every load,
// so a test knows whether a page was reloaded. `/csp` allows no inline style at all.
const page = title => `<!doctype html><html><head><meta charset="utf-8"><title>${title}</title>
<script>
  window.__marker = Math.random().toString(36).slice(2);
  const root = getComputedStyle(document.documentElement);
  window.__atStart = {background: root.backgroundColor, accent: root.getPropertyValue('--crescent-accent').trim()};
</script>
<style>html { background-color: rgb(250, 0, 0); }</style></head><body><p id="t">${title}</p></body></html>`;
const requests = [];
const held = [];  // what ends each page of /slow that is coming in
const server = createServer((request, response) => {
  requests.push(request.url);
  if (request.url.startsWith('/slow')) {
    const [first, rest] = page(request.url).split('</head>');
    response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
    response.write(first + '</head><body>' + ' '.repeat(2048));
    held.push(() => response.end(rest));
    return;
  }
  if (request.url.endsWith('.txt')) {
    response.writeHead(200, {'content-type': 'text/plain; charset=utf-8', 'cache-control': 'no-store'});
    response.end('plain text');
    return;
  }
  const csp = request.url.startsWith('/csp');
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store', ...(csp ? {'content-security-policy': "default-src 'none'; style-src 'none'; script-src 'unsafe-inline'"} : {})});
  // A page with a frame of its own site inside it.
  const many = Array.from({length: 80}, (_, i) => `<iframe src="/child-${i}"></iframe>`).join('');
  response.end(request.url.startsWith('/many') ? page(request.url).replace('</body>', many + '</body>') : request.url.startsWith('/frames-parent') ? page(request.url).replace('</body>', '<iframe id="inner" src="/frames-child"></iframe></body>') : page(request.url));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const port = server.address().port;
const url = (host, path = '/') => `http://${host}.test:${port}${path}`;

const BOOSTED = 'boosted';   // boosted.test: a boost with no paths (registered)
const SCOPED = 'scoped';     // scoped.test: a boost with paths (applied per tab)
const PLAIN = 'plain';       // plain.test: no boost
const FRAMES = 'frames';     // frames.test: a boost with paths and frames = "all"
const MANY = 'many';         // many.test: a registered boost with frames = "all"
const BOOST_COLOR = 'rgb(1, 2, 3)';
const SCOPED_COLOR = 'rgb(4, 5, 6)';
const PAGE_COLOR = 'rgb(250, 0, 0)';

// ---- Small helpers ----
async function waitFor(check, description, timeout = 30000) {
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
  await mkdir(resolve(path, 'Default'), {recursive: true});
  await mkdir(config, {recursive: true});
  // Restore the last session at start (check 7), and nothing else of the Profile is made by hand.
  await writeFile(resolve(path, 'Default', 'Preferences'), JSON.stringify({session: {restore_on_startup: 1}}));
  return {name, path, config};
}

const boostFile = (profile, id, file) => resolve(profile.config, 'superboosts', id, file);
async function writeBoost(profile, id, files) {
  for (const [file, text] of Object.entries(files)) {
    await mkdir(dirname(boostFile(profile, id, file)), {recursive: true});
    await writeFile(boostFile(profile, id, file), text);
  }
}
const tomlFor = (host, extra = '') => `v = 1\nsites = ["${host}.test"]\nhttp = true\n${extra}`;
const cssFor = color => `html { background-color: ${color} !important; }\n`;

const started = new Set();
async function quit(browser) {
  if (browser.quit) return;
  browser.quit = true;
  try { await browser.cdp.close(); } catch {}
  await browser.child.stop();
  started.delete(browser);
}

async function start(profile) {
  await rm(resolve(profile.path, 'DevToolsActivePort'), {force: true});
  const child = launchTestBrowser(binary, profile.path, null, 'Default',
    ['--headless=new', onlyLocalHosts(['MAP *.test 127.0.0.1']), '--crescent-config-dir=' + profile.config], ['about:blank'], childEnvironment());
  const browser = {child, profile, cdp: null, quit: false};
  started.add(browser);
  try {
    const endpoint = await waitFor(async () => {
      const [port, pathPart] = (await readFile(resolve(profile.path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      return /^\d+$/.test(port) && pathPart && 'ws://127.0.0.1:' + port + pathPart;
    }, 'No loopback debugger');
    browser.cdp = await connectCDP(endpoint);
    const {send} = browser.cdp;
    // A tab: opened on an address, with a session of its own to ask it things with.
    browser.open = async address => {
      const {targetId} = await send('Target.createTarget', {url: address});
      const {sessionId} = await send('Target.attachToTarget', {targetId, flatten: true});
      const tab = {targetId, sessionId};
      tab.evaluate = async expression => {
        const value = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true}, sessionId);
        if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 300));
        return value.result.value;
      };
      tab.navigate = async next => { await send('Page.navigate', {url: next}, sessionId); };
      // What the page looks like now: its marker (new at each load), its background, the accent variable, and what it had at its first script.
      tab.look = () => tab.evaluate(`(() => { if (!document.documentElement) return {ready: 'loading'}; const s = getComputedStyle(document.documentElement);
        return {href: location.href, marker: window.__marker, background: s.backgroundColor, accent: s.getPropertyValue('--crescent-accent').trim(),
          atStart: window.__atStart, ready: document.readyState}; })()`);
      tab.close = () => send('Target.closeTarget', {targetId}).catch(() => {});
      return tab;
    };
    return browser;
  } catch (error) {
    error.message += '\nbrowser output: ' + child.output().slice(-600);
    await quit(browser);
    throw error;
  }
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

// Opens `address` until the page has the colour at its first script: the first loads may come before the extension has registered anything, which is not what the
// check is about. Returns how many loads it took and the look of the last one.
async function openUntilStyledAtStart(browser, address, color) {
  let attempts = 0;
  let tab;
  await waitFor(async () => {
    if (tab) await tab.close();
    tab = await browser.open(address);
    ++attempts;
    await waitFor(async () => (await tab.look()).ready !== 'loading', 'The page did not load', 10000);
    return (await tab.look()).atStart.background === color;
  }, 'The page never had the boost\'s CSS at its first script (' + attempts + ' loads)', 60000);
  return {tab, attempts};
}

try {
  const one = await makeProfile('one');
  await writeBoost(one, BOOSTED + '.test', {'boost.toml': tomlFor(BOOSTED), 'style.css': cssFor(BOOST_COLOR)});
  await writeBoost(one, SCOPED + '.test', {'boost.toml': tomlFor(SCOPED, 'paths = ["/in/*"]\n'), 'style.css': cssFor(SCOPED_COLOR)});
  await writeBoost(one, FRAMES + '.test', {'boost.toml': tomlFor(FRAMES, 'paths = ["/frames-*"]\nframes = "all"\n'), 'style.css': cssFor(BOOST_COLOR)});
  await writeBoost(one, MANY + '.test', {'boost.toml': tomlFor(MANY, 'frames = "all"\n'), 'style.css': cssFor(BOOST_COLOR)});
  const browser = await start(one);
  let boosted;
  try {
    await check('cssBeforeTheFirstScript', async () => {
      const {tab, attempts} = await openUntilStyledAtStart(browser, url(BOOSTED), BOOST_COLOR);
      boosted = tab;
      // The registration is in now: a new load has it at its first script, every time.
      for (let i = 0; i < 3; ++i) {
        const again = await browser.open(url(BOOSTED, '/again' + i));
        await waitFor(async () => (await again.look()).ready !== 'loading', 'The page did not load', 10000);
        const look = await again.look();
        await again.close();
        assert.equal(look.atStart.background, BOOST_COLOR, 'a load after the registration did not have the CSS at its first script: ' + JSON.stringify(look.atStart));
      }
      const look = await tab.look();
      assert.equal(look.background, BOOST_COLOR);
      return {loadsBeforeRegistration: attempts - 1, atStart: look.atStart};
    });

    await check('strictCspStillGetsCss', async () => {
      const csp = await browser.open(url(BOOSTED, '/csp'));
      await waitFor(async () => (await csp.look()).ready !== 'loading', 'The page did not load', 10000);
      const look = await csp.look();
      // The control: the policy does block the page's own inline style (the page's own colour is then the browser's default, not its red).
      assert.notEqual(look.background, PAGE_COLOR, 'the page\'s own inline style was not blocked, so the policy proves nothing: ' + look.background);
      assert.equal(look.background, BOOST_COLOR, 'the boost did not style a page whose policy allows no inline style: ' + look.background);
      await csp.close();
      return {background: look.background};
    });

    await check('variablesOnlyWhereBoosted', async () => {
      assert.ok(boosted, 'the boosted page of the first check');
      const accent = await waitFor(async () => (await boosted.look()).accent, 'The boosted tab has no theme variable');
      const plain = await browser.open(url(PLAIN));
      await waitFor(async () => (await plain.look()).ready !== 'loading', 'The page did not load', 10000);
      await sleep(1500);
      const plainLook = await plain.look();
      assert.equal(plainLook.accent, '', 'a tab no boost is for has a theme variable: ' + plainLook.accent);
      assert.equal(plainLook.background, PAGE_COLOR, 'a tab no boost is for was styled');
      // The same site as the scoped boost, outside its paths.
      const outside = await browser.open(url(SCOPED, '/out/page'));
      await waitFor(async () => (await outside.look()).ready !== 'loading', 'The page did not load', 10000);
      await sleep(1500);
      const outsideLook = await outside.look();
      assert.equal(outsideLook.accent, '', 'a page outside a boost\'s paths has a theme variable');
      assert.equal(outsideLook.background, PAGE_COLOR);
      await plain.close();
      await outside.close();
      return {boostedAccent: accent};
    });

    await check('pathsAreAppliedPerTab', async () => {
      const inside = await browser.open(url(SCOPED, '/in/page'));
      await waitFor(async () => (await inside.look()).background === SCOPED_COLOR, 'A page in the boost\'s paths was not styled');
      assert.notEqual((await inside.look()).accent, '', 'and has no theme variable');
      // A same-document navigation out of the scope takes the CSS off.
      await inside.evaluate(`history.pushState({}, '', '/out/moved'); true`);
      await waitFor(async () => (await inside.look()).background === PAGE_COLOR, 'A page that moved out of the paths kept the CSS');
      assert.equal((await inside.look()).accent, '', 'and its theme variable');
      await inside.evaluate(`history.pushState({}, '', '/in/back'); true`);
      await waitFor(async () => (await inside.look()).background === SCOPED_COLOR, 'A page that moved back into the paths did not get the CSS again');
      await inside.close();
      return {};
    });

    await check('switchingOffTakesCssOff', async () => {
      const before = await boosted.look();
      assert.equal(before.background, BOOST_COLOR);
      await writeBoost(one, BOOSTED + '.test', {'boost.toml': tomlFor(BOOSTED, 'enabled = false\n')});
      await waitFor(async () => (await boosted.look()).background === PAGE_COLOR, 'The boost\'s CSS stayed on an open page after the boost was turned off');
      const off = await boosted.look();
      assert.equal(off.accent, '', 'the theme variable stayed');
      assert.equal(off.marker, before.marker, 'the page was reloaded');
      await writeBoost(one, BOOSTED + '.test', {'boost.toml': tomlFor(BOOSTED)});
      await waitFor(async () => (await boosted.look()).background === BOOST_COLOR, 'The boost\'s CSS did not come back when it was turned on');
      const on = await boosted.look();
      assert.notEqual(on.accent, '', 'the theme variable did not come back');
      assert.equal(on.marker, before.marker, 'the page was reloaded');
      return {reloaded: false};
    });

    await check('textDocumentIsNotStyled', async () => {
      assert.ok(boosted, 'the boosted page of the first check');
      const text = await browser.open(url(BOOSTED, '/plain.txt'));
      await waitFor(async () => (await text.look()).ready === 'complete', 'The text page did not load', 10000);
      assert.equal(await text.evaluate('document.contentType'), 'text/plain');
      const unstyled = async when => {
        await sleep(3000);
        const look = await text.look();
        assert.notEqual(look.background, BOOST_COLOR, 'a text/plain page has the boost\'s CSS ' + when);
        assert.equal(look.accent, '', 'a text/plain page has a theme variable ' + when);
      };
      await unstyled('a few seconds after it loaded');
      // The HTML page beside it shows when the switch has arrived, each way.
      await writeBoost(one, BOOSTED + '.test', {'boost.toml': tomlFor(BOOSTED, 'enabled = false\n')});
      await waitFor(async () => (await boosted.look()).background === PAGE_COLOR, 'The boost was not turned off');
      await writeBoost(one, BOOSTED + '.test', {'boost.toml': tomlFor(BOOSTED)});
      await waitFor(async () => (await boosted.look()).background === BOOST_COLOR, 'The boost was not turned on again');
      await unstyled('after the boost was switched off and on');
      await text.close();
      return {};
    });

    await check('editChangesOpenPage', async () => {
      const before = await boosted.look();
      await writeBoost(one, BOOSTED + '.test', {'style.css': cssFor('rgb(7, 8, 9)')});
      await waitFor(async () => (await boosted.look()).background === 'rgb(7, 8, 9)', 'An edited style.css did not change an open page');
      const after = await boosted.look();
      assert.equal(after.marker, before.marker, 'the page was reloaded');
      // Back to the first colour: the stylesheet it replaced is gone, not stacked under the new one.
      await writeBoost(one, BOOSTED + '.test', {'style.css': cssFor(BOOST_COLOR)});
      await waitFor(async () => (await boosted.look()).background === BOOST_COLOR, 'The first style.css did not come back');
      return {reloaded: false};
    });

    await check('framesAreReconciled', async () => {
      const inner = tab => tab.evaluate(`(() => { const d = document.getElementById('inner')?.contentDocument; return d?.documentElement ? getComputedStyle(d.documentElement).backgroundColor : null; })()`);
      const parent = await browser.open(url(FRAMES, '/frames-parent'));
      await waitFor(async () => (await parent.look()).background === BOOST_COLOR, 'The page of a boost with frames = "all" was not styled');
      await waitFor(async () => (await inner(parent)) === BOOST_COLOR, 'The frame inside it was not styled');
      const marker = (await parent.look()).marker;
      await writeBoost(one, FRAMES + '.test', {'boost.toml': tomlFor(FRAMES, 'enabled = false\npaths = ["/frames-*"]\nframes = "all"\n')});
      await waitFor(async () => (await parent.look()).background === PAGE_COLOR, 'The boost was turned off and the page kept the CSS');
      await waitFor(async () => (await inner(parent)) !== BOOST_COLOR, 'The boost was turned off and the frame inside the page kept the CSS');
      await writeBoost(one, FRAMES + '.test', {'boost.toml': tomlFor(FRAMES, 'paths = ["/frames-*"]\nframes = "all"\n')});
      await waitFor(async () => (await parent.look()).background === BOOST_COLOR && (await inner(parent)) === BOOST_COLOR, 'The CSS did not come back to the page and its frame');
      assert.equal((await parent.look()).marker, marker, 'the page was reloaded');
      await parent.close();
      return {reloaded: false};
    });

    await check('eightyFramesLoseCss', async () => {
      const many = await browser.open(url(MANY, '/many'));
      const count = color => many.evaluate(`[document, ...[...document.querySelectorAll('iframe')].map(f => f.contentDocument)]
        .filter(d => d && d.documentElement && getComputedStyle(d.documentElement).backgroundColor === ${JSON.stringify(color)}).length`);
      await waitFor(async () => await count(BOOST_COLOR) === 81, 'Not every frame was styled');
      await writeBoost(one, MANY + '.test', {'boost.toml': tomlFor(MANY, 'enabled = false\nframes = "all"\n')});
      await waitFor(async () => await count(PAGE_COLOR) === 81, 'The boost was turned off and a frame kept the CSS');
      await writeBoost(one, MANY + '.test', {'boost.toml': tomlFor(MANY, 'frames = "all"\n')});
      await waitFor(async () => await count(BOOST_COLOR) === 81, 'The CSS did not come back to every frame');
      await many.close();
      return {frames: 81};
    });

    await check('offWhileLoading', async () => {
      const waits = [0, 250, 750, 1500];
      for (const [round, wait] of waits.entries()) {
        await writeBoost(one, BOOSTED + '.test', {'boost.toml': tomlFor(BOOSTED)});
        await waitFor(async () => (await boosted.look()).background === BOOST_COLOR, 'The boost is not on again');
        const tab = await browser.open('about:blank');
        await tab.navigate(url(BOOSTED, '/slow-' + round));
        const finish = await waitFor(async () => held.shift(), 'The slow page was not asked for');
        await waitFor(async () => (await tab.look()).background === BOOST_COLOR, 'The page that is coming in was not styled');
        await writeBoost(one, BOOSTED + '.test', {'boost.toml': tomlFor(BOOSTED, 'enabled = false\n')});
        await sleep(wait);
        finish();
        await waitFor(async () => { const look = await tab.look(); return look.ready === 'complete' && look.background === PAGE_COLOR; },
          `The page kept the CSS of a boost that was switched off ${wait} ms before it was all there`, 15000);
        await sleep(1000);
        assert.equal((await tab.look()).background, PAGE_COLOR, 'the CSS came back');
        await tab.close();
      }
      await writeBoost(one, BOOSTED + '.test', {'boost.toml': tomlFor(BOOSTED)});
      await waitFor(async () => (await boosted.look()).background === BOOST_COLOR, 'The boost is not on again');
      return {rounds: waits.length};
    });

    // Leave a boosted tab and a plain one in the session for the next run.
    await boosted?.close();  // none, when the first check failed
    const left = await browser.open(url(BOOSTED, '/restored'));
    await waitFor(async () => (await left.look()).ready !== 'loading', 'The page did not load', 10000);
    await sleep(2000);
  } finally {
    await quit(browser);
  }

  // ---- Run 2: the tab of the last session comes back (check 7) ----
  await check('restoredTabGetsCss', async () => {
    const again = await start(one);
    try {
      const {targetInfos: targets} = await again.cdp.send('Target.getTargets');
      const restored = targets.find(t => t.type === 'page' && t.url.startsWith(url(BOOSTED, '/restored')));
      assert.ok(restored, 'The session did not bring the tab back: ' + JSON.stringify(targets.map(t => t.url)));
      const {sessionId} = await again.cdp.send('Target.attachToTarget', {targetId: restored.targetId, flatten: true});
      const evaluate = async expression => (await again.cdp.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true}, sessionId)).result.value;
      const style = () => evaluate(`(() => { const s = getComputedStyle(document.documentElement); return {background: s.backgroundColor, accent: s.getPropertyValue('--crescent-accent').trim()}; })()`);
      await waitFor(async () => (await style()).background === BOOST_COLOR, 'The restored tab never got the boost\'s CSS');
      await waitFor(async () => (await style()).accent !== '', 'The restored tab never got the theme variables');
      // It stays: nothing that comes after (the registration, the tab's own pass) takes it off again.
      await sleep(3000);
      const final = await style();
      assert.equal(final.background, BOOST_COLOR);
      return {background: final.background};
    } finally {
      await quit(again);
    }
  });
} finally {
  for (const browser of [...started]) await quit(browser).catch(() => {});
  server.close();
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

const missing = NAMES.filter(name => !(name in results) && !(name in failures));
for (const name of missing) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('SUPERBOOST_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('SUPERBOOST_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
