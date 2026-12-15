// Task-owned command-bar fixture: synthetic pages in a temporary Profile.
// CDP cannot deliver browser shortcuts (DevTools key events skip browser
// accelerators) or observe native Views, so the bar itself is driven through
// background accessibility actions (Cua: File menu items, AX set-value/press,
// background keys). This script prepares state and asserts the resulting tabs.
//
//   node tools/chromium-command-bar-qa.mjs serve [browser-binary]
//   node tools/chromium-command-bar-qa.mjs state
//   node tools/chromium-command-bar-qa.mjs expect '{"pages":3,"visible":["/gamma"]}'
//   node tools/chromium-command-bar-qa.mjs stop
import {createServer} from 'node:http';
import {mkdtemp, mkdir, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import assert from 'node:assert/strict';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';

const receipt = resolve('build/crescent-command-bar-qa-fixture.json');
const pages = {
  '/alpha': 'Command Bar Alpha',
  '/beta': 'Command Bar Beta',
  '/gamma': 'Command Bar Gamma',
};

async function devtools(fixture) {
  const [port] = (await readFile(resolve(fixture.profile, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
  assert.match(port, /^\d+$/);
  return `http://127.0.0.1:${port}`;
}

// Page targets with their visibility (the active tab, or both split panes).
async function state(fixture) {
  const base = await devtools(fixture);
  const list = await (await fetch(`${base}/json/list`)).json();
  const result = [];
  for (const target of list.filter(t => t.type === 'page')) {
    let visibility = 'unknown';
    try {
      const page = await connectCDP(target.webSocketDebuggerUrl);
      const value = await page.send('Runtime.evaluate', {expression: 'document.visibilityState', returnByValue: true});
      visibility = value.result.value;
      page.close();
    } catch {}
    const url = new URL(target.url);
    const local = url.origin === fixture.origin;
    result.push({path: local ? url.pathname : null, scheme: url.protocol, title: local ? target.title : '', visibility});
  }
  return result;
}

const mode = process.argv[2] ?? 'serve';
if (mode === 'serve') {
  const directory = await mkdtemp(resolve(tmpdir(), 'crescent-command-bar-qa-'));
  const profile = resolve(directory, 'profile');
  const server = createServer((request, response) => {
    const title = pages[new URL(request.url, 'http://127.0.0.1').pathname];
    if (!title) { response.writeHead(204).end(); return; }
    response.writeHead(200, {'content-type': 'text/html;charset=utf-8', 'cache-control': 'no-store'});
    response.end(`<!doctype html><title>${title}</title><h1>${title}</h1>`);
  });
  await new Promise(r => server.listen(0, '127.0.0.1', r));
  const origin = `http://127.0.0.1:${server.address().port}`;
  // Both Profiles are synthetic; keep an empty peer for native isolation checks.
  for (const [key, name] of [['Default', 'Creation QA'], ['Profile 1', 'Creation QA Peer']]) {
    await mkdir(resolve(profile, key), {recursive: true});
    await writeFile(resolve(profile, key, 'Preferences'), JSON.stringify({
      profile: {name, using_default_name: false}, crescent: {theme: {id: 'afterglow'}, auto_archive_hours: 0},
    }));
  }
  await writeFile(resolve(profile, 'Local State'), JSON.stringify({profile: {info_cache: {
    Default: {name: 'Creation QA', is_using_default_name: false},
    'Profile 1': {name: 'Creation QA Peer', is_using_default_name: false},
  }}}));
  const app = await findTestBrowser(process.argv[3]);
  const browser = launchTestBrowser(app, profile, null, 'Default');
  // Report how the browser ended (a crash reports a signal), for teardown checks.
  browser.exited.then(result => console.log(JSON.stringify({browserExited: {code: result.code, signal: result.signal},
    crashMarkers: (browser.output().match(/(Received signal|CHECK failed|FATAL|DCHECK failed)[^\n]*/g) ?? []).slice(0, 5),
    ...(process.env.CRESCENT_QA_STACK ? {tail: browser.output().slice(browser.output().indexOf('FATAL'), browser.output().indexOf('FATAL') + 6000)} : {})})));
  const fixture = {directory, profile, origin, app};
  let base;
  for (let i = 0; i < 100 && !base; ++i) {
    try { base = await devtools(fixture); } catch { await new Promise(r => setTimeout(r, 200)); }
  }
  assert.ok(base, 'Browser did not expose its loopback debugger');
  const version = await (await fetch(`${base}/json/version`)).json();
  const root = await connectCDP(version.webSocketDebuggerUrl);
  // Two synthetic pages: Alpha (background) and Beta (active).
  for (const path of ['/alpha', '/beta'])
    await root.send('Target.createTarget', {url: origin + path});
  root.close();
  await writeFile(receipt, JSON.stringify(fixture, null, 2) + '\n');
  console.log(JSON.stringify({...fixture, ready: true}));
  const shutdown = async () => {
    await browser.stop();
    server.closeAllConnections();
    server.close();
    await rm(directory, {recursive: true, force: true});
    await rm(receipt, {force: true});
    process.exit(0);
  };
  for (const signal of ['SIGINT', 'SIGTERM']) process.on(signal, shutdown);
} else {
  const fixture = JSON.parse(await readFile(receipt, 'utf8'));
  assert.ok(fixture.directory.startsWith(resolve(tmpdir(), 'crescent-command-bar-qa-')));
  if (mode === 'state') {
    console.log(JSON.stringify(await state(fixture), null, 1));
  } else if (mode === 'expect') {
    const expected = JSON.parse(process.argv[3] ?? '{}');
    const current = await state(fixture);
    if (expected.pages !== undefined) assert.equal(current.length, expected.pages, JSON.stringify(current));
    for (const path of expected.has ?? [])
      assert.ok(current.some(t => t.path === path), `missing ${path}: ${JSON.stringify(current)}`);
    if (expected.visible) {
      const visible = current.filter(t => t.visibility === 'visible').map(t => t.path ?? t.scheme).sort();
      assert.deepEqual(visible, [...expected.visible].sort(), JSON.stringify(current));
    }
    console.log('COMMAND_BAR_TAB_STATE_PASS ' + JSON.stringify(expected));
  } else {
    assert.equal(mode, 'stop');
    const base = await devtools(fixture);
    const version = await (await fetch(`${base}/json/version`)).json();
    const root = await connectCDP(version.webSocketDebuggerUrl);
    try { await root.send('Browser.close'); } catch {}
    root.close();
  }
}
