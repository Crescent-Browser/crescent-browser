// Copyright 2026 Crescent Authors. MIT License.
// Everything the component updater fetches on a fresh, idle Profile: what the update service answers, every download (address,
// size, transport), every file each component puts in the Profile, and what chrome://components lists afterwards. A copy of the
// fetched component folders is kept in the scratch folder so their contents can be read. Network: the update service and one
// download host only. Stops if the Profile grows beyond 500 MB (an on-device AI model would).
//
//   node components_inventory.mjs [--seconds 900]
import {cp, mkdir, readFile, readdir, rm, stat} from 'node:fs/promises';
import {join} from 'node:path';
import {config, createProfile, resolverRules, launch, openTab, startServer, removeProfile, auditNetlog, checkDisk, save, log, sleep,
  sha256} from './harness.mjs';

const seconds = Number(process.argv.includes('--seconds') ? process.argv[process.argv.indexOf('--seconds') + 1] : 900);
const ALLOWED = ['update.googleapis.com', 'edgedl.me.gvt1.com'];
// Profile folders that are the browser's own, not components'.
const OWN = new Set(['Default', 'Crashpad', 'component_crx_cache', 'extensions_crx_cache', 'GraphiteDawnCache', 'GPUPersistentCache', 'ShaderCache',
  'GrShaderCache', 'segmentation_platform']);
const server = await startServer();
const profile = await createProfile('inventory');
const browser = await launch(profile, {resolver: resolverRules({port: server.port, testHosts: ['*.test'], allow: ALLOWED}), background: false,
  componentUpdates: true, netlogName: 'inventory', extraArgs: ['--net-log-capture-mode=Everything']});
const report = {allowedHosts: ALLOWED, seconds, timeline: []};

async function walk(dir, depth = 0, out = []) {
  for (const entry of await readdir(dir, {withFileTypes: true}).catch(() => [])) {
    const path = join(dir, entry.name);
    if (depth === 0 && (!entry.isDirectory() || OWN.has(entry.name))) continue;
    if (entry.isDirectory()) { if (depth < 6) await walk(path, depth + 1, out); }
    else if (entry.isFile()) out.push([path.slice(profile.udd.length + 1), (await stat(path)).size]);
  }
  return out;
}
async function total(dir) {
  let sum = 0;
  for (const entry of await readdir(dir, {withFileTypes: true}).catch(() => [])) {
    const path = join(dir, entry.name);
    if (entry.isDirectory()) sum += await total(path);
    else if (entry.isFile()) sum += (await stat(path).catch(() => ({size: 0}))).size;
  }
  return sum;
}
const READ = `(() => { const rows = []; const walk = root => { for (const e of root.querySelectorAll('*')) { if (e.shadowRoot) walk(e.shadowRoot);
  if (e.classList?.contains('component')) rows.push(e.innerText.replace(/\\s+/g, ' ').trim()); } }; walk(document); return rows; })()`;
async function listed() {
  const tab = await openTab(browser, 'chrome://components/');
  await sleep(2000);
  const rows = await tab.eval(READ);
  await tab.close();
  return rows;
}

