// SuperBoost scripts in an isolated packaged macOS development browser: what Chromium's own user script loader, a world of each boost, the worker of the built-in
// extension and crescentBoosts.call do with the script.js of the boosts in the config folder's superboosts/.
// node tools/chromium-superboost-script-live-smoke.mjs <packaged binary> [report]
//
// The click that turns a script on is in Crescent's own window and cannot be made headless. This run writes the Profile's record of the switch
// (`crescent.superboost.scripts` in Preferences) as the click would, while the browser is not running. It therefore proves what a recorded approval does, and not the
// switch itself. The record's key is computed here as config::BoostScriptsKey does (superboost_script_test holds that form).
//
//   noRecordNoScript       a boost with a script.js and no record: its CSS is on the page and its script is not.
//   runsOnItsSite          with a record, the script runs on its site, at the start of the document for run_at = "start", and on no page of another site.
//   strictCspStillRuns     a page whose policy is default-src 'none' gets it.
//   worldsAreSeparate      two boosts on one page do not see each other's globals, and the page sees neither them, nor `crescent`, nor a way to send to the extension.
//   mainWorldOnlyAsked     only a boost with world = "main" shares the page's globals, and it gets no `crescent`.
//   topFrameOnly           a boost with no frames = "all" runs in no frame: of its own site, or of its site inside another site's page.
//   ownPermissionsOnly     theme.get and storage work from a boost's world; tabs.list works for the boost that has tabs.read and not for the other, also when the
//                          other names the first in what it sends; one boost does not read what another stored.
//   privateGetsNothing     a page of an off-the-record context gets no script and no CSS.
//   editStopsTheScript     an edit of script.js: the next load has neither the old nor the new script, the CSS stays, the other boost's script runs.
//   oldBytesStayOff        with the approved bytes put back after that edit, the next start does not run them: the record is gone from the Profile.
//   newRecordRunsNewBytes  with a record for the new bytes, the new script runs.
//   noRecordStops          with the record removed (what turning Scripts off does), the next start runs it no more; the other boost's script runs.
//   safeModeStops          with --crescent-safe-mode no script runs.
// Not reachable here: the switch and Reload in the popover and in Settings, turning Scripts off while the browser runs, approval of code from elsewhere, commands and
// keys (they need a window), and per-tab scripts of a boost with `paths`.
//
// Rules of the run: the browser is always --headless=new. HOME, the browser's data folder and the config folder are made new in a temporary folder and removed at the
// end. The browser reaches this computer only. Only browsers this run started are ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {createHash} from 'node:crypto';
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
const frameworks = resolve(contents, 'Frameworks');
const framework = (await readdir(frameworks)).find(name => name.endsWith('.framework') && name.includes('Framework'));
assert.ok(framework, 'No Chromium framework in ' + frameworks);
await access(resolve(frameworks, framework, 'Resources/crescent_superboost/service_worker.js'));
const report = resolve(process.argv[3] || 'build/chromium-superboost-script-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-superboost-script-live-'));
const home = resolve(scratch, 'home');
const profile = {path: resolve(scratch, 'profile'), config: resolve(scratch, 'config')};
await mkdir(home);
await mkdir(resolve(profile.path, 'Default'), {recursive: true});

const NAMES = ['noRecordNoScript', 'runsOnItsSite', 'strictCspStillRuns', 'worldsAreSeparate', 'mainWorldOnlyAsked', 'topFrameOnly', 'ownPermissionsOnly',
  'privateGetsNothing', 'editStopsTheScript', 'oldBytesStayOff', 'newRecordRunsNewBytes', 'noRecordStops', 'safeModeStops'];

