// downloads.toml in an isolated packaged macOS development browser, with a local server: node tools/chromium-download-rules-live-smoke.mjs <packaged binary>
//
// ruleFolderAndName     a download from a rule's site lands in the rule's folder under the rule's name, and another file in the download folder as always.
// dangerousStillWarns   a file of a dangerous type goes to the rule's folder and stays held there: no file appears under its final name.
// folderThatBecameALink a rule's folder that is a link out of the home folder is not used: the file lands in the download folder, nothing is written through it.
// extensionOverwrite    an extension that names another file and asks to overwrite it, for a download a rule named, does not get to write over that file, and the
//                       file it named is not one the rule cleans up.
// privateWindow         a private window's download ignores the rules and is in no record.
// cleanAfter            with a day made 4 seconds long (--crescent-test-download-day, which an official build does not have) and a folder standing for the Trash
//                       (--crescent-test-download-trash), an untouched file of a rule with clean_after_days = 1 is moved there, and one that was edited stays.
// opening               in a second browser, over HTTPS, with a Safe Browsing proxy of this run and a file that stands for the opener (--crescent-test-download-opener,
//                       which an official build does not have): a line for each file that would be opened, and no app is started. The clicks are a debugger's, so the
//                       five minutes without one are two seconds here (--crescent-test-download-quiet, also not in an official build). Not opened, each with its reason in
//                       the browser's log: a download from before Safe Browsing's lists are there, one a page starts by itself, one from an address that shares only the
//                       start of its hash with a listed one, one with a step over HTTP, a page named .txt, a text with a control character past its first 64 KiB, a PDF
//                       for a named app with Run my programs off, one while a debugger is on a page, one right after it let go, one whose connection broke and that went
//                       on, one an extension starts, and one the site's service worker made up.
//                       Then, with every place free: a click in a private window and one in a throwaway context ask for a file; no rule looks at it, and nothing is
//                       opened or said (Chromium asks where to save it, which nobody answers here), while the same click in an ordinary window opens it. Then a picture and another text are opened,
//                       and a fourth file is not.
// Not reached here: a network volume, a debugger or a script session that let go minutes before, the macOS Trash itself, the Library's mark, "Ask where to save", and macOS
// opening a file in an app.
//
// HOME, the browser's data folder and the config folder are made new for the run and removed at the end. The browser reaches this computer only.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {createHash, X509Certificate} from 'node:crypto';
import {access, mkdir, mkdtemp, readdir, readFile, realpath, rm, symlink, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {createServer as createHttpsServer} from 'node:https';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, onlyLocalHosts, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
import {createProxy} from '../packages/safe-browsing/src/proxy.mjs';
import {LedgerCore} from '../packages/safe-browsing/src/ledger.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(dirname(binary), '..', 'Info.plist')])).stdout.trim(),
  'com.crescentbrowser.macos.dev');

// Not under a name that starts with a dot: the folder rules refuse those.
const scratch = await realpath(await mkdtemp(resolve(tmpdir(), 'crescent-download-rules-')));
const home = resolve(scratch, 'home');
const data = resolve(scratch, 'data');
const config = resolve(scratch, 'config');
const downloads = resolve(home, 'Downloads');
const trash = resolve(scratch, 'trash');
const outside = resolve(scratch, 'outside');
const extension = resolve(scratch, 'extension');
for (const path of [home, config, downloads, trash, outside, extension, resolve(data, 'Default')]) await mkdir(path, {recursive: true});
// Names mine.txt for every text file and asks to write over what is there.
await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'overwrites', version: '1', permissions: ['downloads'],
  background: {service_worker: 'worker.js'}}));
await writeFile(resolve(extension, 'worker.js'), `chrome.downloads.onDeterminingFilename.addListener((item, suggest) => {
  if (item.filename.endsWith('.txt')) suggest({filename: 'mine.txt', conflictAction: 'overwrite'});
  else suggest();
});`);
await writeFile(resolve(downloads, 'mine.txt'), 'the person\'s own file');
await symlink(outside, resolve(home, 'Away'));
await writeFile(resolve(data, 'Default', 'Preferences'), JSON.stringify({download: {default_directory: downloads, prompt_for_download: false}}));
await writeFile(resolve(config, 'downloads.toml'), `
[download.pdf]
type = "pdf"
folder = "~/Rule"
name = "kept-{name}"

[download.danger]
type = "command"
folder = "~/Rule"

[download.text]
type = "txt"
name = "named-{name}"
clean_after_days = 1

[download.away]
type = "csv"
folder = "~/Away"

[download.clean]
type = "zip"
folder = "~/Clean"
clean_after_days = 1
`);

