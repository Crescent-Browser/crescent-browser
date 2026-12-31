#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Live check of which components the browser fetches or registers, and of the AI features it offers to web pages (research/content-blocking/components-review-2026-11-30.md,
// the owner's answers of 2026-11-30): of the 19 default components the 9 that protect the person stay and the rest are not registered; a web page is offered no AI (Prompt,
// Summarizer, Writer, Rewriter, Proofreader, Translator, Language Detector, nor on-device speech recognition); opening a scanned PDF registers nothing; and files an earlier
// start downloaded are deleted. The component updater is NOT switched off (`--disable-component-update` is not used): it is pointed at a loopback server that records each
// update check and answers it as a real server would (a valid response), and every Google host a download could come from is mapped to the same loopback server, which
// logs each request (and, for a TLS connection, the host name in its first bytes), so a start with no network reaches none of them.
//
// What "reaches no download host" means here, and what it does not. Every response of the update server is signed (the updater checks a CUP, ML-DSA-44, proof that only Google's
// server can make), so a stand-in server can answer nothing the browser will believe: its answers are discarded, and no download can be offered to the browser here. The smoke
// therefore shows three things, and not a fourth:
//   1. The update checks name only the nine kept components (a component that is not kept is not registered, so no update or download is ever asked for it).
//   2. In a start with no network, no connection is made to a component download host (edgedl.me.gvt1.com, dl.google.com, redirector.gvt1.com): all are mapped to the loopback
//      server, which logs each request and, for a TLS connection, the host name in its first bytes.
//   3. The logger can see such a connection: a page of the test asks for https://edgedl.me.gvt1.com/ and the logger sees the host name (the control for 2).
// Not shown: that a real update server will never offer a kept component a download (it may; File Type Policies, Safety Tips and the other kept components then fetch it from
// a Google host), and what a removed component would have done (it is not registered, which is what 1 shows). Also a limit of the logger: it reads only the first chunk of a
// connection, so a TLS ClientHello whose server name is split across chunks would be missed; 2 is a claim about connections whose first chunk names a download host, and 3 shows
// that a connection of that kind is seen by name.
//
// A synthetic Profile in a scratch folder only. The browser's windows are kept invisible (the in-process driver of the measurement harness), so that its graphics check, which
// decides whether the AI features are offered at all, sees the real hardware and the result is not an empty pass.
import assert from 'node:assert/strict';
import {mkdtemp, mkdir, readdir, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {findTestBrowser} from './chromium-test-process.mjs';

const root = resolve(fileURLToPath(import.meta.url), '../..');
const app = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] ?? join(root, 'build/components-result.json');
const work = await mkdtemp(join(tmpdir(), 'crescent-components-'));
process.env.CRESCENT_DNR_APP = app;
process.env.CRESCENT_DNR_WORK = work;
const H = await import('../research/content-blocking/dnr-measurement/harness.mjs');
const {sleep} = H;

