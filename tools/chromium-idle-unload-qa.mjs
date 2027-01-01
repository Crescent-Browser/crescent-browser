#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Live check of what the browser unloads on its own (docs/plans/memory.md, stages 2a and 2c), in a test copy with a new Profile.
//
//   node tools/chromium-idle-unload-qa.mjs [<browser executable>] [<result.json>]
//
// Opens pins and Today tabs on loopback sites, then asks for urgent unloads through chrome://discards, which skips only the ten-minute wait after a tab was last seen.
// Idle pins and tabs must go; the open page, a page with typed text, a page that asks before leaving (itself, or a frame in it) and a page with a Peek over it must stay. An unloaded pin keeps its
// place, title and last-used time, and loads again when it is opened. The Memory Saver starting values are read from the browser as well.
import assert from 'node:assert/strict';
import {mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, onlyLocalHosts, removeAfterExit} from './chromium-test-process.mjs';

const sleep = ms => new Promise(r => setTimeout(r, ms));
const app = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3];

// name, pinned, whether an urgent unload must take it
const PAGES = [
  {name: 'pin-idle', pinned: true, goes: true},
  {name: 'pin-idle-two', pinned: true, goes: true},
  {name: 'pin-typed', pinned: true, goes: false},
  {name: 'pin-asks', pinned: true, goes: false},
  {name: 'pin-peek', pinned: true, goes: false},
  // The prompt is a frame's of the same origin, and the gesture is in the page around it.
  {name: 'pin-frame-asks', pinned: true, goes: false},
  {name: 'pin-frame-unused', pinned: true, goes: true},
  {name: 'today-idle', pinned: false, goes: true},
  {name: 'today-typed', pinned: false, goes: false},
  {name: 'today-open', pinned: false, goes: false},
];
const ASKS = '<script>addEventListener("beforeunload", e => { e.preventDefault(); e.returnValue = "x"; });</script>';
const loads = {};
const server = createServer((req, res) => {
  const host = String(req.headers.host).split('.')[0];
  if (req.url === '/frame') { res.writeHead(200, {'content-type': 'text/html'}); return res.end('<!doctype html>' + ASKS); }
  if (req.url !== '/') { res.writeHead(404); return res.end(); }
  loads[host] = (loads[host] || 0) + 1;
  res.writeHead(200, {'content-type': 'text/html', 'cache-control': 'no-store'});
  res.end(`<!doctype html><title>${host}</title><body style="margin:0"><input id="text" style="position:absolute;left:40px;top:40px;width:200px;height:40px">`
    + `<a id="out" href="http://elsewhere.test:${server.address().port}/" style="position:absolute;left:40px;top:140px;width:200px;height:60px;background:#ddd">Elsewhere</a>`
    + (host.includes('-frame-') ? '<iframe src="/frame" style="position:absolute;left:40px;top:240px;width:200px;height:60px"></iframe>' : '')
    + (host === 'pin-asks' ? ASKS : ''));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const urlOf = name => `http://${name}.test:${server.address().port}/`;

const work = await mkdtemp(join(tmpdir(), 'crescent-idle-unload-'));
const data = join(work, 'data');
const extension = join(work, 'extension');
await mkdir(join(data, 'Default'), {recursive: true});
await mkdir(extension);
// chrome://discards is a debugging page, off unless Local State says otherwise.
await writeFile(join(data, 'Local State'), JSON.stringify({internal_only_uis_enabled: true}));
await writeFile(join(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'Idle unload QA', version: '0.0.1', permissions: ['tabs'], background: {service_worker: 'worker.js'}}));
await writeFile(join(extension, 'worker.js'), 'chrome.runtime.onInstalled.addListener(() => {});');
await writeFile(join(extension, 'page.html'), '<!doctype html><title>qa</title>');

// Behind another window the pages would never have been seen, and a page nobody has seen yet counts as visible: a covered window counts as shown here.
const browser = launchTestBrowser(app, data, extension, 'Default', [onlyLocalHosts(['MAP *.test 127.0.0.1']), '--disable-backgrounding-occluded-windows']);
const report = {app, rounds: 0, pages: {}};
let client;
let failed;
try {
  let port;
  for (let i = 0; i < 150 && !port; ++i) {
    port = await readFile(join(data, 'DevToolsActivePort'), 'utf8').then(t => t.trim().split('\n'), () => null);
    if (!port) await Promise.race([sleep(200), browser.exited.then(e => { throw new Error(JSON.stringify(e)); })]);
  }
  assert.ok(port, 'the browser gave no debugging port');
  client = await connectCDP(`ws://127.0.0.1:${port[0]}${port[1]}`);
  const targets = async () => (await client.send('Target.getTargets')).targetInfos;
  const attach = async targetId => (await client.send('Target.attachToTarget', {targetId, flatten: true})).sessionId;
  // Never as a user gesture: that would count as the person using the page, which may then ask before leaving.
  const evaluate = async (expression, sessionId) => {
    const {result, exceptionDetails} = await client.send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, sessionId);
    if (exceptionDetails) throw new Error(exceptionDetails.exception?.description ?? exceptionDetails.text);
    return result.value;
  };
  const click = async (sessionId, x, y, modifiers = 0) => {
    for (const type of ['mousePressed', 'mouseReleased'])
      await client.send('Input.dispatchMouseEvent', {type, x, y, button: 'left', clickCount: 1, modifiers}, sessionId);
  };

  let worker;
  for (let i = 0; i < 50 && !worker; ++i) {
    worker = (await targets()).find(t => t.type === 'service_worker' && t.url.endsWith('/worker.js'));
    if (!worker) await sleep(200);
  }
  assert.ok(worker, 'the fixture extension did not start');
  // The extension's own page, in a tab, keeps its API at hand whether its worker sleeps or not. It is a Today tab, and never one of the pages judged below.
  const extensionPage = await client.send('Target.createTarget', {url: new URL('page.html', worker.url).href, background: true});
  const api = await attach(extensionPage.targetId);
  const tabs = async () => JSON.parse(await evaluate('chrome.tabs.query({}).then(t => JSON.stringify(t))', api));
  const tabOf = async name => (await tabs()).find(t => (t.url || t.pendingUrl || '').startsWith(`http://${name}.test`));

  for (const page of PAGES) {
    const {targetId} = await client.send('Target.createTarget', {url: urlOf(page.name)});
    const session = await attach(targetId);
    for (let i = 0; i < 50 && await evaluate('document.readyState + document.title', session) !== `complete${page.name}`; ++i) await sleep(100);
    if (page.pinned) await evaluate(`chrome.tabs.update(${(await tabOf(page.name)).id}, {pinned: true}).then(() => 1)`, api);
    await client.send('Page.bringToFront', {}, session);
    await sleep(400);
    if (page.name.endsWith('-typed')) {
      await click(session, 100, 60);
      await client.send('Input.insertText', {text: 'not saved anywhere'}, session);
    } else if (page.name === 'pin-asks' || page.name === 'pin-frame-asks') {
      await click(session, 400, 400);                   // a page may only ask after the person has used it
    } else if (page.name === 'pin-peek') {
      await click(session, 100, 170);                   // a link to another site, from a pin, opens over it
      for (let i = 0; i < 40 && !loads.elsewhere; ++i) await sleep(100);
      assert.ok(loads.elsewhere, 'the link opened nothing');
      assert.ok((await tabOf('pin-peek')), 'the pin went to the other site');
      assert.equal(await tabOf('elsewhere'), undefined, 'the link opened a tab, not a Peek');
    }
    await sleep(300);
    await client.send('Target.detachFromTarget', {sessionId: session});   // a page with a debugger on it is never unloaded
  }

  // The starting values, as Settings reads them.
  const settings = await client.send('Target.createTarget', {url: 'chrome://settings/performance', newWindow: true, background: true});
  const settingsSession = await attach(settings.targetId);
  await sleep(1500);
  const pref = name => evaluate(`chrome.settingsPrivate.getPref(${JSON.stringify(name)}).then(p => p.value)`, settingsSession);
  report.memorySaver = await pref('performance_tuning.high_efficiency_mode.state');
  report.memorySaverMode = await pref('performance_tuning.high_efficiency_mode.aggressiveness');
  await client.send('Target.closeTarget', {targetId: settings.targetId});

  const before = Object.fromEntries(await Promise.all(PAGES.map(async p => [p.name, await tabOf(p.name)])));
  const discards = await client.send('Target.createTarget', {url: 'chrome://discards', newWindow: true, background: true});
  const discardsSession = await attach(discards.targetId);
  await sleep(1500);
  const provider = `(await import('chrome://discards/discards.mojom-webui.js')).DetailsProvider.getRemote()`;
  const infos = async () => JSON.parse(await evaluate(`(async () => JSON.stringify((await ${provider}.getTabDiscardsInfo()).infos, (k, v) => typeof v === 'bigint' ? Number(v) : v))()`, discardsSession));
  for (; report.rounds < 14; ++report.rounds) {         // one page goes at a time, so more rounds than pages
    await evaluate(`(async () => { await ${provider}.discard(); return 1; })()`, discardsSession);
    await sleep(500);
  }
  const states = await infos();
  for (const page of PAGES) {
    const tab = await tabOf(page.name);
    const info = states.find(i => i.tabUrl.startsWith(`http://${page.name}.test`));
    report.pages[page.name] = {unloaded: tab?.discarded, pinned: tab?.pinned, title: tab?.title, sameLastUsed: tab?.lastAccessed === before[page.name].lastAccessed, reasons: info?.cannotDiscardReasons};
  }
  await client.send('Target.closeTarget', {targetId: discards.targetId});

  for (const page of PAGES) {
    const seen = report.pages[page.name];
    assert.equal(seen.unloaded, page.goes, `${page.name}: unloaded ${seen.unloaded}, expected ${page.goes} (${seen.reasons})`);
    assert.equal(seen.pinned, page.pinned, `${page.name}: pinned ${seen.pinned}`);
    assert.equal(seen.title, page.name, `${page.name}: its title is now ${seen.title}`);
    if (page.goes) assert.ok(seen.sameLastUsed, `${page.name}: unloading changed when it was last used`);
  }
  assert.equal(report.memorySaver, 2, 'Memory Saver is not on by default');
  assert.equal(report.memorySaverMode, 0, 'Memory Saver does not start at its longest delay');

  // Opening an unloaded pin loads the same page again, once.
  const loaded = loads['pin-idle'];
  const pin = await tabOf('pin-idle');
  await evaluate(`chrome.tabs.update(${pin.id}, {active: true}).then(() => 1)`, api);
  let again;
  for (let i = 0; i < 50; ++i) {
    again = await tabOf('pin-idle');
    if (again && !again.discarded && again.status === 'complete') break;
    await sleep(100);
  }
  report.reopened = {discarded: again.discarded, pinned: again.pinned, url: again.url, loads: loads['pin-idle'] - loaded};
  assert.deepEqual(report.reopened, {discarded: false, pinned: true, url: urlOf('pin-idle'), loads: 1});
  report.pass = true;
} catch (error) {
  failed = error;
  report.pass = false;
  report.error = String(error?.message ?? error);
} finally {
  client?.close();
  await browser.stop();
  server.closeAllConnections();
  server.close();
  report.cleaned = (await removeAfterExit(data)).removed;
  await rm(work, {recursive: true, force: true}).catch(() => {});
}
if (reportPath) await writeFile(reportPath, JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify(report, null, 2));
process.exit(failed ? 1 : 0);
