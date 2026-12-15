// Full Chromium gate using only a fresh, task-owned Profile and local fixtures.
// This does not test Web Store installation or every extension API.
import {randomUUID} from 'node:crypto';
import {createServer} from 'node:http';
import {mkdir, mkdtemp, writeFile} from 'node:fs/promises';
import {resolve} from 'node:path';
import {findTestBrowser, launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

const prepareOnly = process.argv.includes('--prepare-only');
const requestedApp = process.argv.slice(2).find(arg => arg !== '--prepare-only');
const app = prepareOnly ? '' : await findTestBrowser(requestedApp);
await mkdir('.cache', {recursive: true});
await mkdir('build', {recursive: true});
const directory = await mkdtemp(resolve('.cache/chromium-runtime-'));
const extension = resolve(directory, 'extension');
await mkdir(extension);
const token = randomUUID();
let deliver;
const result = new Promise(r => { deliver = r; });
const server = createServer((request, response) => {
  if (request.method === 'POST' && request.url === `/result/${token}`) {
    let body = '';
    request.on('data', data => {
      body += data;
      if (body.length > 16384) request.destroy();
    });
    request.on('end', () => {
      try { deliver(JSON.parse(body)); } catch { deliver({pass: false, error: 'Invalid probe result'}); }
      response.writeHead(204).end();
    });
    return;
  }
  response.writeHead(200, {'content-type': 'text/html'});
  response.end('<!doctype html><title>Crescent native fixture</title><h1 id="probe">Local fixture</h1>');
});
if (!prepareOnly) {
  await new Promise((r, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', r);
  });
}
const origin = prepareOnly ? 'http://127.0.0.1:3000' : `http://127.0.0.1:${server.address().port}`;
await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({
  manifest_version: 3, name: 'Crescent native browser gate', version: '0.0.1',
  permissions: ['tabs', 'storage', 'scripting'],
  host_permissions: [`${origin}/*`], background: {service_worker: 'worker.js'},
  content_scripts: [{matches: [`${origin}/*`], js: ['content.js'], run_at: 'document_end'}],
}));
await writeFile(resolve(extension, 'content.js'), `document.getElementById('probe').dataset.extension = 'active';`);
await writeFile(resolve(extension, 'worker.js'), `
const origin = ${JSON.stringify(origin)};
const endpoint = origin + ${JSON.stringify(`/result/${token}`)};
async function loaded(id) {
  for (let attempt = 0; attempt < 100; ++attempt) {
    if ((await chrome.tabs.get(id)).status === 'complete') return;
    await new Promise(r => setTimeout(r, 100));
  }
  throw new Error('Fixture tab did not load');
}
async function run() {
  try {
    if (typeof chrome.tabs.createSplit !== 'function') throw new Error('Native split API unavailable');
    const window = await chrome.windows.create({url: origin + '/left', width: 1100, height: 800});
    const first = window.tabs[0];
    const second = await chrome.tabs.create({windowId: window.id, index: first.index + 1, url: origin + '/right'});
    await Promise.all([loaded(first.id), loaded(second.id)]);
    const splitId = await chrome.tabs.createSplit([first.id, second.id]);
    const tabs = await Promise.all([chrome.tabs.get(first.id), chrome.tabs.get(second.id)]);
    if (!Number.isInteger(splitId) || splitId < 0 || tabs.some(t => t.splitViewId !== splitId)) throw new Error('Split membership mismatch');
    for (const tab of tabs) {
      const execution = await chrome.scripting.executeScript({target: {tabId: tab.id}, func: () => document.getElementById('probe').dataset.extension});
      if (execution[0]?.result !== 'active') throw new Error('Content script missing in split pane');
    }
    await chrome.storage.local.set({crescentProbe: 'roundtrip'});
    if ((await chrome.storage.local.get('crescentProbe')).crescentProbe !== 'roundtrip') throw new Error('Storage roundtrip failed');
    await chrome.tabs.update(first.id, {url: origin + '/navigated'});
    await loaded(first.id);
    const after = await chrome.tabs.get(first.id);
    if (after.url !== origin + '/navigated' || after.splitViewId !== splitId) throw new Error('Tab navigation broke split');
    await fetch(endpoint, {method: 'POST', body: JSON.stringify({pass: true, checks: ['MV3 service worker', 'native two-pane split', 'content scripts in both panes', 'scripting API', 'extension storage', 'tab navigation in split']})});
  } catch (error) {
    await fetch(endpoint, {method: 'POST', body: JSON.stringify({pass: false, error: String(error)})});
  }
}
chrome.runtime.onInstalled.addListener(() => {});
run();
`);

if (prepareOnly) {
  console.log(JSON.stringify({directory, extension}));
  process.exit(0);
}

const browser = launchTestBrowser(app, resolve(directory, 'profile'), extension, 'Default', [ONLY_LOCAL_HOSTS]);
let timer;
let report;
try {
  report = await Promise.race([result, browser.exited, new Promise(r => {
    timer = setTimeout(() => r({pass: false, error: 'Native extension probe timed out'}), 45000);
  })]);
} finally {
  clearTimeout(timer);
  await browser.stop();
  server.closeAllConnections();
  server.close();
}
// A passing run's Profile is removed; a failing one is kept for a look.
const cleanup = report.pass ? await removeAfterExit(directory) : {removed: false};
report = {...report, app, dataDirectory: directory, dataDirectoryRemoved: cleanup.removed,
  ...(cleanup.error ? {cleanupError: cleanup.error} : {}), date: new Date().toISOString()};
await writeFile('build/chromium-runtime.log', browser.output());
await writeFile('build/chromium-runtime-result.json', JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify(report, null, 2));
if (!report.pass) process.exitCode = 1;
