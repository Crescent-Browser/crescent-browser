// Copyright 2026 Crescent Authors. MIT License.
// Usage: node tools/chromium-little-crescent-copy-qa.mjs <macOS browser binary or .app> [screenshot.png]
// Shift+Cmd+C (Copy URL) in Little Crescent: a link opened from another app (`open -a`) shows in a Little Crescent window; the real key, pressed through
// System Events, copies the page's clean address and shows the "Copied Current URL" toast there, as it does in the main window. The toast is proved by
// the browser's own toast metrics (read over the DevTools protocol): Toast.TriggeredToShow when it is asked for, and Toast.CrescentURLCopied.Dismissed
// once its view closed by itself, which only a toast that was made and shown records. Before the fix, Little Crescent, a popup window, had no toast
// service: the address was copied and nothing was shown.
// It needs a logged-in macOS session that lets this terminal control the computer (Accessibility), and it takes the keyboard focus for a few seconds:
// don't type while it runs. The clipboard's text is put back at the end. Only loopback pages are opened.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {mkdtemp, mkdir, readFile, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

assert.equal(process.platform, 'darwin', 'Little Crescent and its key are macOS only');
const given = await findTestBrowser(process.argv[2]);
const screenshot = process.argv[3] ? resolve(process.argv[3]) : null;
// An .app is run by the program its Info.plist names.
const binary = given.endsWith('.app')
  ? join(given, 'Contents/MacOS', execFileSync('plutil', ['-extract', 'CFBundleExecutable', 'raw', join(given, 'Contents/Info.plist')], {encoding: 'utf8'}).trim())
  : given;
const app = binary.slice(0, binary.indexOf('.app/') + 4);
assert.ok(app.endsWith('.app'), 'the browser must be inside an .app, so `open -a` can hand it a link');

const pasteboard = () => execFileSync('pbpaste', {encoding: 'utf8'});
const setPasteboard = text => execFileSync('pbcopy', {input: text});
const until = async (probe, what, ms = 15000) => {
  const deadline = Date.now() + ms;
  for (;;) {
    const value = await probe();
    if (value) return value;
    if (Date.now() > deadline) throw new Error('Timed out: ' + what);
    await pause(200);
  }
};