// The components that stay (their update ids) and the ones that must not be asked about.
const KEPT = {
  hfnkpimlhhgieaddgfemjhofmfblmnib: 'CRLSet', efniojlnjndmcbiieegkicadnoecjjef: 'PKI Metadata', giekcmmlnklenlaomppkphknjmnnpneh: 'Certificate Error Assistant',
  jflookgnkcckhobaglndicnbbgbonegd: 'Safety Tips', khaoiebndkojlmppeemjhbpbandiljpe: 'File Type Policies', llkgjffcdpffmhiakmfcdcblohccpfmo: 'Origin Trials',
  ojhpjlocmbogdgmfpkhlaaeamibhnphh: 'Zxcvbn Data Dictionaries', kiabhabjdbkjdpjbpigfodbdjmbglcoo: 'Trust Token Key Commitments', laoigpblnllgcgjnjnllmfolckpjlhki: 'MEI Preload',
};
const REMOVED = {
  ceofaddefefcbblgcgnibnonglccbfja: 'Optimization Guide On DeviceModels Manifest', kpfeefaldebcckpkaeelpiecbjfpbmle: 'Optimization Guide Geolocation Permission Predictions',
  ninodabcejpeglfjbkhdplaoglpcbffj: 'Actor Safety Lists', lmelglejhemejginpboagddgdfbepgmp: 'Optimization Hints', gcmjkmgdlgnkkcocmoeiminaijmmjnii: 'Subresource Filter Rules',
  obedbbhbpmojnkanicioggnmelmoomoc: 'OnDeviceHeadSuggest', ggkkehgbnfjpeggfpleeakpidbkibbmn: 'Crowd Deny', pficcddpglkpaaihklmahepgjmefdnom: 'Captcha Providers',
  aadedcgdooinnahidejdmjkhmpgaofpk: 'Autofill Custom Form Control Scripts',
  hajigopbbjhghbfimgkfmpenfkclmohk: 'Amount Extraction Heuristic Regexes', bjbcblmdcnggnibecjikpoljcgkbgphl: 'WASM TTS Engine', lbimbicckdokpoicboneldipejkhjgdg: 'Chrome TranslateKit',
  gdlnbajieokkmdlodloaihlkadfnhngo: 'TranslateKit language pack (en-es)',
};
// Folders an earlier start left in the Profile's data folder, and one that must stay.
const OLD_FOLDERS = ['OptimizationGuideModelsManifest', 'OptGuidePredictionModels', 'Subresource Filter', 'ActorSafetyLists', 'AmountExtractionHeuristicRegexes', 'CaptchaProviders',
  'AutofillCustomFormControlScripts', 'Crowd Deny', 'OnDeviceHeadSuggestModel', 'OptimizationHints', 'WasmTtsEngine', 'TranslateKit', 'screen_ai'];
const KEPT_FOLDER = 'ZxcvbnData';
// Every Google host a component download could come from or be sent to: all mapped to the loopback server, so none can be reached. www.google.com is mapped too (an update can
// redirect to it) but it is also the default search engine's address, so the browser may reach it for reasons that are not components: it is not one of the hosts asserted on.
const DOWNLOAD_HOSTS = ['edgedl.me.gvt1.com', 'dl.google.com', 'redirector.gvt1.com', 'www.google.com'];
const COMPONENT_DOWNLOAD_HOSTS = ['edgedl.me.gvt1.com', 'dl.google.com', 'redirector.gvt1.com'];

// A one-page PDF that is only a picture (a grey square), like a scanned page: no text to select.
function scannedPdf() {
  const image = Buffer.alloc(200 * 200, 128);
  const content = Buffer.from('q 360 0 0 360 20 20 cm /Im Do Q');
  const objects = [
    '<< /Type /Catalog /Pages 2 0 R >>', '<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
    '<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Resources << /XObject << /Im 4 0 R >> >> /Contents 5 0 R >>',
    Buffer.concat([Buffer.from(`<< /Type /XObject /Subtype /Image /Width 200 /Height 200 /ColorSpace /DeviceGray /BitsPerComponent 8 /Length ${image.length} >>\nstream\n`), image, Buffer.from('\nendstream')]),
    Buffer.concat([Buffer.from(`<< /Length ${content.length} >>\nstream\n`), content, Buffer.from('\nendstream')]),
  ];
  const chunks = [Buffer.from('%PDF-1.4\n')], offsets = [];
  let length = chunks[0].length;
  const push = b => { chunks.push(b); length += b.length; };
  objects.forEach((body, i) => {
    offsets.push(length);
    push(Buffer.concat([Buffer.from(`${i + 1} 0 obj\n`), Buffer.isBuffer(body) ? body : Buffer.from(body), Buffer.from('\nendobj\n')]));
  });
  const xref = length;
  push(Buffer.from(`xref\n0 6\n0000000000 65535 f \n${offsets.map(o => `${String(o).padStart(10, '0')} 00000 n \n`).join('')}trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n${xref}\n%%EOF\n`));
  return Buffer.concat(chunks);
}

