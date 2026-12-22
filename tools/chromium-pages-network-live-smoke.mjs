// What a page of yours fetches, in an isolated packaged macOS development browser.
// node tools/chromium-pages-network-live-smoke.mjs <packaged binary> [report]
//
// The servers are this computer's, under names of .test. The one that stands for a public site is made so with Chromium's own switch --ip-address-space-overrides for its
// port only; the others stay what they are, loopback, so a request that reaches one of them is a failure. There is no switch of Crescent's own.
//
//   nothingBeforeConsent   the page is open and drawn, and no server has been asked for anything.
//   noClickNoConsent       the page's message sent without a person's click behind it records nothing and fetches nothing.
//   feedAndCalendarShow    after the click on Allow: the feed's items and today's event, and the Local State has the page's hosts.
//   nothingPersonalSent    no cookie (though the Profile has one for the host), no referrer and no credentials were sent, and the User-Agent and Accept-Language are the fixed ones.
//   redirectToHttpRefused  a redirect to http is not followed: the http server is never asked, and the section says so.
//   localRefused           a name that resolves to this computer is not fetched, directly or through a redirect: that server gets no connection.
//   takenBack              Stop loading drops what was shown, and nothing is asked afterwards.
// Not reached here: a name that resolves differently the second time (the refusal is at the connection, on every one), a proxy, and a Private window.
//
// Rules of the run: always --headless=new; HOME, the browser's data folder and the config folder are made new in a temporary folder and removed at the end; the browser
// reaches this computer only; only browsers this run started are ended.
import assert from 'node:assert/strict';
import {createHash, X509Certificate} from 'node:crypto';
import {execFile} from 'node:child_process';
import {createServer as createHttpServer} from 'node:http';
import {createServer as createHttpsServer} from 'node:https';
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
const report = resolve(process.argv[3] || 'build/chromium-pages-network-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-pages-network-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const NAMES = ['nothingBeforeConsent', 'noClickNoConsent', 'feedAndCalendarShow', 'nothingPersonalSent', 'redirectToHttpRefused', 'localRefused', 'takenBack'];

// A certificate of this run's own, trusted by its key only.
await exec('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '2', '-subj', '/CN=feeds.test', '-addext', 'subjectAltName=DNS:feeds.test,DNS:private.test',
  '-keyout', resolve(scratch, 'key.pem'), '-out', resolve(scratch, 'cert.pem')]);
const key = await readFile(resolve(scratch, 'key.pem'));
const cert = await readFile(resolve(scratch, 'cert.pem'));
const spki = createHash('sha256').update(new X509Certificate(cert).publicKey.export({type: 'spki', format: 'der'})).digest('base64');

const today = new Date();
const day = `${today.getFullYear()}${String(today.getMonth() + 1).padStart(2, '0')}${String(today.getDate()).padStart(2, '0')}`;
const RSS = '<?xml version="1.0"?><rss version="2.0"><channel><title>t</title><item><title>&lt;img src=x onerror=alert(1)&gt;</title><link>https://feeds.test/1</link></item>' +
  '<item><title>Second item</title><link>javascript:alert(1)</link></item></channel></rss>';
const ICS = `BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\nUID:1\r\nSUMMARY:Today's event\r\nDTSTART;VALUE=DATE:${day}\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n`;

