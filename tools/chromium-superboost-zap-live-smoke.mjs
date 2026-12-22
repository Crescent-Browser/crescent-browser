// Zap in an isolated packaged macOS development browser: the picker started by a key, an element pressed with the debugger's input events, the rule in zap.css, the
// element gone with no reload, and undo (v0.2 step 6, PR 7).
// node tools/chromium-superboost-zap-live-smoke.mjs <packaged binary> [report]
//
// The command has no default key, so each run's Profile gives it one (Ctrl+Shift+F9, as Settings would). What each check proves:
//   pickHidesTheElement       the command starts picking on the page; a press on an element makes the boost (boost.toml with `http = true` for an http page, and nothing
//                             else), writes one rule to zap.css, and the element is gone with the page not reloaded. Its neighbours stay.
//   undoTakesTheLastOneBack   picking stays on; two more presses hide two more elements; Cmd+Z removes exactly the last rule, that element is back, and the others
//                             stay hidden.
//   escapeEndsPicking         Escape takes the picker off the page; a press after it writes nothing and reaches the page.
//   leavingEndsPicking        a navigation takes the picker with it; a press on the next page writes nothing.
//   handWrittenFileIsKept     a zap.css a person wrote keeps every byte, and the rule is added after it.
//   offBoostIsNotZapped       the command does nothing on a site whose boost is off.
//   hostilePageChangesNothing a page that replaces DOM methods, names elements after document's properties and makes up its own events: a made-up press writes nothing,
//                             a real press writes exactly the selector of the pressed element, the page's replaced methods are never handed it, and the page's own
//                             `__crescentZap` is left alone.
// Not reachable here: the popover's Zap button and list (they need a window), a Private window, the notices' text, Shift+press (the picker's test in
// tests/superboost_zap_picker.test.mjs has it), and Windows.
//
// Rules of the run: the browser is always --headless=new. HOME, the browser's data folder and the config folder are made new in a temporary folder and removed at the
// end. The browser reaches this computer only. Only browsers this run started are ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {createServer} from 'node:http';
import {access, mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, onlyLocalHosts} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
const report = resolve(process.argv[3] || 'build/chromium-superboost-zap-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-zap-live-'));
const home = resolve(scratch, 'home');
const profile = resolve(scratch, 'profile');
const config = resolve(scratch, 'config');

const NAMES = ['pickHidesTheElement', 'undoTakesTheLastOneBack', 'escapeEndsPicking', 'leavingEndsPicking', 'handWrittenFileIsKept', 'offBoostIsNotZapped',
  'hostilePageChangesNothing'];

// ---- The pages of this run ----
// Each block is at a fixed place, so a press needs no measuring: the middle of `ad` is (150, 75), of `promo` (150, 225), of `keep` (150, 375).
const block = (attributes, top, text) => `<div ${attributes} style="position:absolute;left:50px;top:${top}px;width:200px;height:50px;background:#ccc">${text}</div>`;
const AD = {x: 150, y: 75};
const PROMO = {x: 150, y: 225};
const KEEP = {x: 150, y: 375};
const plain = `<!doctype html><meta charset="utf-8"><title>zap</title><body>
<script>window.__presses = 0; addEventListener('pointerdown', () => ++window.__presses);</script>
${block('id="ad"', 50, 'ad')}${block('class="promo"', 200, 'promo')}${block('id="keep"', 350, 'keep')}</body>`;
// A page that tries: its own methods record what they are given, elements are named after properties of document, and it has a `__crescentZap` of its own.
const hostile = `<!doctype html><meta charset="utf-8"><title>hostile</title><body>
<script>
  window.__seen = [];
  window.__crescentZap = 'the page\\'s own';
  const record = (owner, name) => { const real = owner[name]; owner[name] = function (...a) { window.__seen.push(name + ':' + a.join(',')); return real.apply(this, a); }; };
  for (const name of ['querySelectorAll', 'querySelector', 'createElement', 'elementFromPoint']) record(Document.prototype, name);
  for (const name of ['getAttribute', 'setAttribute', 'matches', 'closest']) record(Element.prototype, name);
  record(CSS, 'escape');
  record(window, 'addEventListener');
  window.__fake = () => {
    const target = Element.prototype.getElementsByTagName.call(document.body, 'div')[0];
    for (const type of ['pointermove', 'pointerdown', 'mousedown', 'click']) target.dispatchEvent(new PointerEvent(type, {bubbles: true, button: 0, clientX: 150, clientY: 75}));
  };
</script>
<img name="documentElement"><img name="activeElement"><img name="createElement"><img name="querySelectorAll">
${block('data-testid="buy-box" class="a{b} x"', 50, 'ad')}${block('id="keep"', 350, 'keep')}</body>`;

