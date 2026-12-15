// Live check that a test browser launched with the shared offline flag (tools/chromium-test-process.mjs
// ONLY_LOCAL_HOSTS) never asks the network. A loopback server logs every request it gets; the page it serves
// asks for one name that the rules send to it and two names that no rule maps. The browser's own net log
// (--log-net-log) then says whether its host resolver was ever asked about those two names: with the rule
// "MAP * ^NOTFOUND" it never is (the request fails at once with ERR_NAME_NOT_RESOLVED); with a misspelt sentinel
// it is, because the spelling is read as a host name and handed to the resolver.
//   node tools/chromium-offline-rules-check.mjs [browser binary] [--misspelt] [--report file.json]
// --misspelt runs the same page under the old tilde spelling, to show what the check sees when the rule is wrong.
// Synthetic pages and a throwaway Profile only; headless; the loopback server is the only thing reached.
import assert from 'node:assert/strict';
import {createServer} from 'node:http';
import {mkdir, mkdtemp, readFile, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, onlyLocalHosts, removeAfterExit} from './chromium-test-process.mjs';

const args = process.argv.slice(2);
const misspelt = args.includes('--misspelt');
const reportAt = args.includes('--report') ? args[args.indexOf('--report') + 1] : null;
const browser = await findTestBrowser(args.find((a, i) => !a.startsWith('--') && args[i - 1] !== '--report'));
const pause = ms => new Promise(r => setTimeout(r, ms));

const requests = [];
const server = createServer((request, response) => {
  requests.push({host: request.headers.host, path: request.url});
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store',
    'access-control-allow-origin': '*'});
  response.end(request.url === '/' ? `<!doctype html><title>Offline probe</title><script>
    const results = [];
    const ask = async url => { try { await fetch(url, {mode: 'no-cors'}); results.push(url + ' reached'); }
                               catch (error) { results.push(url + ' failed'); } };
    Promise.all([ask('http://mapped-probe.test:${server.address().port}/mapped'),
                 ask('http://escape-probe-one.example/escape'),
                 ask('http://escape-probe-two.example:8080/escape')]).then(() => { window.probeResults = results; });
  </script>` : 'ok');
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const {port} = server.address();

// The flag as the tools write it, or with the old tilde (a deliberately wrong sentinel).
let flag = onlyLocalHosts([`MAP mapped-probe.test 127.0.0.1`]);
if (misspelt) flag = flag.replace('^NOTFOUND', '~NOTFOUND');
const directory = await mkdtemp(resolve(tmpdir(), 'crescent-offline-'));
await mkdir(resolve(directory, 'Default'));
await writeFile(resolve(directory, 'Default/Preferences'), JSON.stringify({
  download: {default_directory: resolve(directory, 'downloads'), prompt_for_download: false}}));
const netLog = resolve(directory, 'net-log.json');
const running = launchTestBrowser(browser, directory, null, 'Default', ['--headless=new',
  '--disable-features=MacAppCodeSignClone', flag, `--log-net-log=${netLog}`, '--net-log-capture-mode=Everything']);
let results = null;
try {
  let debugPort;
  for (let i = 0; i < 300 && !debugPort; i++, await pause(100))
    debugPort = (await readFile(resolve(directory, 'DevToolsActivePort'), 'utf8').catch(() => '')).split('\n')[0] || null;
  assert.ok(debugPort, 'The test browser did not open its debugger: ' + running.output().slice(-1500));
  let page;
  for (let i = 0; i < 100 && !page; i++, await pause(100)) {
    const targets = await fetch(`http://127.0.0.1:${debugPort}/json/list`).then(r => r.json()).catch(() => []);
    page = targets.find(t => t.type === 'page');
  }
  assert.ok(page, 'No page target');
  const cdp = await connectCDP(page.webSocketDebuggerUrl);
  await cdp.send('Page.enable');
  await cdp.send('Page.navigate', {url: `http://mapped-probe.test:${port}/`});
  for (let i = 0; i < 100 && !results; i++, await pause(100)) {
    const value = await cdp.send('Runtime.evaluate', {expression: 'JSON.stringify(window.probeResults || null)',
      returnByValue: true});
    results = JSON.parse(value.result.value);
  }
  cdp.close();
} finally {
  await running.stop();
  server.close();
}

// The net log is written as the browser exits. Count what its resolver was asked.
const log = JSON.parse(await readFile(netLog, 'utf8'));
const typeOf = Object.fromEntries(Object.entries(log.constants.logEventTypes).map(([name, id]) => [id, name]));
const resolverEvents = [];
for (const event of log.events) {
  const type = typeOf[event.type];
  if (!/^HOST_RESOLVER_(MANAGER_(REQUEST|JOB)|DNS_TASK|SYSTEM_TASK)/.test(type)) continue;
  const host = event.params?.host ?? event.params?.hostname ?? '';
  resolverEvents.push({type, host: String(host)});
}
const asked = names => resolverEvents.filter(e => names.some(n => e.host.includes(n)));
const summary = {
  flag, loopbackPort: port,
  pageResults: results,
  loopbackServerLog: requests,
  resolverEventsForEscapeNames: asked(['escape-probe']),
  resolverEventsForTheSentinelAsAHostName: asked(['NOTFOUND', 'notfound']),
  resolverEventsInAll: resolverEvents.length,
  resolverHostsInAll: [...new Set(resolverEvents.map(e => e.host))].sort(),
};
console.log(JSON.stringify(summary, null, 2));
if (reportAt) await writeFile(reportAt, JSON.stringify(summary, null, 2) + '\n');
const cleaned = await removeAfterExit(directory);
if (!cleaned.removed) console.log('Scratch folder left behind:', cleaned.error);

if (!misspelt) {
  // Only the mapped name (and the browser's own request for its icon) reached the loopback server.
  assert.deepEqual(requests.map(r => `${r.host}${r.path}`.replace(`:${port}`, '')).sort(),
    ['mapped-probe.test/', 'mapped-probe.test/favicon.ico', 'mapped-probe.test/mapped'],
    'the loopback server saw only the mapped name');
  assert.ok(results.some(r => r.includes('mapped-probe.test') && r.endsWith('reached')));
  assert.ok(results.filter(r => r.includes('escape-probe')).every(r => r.endsWith('failed')));
  assert.equal(summary.resolverEventsForEscapeNames.length, 0, 'the resolver was asked about an unmapped name');
  assert.equal(summary.resolverEventsForTheSentinelAsAHostName.length, 0, 'the sentinel reached the resolver');
  console.log('OFFLINE_RULES_PASS');
}