const asked = {open: [], closed: [], plain: []};
let closedConnections = 0;
let ports;
const answer = (request, response) => {
  asked.open.push({url: request.url, headers: request.headers});
  const path = request.url.split('?')[0];
  if (path === '/set-cookie') response.writeHead(200, {'set-cookie': 'session=secret; Secure; SameSite=None; Max-Age=600', 'content-type': 'text/html'}).end('<p>ok');
  else if (path === '/feed') response.writeHead(200, {'content-type': 'application/rss+xml', 'set-cookie': 'from-feed=1; Secure; SameSite=None'}).end(RSS);
  else if (path === '/cal.ics') response.writeHead(200, {'content-type': 'text/calendar'}).end(ICS);
  else if (path === '/to-http') response.writeHead(302, {location: `http://feeds.test:${ports.plain}/feed`}).end();
  else if (path === '/to-private') response.writeHead(302, {location: `https://private.test:${ports.closed}/feed`}).end();
  else response.writeHead(404).end();
};
const listen = server => new Promise(r => server.listen(0, '127.0.0.1', () => r(server.address().port)));
const open = createHttpsServer({key, cert}, answer);
const closed = createHttpsServer({key, cert}, (request, response) => { asked.closed.push(request.url); response.writeHead(200).end(RSS); });
closed.on('connection', () => { closedConnections += 1; });
const plain = createHttpServer((request, response) => { asked.plain.push(request.url); response.writeHead(200).end(RSS); });
ports = {open: await listen(open), closed: await listen(closed), plain: await listen(plain)};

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

const feed = (id, address) => `\n[[section]]\nid = "${id}"\nkind = "feed"\nfeed = "${address}"\n`;
const profile = {path: resolve(scratch, 'profile'), config: resolve(scratch, 'config')};
await mkdir(resolve(profile.path, 'Default'), {recursive: true});
await mkdir(resolve(profile.config, 'pages/morning'), {recursive: true});
await writeFile(resolve(profile.config, 'pages/morning/page.toml'), 'v = 1\ntitle = "Morning"\n' +
  feed('news', `https://feeds.test:${ports.open}/feed`) +
  `\n[[section]]\nid = "days"\nkind = "calendar"\nics = "https://feeds.test:${ports.open}/cal.ics"\n` +
  feed('tohttp', `https://feeds.test:${ports.open}/to-http`) +
  feed('toprivate', `https://feeds.test:${ports.open}/to-private`) +
  feed('private', `https://private.test:${ports.closed}/feed`));
await writeFile(resolve(profile.path, 'Default/Preferences'), JSON.stringify({session: {restore_on_startup: 1}}));