try {
  report.atStart = await listed();
  const started = Date.now();
  let seen = '';
  while (Date.now() - started < seconds * 1000) {
    await sleep(15000);
    await checkDisk();
    const size = await total(profile.udd);
    const files = await walk(profile.udd);
    const key = JSON.stringify(files);
    if (key !== seen) {
      seen = key;
      report.timeline.push({afterSeconds: Math.round((Date.now() - started) / 1000), profileMiB: Math.round(size / 1048576 * 10) / 10,
        folders: [...new Set(files.map(([f]) => f.split('/')[0]))].sort()});
      await log(`inventory: ${files.length} component files, ${report.timeline.at(-1).profileMiB} MiB at ${report.timeline.at(-1).afterSeconds} s`);
    }
    if (size > 500 * 1048576) { report.stopped = `Profile grew to ${Math.round(size / 1048576)} MiB`; break; }
  }
  report.atEnd = await listed();
  report.profileMiB = Math.round(await total(profile.udd) / 1048576 * 10) / 10;
  report.files = {};
  for (const [file, size] of await walk(profile.udd)) report.files[file] = {bytes: size, sha256: await sha256(join(profile.udd, file))};
  report.manifests = {};
  for (const file of Object.keys(report.files).filter(f => f.endsWith('manifest.json') && !f.includes('_metadata')))
    report.manifests[file] = JSON.parse(await readFile(join(profile.udd, file), 'utf8'));
  const state = JSON.parse(await readFile(join(profile.udd, 'Local State'), 'utf8'));
  report.localState = {componentIds: Object.keys(state.updateclientdata?.apps || {}),
    onDeviceAi: state.optimization_guide ?? null};
} catch (error) {
  report.error = String(error.stack || error);
}
await browser.stop();

// The NetLog with bytes: every update-service answer, and every request to the download host.
const text = await readFile(browser.netlog, 'utf8');
let parsed;
try { parsed = JSON.parse(text); } catch { parsed = JSON.parse(text.slice(0, text.lastIndexOf('},\n') + 1) + ']}'); }
const types = Object.fromEntries(Object.entries(parsed.constants.logEventTypes).map(([k, v]) => [v, k]));
const sources = new Map();
for (const event of parsed.events) {
  const type = types[event.type], p = event.params || {};
  const entry = sources.get(event.source.id) || {body: [], sent: []};
  if (type === 'URL_REQUEST_START_JOB' && p.url) Object.assign(entry, {url: p.url, method: p.method});
  if (type === 'HTTP_TRANSACTION_READ_RESPONSE_HEADERS' && p.headers) {
    entry.status = p.headers[0];
    entry.length = Number(p.headers.find(h => /^content-length:/i.test(h))?.split(':')[1]?.trim()) || entry.length;
  }
  if (type === 'URL_REQUEST_JOB_FILTERED_BYTES_READ' && p.bytes && /update\.googleapis/.test(entry.url || '')) entry.body.push(Buffer.from(p.bytes, 'base64'));
  sources.set(event.source.id, entry);
}
report.downloads = [...sources.values()].filter(x => x.url && /gvt1\.com|dl\.google\.com|google\.com\/dl/.test(x.url))
  .map(({url, method, status, length}) => ({url, method, status: status ?? null, bytes: length ?? null}));
report.updateAnswers = [];
for (const x of sources.values()) {
  if (!x.url || !/update\.googleapis/.test(x.url) || !x.body.length) continue;
  const body = Buffer.concat(x.body).toString('utf8');
  try {
    const answer = JSON.parse(body.slice(body.indexOf('{'))).response;
    report.updateAnswers.push({protocol: answer.protocol, apps: (answer.apps || []).map(a => ({appid: a.appid, status: a.status,
      updatecheck: a.updatecheck && {status: a.updatecheck.status, nextversion: a.updatecheck.nextversion,
        pipelines: (a.updatecheck.pipelines || []).map(p => ({id: p.pipeline_id, operations: (p.operations || []).map(o => ({type: o.type,
          size: o.size, urls: (o.urls || []).map(u => u.url)}))}))}}))});
  } catch (error) { report.updateAnswers.push({unreadable: String(error.message), start: body.slice(0, 200)}); }
}
report.netlogOutside = (await auditNetlog(browser.netlog)).resolvedOutside;
const kept = join(config().work, 'components-fetched');
await rm(kept, {recursive: true, force: true});
await mkdir(kept, {recursive: true});
for (const name of new Set(Object.keys(report.files || {}).map(f => f.split('/')[0]))) await cp(join(profile.udd, name), join(kept, name), {recursive: true});
await removeProfile(profile);
await rm(browser.netlog, {force: true});
await server.close();
await save('components-inventory.json', report);
await log(`inventory done: ${report.error ? 'ERROR ' + report.error.split('\n')[0] : 'ok'}`);