// ---- The pages ----
const server = createServer((request, response) => {
  const csp = request.url.startsWith('/csp');
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store', ...(csp ? {'content-security-policy': "default-src 'none'"} : {})});
  const inner = /^\/outer\/(\w+)$/.exec(request.url);
  const frame = inner ? `<iframe id="inner" src="http://${inner[1]}.test:${port}/inner"></iframe>` : '';
  response.end(`<!doctype html><html><head><meta charset="utf-8"><title>page</title></head><body><p>page</p>${frame}</body></html>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const port = server.address().port;
const url = (host, path = '/') => `http://${host}.test:${port}${path}`;
const CSS_COLOR = 'rgb(1, 2, 3)';

// ---- The boosts ----
// A script says what it saw in attributes of <html>, which the page's own world can read.
const head = `const mark = (name, value) => document.documentElement.setAttribute('data-' + name, String(value));\n`;
const attempt = (name, expression) => `(async () => { try { mark('${name}', 'ok:' + JSON.stringify(await (${expression}))); } catch (error) { mark('${name}', 'error:' + error.message); } })();\n`;
const oneScript = version => head + `globalThis.fromOne = 1;\nmark('one', '${version}');\nmark('one-early', document.body === null);\n` +
  attempt('one-theme', 'crescent.theme.get().then(() => true)') + attempt('one-tabs', 'crescent.tabs.list().then(() => true)') +
  attempt('one-store', "crescent.storage.set('k', 'of one').then(() => crescent.storage.get('k'))") +
  `setTimeout(() => mark('one-sees-two', typeof globalThis.fromTwo), 1500);\n`;
const twoScript = head + `globalThis.fromTwo = 1;\nmark('two', 'ran');\nsetTimeout(() => mark('two-sees-one', typeof globalThis.fromOne), 1500);\n` +
  attempt('two-tabs', 'crescent.tabs.list().then(() => true)') +
  attempt('two-forged', "chrome.runtime.sendMessage({method: 'tabs.list', args: [], boost: 'one.test', userScriptWorldId: 'one.test'}).then(reply => reply.ok)") +
  `setTimeout(() => {\n` + attempt('two-store', "crescent.storage.get('k').then(value => value ?? null)") + `}, 1500);\n`;
const mainScript = head + `globalThis.fromMain = 1;\nmark('main', 'ran');\nmark('main-crescent', typeof globalThis.crescent);\n`;

const BOOSTS = {
  'one.test': {host: 'scripted', extra: 'run_at = "start"\npermissions = ["tabs.read"]\n', permissions: ['tabs.read'], world: 'isolated', script: oneScript('first'), css: `html { background-color: ${CSS_COLOR} !important; }\n`},
  'two.test': {host: 'scripted', extra: '', permissions: [], world: 'isolated', script: twoScript},
  'main.test': {host: 'mainworld', extra: 'world = "main"\n', permissions: [], world: 'main', script: mainScript},
};
const boostFile = (id, file) => resolve(profile.config, 'superboosts', id, file);
for (const [id, boost] of Object.entries(BOOSTS)) {
  await mkdir(dirname(boostFile(id, 'boost.toml')), {recursive: true});
  await writeFile(boostFile(id, 'boost.toml'), `v = 1\nsites = ["${boost.host}.test"]\nhttp = true\n${boost.extra}`);
  await writeFile(boostFile(id, 'script.js'), boost.script);
  if (boost.css) await writeFile(boostFile(id, 'style.css'), boost.css);
}

// ---- The record of the switch, as a click would leave it ----
const sha256 = text => createHash('sha256').update(text).digest('hex');
const sorted = items => [...new Set(items)].sort().map(item => item + '\n').join('');
const recordFor = boost => ({
  key: ['1', sha256(sorted([`https://${boost.host}.test`, `http://${boost.host}.test`])), sha256(''), sha256(''), sha256('top'), sha256(boost.world), sha256(sorted(boost.permissions))].join(':'),
  hash: sha256(boost.script),
});
async function writeRecords(ids) {
  const path = resolve(profile.path, 'Default', 'Preferences');
  const prefs = JSON.parse(await readFile(path, 'utf8').catch(() => '{}'));
  prefs.crescent ??= {};
  prefs.crescent.superboost ??= {};
  prefs.crescent.superboost.scripts = Object.fromEntries(ids.map(id => [id, recordFor(BOOSTS[id])]));
  await writeFile(path, JSON.stringify(prefs));
}

// ---- The browser ----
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

const environment = {...process.env, HOME: home};
for (const name of Object.keys(environment)) if (name.startsWith('CRESCENT_')) delete environment[name];

const started = new Set();
async function quit(browser) {
  if (!started.delete(browser)) return;
  // Asked to close first, so that Preferences are written before the next record is put in them.
  try { await browser.cdp.send('Browser.close'); } catch {}
  await sleep(2000);
  try { await browser.cdp.close(); } catch {}
  await browser.child.stop();
}

async function start(extra = []) {
  await rm(resolve(profile.path, 'DevToolsActivePort'), {force: true});
  const child = launchTestBrowser(binary, profile.path, null, 'Default',
    ['--headless=new', onlyLocalHosts(['MAP *.test 127.0.0.1']), '--crescent-config-dir=' + profile.config, ...extra], ['about:blank'], environment);
  const browser = {child, cdp: null};
  started.add(browser);
  const endpoint = await waitFor(async () => {
    const [debugPort, pathPart] = (await readFile(resolve(profile.path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(debugPort) && pathPart && 'ws://127.0.0.1:' + debugPort + pathPart;
  }, 'No loopback debugger');
  browser.cdp = await connectCDP(endpoint);
  const {send} = browser.cdp;
  browser.open = async (address, browserContextId) => {
    const {targetId} = await send('Target.createTarget', {url: address, ...(browserContextId ? {browserContextId} : {})});
    const {sessionId} = await send('Target.attachToTarget', {targetId, flatten: true});
    const tab = {};
    tab.evaluate = async expression => {
      const value = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true}, sessionId);
      if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 300));
      return value.result.value;
    };
    // What the scripts left, and what the page itself has.
    tab.look = () => tab.evaluate(`({ready: document.readyState, background: getComputedStyle(document.documentElement).backgroundColor,
      marks: Object.fromEntries([...document.documentElement.attributes].filter(a => a.name.startsWith('data-')).map(a => [a.name.slice(5), a.value])),
      page: {crescent: typeof window.crescent, command: typeof window.__crescentCommand, fromOne: typeof window.fromOne, fromTwo: typeof window.fromTwo,
        fromMain: typeof window.fromMain, send: typeof window.chrome?.runtime?.sendMessage}})`);
    tab.close = () => send('Target.closeTarget', {targetId}).catch(() => {});
    return tab;
  };
  return browser;
}

// A page after its load and a while more, so that what was to run has run.
async function settled(browser, address, context) {
  const tab = await browser.open(address, context);
  await waitFor(async () => (await tab.look()).ready === 'complete', 'The page did not load: ' + address);
  await sleep(3000);
  const look = await tab.look();
  await tab.close();
  return look;
}
// The first loads may come before the registration is in. Opens until `accept` holds.
const registered = (browser, address, accept, description) => waitFor(async () => {
  const look = await settled(browser, address);
  return accept(look) && look;
}, description, 90000);

const results = {};
const failures = {};
async function check(name, body) {
  try {
    results[name] = (await body()) ?? {};
  } catch (error) {
    failures[name] = error.message;
  }
}

try {
  let browser = await start();
  await check('noRecordNoScript', async () => {
    // The CSS shows that the boost is registered.
    await registered(browser, url('scripted'), look => look.background === CSS_COLOR, 'The boost\'s CSS never came');
    const look = await settled(browser, url('scripted'));
    assert.deepEqual(look.marks, {}, 'a script ran with no record: ' + JSON.stringify(look.marks));
  });
  await quit(browser);

  await writeRecords(['one.test', 'two.test', 'main.test']);
  browser = await start();
  await check('runsOnItsSite', async () => {
    const look = await registered(browser, url('scripted'), l => l.marks.one && l.marks.two, 'The scripts never ran on their site');
    assert.equal(look.marks['one-early'], 'true', 'run_at = "start" ran after the body was there');
    const other = await settled(browser, url('plain'));
    assert.deepEqual(other.marks, {}, 'a script ran on another site: ' + JSON.stringify(other.marks));
  });
  await check('strictCspStillRuns', async () => {
    const look = await settled(browser, url('scripted', '/csp'));
    assert.equal(look.marks.one, 'first');
    assert.equal(look.marks.two, 'ran');
  });
  await check('worldsAreSeparate', async () => {
    const look = await settled(browser, url('scripted'));
    assert.equal(look.marks['one-sees-two'], 'undefined');
    assert.equal(look.marks['two-sees-one'], 'undefined');
    assert.deepEqual(look.page, {crescent: 'undefined', command: 'undefined', fromOne: 'undefined', fromTwo: 'undefined', fromMain: 'undefined', send: 'undefined'});
  });
  await check('mainWorldOnlyAsked', async () => {
    const look = await registered(browser, url('mainworld'), l => l.marks.main, 'The script in the page\'s world never ran');
    assert.equal(look.page.fromMain, 'number');
    assert.equal(look.page.crescent, 'undefined');
    assert.equal(look.marks['main-crescent'], 'undefined');
  });
  await check('topFrameOnly', async () => {
    for (const host of ['scripted', 'plain']) {
      const tab = await browser.open(url(host, '/outer/scripted'));
      await waitFor(async () => (await tab.look()).ready === 'complete', 'The page did not load');
      await sleep(3000);
      // Another site's frame is another process: its document is asked through its own target.
      const {targetInfos} = await browser.cdp.send('Target.getTargets');
      const frameTarget = targetInfos.find(t => t.type === 'iframe' && t.url === url('scripted', '/inner'));
      let marks;
      if (frameTarget) {
        const {sessionId} = await browser.cdp.send('Target.attachToTarget', {targetId: frameTarget.targetId, flatten: true});
        marks = (await browser.cdp.send('Runtime.evaluate', {expression: `[...document.documentElement.attributes].map(a => a.name)`, returnByValue: true}, sessionId)).result.value;
      } else {
        marks = await tab.evaluate(`[...document.getElementById('inner').contentDocument.documentElement.attributes].map(a => a.name)`);
      }
      assert.deepEqual(marks.filter(name => name.startsWith('data-')), [], `a script ran in a frame inside a page of ${host}.test`);
      await tab.close();
    }
  });
  await check('ownPermissionsOnly', async () => {
    const look = await registered(browser, url('scripted'), l => l.marks['one-store'] && l.marks['two-store'] && l.marks['one-tabs'] && l.marks['two-forged'], 'The calls never came back');
    assert.equal(look.marks['one-theme'], 'ok:true');
    assert.equal(look.marks['one-tabs'], 'ok:true');
    assert.equal(look.marks['one-store'], 'ok:"of one"');
    assert.match(look.marks['two-tabs'], /^error:/);
    assert.equal(look.marks['two-forged'], 'ok:false');
    assert.equal(look.marks['two-store'], 'ok:null', 'a boost read what another stored');
    return {refused: look.marks['two-tabs']};
  });
  await check('privateGetsNothing', async () => {
    const {browserContextId} = await browser.cdp.send('Target.createBrowserContext');
    const look = await settled(browser, url('scripted'), browserContextId);
    assert.deepEqual(look.marks, {}, 'a script ran off the record: ' + JSON.stringify(look.marks));
    assert.notEqual(look.background, CSS_COLOR);
    await browser.cdp.send('Target.disposeBrowserContext', {browserContextId});
  });
  await check('editStopsTheScript', async () => {
    BOOSTS['one.test'].script = oneScript('second');
    await writeFile(boostFile('one.test', 'script.js'), BOOSTS['one.test'].script);
    const look = await registered(browser, url('scripted'), l => !l.marks.one, 'The script still ran after an edit');
    assert.equal(look.marks.two, 'ran', 'the other boost\'s script stopped too');
    assert.equal(look.background, CSS_COLOR, 'the CSS went off with the script');
    assert.equal((await settled(browser, url('scripted'))).marks.one, undefined, 'it came back');
    // Changed back: the record was taken away, so the old bytes do not run either.
    await writeFile(boostFile('one.test', 'script.js'), oneScript('first'));
    for (let i = 0; i < 3; ++i) assert.equal((await settled(browser, url('scripted'))).marks.one, undefined, 'the old bytes came back on their own');
    await writeFile(boostFile('one.test', 'script.js'), BOOSTS['one.test'].script);
  });
  await quit(browser);

  // The next start reads the record from the Profile: an edit took it away for good, so the bytes that were once approved do not run.
  await check('oldBytesStayOff', async () => {
    await writeFile(boostFile('one.test', 'script.js'), oneScript('first'));
    browser = await start();
    await registered(browser, url('scripted'), l => l.marks.two, 'The other boost\'s script never ran');
    for (let i = 0; i < 2; ++i) assert.equal((await settled(browser, url('scripted'))).marks.one, undefined, 'the old bytes ran after a restart');
    await quit(browser);
    await writeFile(boostFile('one.test', 'script.js'), BOOSTS['one.test'].script);
  });
  await check('newRecordRunsNewBytes', async () => {
    await writeRecords(['one.test', 'two.test']);
    browser = await start();
    await registered(browser, url('scripted'), l => l.marks.one === 'second', 'The approved new script never ran');
    await quit(browser);
  });
  await check('noRecordStops', async () => {
    await writeRecords(['two.test']);
    browser = await start();
    const look = await registered(browser, url('scripted'), l => l.marks.two, 'The other boost\'s script never ran');
    assert.equal(look.marks.one, undefined, 'a script with no record ran');
    await quit(browser);
  });
  await check('safeModeStops', async () => {
    await writeRecords(['one.test', 'two.test', 'main.test']);
    browser = await start(['--crescent-safe-mode']);
    for (let i = 0; i < 5; ++i) {
      for (const host of ['scripted', 'mainworld']) {
        const look = await settled(browser, url(host));
        assert.deepEqual(look.marks, {}, 'a script ran in safe mode');
      }
    }
    await quit(browser);
  });
} finally {
  for (const browser of [...started]) await quit(browser).catch(() => {});
  server.close();
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

for (const name of NAMES) if (!(name in results) && !(name in failures)) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('SUPERBOOST_SCRIPT_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('SUPERBOOST_SCRIPT_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
