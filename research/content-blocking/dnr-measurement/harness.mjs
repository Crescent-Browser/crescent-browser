// Copyright 2026 Crescent Authors. MIT License.
// Shared harness of the declarativeNetRequest measurements (research, not product code).
//
// Every browser it starts gets a new synthetic Profile in a scratch folder, whose download folder is in that folder too, a mock
// keychain, no proxy, and a host resolver that fails every name except the ones the step lists (test hosts go to a loopback
// server). A NetLog of every run is kept in the scratch folder and audited for the hosts that were really reached.
//
//   CRESCENT_DNR_APP   the test browser's executable (inside "Crescent Browser.app/Contents/MacOS")
//   CRESCENT_DNR_WORK  a scratch folder this harness may fill and delete
import {spawn, execFile, execFileSync} from 'node:child_process';
import {createServer} from 'node:http';
import {appendFile, mkdir, readFile, rm, writeFile, access, readdir, rename, stat, statfs} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {join, resolve, basename} from 'node:path';
import {promisify} from 'node:util';

export const run = promisify(execFile);
export const sleep = ms => new Promise(r => setTimeout(r, ms));
// A time limit that does not by itself keep the script running once everything else is done.
const limit = ms => new Promise(r => setTimeout(r, ms).unref());

export function config() {
  const app = process.env.CRESCENT_DNR_APP;
  const work = process.env.CRESCENT_DNR_WORK;
  if (!app || !work) throw new Error('Set CRESCENT_DNR_APP and CRESCENT_DNR_WORK');
  return {app: resolve(app), work: resolve(work)};
}

// The owner's limit: stop everything when the disk has under 15 GiB free.
export async function checkDisk() {
  const s = await statfs(config().work);
  const free = Number(s.bavail) * Number(s.bsize) / 1024 ** 3;
  if (free < 15) throw new Error(`Free disk ${free.toFixed(1)} GiB is below 15 GiB: stopping`);
  return Number(free.toFixed(1));
}

// ------------------------------------------------------------------------------------------------------------------ Profile

export async function createProfile(name, {prefs = {}} = {}) {
  const root = join(config().work, 'profiles', `${name}-${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 6)}`);
  const udd = join(root, 'udd');
  const downloads = join(root, 'downloads');
  await mkdir(join(udd, 'Default'), {recursive: true});
  await mkdir(downloads, {recursive: true});
  const preferences = deepMerge({
    download: {default_directory: downloads, prompt_for_download: false, directory_upgrade: true},
    savefile: {default_directory: downloads},
    browser: {has_seen_welcome_page: true, check_default_browser: false},
    // The same neutral language for every run, so nothing about the computer's owner is sent where a step may reach the network.
    intl: {accept_languages: 'en-US,en', selected_languages: 'en-US,en'},
  }, prefs);
  await writeFile(join(udd, 'Default', 'Preferences'), JSON.stringify(preferences));
  // Secure DNS off, so no resolver outside the rules is ever used.
  await writeFile(join(udd, 'Local State'), JSON.stringify({dns_over_https: {mode: 'off'}}));
  await writeFile(join(udd, 'First Run'), '');
  return {root, udd, downloads};
}

function deepMerge(a, b) {
  const out = {...a};
  for (const [k, v] of Object.entries(b))
    out[k] = v && typeof v === 'object' && !Array.isArray(v) && a[k] && typeof a[k] === 'object' ? deepMerge(a[k], v) : v;
  return out;
}

// ------------------------------------------------------------------------------------------------------------------ Server

// A loopback server for every test host. `hits` records each request's Host header and path.
export async function startServer(routes = () => null) {
  const hits = [];
  const server = createServer((req, res) => {
    const host = (req.headers.host || '').split(':')[0];
    const url = new URL(req.url, `http://${host || 'localhost'}`);
    hits.push({at: Date.now(), host, path: url.pathname, query: url.search, method: req.method});
    const answer = routes(host, url, req) || defaultAnswer(url);
    res.writeHead(answer.status || 200, {
      'content-type': answer.type || 'text/plain', 'cache-control': 'no-store', 'access-control-allow-origin': '*',
      'timing-allow-origin': '*', ...(answer.headers || {}),
    });
    res.end(answer.body ?? '');
  });
  await new Promise(r => server.listen(0, '127.0.0.1', r));
  return {port: server.address().port, hits, close: () => new Promise(r => { server.closeAllConnections?.(); server.close(r); })};
}

