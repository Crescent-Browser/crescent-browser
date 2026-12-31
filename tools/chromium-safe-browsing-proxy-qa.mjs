#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Live check of Safe Browsing through Crescent's proxy (packages/safe-browsing), in a test copy with a new Profile:
//
//   node tools/chromium-safe-browsing-proxy-qa.mjs [<browser executable>] [<result.json>]
//
// The proxy runs here, on this computer, with a made-up Web Risk: its phishing list holds one page and its malware list one download
// address. The browser is pointed at it with --crescent-safe-browsing-proxy and must:
// - fetch its lists from the proxy (no Google key in the request);
// - show the warning page for the listed page, and not for a page beside it;
// - block the download from the listed address, both as a link the page opens (the warning page) and as a link with the download attribute
//   (the download's own address check: kept back as dangerous), and save the one beside it (a disk image from a site met a moment ago,
//   kept as #21 left it);
// - not offer Enhanced protection on the warning page, as Settings doesn't with the proxy, nor name Chrome; and name Google's list with
//   the notice that it can't be guaranteed (Web Risk's terms);
// - ask the proxy to confirm only prefixes that matched, and nothing else of Google's: every other host resolves to nothing, and the
//   browser's own requests are recorded in a NetLog that must name no Safe Browsing host of Google's.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {createHash} from 'node:crypto';
import {mkdir, mkdtemp, readdir, readFile, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, onlyLocalHosts, removeAfterExit} from './chromium-test-process.mjs';
import {createProxy} from '../packages/safe-browsing/src/proxy.mjs';
import {clientKey} from '../packages/safe-browsing/src/client-key.mjs';
import {LedgerCore} from '../packages/safe-browsing/src/ledger.mjs';

const sleep = ms => new Promise(r => setTimeout(r, ms));
const app = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3];
const sha256 = text => createHash('sha256').update(text).digest();

// Safe Browsing's canonical expressions leave out the scheme and the port.
const PHISHING = 'phishing.crescent-test/sign-in.html';
const MALWARE = 'files.crescent-test/bad.dmg';
const LISTS = {SOCIAL_ENGINEERING: [PHISHING], MALWARE: [MALWARE], UNWANTED_SOFTWARE: []};
const listHashes = type => Buffer.concat(LISTS[type].map(e => sha256(e).subarray(0, 4)).sort(Buffer.compare));

const calls = {diff: [], search: [], requests: []};
const webRisk = {
  async computeDiff(type) {
    calls.diff.push(type);
    const hashes = listHashes(type);
    return {
      reset: true,
      additions: hashes.length ? [{rawHashes: {prefixSize: 4, hashes: new Uint8Array(hashes)}}] : [],
      removals: [],
      newVersionToken: new TextEncoder().encode(`${type}-1`),
      checksum: new Uint8Array(sha256(hashes)),
      recommendedNextDiff: Date.now() + 30 * 60 * 1000,
    };
  },
  async searchHashes(prefix, types) {
    calls.search.push({prefix: Buffer.from(prefix).toString('hex'), types});
    const threats = [];
    for (const type of types) {
      for (const entry of LISTS[type] ?? []) {
        const hash = sha256(entry);
        if (hash.subarray(0, prefix.length).equals(Buffer.from(prefix))) threats.push({types: [type], hash: new Uint8Array(hash), expires: Date.now() + 300_000});
      }
    }
    return {threats, negativeExpires: Date.now() + 3_600_000};
  },
};
const memory = () => { const m = new Map(); return {get: async k => m.get(k), put: async (k, v, s) => { if (s > 0) m.set(k, v); }}; };
const store = new Map();
const ledger = new LedgerCore({
  budget: 100,
  clientKey: clientKey('a secret of the test'),
  storage: {
    get: async k => store.get(k), put: async (k, v) => { store.set(k, v); },
    delete: async ks => { for (const k of [].concat(ks)) store.delete(k); },
    list: async ({prefix}) => new Map([...store].filter(([k]) => k.startsWith(prefix))),
  },
});
const handle = createProxy({webRisk, diffCache: memory(), hashCache: memory(), ledger, limiter: {limit: async () => true}});
const proxy = createServer(async (req, res) => {
  const url = new URL(req.url, 'http://127.0.0.1');
  calls.requests.push({path: url.pathname, key: url.searchParams.has('key')});
  const body = req.method === 'POST' ? Buffer.concat(await req.toArray()) : undefined;
  const response = await handle(new Request(url, {method: req.method, body}));
  res.writeHead(response.status, Object.fromEntries(response.headers));
  res.end(Buffer.from(await response.arrayBuffer()));
});
await new Promise(r => proxy.listen(0, '127.0.0.1', r));
const proxyPrefix = `http://127.0.0.1:${proxy.address().port}/v4`;

