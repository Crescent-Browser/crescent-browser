// Copyright 2026 Crescent Authors. MIT License.
// The history of the config files and the undo of a change, in an isolated packaged macOS development browser: Settings > Advanced > Changes with real files.
// node tools/chromium-config-history-live-smoke.mjs <packaged binary> [report]
//
//   startIsRecorded      the first start keeps every config file as it was, in the data folder, for this user's eyes only.
//   editIsRecorded       a file that is saved by hand is "a file edit", with what was there before.
//   settingsIsRecorded   a switch in Settings that is kept in settings.toml is Settings' change.
//   pageListsThem        Settings > Advanced > Changes has both, with who made them.
//   undoShowsFirst       Show… has the lines of the change; "Undo this change…" says what would be done, and no file is changed by it.
//   undoIsCarriedOut     Undo puts the old text back, keeps the one that was there in config-backups/, and is itself a change in the list.
//   closedIsRecorded     what was changed between two runs is "while Crescent was closed".
//   goBack               "Go back to before this…" marks the files that can run something, and puts every file back as it was then: a script that was new is gone.
//   forget               "Forget history…" asks, and then nothing of before is in the data folder.
//   safeMode             a safe-mode start changes nothing in the history, though a file was edited; the next ordinary start has the edit.
//   privateWindow        a run with a private window alone adds nothing.
//   configFolderIsClean  the history wrote nothing but the undo's copies in the config folder.
// The checks up to undoIsCarriedOut run twice, with a short and a long wait before a dialog's button is pressed.
// Not reachable here: sync's and an approval's own changes (config_history_smoke), a damaged history in Settings, and how the page looks. The last two are checks by hand
// (docs/implementation-status.md).
//
// Rules of the run: the browser is always --headless=new. HOME, the data folder and the config folder are new temporary folders, removed at the end; no real Profile or
// default folder is read or written. The browser reaches this computer only. Only browsers this run started are ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {chmod, mkdir, mkdtemp, readdir, readFile, realpath, rm, stat, writeFile} from 'node:fs/promises';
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
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const report = resolve(process.argv[3] || 'build/chromium-config-history-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-config-history-live-'));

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

// ---- The files ----
// Browser first: a key sent through DevTools carries no system event, so one that a website may take first never comes back to the browser.
const KEYBINDINGS = '[all]\n"Ctrl+Shift+F9" = { command = "settings.open", priority = "browser" }\n';
const SETTINGS = '[scripts]\ncontrol = true\n';
async function makeWorld(name) {
  const root = resolve(scratch, name);
  const world = {data: resolve(root, 'data'), config: resolve(root, 'config'), home: resolve(root, 'home')};
  for (const folder of Object.values(world)) await mkdir(folder, {recursive: true});
  await writeFile(resolve(world.config, 'keybindings.toml'), KEYBINDINGS);
  await writeFile(resolve(world.config, 'settings.toml'), SETTINGS);
  await writeFile(resolve(world.config, 'rules.toml'), '# one\n');
  return world;
}
const text = (world, file) => readFile(resolve(world.config, file), 'utf8').catch(error => { if (error.code === 'ENOENT') return null; throw error; });
const indexText = world => readFile(resolve(world.data, 'config-history', 'index.jsonl'), 'utf8');
const changes = async world => (await indexText(world)).trim().split('\n').map(line => JSON.parse(line));
const last = async world => (await changes(world)).at(-1);
const pathsOf = change => change.files.map(file => file.path).sort();
// The newest change is by `source` and of exactly `paths`.
const newestIs = (world, source, paths) => waitFor(async () => {
  const change = await last(world);
  assert.equal(change.source, source);
  assert.deepEqual(pathsOf(change), paths);
  return change;
}, 'The newest change is not ' + source + ' of ' + paths.join(', '));
const version = (world, hash) => readFile(resolve(world.data, 'config-history', 'objects', hash), 'utf8');
async function filesBelow(folder, prefix = '') {
  const found = [];
  for (const entry of await readdir(folder, {withFileTypes: true})) {
    if (entry.isDirectory()) found.push(...await filesBelow(resolve(folder, entry.name), prefix + entry.name + '/'));
    else found.push(prefix + entry.name);
  }
  return found.sort();
}

