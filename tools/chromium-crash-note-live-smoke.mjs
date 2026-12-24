// Copyright 2026 Crescent Authors. MIT License.
// The crash note after a stop, in an isolated packaged macOS development browser: kill, start again, open the note from the bubble, copy it, and Restore still works.
// node tools/chromium-crash-note-live-smoke.mjs <packaged binary> [report]
//
//   bubbleHasBoth        after a kill the bubble has Restore and Crash note….
//   noteOpens            Crash note… opens the dialog, and the bubble stays.
//   noteSaysWhatIsKnown  how it stopped, the versions, the config problem by file and line, the SuperBoost as a number, and the change of a file before the stop.
//   nothingPrivate       no address, title, name of a Profile, a SuperBoost or a file, no text of a config file, no home path and no user name, though each was there.
//   copied               Copy puts exactly the text that is shown on the clipboard (headless mode has a clipboard of its own, so the computer's is not touched).
//   restoreStillWorks    after Done the bubble is still there, and Restore opens the page again.
//   safeMode             the same note from the bubble in a safe-mode start says so, and says the config folder is not read.
//   normalEndAfterwards  the bubble was not answered and that run ended normally: the next note says so, and that a session is still to be restored.
// The first six run twice, with a short and a long wait before the note is opened.
// Not reachable here: Save… and Show crash files (they open a system panel and Finder), a real crash with a crash file, the row in Settings. They are checks by hand
// (docs/implementation-status.md).
//
// Rules of the run: the browser is always --headless=new. HOME, the data folder and the config folder are new temporary folders, removed at the end; no real Profile or
// default folder is read or written (the times of the development copy's crash files are listed, as the note does). The browser reaches this computer only. Only
// browsers this run started are ended, by the id of the process it started.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {homedir, tmpdir, userInfo} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const report = resolve(process.argv[3] || 'build/chromium-crash-note-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-crash-note-live-'));

