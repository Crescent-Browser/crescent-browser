// Copyright 2026 Crescent Authors. MIT License.
// Usage: node tools/chromium-little-crescent-bar-qa.mjs <macOS browser binary or .app> [screenshot folder] [--light]
// --light: the Profiles use Afterglow (the theme an Arc import applies) in its light scheme; by default, Crescent's own theme as the Mac shows it.
// Little Crescent's top bar, used as a person does (real mouse and keys, through the system's event stream):
// - The Space menu (the chevron) lists every Profile's Spaces, each row with its Profile as a breadcrumb ("Fun › Weekend"): four Profiles of one Space each, as an Arc import
//   leaves them. Only the first Profile is open at launch (the others have no window), so their Spaces show only because Little Crescent
//   loads them. Choosing another Profile's Space opens the page in that Profile's window and closes Little Crescent.
// - The Profile badge and the Open in Space button take the toolbar's colours (light washes of its text on it), not the panel's fixed ones.
// - The address drags the window when held and moved, and a plain click still edits it.
// It needs a logged-in macOS session that lets this terminal control the computer (Accessibility), and it takes the mouse and keyboard for
// some seconds: don't use them while it runs. Only loopback pages are opened.
import assert from 'node:assert/strict';
import {execFile, execFileSync} from 'node:child_process';
import {mkdtemp, mkdir, readFile, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {fileURLToPath} from 'node:url';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

assert.equal(process.platform, 'darwin', 'Little Crescent is macOS only');
const light = process.argv.includes('--light');
const [givenPath, shotsPath] = process.argv.slice(2).filter(a => a !== '--light');
const given = await findTestBrowser(givenPath);
const shots = shotsPath ? resolve(shotsPath) : null;
const binary = given.endsWith('.app')
  ? join(given, 'Contents/MacOS', execFileSync('plutil', ['-extract', 'CFBundleExecutable', 'raw', join(given, 'Contents/Info.plist')], {encoding: 'utf8'}).trim())
  : given;
const app = binary.slice(0, binary.indexOf('.app/') + 4);
assert.ok(app.endsWith('.app'), 'the browser must be inside an .app, so `open -a` can hand it a link');

const until = async (probe, what, ms = 15000) => {
  const deadline = Date.now() + ms;
  for (;;) {
    const value = await probe();
    if (value) return value;
    if (Date.now() > deadline) throw new Error('Timed out: ' + what);
    await pause(200);
  }
};

const folder = await mkdtemp(join(tmpdir(), 'crescent-little-bar-'));
const mouseTool = join(folder, 'mouse');
await promisify(execFile)('xcrun', ['clang', '-O2', '-o', mouseTool, resolve(dirname(fileURLToPath(import.meta.url)), 'mac-test-mouse.c'),
  '-framework', 'ApplicationServices']);
const mouse = (...steps) => execFileSync(mouseTool, steps.map(([kind, x, y]) => kind === 'wait' ? `wait:${x}` : `${kind}:${Math.round(x)},${Math.round(y)}`));

const server = createServer((request, response) => {
  if (request.url === '/favicon.ico') return response.writeHead(204).end();
  const name = new URL(request.url, 'http://x').pathname.slice(1) || 'page';
  response.writeHead(200, {'content-type': 'text/html;charset=utf-8', 'cache-control': 'no-store'});
  response.end(`<!doctype html><title>${name}</title><h1>${name}</h1>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;

// Four Profiles of one Space each, as an import from Arc leaves them; the first is the one that opens.
const profile = join(folder, 'profile');
const seeds = [
  ['Default', 'Office', 'Work', '7b8a70f7-f788-4ab1-a683-eb16b9f14e13', '💼', '#B8D44A'],
  ['Profile 1', 'Fun', 'Weekend', '62cbcd36-2305-4b81-bfac-493c60ce7f3b', '', '#22C55E'],
  ['Profile 2', 'SB', 'Studio', '0d3c3a52-5b5e-4b0f-9d0e-1f7f3c9b2a11', '💰', '#6D28D9'],
  ['Profile 3', 'CB', 'Club', 'a4f1c2d3-8e7b-4c6a-9f5e-2b1d0c9e8f77', '🌙', '#64748B'],
];
const infoCache = {};
for (const [directory, name, space, id, icon, color] of seeds) {
  await mkdir(join(profile, directory), {recursive: true});
  await writeFile(join(profile, directory, 'Preferences'), JSON.stringify({profile: {name, using_default_name: false},
    crescent: {onboarding: {completed: true}, auto_archive_hours: 0, workspace_registry: {version: 1, spaces: [{id, name: space, color, ...(icon ? {icon} : {})}]},
      ...(light ? {theme: {id: 'afterglow', options: {afterglow: {scheme: 'light'}}}} : {})}}));
  infoCache[directory] = {name, is_using_default_name: false};
}
await writeFile(join(profile, 'Local State'), JSON.stringify({browser: {confirm_to_quit: false}, profile: {info_cache: infoCache, last_used: 'Default'}}));

// The colour of each pixel of a screen rectangle (points), read from a 24- or 32-bit BMP capture.
const capturePixels = async (x, y, width, height) => {
  const file = join(folder, `strip-${Date.now()}.bmp`);
  execFileSync('screencapture', ['-x', '-t', 'bmp', `-R${Math.round(x)},${Math.round(y)},${width},${height}`, file]);
  const data = await readFile(file);
  const offset = data.readUInt32LE(10), w = data.readInt32LE(18), h = data.readInt32LE(22), bits = data.readUInt16LE(28);
  const bytes = bits / 8, stride = Math.ceil(w * bytes / 4) * 4;
  const at = (px, py) => {
    const row = h > 0 ? h - 1 - py : py;
    const i = offset + row * stride + px * bytes;
    return [data[i + 2], data[i + 1], data[i]];
  };
  return {width: w, height: Math.abs(h), at, scale: w / width};
};
const distance = (a, b) => Math.max(...a.map((v, i) => Math.abs(v - b[i])));

let browser, cdp, failure;
const results = [];
const check = (name, pass, detail) => { results.push({name, pass: !!pass, ...(detail === undefined ? {} : {detail})}); if (!pass) failure ??= name; };
try {
  browser = launchTestBrowser(binary, profile, null, 'Default', [ONLY_LOCAL_HOSTS], [`${origin}/main`]);
  const [port, path] = (await until(() => readFile(join(profile, 'DevToolsActivePort'), 'utf8').catch(() => ''), 'the browser started', 45000)).trim().split('\n');
  cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
  const pages = async () => (await cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
  const main = await until(async () => (await pages()).find(t => t.url.startsWith(`${origin}/main`)), 'the main window shows its page');
  const windowOf = async targetId => (await cdp.send('Browser.getWindowForTarget', {targetId}));
  const pid = browser.pid;
  const front = () => execFileSync('osascript', ['-e', `tell application "System Events" to set frontmost of (first process whose unix id is ${pid}) to true`]);
  const keys = script => execFileSync('osascript', ['-e', `tell application "System Events"
      if unix id of (first process whose frontmost is true) is not ${pid} then error "the test browser is not in front"
      ${script}
    end tell`]);
  const pageHasFocus = async target => {
    const session = (await cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
    try {
      return (await cdp.send('Runtime.evaluate', {expression: 'document.hasFocus()', returnByValue: true}, session)).result.value;
    } finally {
      await cdp.send('Target.detachFromTarget', {sessionId: session}).catch(() => {});
    }
  };
  const focusPage = async target => {
    const session = (await cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
    front();
    await pause(300);
    await cdp.send('Page.bringToFront', {}, session);
    await cdp.send('Target.detachFromTarget', {sessionId: session}).catch(() => {});
    await until(() => pageHasFocus(target), 'the page has the keyboard focus', 8000);
  };
  const capture = async (bounds, name, height = 90) => {
    if (!shots) return;
    await mkdir(shots, {recursive: true});
    execFileSync('screencapture', ['-x', `-R${bounds.left},${bounds.top},${bounds.width},${height}`, join(shots, name)]);
  };
  const openLittle = async name => {
    execFileSync('open', ['-a', app, `${origin}/${name}`]);
    const target = await until(async () => (await pages()).find(t => t.url.startsWith(`${origin}/${name}`)), `${name} opened from another app`);
    const {bounds, windowId} = await windowOf(target.targetId);
    check(`${name}: opened in Little Crescent (a small window of its own)`,
          windowId !== (await windowOf(main.targetId)).windowId && bounds.width < (await windowOf(main.targetId)).bounds.width, bounds);
    await focusPage(target);
    await pause(600);  // its bar has laid out and the other Profiles have loaded
    return target;
  };
  // The bar's middle line: the badge after the traffic lights and the Back and Forward buttons, the address in the middle, the chevron at the right.
  const barY = bounds => bounds.top + 18;

  // 1. The badge, on the toolbar's colour.
  let little = await openLittle('badge');
  let {bounds} = await windowOf(little.targetId);
  await capture(bounds, 'little-crescent-bar.png');
  // The toolbar's colour, from the empty stretch between the badge and the address; then the badge's wash: the first run of pixels past the
  // Forward button that differ from it.
  const empty = await capturePixels(bounds.left + 260, barY(bounds), 4, 1);
  const toolbar = empty.at(1, 0);
  const strip = await capturePixels(bounds.left + 134, barY(bounds), 60, 1);
  let wash = null;
  for (let x = 0; x < strip.width - 3 && !wash; x++) {
    const run = [0, 1, 2].map(d => strip.at(x + d, 0));
    if (run.every(p => distance(p, toolbar) > 2 && distance(p, run[0]) <= 2)) wash = run[0];
  }
  check('the Profile badge is drawn on the bar', wash, {toolbar});
  // Near the toolbar's colour, and of its hue: a tinted toolbar gives a wash of the same hue, a near-grey one a near-grey wash. The panel's fixed
  // colours were a dark pill whatever the toolbar.
  const hueAndSaturation = ([r, g, b]) => {
    const max = Math.max(r, g, b), min = Math.min(r, g, b), delta = max - min;
    if (!delta) return {hue: 0, saturation: 0};
    const hue = max === r ? ((g - b) / delta + 6) % 6 : max === g ? (b - r) / delta + 2 : (r - g) / delta + 4;
    return {hue: hue * 60, saturation: delta / max};
  };
  const sameTint = (a, b) => {
    const [x, y] = [hueAndSaturation(a), hueAndSaturation(b)];
    if (x.saturation < 0.08 || y.saturation < 0.08) return x.saturation < 0.2 && y.saturation < 0.2;
    const apart = Math.abs(x.hue - y.hue);
    return Math.min(apart, 360 - apart) <= 30;
  };
  const ofToolbar = color => color && distance(color, toolbar) <= 96 && sameTint(color, toolbar);
  check('the badge is a light wash of the toolbar\'s own colour, not a fixed grey', ofToolbar(wash), {toolbar, wash});
  // The Open in Space button: the colour most of its pixels have (its fill, around the label) is the toolbar's, tinted the same way.
  const button = await capturePixels(bounds.left + bounds.width - 150, barY(bounds) - 8, 100, 1);
  const counts = new Map();
  for (let x = 0; x < button.width; x++) {
    const key = button.at(x, 0).join(',');
    counts.set(key, (counts.get(key) || 0) + 1);
  }
  const fill = [...counts.entries()].sort((a, b) => b[1] - a[1])[0][0].split(',').map(Number);
  check('the Open in Space button is drawn in the toolbar\'s colours, not the panel\'s', ofToolbar(fill),
        {toolbar, fill});

  // 2. A held press on the address, moved, drags the window and leaves the address as it was; a click edits it.
  const address = [bounds.left + bounds.width / 2, barY(bounds)];
  mouse(['move', ...address], ['down', ...address], ['wait', 150], ['drag', address[0] + 140, address[1] + 70], ['up', address[0] + 140, address[1] + 70]);
  await pause(500);
  const moved = (await windowOf(little.targetId)).bounds;
  check('a held press on the address, moved, drags the window', Math.abs(moved.left - bounds.left - 140) <= 12 && Math.abs(moved.top - bounds.top - 70) <= 12,
        {before: bounds, after: moved});
  check('dragging the window does not start editing the address (the page keeps the focus)', await pageHasFocus(little));
  bounds = moved;
  const clickAt = [bounds.left + bounds.width / 2, barY(bounds)];
  mouse(['move', ...clickAt], ['down', ...clickAt], ['up', ...clickAt]);
  await pause(500);
  check('a click on the address edits it (the address takes the focus)', !(await pageHasFocus(little)));
  check('a click does not move the window', distance([bounds.left, bounds.top], [(await windowOf(little.targetId)).bounds.left, (await windowOf(little.targetId)).bounds.top]) <= 1);
  keys('key code 53');  // Escape
  await pause(300);

  // 3. The Space menu offers the other Profiles' Spaces; choosing one opens the page in that Profile.
  await focusPage(little);
  const chevron = [bounds.left + bounds.width - 25, barY(bounds)];
  mouse(['move', ...chevron], ['down', ...chevron], ['up', ...chevron]);
  await pause(900);
  if (shots) execFileSync('screencapture', ['-x', `-R${bounds.left + bounds.width - 320},${bounds.top},320,330`, join(shots, 'little-crescent-spaces.png')]);
  // The menu has the keyboard: the own Profile's Space first, then the others' by Profile name (CB, Fun, SB). Down twice reaches Fun's.
  keys('key code 125');  // Down
  await pause(150);
  keys('key code 125');
  await pause(300);
  keys('key code 36');  // Return
  const mainContext = main.browserContextId ?? (await pages()).find(t => t.targetId === main.targetId)?.browserContextId;
  const moved2 = await until(async () => {
    const all = await pages();
    const page = all.find(t => t.url.startsWith(`${origin}/badge`));
    return page && page.targetId !== little.targetId ? page : null;
  }, 'the page opened in another window', 10000).catch(() => null);
  check('choosing another Profile\'s Space opens the page again', moved2);
  check('the page opens in that Profile, not the first one', moved2 && moved2.browserContextId && moved2.browserContextId !== mainContext,
        {first: mainContext, opened: moved2?.browserContextId});
  check('Little Crescent closes once the page has moved', await until(async () => !(await pages()).some(t => t.targetId === little.targetId), 'Little Crescent closed', 5000).catch(() => false));
  if (moved2 && shots) await capture((await windowOf(moved2.targetId)).bounds, 'other-profile-window.png', 400);
  check('the browser is still running', (await cdp.send('Browser.getVersion')).product.length > 0);
} catch (error) {
  failure ??= error.message;
  results.push({name: 'error', pass: false, detail: error.stack});
} finally {
  cdp?.close();
  await browser?.stop();
  server.close();
  await removeAfterExit(folder);
}
console.log(JSON.stringify({results, ...(shots ? {shots} : {})}, null, 2));
console.log(failure ? `LITTLE_CRESCENT_BAR_FAIL: ${failure}` : 'LITTLE_CRESCENT_BAR_PASS');
process.exit(failure ? 1 : 0);