const switches = ['--headless=new', '--no-proxy-server', onlyLocalHosts(['MAP feeds.test 127.0.0.1', 'MAP private.test 127.0.0.1']),
  `--ip-address-space-overrides=127.0.0.1:${ports.open}=public`, '--ignore-certificate-errors-spki-list=' + spki, '--crescent-config-dir=' + profile.config];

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
  browser = {child: launchTestBrowser(binary, profile.path, null, 'Default', switches, ['about:blank'], childEnvironment())};
  const endpoint = await waitFor(async () => {
    const [port, pathPart] = (await readFile(resolve(profile.path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && pathPart && 'ws://127.0.0.1:' + port + pathPart;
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
  const read = id => evaluate(id, `(() => ({
    markup: document.querySelectorAll('#sections img, #sections script').length,
    links: [...document.querySelectorAll('#sections a')].map(a => a.href),
    consent: document.getElementById('consent')?.textContent,
    sections: Object.fromEntries([...document.querySelectorAll('#sections > section')].map(s => [s.dataset.id, {state: s.dataset.state, text: s.textContent}])),
  }))()`);

  // The Profile gets a cookie for the host, the ordinary way.
  const cookie = (await send('Target.createTarget', {url: `https://feeds.test:${ports.open}/set-cookie`})).targetId;
  await waitFor(async () => (await evaluate(cookie, 'document.cookie')).includes('session=secret'), 'The test could not give the Profile a cookie');
  await send('Target.closeTarget', {targetId: cookie});
  asked.open.length = 0;

  const page = (await send('Target.createTarget', {url: 'chrome://crescent-page/morning'})).targetId;
  await send('Target.activateTarget', {targetId: page});

  await check('nothingBeforeConsent', async () => {
    const seen = await waitFor(async () => {
      const now = await read(page);
      return now.sections.news?.state === 'waiting' && now;
    }, 'The page did not wait');
    assert.match(seen.consent, /feeds\.test and private\.test|private\.test and feeds\.test/);
    await sleep(8000);  // past a tick of the service
    assert.deepEqual(asked, {open: [], closed: [], plain: []});
    assert.equal(closedConnections, 0);
    return {requests: 0};
  });

  await check('noClickNoConsent', async () => {
    await sleep(6000);  // past any activation the browser still holds
    await evaluate(page, `(chrome.send('pageAllow', [['feeds.test', 'private.test']]), true)`);
    await sleep(7000);
    assert.equal(asked.open.length, 0, 'fetched without a click');
    assert.equal((await read(page)).sections.news.state, 'waiting');
    return {requests: 0};
  });

  await check('feedAndCalendarShow', async () => {
    await evaluate(page, `(document.querySelector('#consent button').click(), true)`, true);
    const seen = await waitFor(async () => {
      const now = await read(page);
      return now.sections.news?.state === 'ok' && now.sections.days?.state === 'ok' && now;
    }, 'The sections did not show: ' + JSON.stringify(await read(page)).slice(0, 600));
    assert.ok(seen.sections.news.text.includes('<img src=x onerror=alert(1)>') && seen.sections.news.text.includes('Second item'));
    assert.equal(seen.markup, 0, 'text became an element');
    assert.deepEqual(seen.links, ['https://feeds.test/1'], 'only a web address is a link');
    assert.match(seen.sections.days.text, /Today's event/);
    assert.match(seen.consent, /Loads from .*Stop loading/);
    return {sections: 2};
  });

  await check('nothingPersonalSent', async () => {
    assert.ok(asked.open.length >= 4, 'too few requests: ' + asked.open.length);
    for (const {url, headers} of asked.open) {
      for (const name of ['cookie', 'referer', 'authorization', 'origin']) assert.equal(headers[name], undefined, `${url} carried ${name}`);
      assert.equal(headers['user-agent'], 'CrescentPages/1.0', url);
      assert.equal(headers['accept-language'], 'en', url);
    }
    return {requests: asked.open.length};
  });

  await check('redirectToHttpRefused', async () => {
    const seen = await waitFor(async () => {
      const now = await read(page);
      return now.sections.tohttp?.state === 'error' && now;
    }, 'The redirect to http was not refused');
    assert.match(seen.sections.tohttp.text, /not https/);
    assert.deepEqual(asked.plain, []);
    return {plain: 0};
  });

  await check('localRefused', async () => {
    const seen = await waitFor(async () => {
      const now = await read(page);
      return now.sections.toprivate?.state === 'error' && now.sections.private?.state === 'error' && now;
    }, 'A local address was not refused: ' + JSON.stringify(await read(page)).slice(0, 800));
    for (const id of ['toprivate', 'private']) assert.match(seen.sections[id].text, /this computer or a local network/, id);
    assert.deepEqual(asked.closed, [], 'the local server was asked');
    return {connections: closedConnections};
  });

  await check('takenBack', async () => {
    await evaluate(page, `(document.querySelector('#consent button').click(), true)`, true);
    const seen = await waitFor(async () => {
      const now = await read(page);
      return now.sections.news?.state === 'waiting' && now.sections.days?.state === 'waiting' && now;
    }, 'The page did not wait again');
    assert.ok(!seen.sections.news.text.includes('Second item'), 'what was loaded is still shown');
    const before = asked.open.length;
    await sleep(8000);
    assert.equal(asked.open.length, before);
    return {requests: 0};
  });
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  try { browser?.cdp?.close(); } catch {}
  await browser?.child.stop().catch(() => {});
  for (const server of [open, closed, plain]) { server.closeAllConnections(); server.close(); }
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

for (const name of NAMES) if (!(name in results) && !(name in failures)) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('PAGES_NETWORK_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('PAGES_NETWORK_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