// ---- The browser ----
const running = new Set();
function start(world, extra = [], addresses = ['about:blank']) {
  const env = {...process.env, HOME: world.home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  const browser = launchTestBrowser(binary, world.data, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + world.config, '--enable-ui-devtools=0',
    '--enable-features=ui-debug-tools-enable-synthetic-events', ...extra], addresses, env);
  running.add(browser);
  return browser;
}
async function end(world, browser) {
  if (!running.delete(browser)) return;
  try { await browser.stop(); } catch {}
  for (const file of ['DevToolsActivePort', 'UIDevToolsActivePort']) await rm(resolve(world.data, file), {force: true});
}
async function withPage(world, action) {
  const [port, path] = await waitFor(async () => {
    const lines = (await readFile(resolve(world.data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return lines.length === 2 && /^\d+$/.test(lines[0]) && lines;
  }, 'No loopback debugger');
  const cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
  try {
    const target = await waitFor(async () => (await cdp.send('Target.getTargets')).targetInfos.find(one => one.type === 'page'), 'No tab');
    const {sessionId} = await cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
    return await action((method, params = {}) => cdp.send(method, params, sessionId));
  } finally { cdp.close(); }
}
const pressSettingsKey = world => withPage(world, async send => {
  for (const type of ['rawKeyDown', 'keyUp']) {
    await send('Input.dispatchKeyEvent', {type, key: 'F9', code: 'F9', windowsVirtualKeyCode: 120, nativeVirtualKeyCode: 101, modifiers: 2 | 8});
  }
});

// The browser's own views, over the Views debugger.
async function withViews(world, action) {
  const port = await waitFor(async () => {
    const said = (await readFile(resolve(world.data, 'UIDevToolsActivePort'), 'utf8')).trim();
    return /^\d+$/.test(said) && said;
  }, 'No loopback Views debugger');
  const connect = () => connectCDP(`ws://127.0.0.1:${port}/0`);
  let ui = await connect();
  // On macOS the debugger lists the windows that were there when it was asked first: one that opens later is seen by a new connection only. One at a time.
  const again = async () => {
    ui.close();
    await sleep(500);
    ui = await connect();
  };
  // Every node, with the class it is of and the ids and classes of those it is in, the nearest last.
  const nodes = async () => {
    const found = [];
    const walk = (node, inside) => {
      const attributes = node.attributes || [];
      const name = attributes[attributes.indexOf('class') + 1] || node.nodeName;
      found.push({id: node.nodeId, name, inside});
      for (const child of node.children || []) walk(child, [...inside, {id: node.nodeId, name}]);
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
  const press = async id => {
    for (const type of ['mousePressed', 'mouseReleased']) {
      await ui.send('DOM.dispatchMouseEvent', {nodeId: id, event: {type, x: 8, y: 8, button: 'left', wheelDirection: 'none'}});
    }
  };
  // The texts of the labels, top to bottom; `inside` the Settings page or, without it, in a dialog.
  const labels = async inSettings => {
    const said = [];
    for (const node of await nodes()) {
      if (node.name === 'Label' && node.inside.some(one => one.name === 'SettingsView') === inSettings) said.push(await textOf(node.id));
    }
    return said;
  };
  // The control of class `kind` in the row of Settings whose title `matches`.
  const inRow = async (matches, kind) => {
    const all = await nodes();
    for (const node of all) {
      if (node.name !== 'Label') continue;
      const row = node.inside.findLast(one => one.name === 'SettingsRow' || one.name === 'SettingsTabButton');
      if (!row || !matches(await textOf(node.id))) continue;
      if (kind === row.name) return row;
      const control = all.find(one => one.name === kind && one.inside.some(parent => parent.id === row.id));
      if (control) return control;
    }
    return null;
  };
  const dialogButton = async label => {
    for (const node of await nodes()) if (node.name === 'MdTextButton' && await textOf(node.id) === label) return node;
    return null;
  };
  try { return await action({again, press, labels, inRow, dialogButton}); } finally { ui.close(); }
}
async function pressInRow(views, matches, kind, description) {
  await views.press((await waitFor(() => views.inRow(matches, kind), description)).id);
}
// Waits for the dialog that has `button`, and gives its texts. A dialog takes no press in its first half second.
async function dialog(views, button, wait) {
  await waitFor(async () => {
    await views.again();
    return views.dialogButton(button);
  }, 'No dialog with ' + button);
  await sleep(wait);
  return (await views.labels(false)).join('\n');
}
const pressDialog = async (views, label) => await views.press((await waitFor(() => views.dialogButton(label), 'No button ' + label)).id);
async function openChanges(world, views) {
  await waitFor(async () => {
    await pressSettingsKey(world);  // just after a start the key may not be bound yet; once Settings is open the key only shows it
    await sleep(1000);
    await views.again();
    return views.inRow(said => said === 'Advanced', 'SettingsTabButton');
  }, 'Settings did not open', 60000);
  await pressInRow(views, said => said === 'Advanced', 'SettingsTabButton', 'No Advanced');
  await waitFor(async () => (await views.labels(true)).includes('Changes'), 'Settings has no Changes');
}
const isRow = (file, source) => said => said.endsWith(` · ${file} · ${source}`);

const results = {}, failures = {};
async function check(name, body) {
  try { results[name] = (await body()) ?? true; } catch (error) { failures[name] = error.message; throw error; }
}

const FIRST = ['startIsRecorded', 'editIsRecorded', 'settingsIsRecorded', 'pageListsThem', 'undoShowsFirst', 'undoIsCarriedOut'];
const LATER = ['closedIsRecorded', 'goBack', 'forget', 'safeMode', 'privateWindow', 'configFolderIsClean'];
try {
  let world;
  for (const wait of [800, 5000]) {
    const of = name => `${name} (${wait} ms)`;
    world = await makeWorld('world-' + wait);
    const browser = start(world);
    try {
      await check(of('startIsRecorded'), async () => {
        const base = await newestIs(world, 'base', ['keybindings.toml', 'rules.toml', 'settings.toml']);
        assert.equal((await changes(world)).length, 1);
        assert.equal(await version(world, base.files.find(file => file.path === 'rules.toml').after), '# one\n');
        assert.equal((await stat(resolve(world.data, 'config-history'))).mode & 0o777, 0o700);
        assert.equal((await stat(resolve(world.data, 'config-history', 'index.jsonl'))).mode & 0o777, 0o600);
      });
      await check(of('editIsRecorded'), async () => {
        await sleep(wait);
        await writeFile(resolve(world.config, 'rules.toml'), '# two\n');
        const change = await newestIs(world, 'edit', ['rules.toml']);
        assert.equal(await version(world, change.files[0].before), '# one\n');
        assert.equal(await version(world, change.files[0].after), '# two\n');
      });
      await withViews(world, async views => {
        await openChanges(world, views);
        await check(of('settingsIsRecorded'), async () => {
          await pressInRow(views, said => said === 'Let programs talk to this browser', 'SettingsSwitch', 'No switch for programs');
          await waitFor(async () => /control = false/.test(await text(world, 'settings.toml')), 'The switch did not write settings.toml');
          await newestIs(world, 'settings', ['settings.toml']);
        });
        await check(of('pageListsThem'), async () => await waitFor(async () => {
          const said = await views.labels(true);
          return said.some(isRow('settings.toml', 'Settings')) && said.some(isRow('rules.toml', 'a file edit'));
        }, 'The page does not list the two changes'));
        await check(of('undoShowsFirst'), async () => {
          const before = await indexText(world);
          await pressInRow(views, isRow('rules.toml', 'a file edit'), 'LabelButton', 'No Show…');
          const shown = await dialog(views, 'Undo this change…', wait);
          assert.match(shown, /-# one/);
          assert.match(shown, /\+# two/);
          await pressDialog(views, 'Undo this change…');
          const planned = await dialog(views, 'Undo', wait);
          assert.match(planned, /This changes 1 file\./);
          assert.match(planned, /-# two/);
          assert.match(planned, /\+# one/);
          assert.doesNotMatch(planned, /can run something/);
          assert.equal(await text(world, 'rules.toml'), '# two\n', 'the file was changed before anyone agreed');
          assert.equal(await indexText(world), before, 'looking added a change');
          await assert.rejects(stat(resolve(world.config, 'config-backups', 'replaced')), 'a copy was made before anyone agreed');
        });
        await check(of('undoIsCarriedOut'), async () => {
          await pressDialog(views, 'Undo');
          await waitFor(async () => await text(world, 'rules.toml') === '# one\n', 'The file was not put back');
          await newestIs(world, 'undo', ['rules.toml']);
          const said = await dialog(views, 'Done', wait);
          const copy = said.match(/config-backups\/replaced\/\S*rules\.toml(?=\.?(\s|$))/);
          assert.ok(copy, 'the dialog does not say where the old file is: ' + said);
          assert.equal(await text(world, copy[0]), '# two\n');
          await pressDialog(views, 'Done');
          assert.match(await text(world, 'settings.toml'), /control = false/, 'the undo changed another file');
        });
      });
    } finally { await end(world, browser); }
  }

  // The last world goes on.
  await writeFile(resolve(world.config, 'rules.toml'), '# closed\n');
  await mkdir(resolve(world.config, 'scripts'), {recursive: true});
  await writeFile(resolve(world.config, 'scripts', 'live.sh'), '#!/bin/sh\n# live\n');
  await chmod(resolve(world.config, 'scripts', 'live.sh'), 0o755);
  const second = start(world);
  try {
    await check('closedIsRecorded', async () => { await newestIs(world, 'closed', ['rules.toml', 'scripts/live.sh']); });
    await withViews(world, async views => {
      await openChanges(world, views);
      await check('goBack', async () => {
        await pressInRow(views, isRow('settings.toml', 'Settings'), 'LabelButton', 'No Show…');
        await dialog(views, 'Go back to before this…', 1000);
        await pressDialog(views, 'Go back to before this…');
        const planned = await dialog(views, 'Go back', 1000);
        assert.match(planned, /This changes 3 files\./);
        const [plain, marked] = planned.split('These files can run something. Read them before you agree.');
        assert.ok(marked, 'nothing is marked');
        assert.match(plain, /rules\.toml/);
        assert.match(marked, /scripts\/live\.sh/);
        assert.match(marked, /settings\.toml/);
        assert.equal(await text(world, 'rules.toml'), '# closed\n');
        await pressDialog(views, 'Go back');
        await waitFor(async () => await text(world, 'rules.toml') === '# two\n', 'rules.toml is not as it was then');
        assert.match(await waitFor(async () => /control = true/.test(await text(world, 'settings.toml')) && text(world, 'settings.toml'), 'settings.toml is not as it was then'), /control = true/);
        await waitFor(async () => await text(world, 'scripts/live.sh') === null, 'the new script is still there');
        await newestIs(world, 'undo', ['rules.toml', 'scripts/live.sh', 'settings.toml']);
        await dialog(views, 'Done', 1000);
        await pressDialog(views, 'Done');
      });
      await check('forget', async () => {
        await sleep(1000);
        await pressInRow(views, said => said.startsWith('Forget every version'), 'LabelButton', 'No Forget history…');
        await dialog(views, 'Forget', 1000);
        assert.ok((await changes(world)).length > 3, 'it was forgotten before anyone agreed');
        await pressDialog(views, 'Forget');
        await waitFor(async () => (await changes(world)).length === 1, 'The history was not forgotten');
        const kept = await Promise.all((await readdir(resolve(world.data, 'config-history', 'objects'))).map(hash => version(world, hash)));
        assert.ok(!kept.some(one => /# one|# closed|# live|control = false/.test(one)), 'an old version is still there');
        await waitFor(async () => !(await readdir(world.data)).some(name => name.startsWith('config-history.')), 'Something of the old history is still there');
        await waitFor(async () => (await views.labels(true)).includes('Nothing has changed since Crescent began to keep versions.'), 'The page still lists changes');
      });
    });
  } finally { await end(world, second); }

  const forgotten = await indexText(world);
  await check('safeMode', async () => {
    await writeFile(resolve(world.config, 'rules.toml'), '# safe\n');
    const safe = start(world, ['--crescent-safe-mode']);
    try {
      await withPage(world, async () => {});
      await sleep(5000);
      await writeFile(resolve(world.config, 'rules.toml'), '# safer\n');
      await sleep(5000);
      assert.equal(await indexText(world), forgotten);
    } finally { await end(world, safe); }
    assert.equal(await indexText(world), forgotten);
    const ordinary = start(world);
    try { await newestIs(world, 'closed', ['rules.toml']); } finally { await end(world, ordinary); }
  });
  await check('privateWindow', async () => {
    const before = await indexText(world);
    const only = start(world, ['--incognito'], ['data:text/html,zebraprivate']);
    try {
      await withPage(world, async () => {});
      await sleep(8000);
      assert.equal(await indexText(world), before);
    } finally { await end(world, only); }
    assert.equal(await indexText(world), before);
  });
  await check('configFolderIsClean', async () => {
    const files = await filesBelow(world.config);
    const others = files.filter(file => !file.startsWith('config-backups/'));
    // What the browser writes there without the history: the note that settings.toml was upgraded, the copy of its last version, and the colours for other programs.
    const usual = ['settings-toml-upgrade.done', 'settings.toml.bak', 'themed/out/colors.css', 'themed/out/colors.json'];
    assert.deepEqual(others.filter(file => !usual.includes(file)), ['keybindings.toml', 'rules.toml', 'settings.toml']);
    assert.equal(await text(world, 'keybindings.toml'), KEYBINDINGS);
    return files.length;
  });
} catch (error) {
  if (Object.keys(failures).length === 0) failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...running]) { try { await browser.stop(); } catch {} }
  await rm(scratch, {recursive: true, force: true, maxRetries: 5, retryDelay: 200}).catch(() => {});
}

const names = [...[800, 5000].flatMap(wait => FIRST.map(name => `${name} (${wait} ms)`)), ...LATER];
const pass = names.every(name => name in results) && Object.keys(failures).length === 0;
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({pass, failures, ...results}, null, 2));
if (pass) console.log('CONFIG_HISTORY_LIVE_PASS');
else {
  console.error('CONFIG_HISTORY_LIVE_FAIL ' + JSON.stringify(failures));
  process.exitCode = 1;
}
