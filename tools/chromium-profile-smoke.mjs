import {mkdir, mkdtemp, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {randomUUID} from 'node:crypto';
import {resolve} from 'node:path';
import {findTestBrowser, launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

const app = await findTestBrowser(process.argv[2]);
await mkdir('.cache', {recursive: true}); await mkdir('build', {recursive: true});
const directory = await mkdtemp(resolve('.cache/chromium-profiles-'));
const extension = resolve(directory, 'extension'); await mkdir(extension);
const token = randomUUID();
const cases = [
  {id: 'first-default', profile: 'Default', expected: null, write: 'alpha'},
  {id: 'second-profile', profile: 'Profile 1', expected: null, write: 'beta'},
  {id: 'reopened-default', profile: 'Default', expected: 'alpha', write: 'alpha'},
];
let current;
let deliver;
const server = createServer((request, response) => {
  if (request.url === `/case/${token}` && request.method === 'GET') {
    response.writeHead(200, {'content-type': 'application/json', 'cache-control': 'no-store'}).end(JSON.stringify(current));
  } else if (request.url === `/result/${token}` && request.method === 'POST') {
    let body = '';
    request.on('data', data => { body += data; if (body.length > 16384) request.destroy(); });
    request.on('end', () => {
      try { const result = JSON.parse(body); if (result.case === current.id) deliver(result); } catch { deliver({pass: false, error: 'Invalid fixture result'}); }
      response.writeHead(204).end();
    });
  } else response.writeHead(404).end();
});
await new Promise((r, reject) => { server.once('error', reject); server.listen(0, '127.0.0.1', r); });
const origin = `http://127.0.0.1:${server.address().port}`;
await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({
  manifest_version: 3, name: 'Crescent Profile isolation fixture', version: '0.0.1',
  permissions: ['cookies', 'storage'], host_permissions: [`${origin}/*`], background: {service_worker: 'worker.js'},
}));
await writeFile(resolve(extension, 'worker.js'), `
let running = false;
async function run() {
  if (running) return; running = true;
  const origin = ${JSON.stringify(origin)};
  let config;
  try {
    config = await (await fetch(origin + ${JSON.stringify(`/case/${token}`)})).json();
    const cookie = await chrome.cookies.get({url: origin, name: 'crescent-profile-fixture'});
    const storage = await chrome.storage.local.get('crescentProfileFixture');
    if ((cookie?.value ?? null) !== config.expected || (storage.crescentProfileFixture ?? null) !== config.expected) throw new Error('Profile cookie/storage state leaked or was lost');
    await chrome.cookies.set({url: origin, name: 'crescent-profile-fixture', value: config.write, expirationDate: Date.now()/1000 + 3600, sameSite: 'strict', httpOnly: true});
    await chrome.storage.local.set({crescentProfileFixture: config.write});
    await fetch(origin + ${JSON.stringify(`/result/${token}`)}, {method: 'POST', body: JSON.stringify({case: config.id, pass: true})});
  } catch (error) {
    await fetch(origin + ${JSON.stringify(`/result/${token}`)}, {method: 'POST', body: JSON.stringify({case: config?.id, pass: false, error: String(error)})});
  }
}
chrome.runtime.onStartup.addListener(run);
chrome.runtime.onInstalled.addListener(run);
run();
`);
const results = [];
let output = '';
try {
  for (const test of cases) {
    current = test;
    const result = new Promise(r => { deliver = r; });
    const browser = launchTestBrowser(app, resolve(directory, 'data'), extension, test.profile, [ONLY_LOCAL_HOSTS]);
    let timer;
    try {
      const observed = await Promise.race([result, browser.exited, new Promise(r => {
        timer = setTimeout(() => r({pass: false, error: 'Profile probe timed out'}), 30000);
      })]);
      results.push({...observed, profile: test.profile});
    } finally { clearTimeout(timer); await browser.stop(); output += browser.output(); }
    if (!results.at(-1).pass) break;
  }
} finally { server.closeAllConnections(); server.close(); }
const pass = results.length === 3 && results.every(r => r.pass);
// A passing run's Profiles are removed; a failing one is kept for a look.
const cleanup = pass ? await removeAfterExit(directory) : {removed: false};
const report = {pass, app, dataDirectory: directory, dataDirectoryRemoved: cleanup.removed,
  ...(cleanup.error ? {cleanupError: cleanup.error} : {}), results, date: new Date().toISOString()};
await writeFile('build/chromium-profile-runtime.log', output);
await writeFile('build/chromium-profile-runtime-result.json', JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify(report, null, 2));
if (!report.pass) process.exitCode = 1;
