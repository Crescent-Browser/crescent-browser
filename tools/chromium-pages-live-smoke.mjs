// Your own pages (pages/<name>/), in an isolated packaged macOS development browser.
// node tools/chromium-pages-live-smoke.mjs <packaged binary> [report]
//
//   sectionsDrawn          chrome://crescent-page/<name> draws the page from page.toml: an html section (a frame), a script section whose program printed a list, a feed that
//                          waits for the person's OK and a mod section of a mod that is not installed ("off"). A title that looks like markup is text: no element of
//                          it is in the page.
//   htmlRunsNoScript       the html section's words are in its frame and neither its <script> nor its onerror handler ran there or in the page;
//                          opened by itself it is the same sandboxed document (its origin is null).
//   noNetwork              the html section names pictures, styles, scripts and frames on a server of this computer, and the script's list names an address there: after
//                          the page is drawn the server has been asked for nothing.
//   editsShowWithoutReload an edit of page.toml and of the html file shows on the open page, which is the same document as before; a page.toml that stops reading keeps the
//                          last good page and says why.
//   programsOffWaits       with "Run my programs" off the script section says it needs your OK, and the program did not run.
//   emptyPageAddress       chrome://crescent-start/?page=<name> shows the same page.
//   modFillsItsSection     a mod that is on and holds `pages`: pages.list gives its own sections only, setSection fills one (and is refused for another), the open page shows
//                          it, and onShown names the page when it is shown.
// Not reached here: a Private or Guest window (a headless run cannot open one through the DevTools protocol), a pin of a page (a click in the sidebar).
//
// Rules of the run: always --headless=new; HOME, the browser's data folder and the config folder are made new in a temporary folder and removed at the end; the browser
// reaches this computer only; only browsers this run started are ended.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {execFile} from 'node:child_process';
import {createServer} from 'node:http';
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
const report = resolve(process.argv[3] || 'build/chromium-pages-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-pages-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const MOD = 'live.pages';
const NAMES = ['programsOffWaits', 'sectionsDrawn', 'htmlRunsNoScript', 'noNetwork', 'editsShowWithoutReload', 'emptyPageAddress', 'modFillsItsSection'];
const MARKUP = '<img src=x onerror="window.__ran=1">';

// The server every address in the page points at: it must hear nothing.
const asked = [];
const server = createServer((request, response) => {
  asked.push(request.url);
  response.writeHead(200, {'content-type': 'text/plain'}).end('x');
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const there = 'http://127.0.0.1:' + server.address().port;

const sha256 = bytes => createHash('sha256').update(bytes).digest();
const extensionIdOf = modId => [...sha256(sha256(Buffer.concat([Buffer.from('crescent/mod-key/1'), Buffer.from([0]), Buffer.from(modId)]))).subarray(0, 16)]
  .map(b => 'abcdefghijklmnop'[b >> 4] + 'abcdefghijklmnop'[b & 15]).join('');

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

const pageToml = title => `v = 1
title = "${title}"
columns = 2

[[section]]
id = "words"
kind = "html"
file = "words.html"

[[section]]
id = "printed"
kind = "script"
run = "printed"
title = '${MARKUP}'

[[section]]
id = "news"
kind = "feed"
feed = "https://example.com/feed"

[[section]]
id = "sent"
kind = "mod"
mod = "${MOD}"
`;

const html = words => `<!doctype html><meta charset="utf-8">
<style>@import url("${there}/leak.css"); body { background-image: url("${there}/leak-background.png"); }</style>
<p id="words">${words}</p>
<script>window.__ran = 1; document.body.append('SCRIPT RAN');</script>
<img src="${there}/leak.png" onerror="window.__ran = 1">
<script src="${there}/leak.js"></script>
<iframe src="${there}/leak.html"></iframe>
<video src="${there}/leak.mp4" poster="${there}/leak-poster.png" autoplay></video>
`;

async function makeProfile(name, {programs}) {
  const path = resolve(scratch, name);
  const config = resolve(scratch, name + '-config');
  const page = resolve(config, 'pages/morning');
  await mkdir(resolve(path, 'Default'), {recursive: true});
  await mkdir(page, {recursive: true});
  await mkdir(resolve(config, 'scripts'), {recursive: true});
  await writeFile(resolve(config, 'settings.toml'), '[scripts]\ncontrol = true\n');
  await writeFile(resolve(page, 'page.toml'), pageToml('Morning'));
  await writeFile(resolve(page, 'words.html'), html('Static words'));
  const printed = JSON.stringify({v: 1, layout: 'list', items: [{title: MARKUP, subtitle: 'from the script', url: there + '/leak-link'}]});
  await writeFile(resolve(config, 'scripts/printed'), `#!/bin/sh\ntouch "${resolve(scratch, name + '-ran')}"\ncat <<'END'\n${printed}\nEND\n`);
  await chmod(resolve(config, 'scripts/printed'), 0o755);
  if (programs) await writeFile(resolve(path, 'Local State'), JSON.stringify({crescent: {programs: {allowed: true}}}));
  await writeFile(resolve(path, 'Default/Preferences'), JSON.stringify({session: {restore_on_startup: 1}}));
  return {name, path, config, page, ran: resolve(scratch, name + '-ran')};
}

async function crescent(profile, ...args) {
  const result = await exec(cli, [...args, '--json'], {env: {...childEnvironment(), CRESCENT_USER_DATA_DIR: profile.path, CRESCENT_CONFIG_DIR: profile.config}});
  return JSON.parse(result.stdout);
}

// A mod made by the tool itself, holding `pages`, turned on the way the engine keeps it.
async function addMod(profile) {
  const made = await crescent(profile, 'mods', 'new', MOD);
  assert.equal(made.ok, true, 'mods new said ' + JSON.stringify(made).slice(0, 300));
  const source = resolve(profile.config, 'mods', MOD);
  const manifestPath = resolve(source, 'manifest.json');
  const manifest = await readFile(manifestPath, 'utf8');
  const edited = manifest.replace(/"permissions": \[\]\n  \}\n\}\n$/, '"permissions": ["pages"]\n  }\n}\n');
  assert.notEqual(edited, manifest, 'the mod\'s own permissions list was not found in the manifest');
  await writeFile(manifestPath, edited);
  await writeFile(resolve(source, 'probe.html'), '<!doctype html><title>probe</title><p>probe');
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
  browser.close = targetId => send('Target.closeTarget', {targetId});
  // What a page of yours shows now.
  browser.read = id => browser.evaluate(id, `(() => ({
    mark: (window.__mark ??= Math.random()), title: document.getElementById('title')?.textContent, problem: document.getElementById('problem')?.textContent,
    ran: window.__ran === 1, markup: document.querySelectorAll('#sections img, #sections script').length,
    sections: Object.fromEntries([...document.querySelectorAll('#sections > section')].map(s => [s.dataset.id,
      {state: s.dataset.state, text: s.textContent, frame: s.querySelector('iframe')?.src, sandbox: s.querySelector('iframe')?.getAttribute('sandbox')}])),
  }))()`);
  // What the frame of the html section holds.
  browser.frame = async () => {
    const found = await waitFor(async () => (await browser.targets()).find(t => t.url.startsWith('chrome-untrusted://crescent-page-html/morning/words')), 'No target for the frame');
    return browser.evaluate(found.targetId, `({text: document.body.innerText, ran: window.__ran === 1})`);
  };
  return browser;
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

try {
  // ---- Run 1: Run my programs off ----
  {
    const profile = await makeProfile('off', {programs: false});
    const browser = await start(profile);
    try {
      const page = await browser.open('chrome://crescent-page/morning');
      await check('programsOffWaits', async () => {
        const seen = await waitFor(async () => {
          const now = await browser.read(page);
          return now.sections.printed?.state === 'waiting' && now;
        }, 'The script section did not say it waits');
        assert.match(seen.sections.printed.text, /Needs your OK\./);
        await sleep(7000);  // past a tick of the service
        await assert.rejects(stat(profile.ran), 'the program ran while programs are off');
        return {state: 'waiting'};
      });
    } finally {
      await quit(browser);
    }
  }

  // ---- Run 2: programs on, and a mod ----
  {
    const profile = await makeProfile('on', {programs: true});
    await addMod(profile);
    const browser = await start(profile);
    try {
      const page = await browser.open('chrome://crescent-page/morning');
      await check('sectionsDrawn', async () => {
        const seen = await waitFor(async () => {
          const now = await browser.read(page);
          return now.sections.printed?.state === 'ok' && now.sections.words?.state === 'ok' && now;
        }, 'The page was not drawn: ' + JSON.stringify(await browser.read(page)).slice(0, 600));
        assert.equal(seen.title, 'Morning');
        assert.deepEqual(Object.keys(seen.sections), ['words', 'printed', 'news', 'sent']);
        assert.equal(seen.sections.news.state, 'waiting');  // a feed waits for the person's OK (chromium-pages-network-live-smoke.mjs)
        assert.match(seen.sections.news.text, /until you allow it/);
        assert.ok(seen.sections.printed.text.includes(MARKUP) && seen.sections.printed.text.includes('from the script'), 'the markup is not shown as text');
        assert.equal(seen.markup, 0, 'text became an element');
        assert.equal(seen.ran, false);
        assert.equal(seen.sections.words.sandbox, '');
        assert.ok(seen.sections.words.frame.startsWith('chrome-untrusted://crescent-page-html/morning/words?v='));
        return {sections: 4};
      });
      await check('htmlRunsNoScript', async () => {
        const frame = await waitFor(async () => {
          const now = await browser.frame();
          return now.text.includes('Static words') && now;
        }, 'The frame did not show the file');
        await sleep(2000);
        const after = await browser.frame();
        assert.ok(!after.text.includes('SCRIPT RAN') && after.ran === false, 'a script of the section ran: ' + JSON.stringify(after));
        // Opened by itself, with no frame around it that is sandboxed: the response says the same.
        const alone = await browser.open('chrome-untrusted://crescent-page-html/morning/words');
        const itself = await waitFor(async () => {
          const now = await browser.evaluate(alone, `({text: document.body?.innerText ?? '', origin: self.origin, ran: window.__ran === 1})`);
          return now.text.includes('Static words') && now;
        }, 'The section opened by itself did not show the file');
        assert.deepEqual({origin: itself.origin, ran: itself.ran}, {origin: 'null', ran: false}, 'the section opened by itself is not sandboxed');
        await browser.close(alone);
        return {words: frame.text.split('\n')[0]};
      });
      await check('noNetwork', async () => {
        await sleep(5000);
        assert.deepEqual(asked, [], 'the page asked the network: ' + JSON.stringify(asked));
        return {requests: 0};
      });
      await check('editsShowWithoutReload', async () => {
        const before = await browser.read(page);
        await writeFile(resolve(profile.page, 'page.toml'), pageToml('Evening'));
        await waitFor(async () => (await browser.read(page)).title === 'Evening', 'The edit of page.toml did not show', 40000);
        await writeFile(resolve(profile.page, 'words.html'), html('Changed words'));
        await waitFor(async () => (await browser.read(page)).sections.words.frame !== before.sections.words.frame, 'The edit of the html file did not show', 40000);
        await waitFor(async () => (await browser.frame()).text.includes('Changed words'), 'The frame did not load the new file');
        await writeFile(resolve(profile.page, 'page.toml'), 'v = 1\ntitle = "Broken');
        const broken = await waitFor(async () => {
          const now = await browser.read(page);
          return now.problem && now;
        }, 'A page.toml that does not read was not told', 40000);
        assert.equal(broken.title, 'Evening');
        assert.match(broken.problem, /last version that read/);
        assert.equal(Object.keys(broken.sections).length, 4);
        assert.equal(broken.mark, before.mark, 'the page was loaded again');
        await writeFile(resolve(profile.page, 'page.toml'), pageToml('Morning'));
        await waitFor(async () => (await browser.read(page)).title === 'Morning', 'The repaired page did not show', 40000);
        assert.deepEqual(asked, []);
        return {sameDocument: true};
      });
      await check('emptyPageAddress', async () => {
        const start = await browser.open('chrome://crescent-start/?page=morning');
        const seen = await waitFor(async () => {
          const now = await browser.read(start);
          return now.title === 'Morning' && now.sections.printed?.state === 'ok' && now;
        }, 'The page did not show at the empty page\'s address');
        assert.equal(Object.keys(seen.sections).length, 4);
        return {sections: 4};
      });
      await check('modFillsItsSection', async () => {
        const probe = await waitFor(async () => {
          const id = await browser.open('chrome-extension://' + extensionIdOf(MOD) + '/probe.html');
          await sleep(1000);
          return await browser.evaluate(id, `typeof chrome.crescent === 'object' && typeof chrome.crescent.pages === 'object'`) && id;
        }, 'The mod\'s page has no chrome.crescent.pages', 40000);
        const call = expression => browser.evaluate(probe, `(async () => { try { return {ok: await ${expression} ?? null}; } catch (e) { return {error: String(e.message)}; } })()`);
        await browser.evaluate(probe, `(window.__shown = [], chrome.crescent.pages.onShown.addListener(s => window.__shown.push(s.page)), true)`);
        assert.deepEqual((await call('chrome.crescent.pages.list()')).ok, [{name: 'morning', title: 'Morning', sections: [{id: 'sent'}]}]);
        assert.match((await call(`chrome.crescent.pages.setSection('morning', 'printed', {v: 1, layout: 'text', text: 'no'})`)).error ?? '', /^NOT_AVAILABLE: /);
        assert.match((await call(`chrome.crescent.pages.setSection('morning', 'sent', {v: 1, layout: 'frame'})`)).error ?? '', /^BAD_ARGUMENTS: /);
        assert.deepEqual(await call(`chrome.crescent.pages.setSection('morning', 'sent', {v: 1, layout: 'text', text: 'From the mod <b>'})`), {ok: null});
        await waitFor(async () => (await browser.read(page)).sections.sent.text.includes('From the mod <b>'), 'The mod\'s data did not show');
        const shown = await browser.open('chrome://crescent-page/morning');
        await waitFor(async () => (await browser.evaluate(probe, 'window.__shown.slice()')).includes('morning'), 'onShown did not come');
        assert.equal((await browser.read(shown)).markup, 0);
        return {list: 1};
      });
    } finally {
      await quit(browser);
    }
  }
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...started]) await quit(browser).catch(() => {});
  server.close();
  await exec('chmod', ['-R', 'u+rwX', scratch]).catch(() => {});  // the copies of a mod are read-only
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

for (const name of NAMES) if (!(name in results) && !(name in failures)) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('PAGES_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('PAGES_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