const server = createServer((request, response) => {
  if (request.url === '/favicon.ico') return response.writeHead(204).end();
  const name = new URL(request.url, 'http://x').pathname.slice(1) || 'page';
  response.writeHead(200, {'content-type': 'text/html;charset=utf-8', 'cache-control': 'no-store'});
  response.end(`<!doctype html><title>${name}</title><h1>${name}</h1>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;

const folder = await mkdtemp(join(tmpdir(), 'crescent-little-copy-'));
const profile = join(folder, 'profile');
await mkdir(join(profile, 'Default'), {recursive: true});
await writeFile(join(profile, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false}}));
await writeFile(join(profile, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, auto_archive_hours: 0}}));

const saved = pasteboard();
let browser, cdp, failure;
const results = [];
const check = (name, pass, detail) => { results.push({name, pass: !!pass, ...(detail === undefined ? {} : {detail})}); if (!pass) failure ??= name; };
try {
  browser = launchTestBrowser(binary, profile, null, 'Default', [ONLY_LOCAL_HOSTS], [`${origin}/main?utm_source=qa&id=1`]);
  const [port, path] = (await until(() => readFile(join(profile, 'DevToolsActivePort'), 'utf8').catch(() => ''), 'the browser started')).trim().split('\n');
  cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
  const pages = async () => (await cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
  const main = await until(async () => (await pages()).find(t => t.url.startsWith(`${origin}/main`)), 'the main window shows its page');
  const histogram = async name => {
    try { return (await cdp.send('Browser.getHistogram', {name})).histogram.count; } catch { return 0; }
  };
  const window = async targetId => (await cdp.send('Browser.getWindowForTarget', {targetId}));
  const pid = browser.pid;

  // Brings `target`'s window to the front of the browser, the browser to the front of the Mac, and presses Shift+Cmd+C as a person does.
  const pressCopy = async target => {
    const session = (await cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
    execFileSync('osascript', ['-e', `tell application "System Events" to set frontmost of (first process whose unix id is ${pid}) to true`]);
    await pause(400);
    await cdp.send('Page.bringToFront', {}, session);
    // The key goes to the key window: wait until this page has the focus (just after launch the window can take a moment to become key).
    await until(async () => (await cdp.send('Runtime.evaluate', {expression: 'document.hasFocus()', returnByValue: true}, session)).result.value,
                'the page has the keyboard focus', 8000);
    await pause(300);
    execFileSync('osascript', ['-e', `tell application "System Events"
      if unix id of (first process whose frontmost is true) is not ${pid} then error "the test browser is not in front"
      keystroke "c" using {command down, shift down}
    end tell`]);
    await cdp.send('Target.detachFromTarget', {sessionId: session});
  };
  // One press in `target`: what was copied, and whether its toast was asked for, made and closed by itself.
  const copyIn = async (target, label, expected) => {
    setPasteboard('crescent-qa-before-copy');
    const [asked, failed, dismissed] = await Promise.all(['Toast.TriggeredToShow', 'Toast.FailedToShow', 'Toast.CrescentURLCopied.Dismissed'].map(histogram));
    await pressCopy(target);
    const copied = await until(() => { const text = pasteboard(); return text !== 'crescent-qa-before-copy' && text; }, `${label}: Shift+Cmd+C copied nothing`).catch(() => pasteboard());
    check(`${label}: Shift+Cmd+C copies the clean address`, copied === expected, copied);
    check(`${label}: the toast is asked for`, await until(async () => await histogram('Toast.TriggeredToShow') > asked, 'toast', 3000).catch(() => false));
    if (screenshot && label === 'Little Crescent') {
      const {bounds} = await window(target.targetId);
      await pause(250);
      await mkdir(dirname(screenshot), {recursive: true});
      execFileSync('screencapture', ['-x', `-R${bounds.left},${bounds.top},${bounds.width},${bounds.height}`, screenshot]);
    }
    check(`${label}: no toast failed to show`, await histogram('Toast.FailedToShow') === failed);
    check(`${label}: the toast was shown and closed by itself`,
          await until(async () => await histogram('Toast.CrescentURLCopied.Dismissed') > dismissed, 'the toast closed', 15000).catch(() => false));
  };

  // The main window, as the reference.
  await copyIn(main, 'Main window', `${origin}/main?id=1`);

  // A link from another app opens in Little Crescent: a window of its own, not a tab of the main one.
  execFileSync('open', ['-a', app, `${origin}/little?utm_medium=qa&id=2`]);
  const little = await until(async () => (await pages()).find(t => t.url.startsWith(`${origin}/little`)), 'the link from another app opened');
  const [mainWindow, littleWindow] = [await window(main.targetId), await window(little.targetId)];
  check('the link opened in a window of its own', littleWindow.windowId !== mainWindow.windowId, littleWindow);
  check('that window is small (Little Crescent)', littleWindow.bounds.width < mainWindow.bounds.width, {little: littleWindow.bounds, main: mainWindow.bounds});
  await copyIn(little, 'Little Crescent', `${origin}/little?id=2`);
  check('the browser is still running', (await cdp.send('Browser.getVersion')).product.length > 0);
} catch (error) {
  failure ??= error.message;
  results.push({name: 'error', pass: false, detail: error.stack});
} finally {
  cdp?.close();
  await browser?.stop();
  server.close();
  setPasteboard(saved);
  await removeAfterExit(folder);
}
console.log(JSON.stringify({results, ...(screenshot ? {screenshot} : {})}, null, 2));
console.log(failure ? `LITTLE_CRESCENT_COPY_FAIL: ${failure}` : 'LITTLE_CRESCENT_COPY_PASS');
process.exit(failure ? 1 : 0);
