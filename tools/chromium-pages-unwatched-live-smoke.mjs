// `unwatched` and chrome.crescent.history over a real history, in an isolated packaged macOS development browser.
// node tools/chromium-pages-unwatched-live-smoke.mjs <packaged binary> [report]
//
// One site of this computer, videos.test, made a public one for the page's fetch with Chromium's own --ip-address-space-overrides. The history is real: two of its pages
// are visited in tabs, one more in an off-the-record context. It is deleted with chrome.history from a helper extension that only this run loads.
//
//   notReadBeforeOk        with the feed loaded, the section waits for the history's own OK, and the message without a person's click records nothing.
//   unwatchedAfterOk       after the click: the two newest entries not visited, the off-the-record visit counting for nothing.
//   keptForTheseHosts      the Profile's preferences hold the page with exactly the site, and nothing of the history is in them.
//   deletionIsFollowed     after the history is deleted, what was visited is shown again.
//   takenBack              Stop reading history: the section waits again.
//   modReadsItsSite        a mod allowed both permissions reads visited() and search() of its site.
//   modRefusedElsewhere    the same mod is refused another site, and one address elsewhere refuses a whole call.
//   modAsksOnce            a mod not yet allowed is refused and told Crescent is asking; the next call is not told so again.
// Not reached here: a press on the dialog's Allow (it takes a person's pointer), a second Profile, a Private window (only an off-the-record context), a deletion by age.
//
// Rules of the run: always --headless=new; HOME, the browser's data folder and the config folder are made new in a temporary folder and removed at the end; the browser
// reaches this computer only; only browsers this run started are ended.
import assert from 'node:assert/strict';
import {createHash, X509Certificate} from 'node:crypto';
import {execFile} from 'node:child_process';
import {createServer} from 'node:https';
import {access, mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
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
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(process.argv[3] || 'build/chromium-pages-unwatched-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-pages-unwatched-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const NAMES = ['notReadBeforeOk', 'unwatchedAfterOk', 'keptForTheseHosts', 'modReadsItsSite', 'modRefusedElsewhere', 'deletionIsFollowed', 'takenBack', 'modAsksOnce'];
const MODS = {allowed: 'live.history', asking: 'live.asking'};

const sha256 = bytes => createHash('sha256').update(bytes).digest();
const extensionIdOf = modId => {
  const key = sha256(Buffer.concat([Buffer.from('crescent/mod-key/1'), Buffer.from([0]), Buffer.from(modId)]));
  return [...sha256(key).subarray(0, 16)].map(b => 'abcdefghijklmnop'[b >> 4] + 'abcdefghijklmnop'[b & 15]).join('');
};

await exec('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '2', '-subj', '/CN=videos.test', '-addext', 'subjectAltName=DNS:videos.test',
  '-keyout', resolve(scratch, 'key.pem'), '-out', resolve(scratch, 'cert.pem')]);
const key = await readFile(resolve(scratch, 'key.pem'));
const cert = await readFile(resolve(scratch, 'cert.pem'));
const spki = createHash('sha256').update(new X509Certificate(cert).publicKey.export({type: 'spki', format: 'der'})).digest('base64');

let port;
const server = createServer({key, cert}, (request, response) => {
  if (request.url === '/feed') {
    const items = ['one', 'two', 'three', 'four'].map((name, i) => `<item><title>${name}</title><link>https://videos.test:${port}/v/${i + 1}</link></item>`).join('');
    response.writeHead(200, {'content-type': 'application/rss+xml'}).end(`<?xml version="1.0"?><rss version="2.0"><channel><title>t</title>${items}</channel></rss>`);
  } else {
    response.writeHead(200, {'content-type': 'text/html'}).end(`<!doctype html><title>Video ${request.url}</title>`);
  }
});
port = await new Promise(r => server.listen(0, '127.0.0.1', () => r(server.address().port)));
const site = `https://videos.test:${port}`;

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

const profile = {path: resolve(scratch, 'profile'), config: resolve(scratch, 'config')};
await mkdir(resolve(profile.path, 'Default'), {recursive: true});
await mkdir(resolve(profile.config, 'pages/videos'), {recursive: true});
await writeFile(resolve(profile.config, 'pages/videos/page.toml'),
  `v = 1\ntitle = "Videos"\n\n[[section]]\nid = "new"\nkind = "unwatched"\nfeed = "${site}/feed"\nshow = 2\n`);
const childEnvironment = () => {
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  return env;
};
const crescent = async (...args) => JSON.parse((await exec(cli, [...args, '--json'],
  {env: {...childEnvironment(), CRESCENT_USER_DATA_DIR: profile.path, CRESCENT_CONFIG_DIR: profile.config}})).stdout);

// Two mods that ask about the site's history, turned on the way the engine keeps it (a person's click in Crescent's window makes this record): one already allowed.
const records = {};
for (const [kind, id] of Object.entries(MODS)) {
  assert.equal((await crescent('mods', 'new', id)).ok, true);
  const folder = resolve(profile.config, 'mods', id);
  const manifest = JSON.parse(await readFile(resolve(folder, 'manifest.json'), 'utf8'));
  manifest.crescent.optional_permissions = ['history.visited', 'history.search'];
  manifest.crescent.history_hosts = ['videos.test'];
  await writeFile(resolve(folder, 'manifest.json'), JSON.stringify(manifest, null, 2));
  const validated = await crescent('mods', 'validate', folder);
  assert.equal(validated.ok, true, 'mods validate said ' + JSON.stringify(validated).slice(0, 400));
  records[id] = {on: true, approved: validated.hash, ...(kind === 'allowed' ? {granted: ['history.visited', 'history.search'], granted_for: validated.hash} : {})};
}
await writeFile(resolve(profile.path, 'Default/Preferences'), JSON.stringify({session: {restore_on_startup: 1}, crescent: {mods: records}}));

// The helper that deletes history.
const helper = resolve(scratch, 'helper');
await mkdir(helper);
await writeFile(resolve(helper, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'history helper', version: '1', permissions: ['history'], background: {service_worker: 'sw.js'}}));
await writeFile(resolve(helper, 'sw.js'), '');

