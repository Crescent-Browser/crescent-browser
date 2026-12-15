// Copyright 2026 Crescent Authors. MIT License.
// What the stock subresource filter component downloads in this build.
//
//   node components.mjs local                  nothing leaves the computer: the updater is pointed at a loopback server, and
//                                              the update check it would send is recorded
//   node components.mjs real --allow a,b,...   the real update service, with only those hosts resolvable; the browser is
//                                              left alone with default timing, then chrome://components is read
//   [--seconds 600] [--check]                  how long to leave it; --check also presses "Check for update" for the
//                                              subresource filter on chrome://components
import {readFile, readdir, stat} from 'node:fs/promises';
import {join} from 'node:path';
import {createProfile, startServer, resolverRules, launch, openTab, removeProfile, auditNetlog, save, log, sleep, sha256} from './harness.mjs';

const [mode, ...rest] = process.argv.slice(2);
const option = (name, fallback) => rest.includes(name) ? rest[rest.indexOf(name) + 1] : fallback;
const allow = option('--allow', '').split(',').filter(Boolean);
const seconds = Number(option('--seconds', mode === 'local' ? '30' : '420'));
const manual = rest.includes('--check');
const FILTER_ID = 'gcmjkmgdlgnkkcocmoeiminaijmmjnii';
const requests = [];

const server = await startServer((host, url, req) => {
  if (host !== 'update.test') return null;
  const chunks = [];
  req.on('data', c => chunks.push(c));
  req.on('end', () => requests.push({method: req.method, path: url.pathname, query: url.search.replace(/cup2key=[^&]*/, 'cup2key=<nonce>').replace(/cup2hreq=[^&]*/, 'cup2hreq=<hash>'),
    headers: req.headers, body: Buffer.concat(chunks).toString('utf8')}));
  return {status: 503, body: 'recorded, not answered'};
});
const resolver = resolverRules({port: server.port, testHosts: ['*.test'], allow: mode === 'real' ? allow : []});
const profile = await createProfile(`components-${mode}`);
const switches = mode === 'local' ? [`--component-updater=url-source=http://update.test/service/update2/json,initial-delay=2`] : [];
const browser = await launch(profile, {resolver, background: false, componentUpdates: true, extraArgs: switches, netlogName: 'components'});
const report = {mode, allowedHosts: mode === 'real' ? allow : [], seconds, manualCheck: manual, switches: switches.map(s => s.replace(String(server.port), '<port>'))};

async function componentsPage() {
  const tab = await openTab(browser, 'chrome://components/');
  await sleep(2000);
  return tab;
}
const READ = `(() => { const rows = []; const walk = root => { for (const e of root.querySelectorAll('*')) { if (e.shadowRoot) walk(e.shadowRoot);
  if (e.classList?.contains('component')) rows.push(e.innerText.replace(/\\s+/g, ' ').trim()); } }; walk(document);
  return rows.length ? rows : [document.body.innerText.slice(0, 6000)]; })()`;
const timeline = [];

// The Profile folder's component folders, with versions and file sizes.
async function onDisk() {
  const out = {};
  const walk = async (dir, depth) => {
    for (const entry of await readdir(dir, {withFileTypes: true}).catch(() => [])) {
      const path = join(dir, entry.name);
      if (entry.isDirectory()) { if (depth < 4) await walk(path, depth + 1); }
      else out[path.slice(profile.udd.length + 1)] = (await stat(path)).size;
    }
  };
  await walk(join(profile.udd, 'Subresource Filter'), 0);
  return out;
}

// Every component download the NetLog saw: the address, the answer's status and size.
async function downloads(file) {
  let text = await readFile(file, 'utf8');
  let parsed;
  try { parsed = JSON.parse(text); } catch { parsed = JSON.parse(text.slice(0, text.lastIndexOf('},\n') + 1) + ']}'); }
  const types = Object.fromEntries(Object.entries(parsed.constants.logEventTypes).map(([k, v]) => [v, k]));
  const sources = new Map();
  for (const e of parsed.events) {
    const type = types[e.type], q = e.params || {};
    const entry = sources.get(e.source.id) || {};
    if (type === 'URL_REQUEST_START_JOB' && q.url) Object.assign(entry, {url: q.url, method: q.method});
    if (type === 'HTTP_TRANSACTION_READ_RESPONSE_HEADERS' && q.headers) {
      entry.status = q.headers[0];
      entry.length = Number(q.headers.find(h => /^content-length:/i.test(h))?.split(':')[1]?.trim()) || entry.length;
    }
    sources.set(e.source.id, entry);
  }
  return [...sources.values()].filter(x => x.url && /gvt1|dl\.google|google\.com\/dl|update\.googleapis|update\.test/.test(x.url))
    .map(x => ({...x, url: x.url.replace(/(cup2key|cup2hreq)=[^&]*/g, '$1=<>')}));
}

try {
  const tab = await componentsPage();
  report.atStart = await tab.eval(READ);
  const started = Date.now();
  if (manual) {
    await sleep(3000);
    report.clicked = await tab.eval(`(() => { const walk = root => { for (const e of root.querySelectorAll('*')) { if (e.shadowRoot) { const f = walk(e.shadowRoot); if (f) return f; }
      if (e.classList?.contains('component') && e.innerText.includes('Subresource Filter Rules')) { const b = [...e.querySelectorAll('button')].find(b => /check/i.test(b.innerText));
        if (b) { b.click(); return b.innerText; } } } return null; }; return walk(document); })()`, {userGesture: true});
  }
  let seen = '';
  while (Date.now() - started < seconds * 1000) {
    await sleep(Math.min(10000, seconds * 1000));
    const files = await onDisk();
    const summary = JSON.stringify(files);
    if (summary !== seen) { timeline.push({afterSeconds: Math.round((Date.now() - started) / 1000), files}); seen = summary; await log(`components ${mode}: files changed at ${timeline.at(-1).afterSeconds} s`); }
  }
  await tab.close();
  const again = await componentsPage();
  report.atEnd = await again.eval(READ);
  await again.close();
  report.timeline = timeline;
  report.files = await onDisk();
  const manifests = Object.keys(report.files).filter(f => f.endsWith('manifest.json'));
  report.manifests = {};
  for (const f of manifests) report.manifests[f] = JSON.parse(await readFile(join(profile.udd, f), 'utf8'));
  report.hashes = {};
  for (const f of Object.keys(report.files)) report.hashes[f] = await sha256(join(profile.udd, f));
  const license = Object.keys(report.files).find(f => /LICENSE/i.test(f));
  if (license) report.licenceHead = (await readFile(join(profile.udd, license), 'utf8')).slice(0, 600);
  const prefs = JSON.parse(await readFile(join(profile.udd, 'Local State'), 'utf8'));
  report.localState = {subresource_filter: prefs.subresource_filter ?? null, component: prefs.updateclientdata?.apps?.[FILTER_ID] ?? null};
  report.componentFolders = (await readdir(profile.udd)).sort();
} catch (error) {
  report.error = String(error.stack || error);
}
await browser.stop();
report.netlog = await auditNetlog(browser.netlog);
report.downloads = await downloads(browser.netlog);
// What the update client asked each allowed host (paths only): from the NetLog's requests.
if (mode === 'local') report.updateRequests = requests;
await removeProfile(profile);
await server.close();
await save(`components-${mode}${manual ? '-check' : ''}${option('--tag', '')}.json`, report);
await log(`components ${mode} done`);