const GIF = Buffer.from('R0lGODlhAQABAIAAAP///wAAACH5BAEAAAAALAAAAAABAAEAAAICRAEAOw==', 'base64');

function defaultAnswer(url) {
  const p = url.pathname;
  if (p.endsWith('.js')) return {type: 'text/javascript', body: 'window.__scripts=(window.__scripts||[]);window.__scripts.push(document.currentScript&&document.currentScript.src);'};
  if (p.endsWith('.gif') || p.endsWith('.png')) return {type: 'image/gif', body: GIF};
  if (p.endsWith('.css')) return {type: 'text/css', body: '/* ok */'};
  if (p.endsWith('.html')) return {type: 'text/html', body: '<!doctype html><title>frame</title><p>frame</p>'};
  return {type: 'text/plain', body: 'ok'};
}

// `--host-resolver-rules`: the listed patterns go to the loopback server (or, for `allow`, resolve normally); everything else
// fails to resolve.
export function resolverRules({port, testHosts = [], allow = []}) {
  const rules = testHosts.map(h => `MAP ${h} 127.0.0.1:${port}`);
  rules.push('MAP * ^NOTFOUND', 'EXCLUDE localhost', 'EXCLUDE 127.0.0.1');
  for (const host of allow) rules.push(`EXCLUDE ${host}`);
  return rules.join(', ');
}

// ------------------------------------------------------------------------------------------------------------------ Browser

export const BASE_FEATURES_OFF = ['SystemNotifications', 'MacAppCodeSignClone', 'MediaRouter', 'DialMediaRouteProvider',
  'HttpsUpgrades', 'HttpsFirstBalancedModeAutoEnable'];