const checks = [], details = {};
const ok = (name, detail) => { checks.push(name); if (detail !== undefined) details[name] = detail; };
const updateChecks = [];   // each update check the browser sent: when, and the update ids it asked about
const hits = [];           // every request the loopback server saw: when and the host name asked for
const PDF = scannedPdf();
// The host name in the first bytes of a TLS connection (the ClientHello's server_name), or null.
function sniOf(buffer) {
  try {
    if (buffer[0] !== 0x16 || buffer[5] !== 0x01) return null;
    let i = 9 + 2 + 32;                                  // record header (5), handshake header (4), version (2), random (32)
    i += 1 + buffer[i];                                  // session id
    i += 2 + buffer.readUInt16BE(i);                     // cipher suites
    i += 1 + buffer[i];                                  // compression methods
    const end = i + 2 + buffer.readUInt16BE(i);
    i += 2;
    while (i + 4 <= end) {
      const type = buffer.readUInt16BE(i), length = buffer.readUInt16BE(i + 2);
      if (type === 0) return buffer.toString('ascii', i + 9, i + 4 + length);
      i += 4 + length;
    }
  } catch { /* not a ClientHello we can read */ }
  return null;
}
const server = createServer((req, res) => {
  const host = (req.headers.host || '').split(':')[0];
  const chunks = [];
  req.on('data', c => chunks.push(c));
  req.on('end', () => {
    hits.push({at: Date.now(), host, path: req.url.split('?')[0], tls: false});
    if (host === 'update.test') {
      const body = Buffer.concat(chunks).toString('utf8');
      const apps = [...new Set([...body.matchAll(/"appid":"([a-p]{32})"/g)].map(m => m[1]))];
      updateChecks.push({at: Date.now(), apps});
      res.writeHead(503); res.end('recorded, not answered'); return;
    }
    if (req.url.startsWith('/scan.pdf')) { res.writeHead(200, {'content-type': 'application/pdf', 'cache-control': 'no-store'}); res.end(PDF); return; }
    res.writeHead(200, {'content-type': 'text/html', 'cache-control': 'no-store'});
    res.end('<!doctype html><title>probe</title><p>probe</p>');
  });
});
// A connection that starts with a TLS handshake is a download (or any https request) to the host named in it: logged with that name.
server.on('connection', socket => socket.once('data', first => {
  const name = sniOf(first);
  if (name) hits.push({at: Date.now(), host: name, path: '(tls)', tls: true});
}));
await new Promise(r => server.listen(0, '127.0.0.1', r));
const PORT = server.address().port;
const resolver = H.resolverRules({port: PORT, testHosts: ['update.test', ...DOWNLOAD_HOSTS]});

const READ = `(() => { const rows = []; const walk = root => { for (const e of root.querySelectorAll('*')) { if (e.shadowRoot) walk(e.shadowRoot);
  if (e.classList?.contains('component')) rows.push(e.innerText.replace(/\\s+/g, ' ').trim().replace(/ - Version.*$/, '')); } }; walk(document); return rows; })()`;
const APIS = ['LanguageModel', 'Summarizer', 'Writer', 'Rewriter', 'Proofreader', 'Translator', 'LanguageDetector'];