const BODY = Buffer.alloc(4096, 'crescent download fixture\n');
const FILES = ['bad.dmg', 'good.dmg'];
const site = createServer((req, res) => {
  const {pathname} = new URL(req.url, 'http://x');
  if (pathname.endsWith('.dmg')) {
    res.writeHead(200, {'content-type': 'application/octet-stream', 'content-disposition': `attachment; filename="${pathname.slice(1)}"`, 'content-length': BODY.length});
    return res.end(BODY);
  }
  const query = new URL(req.url, 'http://x').searchParams;
  // Only the fixture's own files: the page never repeats what the request says.
  const link = FILES.find(file => query.get('link') === `/${file}`);
  res.writeHead(200, {'content-type': 'text/html'});
  res.end(link
    ? `<!doctype html><title>page</title><a id="get" href="/${link}"${query.has('attribute') ? ' download' : ''} style="position:absolute;left:40px;top:40px;width:200px;height:60px;background:#ddd">Download</a>`
    : '<!doctype html><title>ordinary page</title><p>Nothing here.</p>');
});
await new Promise(r => site.listen(0, '127.0.0.1', r));
const port = site.address().port;
const at = (host, path) => `http://${host}:${port}${path}`;

const work = await mkdtemp(join(tmpdir(), 'crescent-safe-browsing-'));
const data = join(work, 'data');
const folder = join(work, 'downloads');
const netlog = join(work, 'netlog.json');
await mkdir(join(data, 'Default'), {recursive: true});
await mkdir(folder);
await writeFile(join(data, 'Default', 'Preferences'), JSON.stringify({
  download: {default_directory: folder, prompt_for_download: false, directory_upgrade: true},
  safebrowsing: {enabled: true},
}));

