#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Live check that a frozen page whose memory keeps growing, which Chromium discards without asking anyone, stays when it is in use
// (patch 0008, DiscardEligibilityPolicy). In a test copy with a new Profile; takes a few minutes, because Chromium measures memory once a minute.
//
//   node tools/chromium-frozen-unload-qa.mjs [<browser executable>] [<result.json>]
//
// Every background page freezes at once and a small growth is enough (feature parameters below). The pages are of one site in one process, where the
// open page fills memory, so they all grow. The idle one must go; a page that asks before leaving and a page with a Peek over it must stay.
import assert from 'node:assert/strict';
import {mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, onlyLocalHosts, removeAfterExit} from './chromium-test-process.mjs';

const sleep = ms => new Promise(r => setTimeout(r, ms));
async function until(what, check, seconds, every = 250) {
  for (const end = Date.now() + seconds * 1000; Date.now() < end; await sleep(every)) { const value = await check(); if (value) return value; }
  throw new Error(`timed out: ${what}`);
}
const app = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3];
const GOES = {idle: true, asks: false, peek: false};
let peekLoaded = false;
const server = createServer((req, res) => {
  const name = ['', 'grow', ...Object.keys(GOES)].find(known => req.url === `/${known}`);
  if (name === undefined) { res.writeHead(404); return res.end(); }
  if (String(req.headers.host).startsWith('elsewhere')) peekLoaded ||= name === '';
  res.writeHead(200, {'content-type': 'text/html', 'cache-control': 'no-store'});
  res.end(`<!doctype html><title>${name}</title><a href="http://elsewhere.test:${server.address().port}/" style="position:absolute;left:40px;top:140px;width:200px;height:60px;background:#ddd">Elsewhere</a>`
    + (name === 'asks' ? '<script>addEventListener("beforeunload", e => { e.preventDefault(); e.returnValue = "x"; });</script>' : ''));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const urlOf = name => `http://frozen.test:${server.address().port}/${name}`;

const work = await mkdtemp(join(tmpdir(), 'crescent-frozen-unload-'));
const data = join(work, 'data'), extension = join(work, 'extension');
await mkdir(join(data, 'Default'), {recursive: true});
await mkdir(extension);
await writeFile(join(data, 'Local State'), JSON.stringify({internal_only_uis_enabled: true}));   // for chrome://discards
await writeFile(join(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'Frozen unload QA', version: '0.0.1', permissions: ['tabs'], background: {service_worker: 'worker.js'}}));
await writeFile(join(extension, 'worker.js'), 'chrome.runtime.onInstalled.addListener(() => {});');
await writeFile(join(extension, 'page.html'), '<!doctype html><title>qa</title>');

const browser = launchTestBrowser(app, data, extension, 'Default', [
  // Behind another window the pages would never have been seen, and a page nobody has seen yet counts as visible: a covered window counts as shown here.
  '--disable-backgrounding-occluded-windows',
  onlyLocalHosts(['MAP *.test 127.0.0.1']), '--renderer-process-limit=1',
  '--enable-features=InfiniteTabsFreezing:num_protected_tabs/0/unfreeze_interval/1h,'
    + 'CPUMeasurementInFreezingPolicy:freezing_memory_growth_threshold_to_discard_kb/4096/freezing_visible_protection_time/1s',
]);
const report = {app, pages: {}};
let client, failed;
try {
  const port = await until('the debugging port', () => readFile(join(data, 'DevToolsActivePort'), 'utf8').then(t => t.trim().split('\n'), () => null), 30);
  client = await connectCDP(`ws://127.0.0.1:${port[0]}${port[1]}`);
  const attach = async targetId => (await client.send('Target.attachToTarget', {targetId, flatten: true})).sessionId;
  const evaluate = async (expression, sessionId) => {
    const {result, exceptionDetails} = await client.send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, sessionId);
    if (exceptionDetails) throw new Error(exceptionDetails.exception?.description ?? exceptionDetails.text);
    return result.value;
  };
  const click = async (sessionId, x, y) => {
    for (const type of ['mousePressed', 'mouseReleased']) await client.send('Input.dispatchMouseEvent', {type, x, y, button: 'left', clickCount: 1}, sessionId);
  };
  const open = async name => {
    const {targetId} = await client.send('Target.createTarget', {url: urlOf(name)});
    const session = await attach(targetId);
    await until(`${name} to load`, () => evaluate(`document.readyState === 'complete' && document.title === ${JSON.stringify(name)}`, session), 15, 100);
    await client.send('Page.bringToFront', {}, session);
    return session;
  };
  const worker = await until('the fixture extension', async () => (await client.send('Target.getTargets')).targetInfos.find(t => t.type === 'service_worker' && t.url.endsWith('/worker.js')), 15);
  const api = await attach((await client.send('Target.createTarget', {url: new URL('page.html', worker.url).href, background: true})).targetId);
  const tabs = async () => JSON.parse(await evaluate('chrome.tabs.query({}).then(t => JSON.stringify(t))', api));
  const tabOf = async name => (await tabs()).find(t => t.url === urlOf(name));

  for (const name of Object.keys(GOES)) {
    const session = await open(name);
    await evaluate(`chrome.tabs.update(${(await tabOf(name)).id}, {pinned: true}).then(() => 1)`, api);
    if (name === 'asks') await click(session, 400, 400);
    if (name === 'peek') {
      await sleep(500);                                   // the pin's rule for links to other sites applies once the tab is a pin
      await click(session, 100, 170);
      await until('the Peek', () => peekLoaded, 10);
      assert.ok(await tabOf('peek'), 'the pin went to the other site');
    }
    await client.send('Target.detachFromTarget', {sessionId: session});
  }
  const grow = await open('grow');
  const discards = await attach((await client.send('Target.createTarget', {url: 'chrome://discards', newWindow: true, background: true})).targetId);
  await until('chrome://discards', () => evaluate('document.readyState === "complete"', discards), 15);
  const infos = async () => JSON.parse(await evaluate(`(async () => JSON.stringify((await (await import('chrome://discards/discards.mojom-webui.js')).DetailsProvider.getRemote().getTabDiscardsInfo()).infos, (k, v) => typeof v === 'bigint' ? Number(v) : v))()`, discards));
  const stateOf = async () => Object.fromEntries((await infos()).map(i => [i.tabUrl.slice(urlOf('').length), i]));
  const FROZEN = 3;
  await until('every background page to freeze', async () => {
    const states = await stateOf();
    report.frozen = Object.fromEntries(Object.keys(GOES).map(n => [n, {state: states[n]?.state, why: states[n]?.cannotFreezeReasons}]));
    return Object.keys(GOES).every(n => states[n]?.state === FROZEN);
  }, 60, 1000);

  // Fill memory a little at a time, so that it grows after the first measurement whenever that comes, until the idle page has gone.
  await until('the idle page to be unloaded', async () => {
    await evaluate(`{ const part = new Uint8Array(24 << 20); for (let i = 0; i < part.length; i += 65536) crypto.getRandomValues(part.subarray(i, i + 65536)); (window.parts ??= []).push(part); window.parts.length; }`, grow);
    return (await tabOf('idle')).discarded;
  }, 240, 5000);
  // The others were looked at in the same pass, or are in the next one, a minute later.
  for (let i = 0; i < 13 && !(await tabOf('asks')).discarded && !(await tabOf('peek')).discarded; ++i) await sleep(5000);
  const states = await stateOf();
  for (const name of Object.keys(GOES)) report.pages[name] = {unloaded: (await tabOf(name)).discarded, state: states[name]?.state, discardReason: states[name]?.discardReason};
  for (const [name, goes] of Object.entries(GOES)) assert.equal(report.pages[name].unloaded, goes, `${name}: unloaded ${!goes}, expected ${goes}`);
  assert.equal(report.pages.idle.discardReason, 4, 'the idle page went for another reason than growing while frozen');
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