try {
  const profile = await H.createProfile('components');
  for (const dir of [...OLD_FOLDERS, KEPT_FOLDER]) {
    await mkdir(join(profile.udd, dir, '1'), {recursive: true});
    await writeFile(join(profile.udd, dir, '1', 'data.bin'), 'left by an earlier start\n');
  }
  const dylib = await H.buildDriver();
  const driver = await H.driver(dylib, 'components', {quiet: true});
  const browser = await H.launch(profile, {headless: false, resolver, background: false, componentUpdates: true, env: driver.env, featuresOff: ['MacWebContentsOcclusion'],
    extraArgs: ['--component-updater=url-source=http://update.test/service/update2/json,initial-delay=3', '--force-renderer-accessibility', '--disable-backgrounding-occluded-windows',
      '--disable-renderer-backgrounding']});
  const startedAt = Date.now();
  try {
    await sleep(12000);
    ok('A_START_WITH_THE_UPDATER_ON_ASKS_ONLY_ABOUT_THE_KEPT_COMPONENTS', await (async () => {
      const asked = [...new Set(updateChecks.flatMap(c => c.apps))].sort();
      assert.ok(updateChecks.length > 0, 'the browser sent no update check');
      const unexpected = asked.filter(id => !KEPT[id]);
      assert.deepEqual(unexpected, [], 'the update check named components that are not kept: ' + unexpected.map(id => `${id} ${REMOVED[id] ?? '(unknown)'}`).join(', '));
      for (const id of Object.keys(REMOVED)) assert.ok(!asked.includes(id), `${REMOVED[id]} (${id}) is still registered`);
      const missing = Object.keys(KEPT).filter(id => !asked.includes(id));
      assert.deepEqual(missing, [], 'a kept component was not asked about: ' + missing.map(id => KEPT[id]).join(', '));
      return {updateChecks: updateChecks.length, asked: asked.map(id => `${KEPT[id]} (${id})`)};
    })());
    ok('NO_COMPONENT_DOWNLOAD_HOST_IS_REACHED_ON_A_START', await (async () => {
      const reached = hits.filter(h => COMPONENT_DOWNLOAD_HOSTS.includes(h.host));
      assert.deepEqual(reached, [], 'a download host was reached: ' + JSON.stringify(reached.slice(0, 5)));
      const google = hits.filter(h => h.host === 'www.google.com');
      return {mappedToTheLoopbackServer: DOWNLOAD_HOSTS, componentDownloadHostRequests: 0, checksRecorded: updateChecks.length,
        wwwGoogleComConnections: {count: google.length, note: 'not a component download host: the default search engine\'s address (see googleRequestsInTheNetLog); a TLS connection to it is seen only because it is mapped to the loopback logger'}};
    })());
    const folders = await readdir(profile.udd);
    for (const dir of OLD_FOLDERS) assert.ok(!folders.includes(dir), `the old folder ${dir} was not deleted`);
    assert.ok(folders.includes(KEPT_FOLDER), 'the folder of a kept component was deleted');
    ok('FILES_AN_EARLIER_START_DOWNLOADED_ARE_DELETED_AND_A_KEPT_COMPONENTS_ARE_NOT', {deleted: OLD_FOLDERS, kept: KEPT_FOLDER});

    const tab = await H.openTab(browser, 'chrome://components/');
    await sleep(2000);
    const rows = (await tab.eval(READ)).sort();
    await tab.close();
    ok('CHROME_COMPONENTS_SHOWS', {rows, count: rows.length});

    // The control for the check above: a page that asks for the real name of a download host is seen by the logger, by that name.
    const control = await H.openTab(browser, `http://127.0.0.1:${PORT}/probe.html`);
    const controlAt = Date.now();
    await control.eval(`fetch('https://edgedl.me.gvt1.com/control', {mode: 'no-cors'}).catch(() => 0); 'asked'`);
    await sleep(3000);
    const seenByName = hits.filter(h => h.at >= controlAt && h.host === 'edgedl.me.gvt1.com');
    assert.ok(seenByName.length > 0, 'a request for edgedl.me.gvt1.com was not seen by the logger: it could not have seen a download');
    ok('THE_CONTROL_A_REQUEST_FOR_edgedl.me.gvt1.com_IS_SEEN_BY_THE_LOGGER', {connections: seenByName.length, nameSeenIn: seenByName[0].tls ? 'a TLS handshake (server_name)' : 'the Host header'});
    await control.close();

    // What a page is offered: nothing of the built-in AI.
    const page = await H.openTab(browser, `http://127.0.0.1:${PORT}/probe.html`);
    const exposed = await page.eval(`(() => { const out = {}; for (const api of ${JSON.stringify(APIS)}) out[api] = api in self;
      const S = self.SpeechRecognition || self.webkitSpeechRecognition; out.speechInstall = !!S && 'install' in S; out.speechAvailable = !!S && 'available' in S;
      out.ai = 'ai' in self; return out; })()`);
    assert.deepEqual(Object.entries(exposed).filter(([, v]) => v).map(([k]) => k), [], 'a page is offered built-in AI: ' + JSON.stringify(exposed));
    ok('A_PAGE_IS_OFFERED_NO_AI', exposed);
    const before = new Set(updateChecks.flatMap(c => c.apps));
    const asked = Date.now();
    await sleep(8000);
    const after = new Set(updateChecks.filter(c => c.at >= asked).flatMap(c => c.apps));
    assert.deepEqual([...after].filter(id => !before.has(id)), [], 'a page raised a component');
    await page.close();

    // A scanned PDF, opened with no click and no setting, raises no component.
    const viewer = await H.openTab(browser, `http://127.0.0.1:${PORT}/scan.pdf`);
    const pdfAt = Date.now();
    await sleep(20000);
    const raised = [...new Set(updateChecks.filter(c => c.at >= pdfAt).flatMap(c => c.apps))].filter(id => !KEPT[id]);
    assert.deepEqual(raised, [], 'opening a scanned PDF raised a component: ' + raised.join(', '));
    const finalAsked = [...new Set(updateChecks.flatMap(c => c.apps))];
    assert.deepEqual(finalAsked.filter(id => !KEPT[id]), [], 'a component that is not kept was asked about: ' + finalAsked.filter(id => !KEPT[id]).join(', '));
    ok('A_SCANNED_PDF_REGISTERS_NO_COMPONENT', {updateChecksAfterwards: updateChecks.filter(c => c.at >= pdfAt).length});
    await viewer.close();
  } finally {
    await browser.stop();
  }
  const outside = await auditHosts(browser.netlog);
  ok('NOTHING_BUT_THE_LOOPBACK_SERVER_WAS_REACHED', outside);
  details.googleRequestsInTheNetLog = await googleRequests(browser.netlog);
  await H.removeProfile(profile);

  await writeFile(reportPath, JSON.stringify({pass: true, date: new Date().toISOString(), checks, details, secondsRun: Math.round((Date.now() - startedAt) / 1000),
    scope: 'Headed test copy with invisible windows, one synthetic Profile, the component updater on and pointed at a loopback server that records each check and answers nothing the ' +
      'browser would believe (every real response carries a signature only the real server can make). It shows which components the browser asks about, that in a start with no network no ' +
      'connection is made to a component download host, and that the logger can see such a connection (a page asks for the real name). It does not show what a real update server ' +
      'would offer, or what a component that is not kept would do (it is not registered). Not covered: Live Caption and its speech component, Reading mode, a screen reader on a ' +
      'scanned PDF, other platforms.'}, null, 2) + '\n');
  console.log(checks.join('\n'));
} catch (error) {
  await writeFile(reportPath, JSON.stringify({pass: false, date: new Date().toISOString(), checks, details, error: String(error.stack || error)}, null, 2) + '\n').catch(() => {});
  throw error;
} finally {
  server.closeAllConnections?.();
  server.close();
  await rm(work, {recursive: true, force: true, maxRetries: 3}).catch(() => {});
}