// Not launchTestBrowser's --disable-background-networking, which also stops Safe Browsing's list updates: so this run starts the
// browser itself with the same fixture switches minus that one.
const browser = launchTestBrowser(app, data, null, 'Default', [
  onlyLocalHosts(['MAP *.crescent-test 127.0.0.1']),
  `--crescent-safe-browsing-proxy=${proxyPrefix}`, '--safebrowsing-fast-initial-lists-update',
  // The fixture serves plain HTTP under made-up names, and Chromium holds a file fetched that way as an insecure download, which is not what is
  // tested here: these two origins count as secure, as https:// sites would.
  `--unsafely-treat-insecure-origin-as-secure=${at('files.crescent-test', '')},${at('phishing.crescent-test', '')}`,
  `--log-net-log=${netlog}`, '--net-log-capture-mode=Default',
  // No copy of the app per launch in the temporary folder (about 1 GB each, left behind when a run is stopped).
  '--disable-features=MacAppCodeSignClone',
], ['about:blank'], process.env, {backgroundNetworking: true});
const report = {app, proxy: proxyPrefix};
let client;
let failed;
async function open(url) {
  const {targetId} = await client.send('Target.createTarget', {url});
  const {sessionId} = await client.send('Target.attachToTarget', {targetId, flatten: true});
  return {targetId, sessionId};
}
async function pageText(sessionId) {
  let last = '';
  for (let i = 0; i < 60; ++i) {
    // A new tab is a complete about:blank for a moment before its page arrives.
    const {result} = await client.send('Runtime.evaluate', {expression: '[location.href === "about:blank", document.readyState + "|" + document.title + "|" + (document.body?.innerText ?? "").slice(0, 2000)]', returnByValue: true}, sessionId).catch(() => ({result: {}}));
    const [blank, text] = result.value ?? [true, ''];
    last = text;
    if (!blank && last.startsWith('complete|')) return last;
    await sleep(100);
  }
  return last;
}
async function download(name, host, attribute = false) {
  const {targetId, sessionId} = await open(`${at(host, '/page')}?link=${encodeURIComponent(`/${name}`)}${attribute ? '&attribute' : ''}`);
  await pageText(sessionId);
  await client.send('Page.bringToFront', {}, sessionId);
  for (const type of ['mousePressed', 'mouseReleased'])
    await client.send('Input.dispatchMouseEvent', {type, x: 100, y: 70, button: 'left', clickCount: 1}, sessionId);
  // Only files that appear after this click count: an earlier download's partial file is not this one's.
  const before = new Set(await readdir(folder));
  let state = null;
  for (let i = 0; i < 80 && state === null; ++i) {
    await sleep(150);
    const names = (await readdir(folder)).filter(n => !before.has(n));
    if (names.includes(name)) state = 'saved';
    else if (i > 30) state = names.some(n => n.endsWith('.crdownload')) ? 'held' : 'blocked';
  }
  report.folder = {...report.folder, [name]: await readdir(folder)};
  await client.send('Target.closeTarget', {targetId}).catch(() => {});
  return state;
}
try {
  let devtools;
  for (let i = 0; i < 150 && !devtools; ++i) {
    devtools = await readFile(join(data, 'DevToolsActivePort'), 'utf8').then(t => t.trim().split('\n'), () => null);
    if (!devtools) await Promise.race([sleep(200), browser.exited.then(e => { throw new Error(JSON.stringify(e)); })]);
  }
  assert.ok(devtools, 'the browser gave no debugging port');
  client = await connectCDP(`ws://127.0.0.1:${devtools[0]}${devtools[1]}`);

  // The lists arrive within a minute with --safebrowsing-fast-initial-lists-update.
  for (let i = 0; i < 180 && !calls.diff.includes('SOCIAL_ENGINEERING'); ++i) await sleep(500);
  report.listsFetched = [...new Set(calls.diff)].sort();
  assert.deepEqual(report.listsFetched, ['MALWARE', 'SOCIAL_ENGINEERING', 'UNWANTED_SOFTWARE'], 'the browser fetched its lists from the proxy');
  await sleep(3000);  // the stores are written

  const listed = await open(at('phishing.crescent-test', '/sign-in.html'));
  report.listedPage = await pageText(listed.sessionId);
  await client.send('Target.closeTarget', {targetId: listed.targetId}).catch(() => {});
  const beside = await open(at('phishing.crescent-test', '/other.html'));
  report.besidePage = await pageText(beside.sessionId);
  await client.send('Target.closeTarget', {targetId: beside.targetId}).catch(() => {});
  report.badDownload = await download('bad.dmg', 'files.crescent-test');
  report.goodDownload = await download('good.dmg', 'files.crescent-test');
  report.badDownloadByAttribute = await download('bad.dmg', 'files.crescent-test', true);
  report.searches = calls.search;
  report.proxyRequests = calls.requests;

  assert.match(report.listedPage, /deceptive|dangerous|phishing/i, 'the listed page shows the warning');
  assert.match(report.besidePage, /ordinary page/, 'the page beside it opens');
  assert.equal(report.badDownload, 'blocked', 'the download from the listed address is blocked');
  assert.equal(report.goodDownload, 'saved', 'the download beside it is saved');
  assert.notEqual(report.badDownloadByAttribute, 'saved', 'the download from the listed address is not saved when the link asks to download it');
  assert.doesNotMatch(report.listedPage, /enhanced protection/i, 'the warning page offers no Enhanced protection');
  assert.doesNotMatch(report.listedPage, /\bChrome\b/, 'the warning page does not name Chrome');
  assert.match(report.listedPage, /Google's list of unsafe sites, which can't be guaranteed/, 'the warning page names Google\'s list and says it can\'t be guaranteed (Web Risk terms)');
  assert.ok(calls.requests.length > 0 && calls.requests.every(r => !r.key), 'no key is sent to the proxy');
  assert.ok(calls.search.length >= 2, 'the matching prefixes were confirmed');
  const searched = new Set(calls.search.map(s => s.prefix));
  for (const prefix of searched) {
    assert.ok([PHISHING, MALWARE].some(e => sha256(e).subarray(0, 4).toString('hex') === prefix), `only listed prefixes are looked up (${prefix})`);
  }
  report.pass = true;
} catch (error) {
  failed = error;
  report.pass = false;
  report.error = String(error?.message ?? error);
} finally {
  client?.close();
  await browser.stop();
  // What the browser decided about each download (its danger type and state), for a failure's report.
  try {
    const history = join(data, 'Default', 'History');
    const query = 'select tab_url, danger_type, state, interrupt_reason from downloads order by id';
    if (process.platform === 'win32') {                 // Windows has no sqlite3 of its own; Node does.
      const database = new (await import('node:sqlite')).DatabaseSync(history, {readOnly: true});
      try {
        report.downloads = database.prepare(query).all().map(row => Object.values(row).join('|'));
      } finally {
        database.close();
      }
    } else {
      report.downloads = execFileSync('/usr/bin/sqlite3', ['-readonly', history, query], {encoding: 'utf8'}).trim().split('\n');
    }
  } catch {}
  // The download from the listed address by the download attribute is kept back as a dangerous address (danger type 2, DANGEROUS_URL).
  if (report.pass && !(report.downloads ?? []).some(row => row.includes('attribute') && row.split('|')[1] === '2')) {
    report.pass = false;
    report.error = 'the download from the listed address was not marked as a dangerous address';
    failed = new Error(report.error);
  }
  // Google's Safe Browsing hosts never appear in the browser's own requests.
  const log = await readFile(netlog, 'utf8').catch(() => '');
  report.googleSafeBrowsingInNetLog = ['safebrowsing.googleapis.com', 'sb-ssl.google.com', 'safebrowsing.google.com', 'ohttp-relay-safebrowsing']
    .filter(host => log.includes(host));
  if (report.pass && report.googleSafeBrowsingInNetLog.length) {
    report.pass = false;
    report.error = `Google Safe Browsing hosts in the NetLog: ${report.googleSafeBrowsingInNetLog.join(', ')}`;
    failed = new Error(report.error);
  }
  proxy.close();
  site.close();
  report.cleaned = (await removeAfterExit(data)).removed;
  await rm(work, {recursive: true, force: true}).catch(() => {});
}
if (reportPath) await writeFile(reportPath, JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify(report, null, 2));
process.exit(failed ? 1 : 0);