// Everything that must not be in the note has one of these words in it.
const PRIVATE = ['zebrapath', 'zebratitle', 'zebraprofile', 'zebraboost', 'zebrafile', 'zebratoken'];
const server = createServer((request, response) => {
  response.writeHead(200, {'content-type': 'text/html;charset=utf-8'}).end(request.url.startsWith('/paste') ?
    '<!doctype html><title>paste</title><textarea id="box" autofocus></textarea>' : '<!doctype html><title>zebratitle</title><p>A page</p>');
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const site = 'http://127.0.0.1:' + server.address().port;
const page = site + '/zebrapath?id=7';

async function waitFor(check, description, timeout = 30000) {
  const end = Date.now() + timeout;
  let last = '';
  do {
    try {
      const result = await check();
      if (result) return result;
    } catch (error) { last = error.message; }
    await sleep(200);
  } while (Date.now() < end);
  throw new Error(description + (last ? ' (' + last + ')' : ''));
}

// One data folder and config folder, with the browsers that ran on them.
async function makeWorld(name) {
  const root = resolve(scratch, name);
  const world = {data: resolve(root, 'data'), config: resolve(root, 'config'), home: resolve(root, 'home')};
  await mkdir(world.data, {recursive: true});
  await mkdir(world.home, {recursive: true});
  await mkdir(resolve(world.config, 'superboosts', 'zebraboost.example'), {recursive: true});
  await writeFile(resolve(world.config, 'superboosts', 'zebraboost.example', 'boost.toml'), 'v = 1\nname = "zebraboost"\nenabled = true\nsites = ["zebraboost.example"]\n');
  await writeFile(resolve(world.config, 'superboosts', 'zebraboost.example', 'style.css'), 'body { color: red; }\n');
  // A mistake on line 2, with a text that a person would not want to give away.
  await writeFile(resolve(world.config, 'rules.toml'), '# mine\nzebratoken = = "zebratoken"\n');
  await writeFile(resolve(world.config, 'zebrafile.toml'), 'a = 1\n');
  await writeFile(resolve(world.data, 'Local State'), JSON.stringify({profile: {info_cache: {Default: {name: 'zebraprofile', is_using_default_name: false}}}}));
  return world;
}
const running = new Set();
function start(world, addresses, extra = []) {
  const env = {...process.env, HOME: world.home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  const browser = launchTestBrowser(binary, world.data, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + world.config, '--enable-ui-devtools=0',
    '--enable-features=ui-debug-tools-enable-synthetic-events', ...extra], addresses, env);
  running.add(browser);
  return browser;
}
async function end(browser, how) {
  if (!running.delete(browser)) return;
  try { await browser[how](); } catch {}
}

// The pages, over the ordinary debugger.
async function withPages(world, action) {
  const [port, path] = await waitFor(async () => {
    const lines = (await readFile(resolve(world.data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return lines.length === 2 && /^\d+$/.test(lines[0]) && lines;
  }, 'No loopback debugger');
  const cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
  try { return await action(cdp); } finally { cdp.close(); }
}
const addresses = world => withPages(world, async cdp => (await cdp.send('Target.getTargets')).targetInfos.filter(target => target.type === 'page').map(target => target.url));

// The browser's own views, over the Views debugger.
async function withViews(world, action) {
  const port = await waitFor(async () => {
    const text = (await readFile(resolve(world.data, 'UIDevToolsActivePort'), 'utf8')).trim();
    return /^\d+$/.test(text) && text;
  }, 'No loopback Views debugger');
  const connect = () => connectCDP(`ws://127.0.0.1:${port}/0`);
  let ui = await connect();
  try {
    // Every node, with the class it is of, the classes it is in, and its id.
    const nodes = async () => {
      const found = [];
      const walk = (node, inside) => {
        const attributes = node.attributes || [];
        const name = attributes[attributes.indexOf('class') + 1] || node.nodeName;
        found.push({id: node.nodeId, name, inside});
        for (const child of node.children || []) walk(child, [...inside, name]);
      };
      walk((await ui.send('DOM.getDocument')).root, []);
      return found;
    };
    const textOf = async id => {
      const {matchedCSSRules = []} = await ui.send('CSS.getMatchedStylesForNode', {nodeId: id});
      for (const match of matchedCSSRules) {
        const property = match.rule.style.cssProperties.find(one => one.name === 'Text');
        if (property) return property.value;
      }
      return '';
    };
    // The label or button whose text `matches`. A button's text is on the button too.
    const find = async (names, matches, inside) => {
      for (const node of await nodes()) {
        if (!names.includes(node.name) || (inside && !node.inside.includes(inside))) continue;
        const text = await textOf(node.id);
        if (matches(text)) return {...node, text};
      }
      return null;
    };
    const press = async id => {
      for (const type of ['mousePressed', 'mouseReleased']) {
        await ui.send('DOM.dispatchMouseEvent', {nodeId: id, event: {type, x: 8, y: 8, button: 'left', wheelDirection: 'none'}});
      }
    };
    return await action({
      button: (label, inside) => find(['MdTextButton'], text => text === label, inside),
      label: (matches, inside) => find(['Label'], matches, inside),
      has: async name => (await nodes()).some(node => node.name === name),
      press,
      // On macOS the debugger lists the windows that were there when it was asked first: a dialog that opens later is seen by a new connection only. One at a time.
      async again() {
        ui.close();
        await sleep(500);
        ui = await connect();
      },
    });
  } finally { ui.close(); }
}

const results = {}, failures = {};
async function check(name, body) {
  try { results[name] = (await body()) ?? true; } catch (error) { failures[name] = error.message; throw error; }
}

const forNote = 'Crash note…';
const waitForBubble = views => waitFor(async () => {
  const note = await views.button(forNote), restore = await views.button('Restore');
  return note && restore && {note, restore};
}, 'The bubble with Restore and Crash note… did not show');
// A dialog takes no press in its first half second.
async function openNote(views, note) {
  await views.press(note.id);
  const shown = await waitFor(async () => {
    await views.again();
    return views.label(text => /^(Crescent stopped|Crescent closed|It is not known how)/.test(text), 'CrashNoteView');
  }, 'The note did not open');
  await sleep(1000);
  return shown.text;
}
async function killedWorld(name, extra = []) {
  const world = await makeWorld(name);
  const first = start(world, [page], extra);
  try {
    await waitFor(async () => (await addresses(world)).includes(page), 'The page did not open');
    await writeFile(resolve(world.config, 'superboosts', 'zebraboost.example', 'style.css'), 'body { color: blue; }\n');
    await sleep(5000);  // the session is written a few seconds after a change
    // That a run has begun and not ended is written with the other preferences, some ten seconds after the start. Before that a kill leaves no mark.
    await waitFor(async () => JSON.parse(await readFile(resolve(world.data, 'Default', 'Preferences'), 'utf8')).profile?.exit_type === 'Crashed', 'The running mark was not written', 60000);
  } finally { await end(first, 'kill'); }
  // The files that say where the debuggers of the killed browser listened.
  for (const file of ['DevToolsActivePort', 'UIDevToolsActivePort']) await rm(resolve(world.data, file), {force: true});
  return world;
}

try {
  for (const wait of [1000, 8000]) {
    const of = name => `${name} (${wait} ms)`;
    const world = await killedWorld('killed-' + wait);
    const second = start(world, []);
    try {
      await withViews(world, async views => {
        let bubble, note;
        await check(of('bubbleHasBoth'), async () => { bubble = await waitForBubble(views); });
        await sleep(wait);
        await check(of('noteOpens'), async () => {
          note = await openNote(views, bubble.note);
          assert.ok(await views.button('Restore'), 'the bubble closed when the note opened');
        });
        await check(of('noteSaysWhatIsKnown'), async () => {
          assert.match(note, /^Crescent stopped unexpectedly\. A session is still to be restored\.\nVersion not known \(build not known\), Chromium [0-9.]+, macOS [0-9.]+, (arm64|x86_64)\n/);
          assert.match(note, /\. Early stops in a row: not known\. Safe mode: off\.\n/, 'a copy with its own data folder is not counted');
          assert.match(note, /\nConfig problems: rules\.toml line 2, column \d+\.\n/);
          assert.match(note, /\nOn: (no mods|mods not known), 1 SuperBoost, no hooks\. Run my programs: off\.\n/);
          assert.match(note, /\nChanged before it:\n  \d+ [A-Z][a-z]+ \d\d:\d\d  a file edit  1 SuperBoost\n/);
          assert.match(note, /\nCrash files are in: ~\/Library\/Application Support\/Crescent Dev\/Crashpad\n/);
          return note;
        });
        await check(of('nothingPrivate'), async () => {
          const low = note.toLowerCase();
          const user = userInfo().username.toLowerCase();
          for (const word of [...PRIVATE, 'http', '127.0.0.1', '/users/', homedir().toLowerCase(), scratch.toLowerCase()]) assert.ok(!low.includes(word), 'the note has "' + word + '"');
          if (user.length >= 3) assert.ok(!low.includes(user), 'the note has the user name');
        });
        await check(of('copied'), async () => {
          await views.press((await views.button('Copy', 'CrashNoteView')).id);
          await waitFor(() => views.label(text => text === 'Copied', 'CrashNoteView'), 'Copy did not say so');
        });
        await check(of('restoreStillWorks'), async () => {
          await views.press((await views.button('Done')).id);
          await waitFor(async () => !await views.has('CrashNoteView'), 'Done did not close the note');
          assert.ok(!(await addresses(world)).includes(page), 'the page was there before Restore');
          const restore = await views.button('Restore');
          assert.ok(restore, 'the bubble went away with the note');
          await views.press(restore.id);
          await waitFor(async () => (await addresses(world)).includes(page), 'Restore did not open the page again');
        });
        await check(of('copied'), async () => await withPages(world, async cdp => {
          const {targetId} = await cdp.send('Target.createTarget', {url: site + '/paste'});
          const {sessionId} = await cdp.send('Target.attachToTarget', {targetId, flatten: true});
          const value = async expression => (await cdp.send('Runtime.evaluate', {expression, returnByValue: true}, sessionId)).result.value;
          await waitFor(() => value('document.readyState === "complete" && !!document.querySelector("#box")'), 'The page to paste in did not load');
          await cdp.send('Page.bringToFront', {}, sessionId);
          await value('document.querySelector("#box").focus()');
          await cdp.send('Input.dispatchKeyEvent', {type: 'keyDown', key: 'v', code: 'KeyV', commands: ['paste']}, sessionId);
          await cdp.send('Input.dispatchKeyEvent', {type: 'keyUp', key: 'v', code: 'KeyV'}, sessionId);
          assert.equal(await waitFor(() => value('document.querySelector("#box").value'), 'Nothing was pasted'), note);
        }));
      });
    } finally { await end(second, 'stop'); }
  }

  const world = await killedWorld('safe', ['--crescent-safe-mode']);
  const second = start(world, [], ['--crescent-safe-mode']);
  try {
    await check('safeMode', async () => await withViews(world, async views => {
      const bubble = await waitForBubble(views);
      await sleep(1000);
      const note = await openNote(views, bubble.note);
      assert.match(note, /^Crescent stopped unexpectedly\. A session is still to be restored\.\n/);
      assert.match(note, /Safe mode: on, asked for at the start\.\n/);
      assert.match(note, /\nConfig problems: not known, the config folder is not read in safe mode\.\n/);
      for (const word of PRIVATE) assert.ok(!note.includes(word), 'the note has "' + word + '"');
      return note;
    }));
  } finally { await end(second, 'stop'); }
  for (const file of ['DevToolsActivePort', 'UIDevToolsActivePort']) await rm(resolve(world.data, file), {force: true});
  const third = start(world, [], ['--crescent-safe-mode']);
  try {
    await check('normalEndAfterwards', async () => await withViews(world, async views => {
      const bubble = await waitForBubble(views);
      await sleep(1000);
      assert.match(await openNote(views, bubble.note), /^Crescent closed normally the last time\. A session is still to be restored\.\n/);
    }));
  } finally { await end(third, 'stop'); }
} catch (error) {
  if (Object.keys(failures).length === 0) failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...running]) await end(browser, 'stop');
  server.closeAllConnections();
  server.close();
  await rm(scratch, {recursive: true, force: true, maxRetries: 5, retryDelay: 200}).catch(() => {});
}

const names = [1000, 8000].flatMap(wait => ['bubbleHasBoth', 'noteOpens', 'noteSaysWhatIsKnown', 'nothingPrivate', 'copied', 'restoreStillWorks'].map(name => `${name} (${wait} ms)`));
const pass = [...names, 'safeMode', 'normalEndAfterwards'].every(name => name in results) && Object.keys(failures).length === 0;
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({pass, failures, ...results}, null, 2));
if (pass) console.log('CRASH_NOTE_LIVE_PASS');
else {
  console.error('CRASH_NOTE_LIVE_FAIL ' + JSON.stringify(failures));
  process.exitCode = 1;
}