export async function launch(profile, {
  headless = true, resolver, extraArgs = [], featuresOff = [], background = true, componentUpdates = false, url = 'about:blank',
  netlogName = 'netlog', env = {}, label = basename(profile.root), externalProviders = false,
} = {}) {
  const {app} = config();
  await checkDisk();
  if (!resolver) throw new Error('Every run needs host resolver rules');
  await rm(join(profile.udd, 'DevToolsActivePort'), {force: true});
  const netlog = join(profile.root, `${netlogName}-${Date.now().toString(36)}.json`);
  const args = [
    `--user-data-dir=${profile.udd}`, '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--no-proxy-server',
    `--download-default-directory=${profile.downloads}`, '--disable-breakpad', '--remote-debugging-port=0',
    '--remote-debugging-address=127.0.0.1', `--host-resolver-rules=${resolver}`, `--log-net-log=${netlog}`,
    '--net-log-capture-mode=Default', '--disable-sync',
    // --disable-default-apps also switches off the External Extensions folders, so runs that install from one leave it out.
    ...(externalProviders ? [] : ['--disable-default-apps']),
    `--disable-features=${[...BASE_FEATURES_OFF, ...featuresOff].join(',')}`,
    ...(background ? ['--disable-background-networking'] : []),
    ...(componentUpdates ? [] : ['--disable-component-update']),
    ...(headless ? ['--headless=new'] : []),
    ...extraArgs, ...(url ? [url] : []),
  ];
  const startedAt = Date.now();
  const startedHr = process.hrtime.bigint();
  // The executable is started directly, with a UTC clock and nothing else added but what a step asks for.
  const child = spawn(app, args, {detached: true, stdio: ['ignore', 'pipe', 'pipe'], env: {...process.env, TZ: 'UTC', ...env}});
  track(child);
  let output = '';
  const collect = d => { output = (output + d.toString()).slice(-400000); };
  child.stdout.on('data', collect);
  child.stderr.on('data', collect);
  let exitInfo = null;
  const exited = new Promise(r => child.once('exit', (code, signal) => { exitInfo = {code, signal}; r(exitInfo); }));
  let endpoint;
  const deadline = Date.now() + 90000;
  while (!endpoint) {
    if (exitInfo) throw new Error(`Browser exited before DevTools: ${JSON.stringify(exitInfo)}\n${output.slice(-3000)}`);
    if (Date.now() > deadline) { await killGroup(child.pid); throw new Error(`No DevTools endpoint\n${output.slice(-3000)}`); }
    try {
      const [port, path] = (await readFile(join(profile.udd, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      if (/^\d+$/.test(port) && path) endpoint = `ws://127.0.0.1:${port}${path}`;
    } catch {}
    if (!endpoint) await sleep(10);
  }
  const endpointMs = Number(process.hrtime.bigint() - startedHr) / 1e6;
  const cdp = await connect(endpoint);
  let stopped = false;
  const browser = {
    pid: child.pid, args, cdp, netlog, profile, startedAt, endpointMs, label,
    output: () => output, exited,
    async stop() {
      if (stopped) return;
      stopped = true;
      let clean = false;
      try { cdp.send('Browser.close').catch(() => {}); } catch {}
      clean = await Promise.race([exited.then(() => true), limit(15000).then(() => false)]);
      await killGroup(child.pid, clean);
      cdp.close();
      child.stdout.destroy();
      child.stderr.destroy();
      return clean;
    },
  };
  return browser;
}

// Every process group the harness starts is ended when the script ends, however it ends. Windows has no process groups: there it is the process and those under it.
const windows = process.platform === 'win32';
const started = new Set();
function signalGroup(pid, signal) {
  if (!windows) return process.kill(-pid, signal);
  if (signal === 0) return process.kill(pid, 0);
  execFileSync('taskkill', ['/PID', String(pid), '/T', '/F'], {stdio: 'ignore', windowsHide: true});
}
function track(child) {
  started.add(child.pid);
}
process.on('exit', () => {
  for (const pid of started) { try { signalGroup(pid, 'SIGKILL'); } catch {} }
});
for (const signal of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(signal, () => process.exit(1));

// Ends the process group this harness started (the browser is spawned detached, so its helpers share its group). Nothing is
// matched by name.
export async function killGroup(pid, polite = false) {
  const gone = async ms => {
    const end = Date.now() + ms;
    while (Date.now() < end) {
      try { signalGroup(pid, 0); } catch (e) { if (e.code === 'ESRCH') return true; }
      await sleep(100);
    }
    return false;
  };
  const forget = () => started.delete(pid);
  if (polite && await gone(5000)) return forget();
  try { signalGroup(pid, 'SIGTERM'); } catch {}
  if (await gone(5000)) return forget();
  try { signalGroup(pid, 'SIGKILL'); } catch {}
  if (await gone(3000)) forget();
}

// With CRESCENT_DNR_KEEP_NETLOGS=1, a Profile's NetLogs are moved to <work>/netlogs before it is deleted.
export async function removeProfile(profile) {
  if (process.env.CRESCENT_DNR_KEEP_NETLOGS) {
    const keep = join(config().work, 'netlogs');
    await mkdir(keep, {recursive: true});
    for (const name of await readdir(profile.root)) if (name.endsWith('.json')) await rename(join(profile.root, name), join(keep, `${basename(profile.root)}-${name}`));
  }
  // Chromium's helpers may still be writing for a moment after the browser exits.
  // (Windows: a file in use cannot be removed, which rm below tries again.)
  for (let i = 0; i < 20 && !windows; i++) {
    const {stdout} = await run('ps', ['-axww', '-o', 'args=']);
    if (!stdout.split('\n').some(l => l.includes(`--user-data-dir=${profile.udd}`))) break;
    await sleep(250);
  }
  await rm(profile.root, {recursive: true, force: true, maxRetries: 5, retryDelay: 300});
}

// ------------------------------------------------------------------------------------------------------------------ DevTools

export async function connect(endpoint) {
  const socket = new WebSocket(endpoint);
  await new Promise((r, j) => { socket.addEventListener('open', r, {once: true}); socket.addEventListener('error', j, {once: true}); });
  let id = 0;
  const pending = new Map();
  const listeners = new Set();
  socket.addEventListener('message', event => {
    const message = JSON.parse(event.data);
    if (message.id && pending.has(message.id)) {
      const {resolve: ok, reject} = pending.get(message.id);
      pending.delete(message.id);
      if (message.error) reject(new Error(`${message.error.message}${message.error.data ? ': ' + message.error.data : ''}`));
      else ok(message.result);
    } else if (message.method) {
      for (const l of listeners) l(message);
    }
  });
  socket.addEventListener('close', () => { for (const {reject} of pending.values()) reject(new Error('DevTools closed')); pending.clear(); });
  return {
    send(method, params = {}, sessionId, timeout = 120000) {
      return new Promise((ok, reject) => {
        const mine = ++id;
        const timer = setTimeout(() => { pending.delete(mine); reject(new Error(`Timeout: ${method}`)); }, timeout);
        pending.set(mine, {resolve: v => { clearTimeout(timer); ok(v); }, reject: e => { clearTimeout(timer); reject(e); }});
        socket.send(JSON.stringify({id: mine, method, params, ...(sessionId ? {sessionId} : {})}));
      });
    },
    on(listener) { listeners.add(listener); return () => listeners.delete(listener); },
    close() { try { socket.close(); } catch {} },
  };
}

// A tab (or background target) attached with its own flat session.
export async function openTab(browser, url = 'about:blank', {network = false, newWindow = false} = {}) {
  const {cdp} = browser;
  // DevTools answers before the browser's first window is there, and Chromium refuses a tab until it is.
  let targetId;
  for (const end = Date.now() + 30000; !targetId;) {
    try {
      ({targetId} = await cdp.send('Target.createTarget', {url: 'about:blank', newWindow}));
    } catch (e) {
      if (!e.message.includes('no browser is open') || Date.now() > end) throw e;
      await sleep(100);
    }
  }
  const {sessionId} = await cdp.send('Target.attachToTarget', {targetId, flatten: true});
  const requests = new Map();
  const consoleLines = [];
  const off = cdp.on(m => {
    if (m.sessionId !== sessionId) return;
    if (m.method === 'Network.requestWillBeSent') {
      const known = requests.get(m.params.requestId);
      // A redirect keeps the request id: keep the address first asked for, and where it was sent.
      if (known && m.params.redirectResponse) (known.redirects ||= []).push(m.params.request.url.replace(/\?secret=[^&]*/, ''));
      else requests.set(m.params.requestId, {url: m.params.request.url, type: m.params.type});
    }
    if (m.method === 'Network.loadingFailed' && requests.has(m.params.requestId))
      Object.assign(requests.get(m.params.requestId), {failed: m.params.errorText, blockedReason: m.params.blockedReason});
    if (m.method === 'Network.responseReceived' && requests.has(m.params.requestId))
      requests.get(m.params.requestId).status = m.params.response.status;
    if (m.method === 'Runtime.consoleAPICalled') consoleLines.push(m.params.args.map(a => a.value ?? a.description).join(' '));
  });
  await cdp.send('Page.enable', {}, sessionId);
  await cdp.send('Runtime.enable', {}, sessionId);
  if (network) await cdp.send('Network.enable', {}, sessionId);
  const tab = {
    targetId, sessionId, requests, consoleLines,
    async navigate(to, {wait = true, timeout = 60000} = {}) {
      let loaded;
      const done = new Promise(r => {
        loaded = cdp.on(m => { if (m.sessionId === sessionId && m.method === 'Page.loadEventFired') r(true); });
      });
      const result = await cdp.send('Page.navigate', {url: to}, sessionId);
      if (wait && !result.errorText) await Promise.race([done, limit(timeout)]);
      loaded();
      return result;
    },
    async eval(expression, {userGesture = false, timeout = 120000} = {}) {
      const r = await cdp.send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true, userGesture}, sessionId, timeout);
      if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
      return r.result.value;
    },
    send: (method, params) => cdp.send(method, params, sessionId),
    async close() { off(); await cdp.send('Target.closeTarget', {targetId}).catch(() => {}); },
  };
  if (url !== 'about:blank') await tab.navigate(url);
  return tab;
}

export async function waitFor(fn, {timeout = 30000, step = 100, what = 'condition'} = {}) {
  const end = Date.now() + timeout;
  let last;
  for (;;) {
    try { const v = await fn(); if (v) return v; } catch (e) { last = e; }
    if (Date.now() > end) throw new Error(`Timed out waiting for ${what}${last ? ': ' + last.message : ''}`);
    await sleep(step);
  }
}

// CDP's own "Load unpacked". Such an extension is removed again at the next start (CleanUpCdpInstalledExtensions), so the
// restart scenarios use external CRX installs instead.
export async function loadUnpacked(browser, path) {
  const start = process.hrtime.bigint();
  const {id} = await browser.cdp.send('Extensions.loadUnpacked', {path});
  return {id, ms: Number(process.hrtime.bigint() - start) / 1e6};
}

// A page of the extension, from which its chrome.declarativeNetRequest calls can be made.
export async function extensionPage(browser, id, path = 'probe.html') {
  const tab = await openTab(browser, `chrome-extension://${id}/${path}`);
  await waitFor(() => tab.eval(`typeof chrome !== 'undefined' && !!chrome.declarativeNetRequest`), {what: `extension page ${id}`});
  return tab;
}

export async function dnrState(tab) {
  return tab.eval(`(async () => {
    const d = chrome.declarativeNetRequest;
    return {enabled: await d.getEnabledRulesets(), available: await d.getAvailableStaticRuleCount()};
  })()`);
}

// chrome://extensions, whose developerPrivate and management APIs do what its switches do.
export async function extensionsPage(browser) {
  const tab = await openTab(browser, 'chrome://extensions/');
  await waitFor(() => tab.eval(`!!(chrome.developerPrivate && chrome.management)`), {what: 'chrome://extensions'});
  return tab;
}

// The Developer mode switch on chrome://extensions. (A value written into a Profile's Preferences before first launch is
// not kept: the preference is a protected one.)
export async function enableDeveloperMode(tab) {
  await tab.eval(`chrome.developerPrivate.updateProfileConfiguration({inDeveloperMode: true})`, {userGesture: true});
  return waitFor(() => tab.eval(`chrome.developerPrivate.getProfileConfiguration().then(c => c.inDeveloperMode)`), {what: 'Developer mode'});
}

export async function extensionsInfo(tab) {
  return tab.eval(`(async () => (await chrome.developerPrivate.getExtensionsInfo({includeDisabled: true, includeTerminated: true})).map(e => ({
    id: e.id, name: e.name, version: e.version, location: e.location, state: e.state, disableReasons: e.disableReasons,
    installWarnings: e.installWarnings, runtimeWarnings: e.runtimeWarnings, errors: (e.runtimeErrors || []).map(x => x.message),
    manifestErrors: (e.manifestErrors || []).map(x => x.message)})))()`);
}

export async function setExtensionEnabled(tab, id, enabled) {
  return tab.eval(`(async () => {
    try { await chrome.management.setEnabled(${JSON.stringify(id)}, ${enabled}); return 'ok'; }
    catch (e) { return 'error: ' + e.message; }
  })()`, {userGesture: true, timeout: 60000});
}

// ---------------------------------------------------------------------------------------------------------------- driver

// The in-process driver (drive.m) for the harness's own test browser: build it once, pass `driverEnv(dir)` to launch().
export async function buildDriver() {
  const out = join(config().work, 'bin', 'drive.dylib');
  await mkdir(join(config().work, 'bin'), {recursive: true});
  await run('xcrun', ['clang', '-dynamiclib', '-fobjc-arc', '-framework', 'AppKit', '-Wno-deprecated-declarations', '-o', out,
    new URL('./drive.m', import.meta.url).pathname], {timeout: 180000});
  return out;
}

export async function driver(dylib, name, {quiet = false} = {}) {
  const dir = join(config().work, 'drive', `${name}-${Date.now().toString(36)}`);
  await mkdir(dir, {recursive: true});
  let seq = 0;
  return {
    env: {DYLD_INSERT_LIBRARIES: dylib, CRSC_DNR_DRIVE: dir, ...(quiet ? {CRSC_DNR_QUIET: '1'} : {})},
    async send(verb, ...args) {
      const mine = ++seq;
      await writeFile(join(dir, 'cmd'), [mine, verb, ...args].join('\t'));
      return waitFor(() => readFile(join(dir, `out.${mine}`), 'utf8'), {timeout: 30000, step: 50, what: `driver ${verb}`});
    },
  };
}

// ------------------------------------------------------------------------------------------------------------------ CRX

// A CRX3 file's extension id, from the id signed into its header (field 10000, field 1).
export async function crxId(file) {
  const b = await readFile(file);
  if (b.toString('latin1', 0, 4) !== 'Cr24' || b.readUInt32LE(4) !== 3) throw new Error('Not a CRX3 file');
  const header = b.subarray(12, 12 + b.readUInt32LE(8));
  const fields = protoFields(header);
  const signed = fields.find(f => f.field === 10000);
  const id = protoFields(signed.data).find(f => f.field === 1).data;
  return [...id].map(x => String.fromCharCode(97 + (x >> 4)) + String.fromCharCode(97 + (x & 15))).join('');
}

function protoFields(buffer) {
  const out = [];
  let at = 0;
  const varint = () => { let v = 0n, s = 0n; for (;;) { const c = BigInt(buffer[at++]); v |= (c & 127n) << s; if (!(c & 128n)) return Number(v); s += 7n; } };
  while (at < buffer.length) {
    const key = varint();
    const field = Math.floor(key / 8), type = key % 8;
    if (type === 2) { const n = varint(); out.push({field, data: buffer.subarray(at, at + n)}); at += n; }
    else if (type === 0) out.push({field, value: varint()});
    else throw new Error('Unexpected protobuf wire type');
  }
  return out;
}

export async function sha256(file) { return createHash('sha256').update(await readFile(file)).digest('hex'); }

// Packs a folder with the browser's own --pack-extension and a throwaway key, which it deletes at once.
export async function packCrx(folder, key = null) {
  const {app, work} = config();
  const udd = join(work, 'pack-udd');
  await mkdir(udd, {recursive: true});
  const crx = `${folder}.crx`, pem = `${folder}.pem`;
  await rm(crx, {force: true});
  if (!key) await rm(pem, {force: true});
  const args = [`--user-data-dir=${udd}`, '--use-mock-keychain', '--no-first-run', '--headless=new', '--disable-breakpad',
    '--disable-background-networking', '--disable-component-update', '--no-proxy-server',
    '--host-resolver-rules=MAP * ^NOTFOUND', `--disable-features=${BASE_FEATURES_OFF.join(',')}`, `--pack-extension=${folder}`,
    ...(key ? [`--pack-extension-key=${key}`] : [])];
  const child = spawn(app, args, {detached: true, stdio: ['ignore', 'pipe', 'pipe']});
  track(child);
  let output = '';
  child.stdout.on('data', d => output += d);
  child.stderr.on('data', d => output += d);
  const done = await Promise.race([new Promise(r => child.once('exit', r)), limit(120000).then(() => 'timeout')]);
  await killGroup(child.pid);
  child.stdout.destroy(); child.stderr.destroy();
  await rm(udd, {recursive: true, force: true, maxRetries: 5, retryDelay: 300});
  try { await access(crx); } catch { throw new Error(`Packing failed (${done}): ${output.slice(-2000)}`); }
  return {crx, pem: key || pem, output: output.trim()};
}

// A persistent, offline install: the Profile's own "External Extensions" folder. The browser installs the CRX at start,
// disabled until the person (here: the harness, on chrome://extensions) enables it.
export async function addExternalCrx(profile, crx, version) {
  const id = await crxId(crx);
  const dir = join(profile.udd, 'External Extensions');
  await mkdir(dir, {recursive: true});
  await writeFile(join(dir, `${id}.json`), JSON.stringify({external_crx: crx, external_version: version}));
  return id;
}

// ------------------------------------------------------------------------------------------------------------------ NetLog

// Which hosts a run asked for, which answered, and every non-loopback address a socket tried to connect to.
export async function auditNetlog(file) {
  let text = await readFile(file, 'utf8');
  let log;
  try { log = JSON.parse(text); } catch {
    text = text.replace(/,\s*$/s, '');
    for (const tail of [']}', '}]}', '"}}]}']) { try { log = JSON.parse(text + tail); break; } catch {} }
    if (!log) log = JSON.parse(text.slice(0, text.lastIndexOf('},\n') + 1) + ']}');
  }
  const types = Object.fromEntries(Object.entries(log.constants.logEventTypes).map(([k, v]) => [v, k]));
  const sources = new Map();
  const addresses = new Map();
  const jobs = new Map(), resolved = new Map();
  for (const e of log.events) {
    const type = types[e.type], p = e.params || {};
    const s = sources.get(e.source.id) || {};
    // Names that reached the real resolver (only those the rules let through can), and their addresses.
    if (type === 'HOST_RESOLVER_MANAGER_JOB' && p.host) jobs.set(e.source.id, String(p.host).replace(/^\w+:\/\//, '').replace(/:\d+$/, ''));
    if (type === 'HOST_RESOLVER_SYSTEM_TASK' && p.address_list && jobs.has(e.source.id)) {
      const host = jobs.get(e.source.id);
      const list = resolved.get(host) || new Set();
      for (const a of p.address_list) list.add(a.replace(/:\d+$/, ''));
      resolved.set(host, list);
    }
    if (type === 'URL_REQUEST_START_JOB' && p.url) { s.url = p.url; s.method = p.method; }
    if (type === 'HTTP_TRANSACTION_READ_RESPONSE_HEADERS') s.response = true;
    if (p.net_error && p.net_error < 0 && s.url) s.error = p.net_error;
    sources.set(e.source.id, s);
    if (/^(TCP_CONNECT_ATTEMPT|UDP_CONNECT|TCP_CONNECT|UDP_BYTES_SENT)$/.test(type)) {
      for (const a of [p.address, p.remote_address, ...(p.address_list || [])].filter(x => typeof x === 'string')) {
        const entry = addresses.get(a) || {};
        entry[type] = (entry[type] || 0) + 1;
        addresses.set(a, entry);
      }
    }
    // A UDP socket's bytes carry no address: count them against the socket that connected.
    if (type === 'UDP_CONNECT' && p.address) sources.set(e.source.id, {...sources.get(e.source.id), udp: p.address});
    if (type === 'UDP_BYTES_SENT' && s.udp) {
      const entry = addresses.get(s.udp) || {};
      entry.udpBytesSent = (entry.udpBytesSent || 0) + (p.byte_count || 0);
      addresses.set(s.udp, entry);
    }
  }
  const hosts = {};
  for (const s of sources.values()) {
    if (!s.url || !/^(https?|wss?):/.test(s.url)) continue;
    const u = new URL(s.url);
    const h = hosts[u.hostname] ||= {requests: 0, answered: 0, errors: {}, paths: []};
    h.requests++;
    if (s.response) h.answered++;
    if (s.error) h.errors[s.error] = (h.errors[s.error] || 0) + 1;
    const path = u.pathname.split('/').slice(0, 4).join('/');
    if (h.paths.length < 12 && !h.paths.includes(path)) h.paths.push(path);
  }
  // Chromium checks for IPv6 by connecting a UDP socket to 2001:4860:4860::8888 without sending a byte; kept with its events so
  // that a reader can see that nothing was sent.
  const outsideAddresses = Object.fromEntries([...addresses].filter(([a]) => !/^(127\.|\[::1\]|0\.0\.0\.0|\[::\])/.test(a)));
  for (const [address, entry] of Object.entries(outsideAddresses)) {
    const bare = address.replace(/:\d+$/, '');
    const of = [...resolved].filter(([, list]) => list.has(bare) || list.has(`[${bare}]`)).map(([h]) => h);
    if (of.length) entry.resolvedFor = of;
  }
  return {hosts, resolvedOutside: [...resolved.keys()].sort(), outsideAddresses};
}

// ------------------------------------------------------------------------------------------------------------------ misc

export async function memory(pid) {
  const script = new URL('./memory.py', import.meta.url).pathname;
  const {stdout} = await run('python3', [script, String(pid)], {maxBuffer: 1 << 24});
  return JSON.parse(stdout);
}

export function summary(values) {
  const v = values.filter(x => typeof x === 'number' && Number.isFinite(x)).sort((a, b) => a - b);
  if (!v.length) return null;
  const q = p => { const i = (v.length - 1) * p, lo = Math.floor(i), hi = Math.ceil(i); return v[lo] + (v[hi] - v[lo]) * (i - lo); };
  const r = x => Math.round(x * 10) / 10;
  return {n: v.length, median: r(q(0.5)), q1: r(q(0.25)), q3: r(q(0.75)), min: r(v[0]), max: r(v[v.length - 1])};
}

// Scratch paths never reach a committed file.
export function scrub(value) {
  const {work} = config();
  let text = JSON.stringify(value, null, 2);
  const home = process.env.HOME;
  text = text.split(work).join('<work>').split(resolve(config().app, '../../..')).join('<app>');
  if (home) text = text.split(home).join('<home>');
  return text.replace(/\/private\/tmp\/[^"\s]*/g, '<tmp>').replace(/\/var\/folders\/[^"\s]*/g, '<tmp>');
}

export async function save(name, value) {
  const dir = join(config().work, 'results');
  await mkdir(dir, {recursive: true});
  const file = join(dir, name);
  await writeFile(file, scrub(value) + '\n');
  return file;
}

export async function log(line) {
  console.log(line);
  await appendFile(join(config().work, 'harness.log'), `${new Date().toISOString()} ${line}\n`);
}

export async function listDir(path) { try { return await readdir(path); } catch { return []; } }
export async function sizeOf(path) { try { return (await stat(path)).size; } catch { return null; } }
