// The lines of keybindings.toml that are not one key, in an isolated packaged macOS development browser.
// node tools/chromium-key-triggers-live-smoke.mjs <packaged binary> [report]
//
// The keys and buttons are sent through the DevTools protocol (Input.dispatchKeyEvent with macOS key codes, Input.dispatchMouseEvent). The browser makes an AppKit
// event of each key, of no window, and hands it to the page: it goes through BrowserView::PreHandleKeyboardEvent, which is where the sequences are reached here.
// A person's keys reach them from AppKit's key equivalents (chrome_command_dispatcher_delegate.mm) and the event monitor: that path is key_sequences_smoke's
// (real NSEvents) and a person's to try. Each check:
//   sequenceRunsItsCommand        "Mod+G B" opens a new tab, and the page sees neither key, going down or up.
//   commandKeyEndsTheWaitAndRuns  Mod+G then Mod+T, a step of nothing: the wait ends and Mod+T runs its own line (headless has no menu to run the default).
//   plainTypingArrivesWhole       the letters of the sequences, typed alone, all arrive, in order.
//   firstKeyDoesNothingAlone      Mod+G and then nothing: no command runs and the page does not see it.
//   brokenSequenceGivesNothing    Mod+G then a key that completes nothing: neither reaches the page; the same key again is typed.
//   escapeEndsTheWait             Mod+G, Escape, B: the B is typed and no tab opens.
//   theWaitEnds                   the second key 0.5 s after the first runs the command; 2.2 s after, it is typed.
//   boundSideButtonRunsInstead    mouse:4 is bound: the back button opens a tab, the page does not go back and sees neither the press nor the release.
//   unboundSideButtonAsBefore     mouse:5 is not: the forward button goes forward.
//   clickEndsTheWait              Mod+G, a click in the page, B: the B is typed.
//   scriptHoldsRunNothing         hold:Alt is bound and the page is sent Alt going down, and up a second later: no command runs and the page sees both. A script's
//                                 keys never pass the application's queue, where the monitor of held modifiers (key_hold_mac.h) is, so nothing here can show that a
//                                 hold runs. This holds the other half: a script cannot make one run, and the line takes nothing from the page.
// Not reachable here, for a person to try: a person's own keys (with an extension's shortcut and Keyboard Lock beside the first one, and a function key as the
// first), dead keys and an input method, Escape in full screen, a three-finger swipe on a trackpad, a real mouse's side buttons, and the notice that shows what
// can follow (it is the browser's own toast, outside any page). For a held modifier everything but the last check: the list is under "hold:" in
// docs/implementation-status.md.
//
// The browser is always --headless=new. HOME, the browser's data folder and the config folder are new temporary folders, removed at the end. The browser reaches
// this computer only. Only the browser this run started is ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-',
  resolve(dirname(binary), '..', 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const report = resolve(process.argv[3] || 'build/chromium-key-triggers-live-result.json');

async function waitFor(check, description, timeout = 20000) {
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

const PAGE = `<!doctype html><title>keys</title><input id="field" size="60"><script>
window.keys = []; window.buttons = []; window.releases = [];
window.ups = [];
addEventListener('keydown', e => keys.push(e.key), true);
addEventListener('keyup', e => ups.push(e.key), true);
addEventListener('mousedown', e => buttons.push(e.button), true);
addEventListener('mouseup', e => releases.push(e.button), true);
</script>`;
const server = createServer((request, response) => {
  response.writeHead(200, {'content-type': 'text/html', 'cache-control': 'no-store'});
  response.end(PAGE);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const origin = 'http://127.0.0.1:' + server.address().port;

const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-keys-live-'));
const [home, data, config] = ['home', 'data', 'config'].map(name => resolve(scratch, name));
for (const folder of [home, resolve(data, 'Default'), config]) await mkdir(folder, {recursive: true});
await writeFile(resolve(config, 'keybindings.toml'), `[all]
"Mod+G B" = "tab.duplicate"
"Mod+G S" = "tab.duplicate"
"Mod+T" = "tab.duplicate"
"mouse:4" = "tab.duplicate"
[macos]
"hold:Alt" = "tab.duplicate"
`);

const environment = {...process.env, HOME: home};
for (const name of Object.keys(environment)) if (name.startsWith('CRESCENT_')) delete environment[name];

const results = {};
const failures = {};
let child, cdp;
try {
  child = launchTestBrowser(binary, data, null, 'Default',
    ['--headless=new', ONLY_LOCAL_HOSTS, '--window-size=1200,800', '--crescent-config-dir=' + config], ['about:blank'], environment);
  const endpoint = await waitFor(async () => {
    const [port, path] = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && path && 'ws://127.0.0.1:' + port + path;
  }, 'No loopback debugger');
  cdp = await connectCDP(endpoint);
  const {send} = cdp;
  const pages = async () => (await send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
  const tab = (await waitFor(async () => (await pages()).find(t => t.url === 'about:blank'), 'No tab')).targetId;
  const sessionId = (await send('Target.attachToTarget', {targetId: tab, flatten: true})).sessionId;
  const page = (method, params) => send(method, params, sessionId);
  const evaluate = async expression => {
    const value = await page('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true});
    if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 400));
    return value.result.value;
  };
  const go = async path => {
    await page('Page.navigate', {url: origin + path});
    await waitFor(() => evaluate(`location.pathname === '${path}' && document.readyState === 'complete'`), 'No ' + path);
  };

  const META = 4;
  // macOS's key codes (Carbon's kVK_ names): with one, the browser makes an AppKit event of the key, as for the other live tests' keys.
  // KeyA's is 0, which the protocol takes for none: that key goes to the page alone, so no sequence here has it.
  const NATIVE = {KeyA: 0, KeyS: 1, KeyB: 11, KeyG: 5, KeyT: 17, KeyX: 7, Space: 49, Escape: 53, AltLeft: 58};
  const key = async (type, {name, code, windows}, modifiers = 0, text = undefined) => {
    assert.ok(code in NATIVE, 'no key code for ' + code);
    await page('Input.dispatchKeyEvent', {type, modifiers, key: name, code, windowsVirtualKeyCode: windows, nativeVirtualKeyCode: NATIVE[code],
      ...(text === undefined ? {} : {text, unmodifiedText: text})});
  };
  const letter = character => character === ' ' ? {name: ' ', code: 'Space', windows: 32} :
    {name: character, code: 'Key' + character.toUpperCase(), windows: character.toUpperCase().charCodeAt(0)};
  const type = async text => {
    for (const character of text) {
      await key('keyDown', letter(character), 0, character);
      await key('keyUp', letter(character));
    }
  };
  const first = async () => {
    await key('rawKeyDown', letter('g'), META);
    await key('keyUp', letter('g'), META);
  };
  const escape = async () => {
    for (const which of ['rawKeyDown', 'keyUp']) await key(which, {name: 'Escape', code: 'Escape', windows: 27});
  };

  // Each check starts on a fresh page with the field focused and one tab.
  const fresh = async () => {
    for (const other of await pages()) if (other.targetId !== tab) await send('Target.closeTarget', {targetId: other.targetId});
    await send('Target.activateTarget', {targetId: tab});
    await go('/one');
    await evaluate(`document.getElementById('field').focus(); true`);
    await sleep(2000);  // longer than any wait left over
  };
  const state = async () => ({
    tabs: (await pages()).length,
    ...await evaluate(`({field: document.getElementById('field').value, keys: window.keys, ups: window.ups, buttons: window.buttons, releases: window.releases, path: location.pathname})`),
  });
  const check = async (name, body) => {
    try {
      await fresh();
      results[name] = await body();
    } catch (error) {
      failures[name] = error.message;
    }
  };

  // The file is read after the window opens: wait until the sequence answers.
  await go('/one');
  await waitFor(async () => {
    await first();
    await key('keyDown', letter('b'), 0, 'b');
    await key('keyUp', letter('b'));
    await sleep(500);
    return (await pages()).length > 1;
  }, 'The sequence never ran');

  await check('sequenceRunsItsCommand', async () => {
    await first();
    await type('b');
    await waitFor(async () => (await pages()).length === 2, 'No new tab');
    await sleep(500);
    const after = await state();
    assert.equal(after.tabs, 2);
    assert.equal(after.field, '');
    assert.ok(!after.keys.includes('g') && !after.keys.includes('b'), 'the page saw ' + after.keys);
    assert.ok(!after.ups.includes('g') && !after.ups.includes('b'), 'the page saw the release of ' + after.ups);
    return after;
  });
  await check('commandKeyEndsTheWaitAndRuns', async () => {
    await first();
    await key('rawKeyDown', letter('t'), META);
    await key('keyUp', letter('t'), META);
    await waitFor(async () => (await pages()).length === 2, 'Mod+T did not run after the wait');
    return state();
  });
  await check('plainTypingArrivesWhole', async () => {
    const text = 'a gas bag sags as a saga gags';
    await type(text);
    await sleep(500);
    const after = await state();
    assert.equal(after.field, text);
    assert.equal(after.tabs, 1);
    return after;
  });
  await check('firstKeyDoesNothingAlone', async () => {
    await first();
    await sleep(2200);
    const after = await state();
    assert.equal(after.tabs, 1);
    assert.ok(!after.keys.includes('g'), 'the page saw ' + after.keys);
    return after;
  });
  await check('brokenSequenceGivesNothing', async () => {
    await first();
    await type('x');
    await sleep(300);
    const broken = await state();
    assert.equal(broken.field, '');
    assert.ok(!broken.keys.includes('x') && !broken.keys.includes('g'), 'the page saw ' + broken.keys);
    await type('x');
    await sleep(300);
    const after = await state();
    assert.equal(after.field, 'x');
    assert.equal(after.tabs, 1);
    return after;
  });
  await check('escapeEndsTheWait', async () => {
    await first();
    await escape();
    await type('b');
    await sleep(500);
    const after = await state();
    assert.equal(after.field, 'b');
    assert.ok(!after.keys.includes('Escape'), 'the page saw ' + after.keys);
    assert.equal(after.tabs, 1);
    return after;
  });
  await check('theWaitEnds', async () => {
    await first();
    await sleep(2200);
    await type('b');
    await sleep(500);
    const late = await state();
    assert.equal(late.field, 'b');
    assert.equal(late.tabs, 1);
    await first();
    await sleep(500);
    await type('s');
    await waitFor(async () => (await pages()).length === 2, 'No new tab after half a second');
    return late;
  });

  // ---- The mouse's side buttons ----
  const mouse = async (type, button, buttons) => page('Input.dispatchMouseEvent', {type, x: 600, y: 300, button, buttons, clickCount: 1});
  const press = async (button, bit) => {
    await mouse('mousePressed', button, bit);
    await mouse('mouseReleased', button, 0);
  };
  await check('boundSideButtonRunsInstead', async () => {
    await go('/two');
    await press('back', 8);
    await waitFor(async () => (await pages()).length === 2, 'No new tab');
    await sleep(1000);
    const after = await state();
    assert.equal(after.path, '/two', 'the page went back');
    assert.deepEqual(after.buttons, [], 'the page saw the press');
    assert.deepEqual(after.releases, [], 'the page saw the release');
    return after;
  });
  await check('unboundSideButtonAsBefore', async () => {
    await go('/two');
    await evaluate('history.back(); true');
    await waitFor(() => evaluate(`location.pathname === '/one'`), 'history.back did nothing');
    await sleep(500);
    await press('forward', 16);
    await waitFor(() => evaluate(`location.pathname === '/two'`), 'The forward button did not go forward');
    return state();
  });
  await check('clickEndsTheWait', async () => {
    await first();
    await press('left', 1);
    await evaluate(`document.getElementById('field').focus(); true`);
    await type('b');
    await sleep(500);
    const after = await state();
    assert.equal(after.field, 'b');
    assert.equal(after.tabs, 1);
    return after;
  });
  // ---- End of the side buttons ----
  await check('scriptHoldsRunNothing', async () => {
    const ALT = 1, alt = {name: 'Alt', code: 'AltLeft', windows: 18};
    await key('rawKeyDown', alt, ALT);
    await sleep(1000);
    await key('keyUp', alt);
    await sleep(500);
    const after = await state();
    assert.equal(after.tabs, 1, 'a command ran');
    assert.deepEqual([after.keys, after.ups], [['Alt'], ['Alt']], 'the page did not see the modifier');
    return after;
  });
} finally {
  try { await cdp?.close(); } catch {}
  await child?.stop();
  server.close();
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({results, failures}, null, 2) + '\n');
console.log(JSON.stringify({results, failures}, null, 2));
process.exitCode = Object.keys(failures).length || Object.keys(results).length !== 11 ? 1 : 0;