const server = createServer((request, response) => {
  const name = decodeURIComponent(request.url.slice(1));
  // A program its server calls a PDF is always held (crescent/download_names.h).
  response.writeHead(200, {'content-type': name.endsWith('.command') ? 'application/pdf' : 'application/octet-stream', 'content-disposition': 'attachment; filename="' + name + '"'});
  response.end('body of ' + name);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const url = name => `http://127.0.0.1:${server.address().port}/${name}`;

async function waitFor(check, description, timeout = 20000) {
  const end = Date.now() + timeout;
  do {
    const result = await check().catch(() => false);
    if (result) return result;
    await sleep(100);
  } while (Date.now() < end);
  throw new Error(description);
}
const exists = path => access(path).then(() => true, () => false);
const files = path => readdir(path).catch(() => []);

const env = {...process.env, HOME: home};
for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
const child = launchTestBrowser(binary, data, extension, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config,
  '--crescent-test-download-day=4', '--crescent-test-download-trash=' + trash], ['about:blank'], env);
let cdp;
try {
  const endpoint = await waitFor(async () => {
    const [port, path] = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && path && 'ws://127.0.0.1:' + port + path;
  }, 'No loopback debugger');
  cdp = await connectCDP(endpoint);
  const {send} = cdp;
  const download = (name, browserContextId) => send('Target.createTarget', {url: url(name), ...(browserContextId ? {browserContextId} : {})});
  await sleep(4000);  // the first window has set the rules up

  await download('report.pdf');
  await waitFor(() => exists(resolve(home, 'Rule', 'kept-report.pdf')), 'ruleFolderAndName: no file in the rule\'s folder');
  await download('other.bin');
  await waitFor(() => exists(resolve(downloads, 'other.bin')), 'ruleFolderAndName: a file no rule matches is not in the download folder');
  await download('report.pdf');
  await waitFor(() => exists(resolve(home, 'Rule', 'kept-report (1).pdf')), 'ruleFolderAndName: a second file replaced the first');

  await download('run.command');
  await waitFor(async () => (await files(resolve(home, 'Rule'))).some(f => f.endsWith('.crdownload')), 'dangerousStillWarns: nothing held in the rule\'s folder');
  await sleep(2000);
  assert.equal(await exists(resolve(home, 'Rule', 'run.command')), false, 'dangerousStillWarns: the file got its name without a choice');

  await download('table.csv');
  await waitFor(() => exists(resolve(downloads, 'table.csv')), 'folderThatBecameALink: not in the download folder');
  assert.deepEqual(await files(outside), [], 'folderThatBecameALink: something was written through the link');

  await download('note.txt');
  await waitFor(() => exists(resolve(downloads, 'mine (1).txt')), 'extensionOverwrite: no second file under the extension\'s name');
  assert.equal(await readFile(resolve(downloads, 'mine.txt'), 'utf8'), 'the person\'s own file', 'extensionOverwrite: a file was written over');

  const {browserContextId} = await send('Target.createBrowserContext', {});
  await send('Browser.setDownloadBehavior', {behavior: 'allow', browserContextId, downloadPath: downloads}).catch(() => {});
  await download('secret.pdf', browserContextId);
  await waitFor(() => exists(resolve(downloads, 'secret.pdf')), 'privateWindow: not in the download folder');
  assert.equal(await exists(resolve(home, 'Rule', 'kept-secret.pdf')), false, 'privateWindow: a rule applied');
  await download('secret.zip', browserContextId);
  await waitFor(() => exists(resolve(downloads, 'secret.zip')), 'privateWindow: the zip is not in the download folder');

  await download('old.zip');
  await download('edited.zip');
  await waitFor(() => exists(resolve(home, 'Clean', 'edited.zip')), 'cleanAfter: no download');
  await waitFor(() => exists(resolve(home, 'Clean', 'old.zip')), 'cleanAfter: no download');
  await writeFile(resolve(home, 'Clean', 'edited.zip'), 'the person\'s own change');
  await waitFor(() => exists(resolve(trash, 'old.zip')), 'cleanAfter: the untouched file was not moved', 40000);
  await sleep(10000);
  assert.equal(await exists(resolve(home, 'Clean', 'edited.zip')), true, 'cleanAfter: an edited file was moved');
  assert.ok(!(await readFile(resolve(data, 'Default', 'Crescent Download Cleanup'), 'utf8')).includes('secret'), 'privateWindow: in a record');
  assert.equal(await exists(resolve(downloads, 'mine (1).txt')), true, 'extensionOverwrite: a file an extension named was cleaned up');
} catch (error) {
  console.error(error.message + '\nbrowser output: ' + child.output().slice(-600));
  process.exitCode = 1;
} finally {
  cdp?.close();
  await child.stop();
  server.close();
}

// ---- Opening ----

async function opening() {
  const data = resolve(scratch, 'data-open');
  const config = resolve(scratch, 'config-open');
  const extension = resolve(scratch, 'extension-open');
  const opened = resolve(scratch, 'opened.txt');
  for (const path of [resolve(data, 'Default'), resolve(config, 'local'), extension]) await mkdir(path, {recursive: true});
  await writeFile(opened, '');  // the browser only adds to it
  await writeFile(resolve(data, 'Default', 'Preferences'), JSON.stringify({download: {default_directory: downloads, prompt_for_download: false}, safebrowsing: {enabled: true}}));
  await writeFile(resolve(config, 'downloads.toml'), `
[download.texts]
type = "txt"
folder = "~/Opened"
open_with = "default"

[download.pictures]
type = "png"
open_with = "default"

[download.papers]
type = "pdf"
open_with = "{path:viewer}"
`);
  await writeFile(resolve(config, 'local', 'paths.toml'), '[paths]\nviewer = "/System/Applications/Preview.app"\n');

  await exec('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '2', '-subj', '/CN=files.open.test', '-addext', 'subjectAltName=DNS:files.open.test',
    '-keyout', resolve(scratch, 'key.pem'), '-out', resolve(scratch, 'cert.pem')]);
  const cert = await readFile(resolve(scratch, 'cert.pem'));
  const spki = createHash('sha256').update(new X509Certificate(cert).publicKey.export({type: 'spki', format: 'der'})).digest('base64');

  const PNG = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==', 'base64');
  const FILES = {'early.txt': 'early', 'note.txt': 'a note', 'dot.png': PNG, 'third.txt': 'third', 'fourth.txt': 'fourth', 'alone.txt': 'alone', 'prefix.txt': 'prefix',
    'hop.txt': 'hop', 'page.txt': '<!DOCTYPE html><title>a page</title>', 'paper.pdf': '%PDF-1.4\n%%EOF\n', 'debugged.txt': 'debugged', 'extension.txt': 'extension',
    'shared.txt': 'the same file for every window', 'soon.txt': 'soon', 'cut.txt': 'c'.repeat(100000), 'late.txt': 'a'.repeat(200000) + '\x1b[31m'};
  const WORKER = `self.addEventListener('fetch', event => { if (new URL(event.request.url).pathname === '/worked.txt') event.respondWith(new Response('made up', {headers:
    {'content-type': 'application/octet-stream', 'content-disposition': 'attachment; filename="worked.txt"'}})); });`;
  // A page with a button. The download starts a while after the click, longer than --crescent-test-download-quiet after the debugger that clicked has let go of the page,
  // and before Chromium forgets the click (5 seconds); with `soon` right after it has let go; with `alone` it starts with no click.
  const page = (target, alone, soon) => `<!doctype html><title>page</title><button id="get" style="position:absolute;left:40px;top:40px;width:200px;height:60px">Get</button>
<script>const get = () => setTimeout(() => { location.href = ${JSON.stringify(target)}; }, ${soon ? 700 : 3500}); ${alone ? 'get()' : "document.getElementById('get').onclick = get"};</script>`;
  // A page whose button is there once the site's service worker answers for it.
  const workedPage = page(() => '', false).replace(/<script>[^]*/, `<script>navigator.serviceWorker.register('/sw.js').then(() => navigator.serviceWorker.ready).then(() => {
  document.getElementById('get').onclick = () => setTimeout(() => { location.href = '/worked.txt'; }, 3500);
});</script>`);
  let cut = false;
  const served = [];
  const answer = (request, response, target) => {
    const {pathname, searchParams} = new URL(request.url, 'https://files.open.test');
    if (pathname === '/sw.js') return response.writeHead(200, {'content-type': 'text/javascript'}).end(WORKER);
    if (pathname === '/page' && searchParams.get('file') === 'worked.txt') return response.writeHead(200, {'content-type': 'text/html'}).end(workedPage);
    const name = Object.keys(FILES).find(file => file === (pathname === '/page' ? searchParams.get('file') : pathname.slice(1)));
    if (!name) return response.writeHead(404).end();
    if (pathname === '/page') return response.writeHead(200, {'content-type': 'text/html'}).end(page(target(name), searchParams.has('alone'), name === 'soon.txt'));
    served.push(name);
    const headers = {'content-type': 'application/octet-stream', 'content-disposition': `attachment; filename="${name}"`};
    // The connection breaks in the middle. The browser asks for the rest by itself.
    if (name === 'cut.txt') {
      const from = Number(/^bytes=(\d+)-/.exec(request.headers.range ?? '')?.[1] ?? 0);
      Object.assign(headers, {etag: '"cut"', 'last-modified': 'Wed, 01 Jan 2025 00:00:00 GMT', 'accept-ranges': 'bytes', 'content-length': FILES[name].length - from});
      if (from) return response.writeHead(206, {...headers, 'content-range': `bytes ${from}-${FILES[name].length - 1}/${FILES[name].length}`}).end(FILES[name].slice(from));
      if (!cut) {
        cut = true;
        response.writeHead(200, headers).write(FILES[name].slice(0, 50000));
        return setTimeout(() => response.socket.destroy(), 1000);
      }
    }
    response.writeHead(200, headers).end(FILES[name]);
  };
  const site = createHttpsServer({key: await readFile(resolve(scratch, 'key.pem')), cert}, (request, response) => answer(request, response, name => '/' + name));
  await new Promise(r => site.listen(0, '127.0.0.1', r));
  const at = path => `https://files.open.test:${site.address().port}${path}`;
  // The same file by way of a plain HTTP step.
  const plain = createServer((request, response) => {
    if (request.url === '/go/hop.txt') return response.writeHead(302, {location: at('/hop.txt')}).end();
    answer(request, response, name => '/go/' + name);
  });
  await new Promise(r => plain.listen(0, '127.0.0.1', r));

  await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'opens', version: '1', permissions: ['tabs'], background: {service_worker: 'worker.js'}}));
  await writeFile(resolve(extension, 'worker.js'), `setTimeout(() => chrome.tabs.create({url: ${JSON.stringify(at('/extension.txt'))}}), 5000);
// The only way here to a private window: a tab with this address asks for one.
chrome.tabs.onUpdated.addListener((id, change) => {
  if (change.url?.endsWith('/page?file=note.txt&private')) chrome.windows.create({incognito: true, url: ${JSON.stringify(at('/page?file=shared.txt'))}});
});`);

  // The proxy, with a made-up Web Risk: its malware list, which the browser is given as the one for downloads, holds the start of the hash of one address here, and of nothing else; asked for the whole hash it
  // has none. Chromium calls that download safe. It holds its lists back until `serve` is called.
  const listed = createHash('sha256').update('files.open.test/prefix.txt').digest().subarray(0, 4);
  let serve;
  const serving = new Promise(r => { serve = r; });
  const given = new Set();
  const webRisk = {
    async computeDiff(type) {
      await serving;
      given.add(type);
      return {reset: true, additions: [{rawHashes: {prefixSize: 4, hashes: new Uint8Array(listed)}}], removals: [], newVersionToken: new TextEncoder().encode(`${type}-1`),
        checksum: new Uint8Array(createHash('sha256').update(listed).digest()), recommendedNextDiff: Date.now() + 30 * 60 * 1000};
    },
    async searchHashes() { return {threats: [], negativeExpires: Date.now() + 3_600_000}; },
  };
  const memory = () => { const m = new Map(); return {get: async k => m.get(k), put: async (k, v, s) => { if (s > 0) m.set(k, v); }}; };
  const store = new Map();
  const ledger = new LedgerCore({budget: 100, storage: {
    get: async k => store.get(k), put: async (k, v) => { store.set(k, v); },
    delete: async ks => { for (const k of [].concat(ks)) store.delete(k); },
    list: async ({prefix}) => new Map([...store].filter(([k]) => k.startsWith(prefix))),
  }});
  const handle = createProxy({webRisk, diffCache: memory(), hashCache: memory(), ledger, limiter: {limit: async () => true}});
  const proxy = createServer(async (request, response) => {
    const body = request.method === 'POST' ? Buffer.concat(await request.toArray()) : undefined;
    const reply = await handle(new Request(new URL(request.url, 'http://127.0.0.1'), {method: request.method, body}));
    response.writeHead(reply.status, Object.fromEntries(reply.headers)).end(Buffer.from(await reply.arrayBuffer()));
  });
  await new Promise(r => proxy.listen(0, '127.0.0.1', r));

  const child = launchTestBrowser(binary, data, extension, 'Default', ['--headless=new', '--no-proxy-server', '--enable-logging=stderr', onlyLocalHosts(['MAP *.open.test 127.0.0.1']),
    '--crescent-config-dir=' + config, '--crescent-test-download-opener=' + opened, '--crescent-test-download-quiet=2', `--crescent-safe-browsing-proxy=http://127.0.0.1:${proxy.address().port}/v4`,
    '--safebrowsing-fast-initial-lists-update', '--ignore-certificate-errors-spki-list=' + spki, '--disable-features=HttpsUpgrades,MacAppCodeSignClone'], ['about:blank'], env,
    {backgroundNetworking: true});
  let cdp;
  try {
    const endpoint = await waitFor(async () => {
      const [port, path] = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      return /^\d+$/.test(port) && path && 'ws://127.0.0.1:' + port + path;
    }, 'opening: no loopback debugger');
    cdp = await connectCDP(endpoint);
    const {send} = cdp;
    const lines = async () => (await readFile(opened, 'utf8').catch(() => '')).split('\n').filter(Boolean).map(line => line.split('\t'));
    const refused = () => child.output().split('\n').filter(line => line.includes('not opened: '));
    // Clicks the button of a page, then lets go of the page (or, with `hold`, does not).
    const clickIn = async (targetId, what, hold = false) => {
      const {sessionId} = await send('Target.attachToTarget', {targetId, flatten: true});
      await waitFor(async () => (await send('Runtime.evaluate', {expression: '!!document.getElementById("get")?.onclick', returnByValue: true}, sessionId)).result.value, `opening: no page for ${what}`);
      await send('Page.bringToFront', {}, sessionId);
      for (const type of ['mousePressed', 'mouseReleased']) await send('Input.dispatchMouseEvent', {type, x: 100, y: 70, button: 'left', clickCount: 1}, sessionId);
      if (!hold) await send('Target.detachFromTarget', {sessionId});
      return sessionId;
    };
    const click = async (file, {base = at(''), browserContextId, hold = false, alone = false} = {}) => {
      const {targetId} = await send('Target.createTarget', {url: `${base}/page?file=${file}${alone ? '&alone' : ''}`, ...(browserContextId ? {browserContextId} : {})});
      if (!alone) return clickIn(targetId, file, hold);
    };
    // One download that is not opened: one more refusal, with these words, and no more lines.
    const notOpened = async (what, words, start) => {
      const before = refused().length;
      const openedBefore = (await lines()).length;
      const result = await start();
      await waitFor(async () => refused().length > before, `${what}: no refusal`);
      assert.match(refused().at(-1), words, what);
      assert.equal((await lines()).length, openedBefore, `${what}: something was opened`);
      return result;
    };

    // The extension's own tab, a few seconds after the start.
    await waitFor(async () => refused().length === 1, 'extensionStarted: no refusal');
    assert.match(refused()[0], /texts: not opened: (an extension, a script or a debugger may have|no click of yours) started/, 'extensionStarted');

    await notOpened('beforeTheLists', /malware list/, () => click('early.txt'));
    serve();
    await waitFor(async () => given.has('MALWARE'), 'opening: the browser did not ask for its lists', 120000);
    await sleep(4000);  // the lists are written

    await notOpened('noClick', /no click of yours/, () => click('alone.txt', {alone: true}));
    await notOpened('startOfAListedHash', /malware list/, () => click('prefix.txt'));
    await notOpened('plainStep', /not secure/, () => click('hop.txt', {base: `http://hop.open.test:${plain.address().port}`}));
    await notOpened('pageNamedText', /what is in the file/, () => click('page.txt'));
    await notOpened('lateInTheText', /what is in the file/, () => click('late.txt'));
    await notOpened('programsOff', /Run my programs/, () => click('paper.pdf'));
    const held = await notOpened('debuggerAttached', /a debugger may have started/, () => click('debugged.txt', {hold: true}));
    await send('Target.detachFromTarget', {sessionId: held}).catch(() => {});
    await notOpened('debuggerJustLeft', /in the last five minutes/, () => click('soon.txt'));
    await notOpened('interrupted', /was interrupted/, () => click('cut.txt'));
    await notOpened('serviceWorker', /service worker/, () => click('worked.txt'));

    // Nothing was opened, so no place is taken: a file of a private window that is not opened is not opened because of the window. No download folder is set through the
    // debugger, which would take the download off the way where rules are asked.
    assert.deepEqual(await lines(), [], 'opening: something was opened');
    const said = refused().length;
    const pages = async () => (await send('Target.getTargets')).targetInfos.filter(target => target.type === 'page');
    // Chromium asks where to save every file of such a window, whatever the setting says, and headless mode answers with Cancel.
    const quietly = async (what, start) => {
      const before = served.length;
      const there = await files(downloads);
      await start();
      await waitFor(async () => served.length > before, `${what}: the file was not asked for`);
      await sleep(3000);
      assert.deepEqual(await files(downloads), there, `${what}: saved without the question`);
      assert.equal(await exists(resolve(home, 'Opened', 'shared.txt')), false, `${what}: a rule gave the folder`);
      assert.deepEqual(await lines(), [], `${what}: opened`);
      assert.equal(refused().length, said, `${what}: a rule was looked at`);
    };
    await send('Target.createTarget', {url: at('/page?file=note.txt&private')});
    const inPrivate = await waitFor(async () => (await pages()).find(target => target.url === at('/page?file=shared.txt')), 'privateWindow: no window');
    await quietly('privateWindow', () => clickIn(inPrivate.targetId, 'shared.txt'));
    const {browserContextId} = await send('Target.createBrowserContext', {});
    await quietly('throwawayContext', () => click('shared.txt', {browserContextId}));

    await click('shared.txt');
    await waitFor(async () => (await lines()).length === 1, 'clickedText: the same click in an ordinary window opens nothing');
    await click('dot.png');
    await waitFor(async () => (await lines()).length === 2, 'clickedPicture: not opened');
    await sleep(2000);
    assert.deepEqual((await lines()).map(line => line[1]), [resolve(home, 'Opened', 'shared.txt'), resolve(downloads, 'dot.png')], 'opened once each, the downloaded files');
    for (const [app] of await lines()) assert.match(app, /^\/.*\.app$/, 'with an app');
    await click('third.txt');
    await waitFor(async () => (await lines()).length === 3, 'boundOfThree: the third was not opened');
    await notOpened('boundOfThree', /at most 3 files a minute/, () => click('fourth.txt'));
  } catch (error) {
    error.message += '\nbrowser output: ' + child.output().slice(-1500);
    throw error;
  } finally {
    serve();
    cdp?.close();
    await child.stop();
    for (const each of [site, plain, proxy]) { each.closeAllConnections(); each.close(); }
  }
}

try {
  if (!process.exitCode) {
    await opening();
    console.log('DOWNLOAD_RULES_LIVE_PASS');
  }
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
} finally {
  await rm(scratch, {recursive: true, force: true});
}