// The addresses on www.google.com the browser asked for (path only, no query), from its NetLog: to say what the connections to that host were.
async function googleRequests(path) {
  const {readFile} = await import('node:fs/promises');
  const text = await readFile(path, 'utf8').catch(() => '');
  const counts = {};
  for (const m of text.matchAll(/"url":"https:\/\/www\.google\.com(\/[^"?#]*)/g)) counts[m[1]] = (counts[m[1]] || 0) + 1;
  return counts;
}

// The host names the browser asked to resolve that the rules did not map to this computer (the names that fail are logged as "~notfound": counted, not listed).
async function auditHosts(path) {
  const {readFile} = await import('node:fs/promises');
  const text = await readFile(path, 'utf8').catch(() => '');
  const names = new Set();
  let refused = 0;
  for (const m of text.matchAll(/"host":"([^"]+)"/g)) {
    const name = m[1].replace(/^[a-z]+:\/\//, '').replace(/:\d+$/, '').replace(/^\[(.*)\]$/, '$1');
    if (name === '~notfound') refused += 1; else names.add(name);
  }
  const allowed = new Set(['update.test', ...DOWNLOAD_HOSTS, '127.0.0.1', 'localhost']);
  const outside = [...names].filter(n => !allowed.has(n) && !/^[0-9a-f:.]+$/.test(n));
  assert.deepEqual(outside, [], 'the browser asked to resolve a host the fixture does not name: ' + outside.join(', '));
  return {namesResolved: [...names].sort(), lookupsTheResolverRefused: refused};
}