const server = createServer((request, response) => {
  response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
  response.end(request.url.startsWith('/hostile') ? hostile : plain);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const port = server.address().port;
const url = (host, path = '/') => `http://${host}.test:${port}${path}`;

// ---- The config folder ----
const boostFile = (host, file) => resolve(config, 'superboosts', host + '.test', file);
const read = (host, file) => readFile(boostFile(host, file), 'utf8').catch(error => { if (error.code === 'ENOENT') return null; throw error; });
async function writeBoost(host, files) {
  for (const [file, text] of Object.entries(files)) {
    await mkdir(dirname(boostFile(host, file)), {recursive: true});
    await writeFile(boostFile(host, file), text);
  }
}
const rules = async host => ((await read(host, 'zap.css')) || '').split('\n').filter(line => line.includes('display: none !important'));
const rule = selector => `${selector} { display: none !important; }`;

async function waitFor(check, description, timeout = 15000) {
  const end = Date.now() + timeout;
  let last;
  do {
    try {
      const result = await check();
      if (result) return result;
    } catch (error) { last = error.message; }
    await sleep(100);
  } while (Date.now() < end);
  throw new Error(description + (last ? ' (' + last + ')' : ''));
}

// ---- The browser ----
// Key codes are Windows' and macOS'.
const KEYS = {zap: {key: 'F9', code: 'F9', windowsVirtualKeyCode: 120, nativeVirtualKeyCode: 101, modifiers: 2 | 8},
  undo: {key: 'z', code: 'KeyZ', windowsVirtualKeyCode: 90, nativeVirtualKeyCode: 6, modifiers: 4},
  escape: {key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27, nativeVirtualKeyCode: 53, modifiers: 0}};

let child, cdp, session;
const send = (method, params = {}) => cdp.send(method, params, session);

async function start() {
  await mkdir(home);
  await mkdir(resolve(profile, 'Default'), {recursive: true});
  await mkdir(config, {recursive: true});  // a boost written before the start made it
  await writeFile(resolve(config, 'keybindings.toml'), `[all]\n"Ctrl+Shift+F9" = "superboost.zap"\n`);
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  child = launchTestBrowser(binary, profile, null, 'Default',
    ['--headless=new', onlyLocalHosts(['MAP *.test 127.0.0.1']), '--crescent-config-dir=' + config], ['about:blank'], env);
  const endpoint = await waitFor(async () => {
    const [debugPort, path] = (await readFile(resolve(profile, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(debugPort) && path && 'ws://127.0.0.1:' + debugPort + path;
  }, 'No loopback debugger', 30000);
  cdp = await connectCDP(endpoint);
  // The one tab of the window, which stays the tab in front.
  const target = await waitFor(async () => (await cdp.send('Target.getTargets')).targetInfos.find(t => t.type === 'page' && t.url === 'about:blank'), 'No first tab');
  session = (await cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
}

// What this run reads of the page, in a world of its own: the page's replaced methods are not there.
async function look(expression) {
  const {frameTree} = await send('Page.getFrameTree');
  const {executionContextId} = await send('Page.createIsolatedWorld', {frameId: frameTree.frame.id, worldName: 'zap-check'});
  const value = await send('Runtime.evaluate', {expression, contextId: executionContextId, returnByValue: true});
  if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 300));
  return value.result.value;
}
const inPage = async expression => (await send('Runtime.evaluate', {expression, returnByValue: true})).result.value;
const loader = async () => (await send('Page.getFrameTree')).frameTree.frame.loaderId;
const picking = () => look(`!!Document.prototype.querySelector.call(document, 'div[popover="manual"]')`);
const shown = selector => look(`getComputedStyle(Document.prototype.querySelector.call(document, ${JSON.stringify(selector)})).display !== 'none'`);

async function go(address) {
  await send('Page.navigate', {url: address});
  await waitFor(async () => (await look(`location.href === ${JSON.stringify(address)} && document.readyState === 'complete'`)), address + ' did not load');
}

async function key(name) {
  for (const type of ['rawKeyDown', 'keyUp']) await send('Input.dispatchKeyEvent', {type, ...KEYS[name]});
}

async function press({x, y}) {
  await send('Input.dispatchMouseEvent', {type: 'mouseMoved', x, y});
  await send('Input.dispatchMouseEvent', {type: 'mousePressed', x, y, button: 'left', clickCount: 1});
  await send('Input.dispatchMouseEvent', {type: 'mouseReleased', x, y, button: 'left', clickCount: 1});
}

// Presses the command's key until the picker is on the page: just after a start the extension may not be attached yet, and the command then only says so.
async function startPicking() {
  for (let attempt = 0; attempt < 8; attempt++) {
    await key('zap');
    try {
      await waitFor(picking, 'no picker', 3000);
      return attempt + 1;
    } catch {}
  }
  throw new Error('The picker never came onto the page');
}

async function stopPicking() {
  if (await picking()) {
    await key('escape');
    await waitFor(async () => !(await picking()), 'Escape did not end picking');
  }
}

const results = {};
const failures = {};
async function check(name, body) {
  try {
    if (session) await stopPicking();
    results[name] = await body();
  } catch (error) {
    failures[name] = error.message;
  }
}

const HAND = '/* mine, by hand */\n.sidebar   {\n  display:none\n}\n';

try {
  await writeBoost('hand', {'boost.toml': 'v = 1\nsites = ["hand.test"]\nhttp = true\n', 'zap.css': HAND});
  await writeBoost('off', {'boost.toml': 'v = 1\nsites = ["off.test"]\nhttp = true\nenabled = false\n'});
  await start();

  await check('pickHidesTheElement', async () => {
    await go(url('pick'));
    const attempts = await startPicking();
    const before = await loader();
    await press(AD);
    await waitFor(async () => (await rules('pick')).length === 1, 'No rule was written');
    assert.deepEqual(await rules('pick'), [rule('div#ad')]);
    const toml = await read('pick', 'boost.toml');
    assert.deepEqual(toml.split('\n').filter(line => line && !line.startsWith('#')), ['http = true']);
    await waitFor(async () => !(await shown('#ad')), 'The element is still shown');
    assert.ok(await shown('.promo') && await shown('#keep'), 'Something else was hidden');
    assert.equal(await loader(), before, 'The page was reloaded');
    return {attempts};
  });

  await check('undoTakesTheLastOneBack', async () => {
    await go(url('pick', '/again'));
    await waitFor(async () => !(await shown('#ad')), 'The first Zap is not on the next load');
    await startPicking();
    const before = await loader();
    await press(PROMO);
    await waitFor(async () => (await rules('pick')).length === 2, 'No second rule');
    await waitFor(async () => !(await shown('.promo')), 'The second element is still shown');
    assert.ok(await picking(), 'Picking ended after a pick');
    const two = await rules('pick');
    await press(KEEP);
    await waitFor(async () => (await rules('pick')).length === 3, 'No third rule');
    await waitFor(async () => !(await shown('#keep')), 'The third element is still shown');
    await key('undo');
    await waitFor(async () => (await rules('pick')).length === 2, 'Undo wrote nothing');
    assert.deepEqual(await rules('pick'), two);
    await waitFor(() => shown('#keep'), 'The undone element stays hidden');
    assert.ok(!(await shown('#ad')) && !(await shown('.promo')), 'Undo took back an earlier Zap too');
    assert.equal(await loader(), before, 'The page was reloaded');
    return true;
  });

  await check('escapeEndsPicking', async () => {
    await go(url('escape'));
    await startPicking();
    await key('escape');
    await waitFor(async () => !(await picking()), 'The picker stayed');
    await press(AD);
    await sleep(1500);
    assert.equal(await read('escape', 'zap.css'), null);
    assert.equal(await inPage('window.__presses'), 1, 'The press did not reach the page');
    return true;
  });

  await check('leavingEndsPicking', async () => {
    await go(url('leave'));
    await startPicking();
    await go(url('leave', '/next'));
    await sleep(1000);
    assert.ok(!(await picking()), 'The next page has a picker');
    await press(AD);
    await sleep(1500);
    assert.equal(await read('leave', 'zap.css'), null);
    return true;
  });

  await check('handWrittenFileIsKept', async () => {
    await go(url('hand'));
    await startPicking();
    await press(AD);
    await waitFor(async () => (await rules('hand')).includes(rule('div#ad')), 'No rule was written');
    const text = await read('hand', 'zap.css');
    assert.ok(text.startsWith(HAND), 'The hand-written text changed: ' + JSON.stringify(text));
    await waitFor(async () => !(await shown('#ad')), 'The element is still shown');
    return true;
  });

  await check('offBoostIsNotZapped', async () => {
    await go(url('off'));
    for (let i = 0; i < 2; i++) {
      await key('zap');
      await sleep(2000);
      assert.ok(!(await picking()), 'Picking started on a site whose boost is off');
    }
    await press(AD);
    await sleep(1000);
    assert.equal(await read('off', 'zap.css'), null);
    return true;
  });

  await check('hostilePageChangesNothing', async () => {
    await go(url('hostile', '/hostile'));
    await startPicking();
    await inPage('window.__fake()');
    await sleep(1500);
    assert.equal(await read('hostile', 'zap.css'), null, 'A made-up press was taken');
    await press(AD);
    await waitFor(async () => (await rules('hostile')).length === 1, 'No rule was written');
    assert.deepEqual(await rules('hostile'), [rule('div[data-testid="buy-box"]')]);
    await waitFor(async () => !(await shown('[data-testid]')), 'The element is still shown');
    assert.ok(await shown('#keep'));
    const seen = await inPage(`window.__seen.filter(line => line.includes('buy-box') || line.includes('__crescent'))`);
    assert.deepEqual(seen, [], 'The page was handed the selector');
    assert.equal(await inPage('window.__crescentZap'), 'the page\'s own');
    await key('escape');
    await waitFor(async () => !(await picking()), 'The picker stayed');
    return true;
  });
} finally {
  try { await cdp?.close(); } catch {}
  await child?.stop();
  server.close();
  await rm(scratch, {recursive: true, force: true, maxRetries: 5}).catch(() => {});
}

const missing = NAMES.filter(name => !(name in results) && !(name in failures));
for (const name of missing) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('SUPERBOOST_ZAP_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('SUPERBOOST_ZAP_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