const switches = ['--headless=new', '--no-proxy-server', onlyLocalHosts(['MAP videos.test 127.0.0.1']), `--ip-address-space-overrides=127.0.0.1:${port}=public`,
  '--ignore-certificate-errors-spki-list=' + spki, '--crescent-config-dir=' + profile.config];

const results = {};
const failures = {};
async function check(name, body) {
  try {
    results[name] = await body();
  } catch (error) {
    failures[name] = error.message;
  }
}

let browser;
try {
  browser = {child: launchTestBrowser(binary, profile.path, helper, 'Default', switches, ['about:blank'], childEnvironment())};
  const endpoint = await waitFor(async () => {
    const [debugPort, pathPart] = (await readFile(resolve(profile.path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(debugPort) && pathPart && 'ws://127.0.0.1:' + debugPort + pathPart;
  }, 'No loopback debugger');
  browser.cdp = await connectCDP(endpoint);
  const {send} = browser.cdp;
  const sessions = new Map();
  const evaluate = async (targetId, expression, userGesture = false) => {
    if (!sessions.has(targetId)) sessions.set(targetId, (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId);
    const value = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture}, sessions.get(targetId));
    if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 400));
    return value.result.value;
  };
  const visit = async (path, context) => {
    const {targetId} = await send('Target.createTarget', {url: site + path, ...(context ? {browserContextId: context} : {})});
    await waitFor(async () => (await evaluate(targetId, 'document.title')) === 'Video ' + path, 'The page did not load: ' + path);
    await sleep(500);  // the history hears of the title after the load
    await send('Target.closeTarget', {targetId});
  };
  await visit('/v/1');
  await visit('/v/3');
  const {browserContextId} = await send('Target.createBrowserContext', {});
  await visit('/v/2', browserContextId);

  const page = (await send('Target.createTarget', {url: 'chrome://crescent-page/videos'})).targetId;
  await send('Target.activateTarget', {targetId: page});
  const read = () => evaluate(page, `(() => {
    const section = document.querySelector('#sections > section[data-id="new"]');
    return {state: section?.dataset.state, text: section?.textContent || '', links: [...document.querySelectorAll('#sections a')].map(a => new URL(a.href).pathname),
      history: document.getElementById('history')?.textContent || ''};
  })()`);
  const shows = (links, what) => waitFor(async () => {
    const now = await read();
    return now.state === 'ok' && JSON.stringify(now.links) === JSON.stringify(links) && now;
  }, what + ': ' + links.join(' '));

  await check('notReadBeforeOk', async () => {
    await waitFor(async () => (await read()).state === 'waiting', 'The page did not wait');
    await evaluate(page, `(document.querySelector('#consent button').click(), true)`, true);
    await waitFor(async () => (await read()).text.includes('Your history is not read'), 'The section does not wait for the history OK');
    assert.match((await read()).history, /videos\.test/);
    await sleep(6000);  // past any activation the browser still holds
    await evaluate(page, `(chrome.send('pageHistoryAllow', [['videos.test']]), true)`);
    await sleep(2000);
    assert.match((await read()).text, /Your history is not read/);
    return {state: 'waiting'};
  });
  await check('unwatchedAfterOk', async () => {
    await evaluate(page, `(document.querySelector('#history button').click(), true)`, true);
    await shows(['/v/2', '/v/4'], 'Not the unvisited entries');
    return {shown: 2};
  });
  await check('keptForTheseHosts', async () => {
    const prefs = await waitFor(async () => {
      const now = JSON.parse(await readFile(resolve(profile.path, 'Default/Preferences'), 'utf8'));
      return now.crescent?.pages?.history_hosts && now;
    }, 'The agreement was not written', 20000);
    assert.deepEqual(prefs.crescent.pages.history_hosts, {videos: ['videos.test']});
    assert.ok(!JSON.stringify(prefs.crescent).includes('/v/'), 'an address of the history is in the preferences');
    return {hosts: 1};
  });

  const extensionPage = async (id, path) => {
    const {targetId} = await send('Target.createTarget', {url: `chrome-extension://${id}/${path}`});
    await waitFor(async () => evaluate(targetId, `location.protocol === 'chrome-extension:' && document.readyState === 'complete'`), 'The extension page did not open: ' + id);
    return targetId;
  };
  const call = (target, expression) => evaluate(target, `${expression}.then(value => ({value}), error => ({error: error.message}))`);

  await check('modReadsItsSite', async () => {
    const mod = await extensionPage(extensionIdOf(MODS.allowed), 'panel.html');
    const visited = await waitFor(async () => {
      const now = await call(mod, `chrome.crescent.history.visited({urls: ['${site}/v/1', '${site}/v/2', '${site}/v/3']})`);
      return now.value && now;
    }, 'visited() did not answer');
    assert.deepEqual(visited.value, [true, false, true]);
    const found = await call(mod, `chrome.crescent.history.search({host: 'videos.test'})`);
    assert.deepEqual(found.value.map(v => new URL(v.url).pathname).filter(p => p.startsWith('/v/')).sort(), ['/v/1', '/v/3']);
    return {visited: visited.value};
  });
  await check('modRefusedElsewhere', async () => {
    const mod = await extensionPage(extensionIdOf(MODS.allowed), 'panel.html');
    assert.match((await call(mod, `chrome.crescent.history.search({host: 'other.test'})`)).error, /^PERMISSION\(history\.search\): /);
    assert.match((await call(mod, `chrome.crescent.history.visited({urls: ['${site}/v/1', 'https://other.test/']})`)).error, /^PERMISSION\(history\.visited\): /);
    return {refused: 2};
  });
  await check('deletionIsFollowed', async () => {
    const worker = await waitFor(async () => (await send('Target.getTargets')).targetInfos.find(t => t.type === 'service_worker' && t.url.endsWith('/sw.js')), 'No helper worker');
    await send('Target.activateTarget', {targetId: page});
    await evaluate(worker.targetId, `chrome.history.deleteAll().then(() => true)`);
    await shows(['/v/1', '/v/2'], 'The deletion was not followed');
    return {shown: 2};
  });
  await check('takenBack', async () => {
    await evaluate(page, `(document.querySelector('#history button').click(), true)`, true);
    await waitFor(async () => (await read()).text.includes('Your history is not read'), 'The section does not wait again');
    return {state: 'waiting'};
  });
  // Last: it leaves the dialog up.
  await check('modAsksOnce', async () => {
    const mod = await extensionPage(extensionIdOf(MODS.asking), 'panel.html');
    const first = await waitFor(async () => {
      const now = await call(mod, `chrome.crescent.history.search({host: 'videos.test'})`);
      return now.error?.startsWith('PERMISSION') && now;
    }, 'The mod was not refused');
    assert.match(first.error, /Crescent is asking/);
    const second = await call(mod, `chrome.crescent.history.search({host: 'videos.test'})`);
    assert.match(second.error, /^PERMISSION\(history\.search\): /);
    assert.doesNotMatch(second.error, /Crescent is asking/);
    return {asked: 1};
  });

} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  try { browser?.cdp?.close(); } catch {}
  await browser?.child.stop().catch(() => {});
  server.closeAllConnections();
  server.close();
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

for (const name of NAMES) if (!(name in results) && !(name in failures)) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('PAGES_UNWATCHED_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('PAGES_UNWATCHED_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
