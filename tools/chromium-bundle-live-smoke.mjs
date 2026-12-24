// Copyright 2026 Crescent Authors. MIT License.
// A shared setup file from one computer to another, in an isolated packaged macOS development browser: Share my setup… in one data folder, Open a shared file… in a second one.
// node tools/chromium-bundle-live-smoke.mjs <packaged binary> [report]
//
//   shareShowsAndTicksNothing  Settings > Advanced > Share my setup… lists what can be shared, nothing is ticked, and Save… is off. settings.toml and local/ are not in the list.
//   textOnAClick               the text of a theme's file is shown only after Show, whole.
//   savedAsShown               after ticks Save… writes one file, readable by the person alone, with exactly the five things and the SuperBoost off. A theme that was not ticked is not in it.
//   openShowsTheGroups         the second browser shows what will be added, then what waits for review; nothing is ticked, Add is off, and nothing was written yet.
//   added                      Add writes the theme, the SuperBoost (off), the command and the key, keeps what was in the files, and says so in the window.
//   keyRunsTheCommand          the new key opens the address of the new command in a page, with no restart.
//   modWaits                   the mod is in quarantine and not in mods/, and no page or worker of it is there.
//   onceMore                   the same file again: every item but the mod is "here already".
//   changedMeanwhile           a theme that came into themes/ after the window opened (after a short and a long wait): the shared theme is not written, and the window says why.
//                              Nothing that was not ticked is written.
//
// The Open and the Save panel are the system's and cannot open headless. Two switches give their answer instead: --crescent-test-share-to and --crescent-test-open-from. They are
// read only in a build that is no release, and there only together with --enable-ui-devtools, which already lets a program press every button. No page, no file and no command of
// `crescent` can set a switch of a browser that runs, and a press in Settings still comes first. Not reachable here: the panels, safe mode (its keys are not read, so nothing opens
// Settings), and Approve. They are checks by hand (docs/implementation-status.md).
//
// Rules of the run: the browser is always --headless=new. HOME, the data folders and the config folders are new temporary folders, removed at the end; no real Profile or default
// folder is read or written. The browser reaches this computer only. Only browsers this run started are ended, by the id of the process it started.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, mkdir, mkdtemp, readFile, readdir, realpath, rm, stat, writeFile} from 'node:fs/promises';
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
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const report = resolve(process.argv[3] || 'build/chromium-bundle-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-bundle-live-'));
const shared = resolve(scratch, 'My Crescent setup.crescent-bundle');

const server = createServer((request, response) => response.writeHead(200, {'content-type': 'text/html;charset=utf-8'}).end('<!doctype html><title>A page</title><p>A page</p>'));
await new Promise(r => server.listen(0, '127.0.0.1', r));
const site = 'http://127.0.0.1:' + server.address().port;
const home = site + '/start', target = site + '/shared';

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
const there = path => access(path).then(() => true, () => false);
const text = path => readFile(path, 'utf8');

const THEME = 'name = "Harbor"\nbase = "prism"\n# the end of the harbor\n';
const BOOST = 'name = "Wide mail"\nenabled = true\nsites = ["mail.example.com"]\n';
// Browser first: a key sent through DevTools carries no system event, so one that a website may take first never comes back to the browser.
const SETTINGS_KEY = '[all]\n"Ctrl+Shift+F9" = { command = "settings.open", priority = "browser" }\n';
const SECRET = 'zebra-stays-here';

async function makeWorld(name, files) {
  const root = resolve(scratch, name);
  const world = {data: resolve(root, 'data'), home: resolve(root, 'home'), config: resolve(root, 'config')};
  await mkdir(world.data, {recursive: true});
  await mkdir(world.home, {recursive: true});
  for (const [path, value] of Object.entries(files)) {
    await mkdir(dirname(resolve(world.config, path)), {recursive: true});
    await writeFile(resolve(world.config, path), value);
  }
  return world;
}
const running = new Set();
function start(world, extra = []) {
  const env = {...process.env, HOME: world.home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  const browser = launchTestBrowser(binary, world.data, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + world.config, '--enable-ui-devtools=0',
    '--enable-features=ui-debug-tools-enable-synthetic-events', ...extra], [home], env);
  running.add(browser);
  return browser;
}
async function end(browser) {
  if (!running.delete(browser)) return;
  try { await browser.stop(); } catch {}
}

// The pages, over the ordinary debugger.
async function withPages(world, action) {
  const [port, path] = await waitFor(async () => {
    const lines = (await text(resolve(world.data, 'DevToolsActivePort'))).trim().split('\n');
    return lines.length === 2 && /^\d+$/.test(lines[0]) && lines;
  }, 'No loopback debugger');
  const cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
  try { return await action(cdp); } finally { cdp.close(); }
}
const targets = world => withPages(world, async cdp => (await cdp.send('Target.getTargets')).targetInfos);
// Ctrl+Shift+F8 or F9, on the first page. Menus' keys do not run headless, those of keybindings.toml do.
const pressKey = (world, name) => withPages(world, async cdp => {
  const page = (await cdp.send('Target.getTargets')).targetInfos.find(one => one.type === 'page' && one.url.startsWith(site));
  assert.ok(page, 'no page to press a key on');
  const {sessionId} = await cdp.send('Target.attachToTarget', {targetId: page.targetId, flatten: true});
  await cdp.send('Page.bringToFront', {}, sessionId);
  const key = {key: name, code: name, windowsVirtualKeyCode: {F8: 119, F9: 120}[name], nativeVirtualKeyCode: {F8: 100, F9: 101}[name], modifiers: 2 | 8};
  await cdp.send('Input.dispatchKeyEvent', {type: 'rawKeyDown', ...key}, sessionId);
  await cdp.send('Input.dispatchKeyEvent', {type: 'keyUp', ...key}, sessionId);
});

// The browser's own views, over the Views debugger.
async function withViews(world, action) {
  const port = await waitFor(async () => {
    const value = (await text(resolve(world.data, 'UIDevToolsActivePort'))).trim();
    return /^\d+$/.test(value) && value;
  }, 'No loopback Views debugger');
  const connect = () => connectCDP(`ws://127.0.0.1:${port}/0`);
  let ui = await connect();
  try {
    // Every node: the class it is of, and the nodes it is in.
    const nodes = async () => {
      const found = [];
      const walk = (node, above) => {
        const attributes = node.attributes || [];
        const one = {id: node.nodeId, name: attributes[attributes.indexOf('class') + 1] || node.nodeName, above};
        found.push(one);
        for (const child of node.children || []) walk(child, [...above, one]);
      };
      walk((await ui.send('DOM.getDocument')).root, []);
      return found;
    };
    const property = async (id, name) => {
      const {matchedCSSRules = []} = await ui.send('CSS.getMatchedStylesForNode', {nodeId: id});
      for (const match of matchedCSSRules) {
        const found = match.rule.style.cssProperties.find(one => one.name === name);
        if (found) return found.value;
      }
      return '';
    };
    const isIn = (node, name) => node.above.some(one => one.name === name);
    const views = {
      nodes, property,
      async has(name) { return (await nodes()).some(node => node.name === name); },
      async button(label, inside) {
        for (const node of await nodes()) {
          if (/Button$/.test(node.name) && isIn(node, inside) && await property(node.id, 'Text') === label) return node;
        }
        return null;
      },
      // The texts below a node, or below every view of a class, in their order.
      async texts(inside) {
        const found = [];
        for (const node of await nodes()) {
          if (node.name === 'Label' && node.above.some(one => one.name === inside || one.id === inside)) found.push(await property(node.id, 'Text'));
        }
        return found;
      },
      async press(id) {
        for (const type of ['mousePressed', 'mouseReleased']) {
          await ui.send('DOM.dispatchMouseEvent', {nodeId: id, event: {type, x: 8, y: 8, button: 'left', wheelDirection: 'none'}});
        }
      },
      async pressButton(label, inside) {
        const node = await waitFor(() => views.button(label, inside), `No button ${label} in ${inside}`);
        await views.press(node.id);
      },
      // The items of an open dialog: their texts, and their tick box.
      async items() {
        const all = await nodes(), found = [];
        for (const row of all.filter(node => node.name === 'SharedItemRow')) {
          const box = all.find(node => node.name === 'Checkbox' && node.above.some(one => one.id === row.id));
          found.push({id: row.id, box: box?.id, texts: await views.texts(row.id), ticked: box ? await property(box.id, 'Checked') === 'true' : false});
        }
        return found;
      },
      // On macOS the debugger lists the windows that were there when it was asked first: one that opens later is seen by a new connection only. One at a time.
      async again() {
        ui.close();
        await sleep(500);
        ui = await connect();
      },
      async waitForView(name, description) {
        await waitFor(async () => { await views.again(); return views.has(name); }, description);
        await sleep(1000);  // a dialog takes no press in its first half second
      },
    };
    return await action(views);
  } finally { ui.close(); }
}

const results = {}, failures = {};
async function check(name, body) {
  try { results[name] = (await body()) ?? true; } catch (error) { failures[name] = error.message; throw error; }
}

async function openAdvanced(world, views) {
  await waitFor(async () => (await targets(world)).some(one => one.url === home), 'The page did not open');
  await sleep(2000);
  await pressKey(world, 'F9');
  await views.waitForView('SettingsView', 'Settings did not open');
  const all = await views.nodes();
  for (const node of all.filter(one => one.name === 'Label')) {
    const tab = node.above.at(-1);
    if (tab?.name !== 'SettingsTabButton' || await views.property(node.id, 'Text') !== 'Advanced') continue;
    await views.press(tab.id);
    await waitFor(() => views.button('Share my setup…', 'SettingsView'), 'The Advanced page has no Share my setup…');
    return;
  }
  throw new Error('Settings has no Advanced page');
}
const called = (items, id) => {
  const found = items.filter(item => item.texts[1] === id);
  assert.equal(found.length, 1, `${id} is in the window ${found.length} times`);
  return found[0];
};
const IDS = ['harbor', 'mail.example.com', 'example.tidy', 'user.shared', 'Ctrl+Shift+F8'];

try {
  // ---- The one who shares ----
  const mine = await makeWorld('mine', {
    'themes/harbor/crescent.toml': THEME,
    'themes/quay/crescent.toml': 'name = "Quay"\nbase = "prism"\n',  // never ticked
    'superboosts/mail.example.com/boost.toml': BOOST,
    'superboosts/mail.example.com/style.css': 'body { color: red }\n',
    'mods/example.tidy/manifest.json': JSON.stringify({manifest_version: 3, name: 'Tidy', version: '0.1.0', permissions: ['crescent', 'sidePanel'], side_panel: {default_path: 'panel.html'},
      crescent: {v: 1, id: 'example.tidy', kinds: ['panel'], entries: {panel: {title: 'Tidy'}}, permissions: []}}),
    'mods/example.tidy/panel.html': '<!doctype html><title>Tidy</title><p>Tidy</p>',
    'commands.jsonc': JSON.stringify({commands: [{id: 'user.shared', title: 'Shared', url: target}]}, null, 2) + '\n',
    'keybindings.toml': SETTINGS_KEY + '"Ctrl+Shift+F8" = "user.shared"\n',
    'settings.toml': `# ${SECRET}\n`,
    'local/commands.jsonc': `// ${SECRET}\n{}\n`,
  });
  const first = start(mine, ['--crescent-test-share-to=' + shared]);
  try {
    await withViews(mine, async views => {
      await openAdvanced(mine, views);
      await views.pressButton('Share my setup…', 'SettingsView');
      await views.waitForView('ShareSetupView', 'The window to share did not open');
      let items = await views.items();
      await check('shareShowsAndTicksNothing', async () => {
        for (const id of [...IDS, 'quay']) assert.ok(called(items, id).box, `${id} has no tick box`);
        assert.ok(items.every(item => !item.ticked), 'something is ticked');
        const save = await views.button('Save…', 'ShareSetupView');
        assert.equal(await views.property(save.id, 'Enabled'), 'false', 'Save… is on with nothing ticked');
        assert.ok(!(await views.texts('ShareSetupView')).some(line => line.includes(SECRET)), 'a text of settings.toml or local/ is shown');
      });
      await check('textOnAClick', async () => {
        assert.ok(!called(items, 'harbor').texts.some(line => line.includes('the end of the harbor')), 'the text is there before Show');
        const all = await views.nodes();
        const row = called(items, 'harbor').id;
        const show = all.find(node => node.name === 'MdTextButton' && node.above.some(one => one.id === row));
        await views.press(show.id);
        await waitFor(async () => (await views.texts(row)).some(line => line.includes('# the end of the harbor')), 'Show does not show the whole text');
      });
      await check('savedAsShown', async () => {
        items = await views.items();
        for (const id of IDS) await views.press(called(items, id).box);
        await waitFor(async () => (await views.texts('ShareSetupView')).some(line => line.startsWith('In the file: 5 things')), 'The window does not say what is in the file');
        await views.pressButton('Save…', 'ShareSetupView');
        await waitFor(async () => (await views.texts('ShareSetupView')).some(line => line.startsWith('Saved.')), 'Saving did not say so');
        assert.equal((await stat(shared)).mode & 0o777, 0o600);
        const file = JSON.parse(await text(shared));
        assert.deepEqual(file.items.map(item => item.id).sort(), [...IDS].sort(), 'not exactly what was ticked');
        assert.match(file.items.find(item => item.kind === 'boost').files['boost.toml'].text, /enabled = false/);
        assert.ok(!(await text(shared)).includes(SECRET));
      });
    });
  } finally { await end(first); }

  // ---- The one who opens it ----
  const start2 = {'keybindings.toml': '# mine\n' + SETTINGS_KEY, 'commands.jsonc': '{\n  // my own\n}\n'};
  const theirs = await makeWorld('theirs', start2);
  const second = start(theirs, ['--crescent-test-open-from=' + shared]);
  try {
    await withViews(theirs, async views => {
      await openAdvanced(theirs, views);
      await views.pressButton('Open a shared file…', 'SettingsView');
      await views.waitForView('OpenSharedFileView', 'The window of the shared file did not open');
      await check('openShowsTheGroups', async () => {
        const items = await views.items();
        assert.deepEqual(items.map(item => item.texts[1]).at(-1), 'example.tidy', 'the mod is not last');
        for (const id of IDS) assert.ok(called(items, id).box, `${id} has no tick box`);
        assert.ok(items.every(item => !item.ticked), 'something is ticked');
        const lines = await views.texts('OpenSharedFileView');
        assert.ok(lines.indexOf('Will be added') >= 0 && lines.indexOf('Will be added') < lines.findIndex(line => line.startsWith('Code: waits for your review')));
        assert.ok(lines.includes('From My Crescent setup.crescent-bundle'));
        assert.equal(await views.property((await views.button('Add', 'OpenSharedFileView')).id, 'Enabled'), 'false');
        assert.ok(!await there(resolve(theirs.config, 'themes')), 'something was written before Add');
      });
      await check('added', async () => {
        for (const id of IDS) await views.press(called(await views.items(), id).box);
        await views.pressButton('Add', 'OpenSharedFileView');
        const lines = await waitFor(async () => {
          const now = await views.texts('OpenSharedFileView');
          return now.some(line => line.startsWith('Done.')) && now;
        }, 'Adding did not end', 60000);
        for (const line of ['theme harbor was added.', 'boost mail.example.com was added. It is off.', 'command user.shared was added.', 'key Ctrl+Shift+F8 was added.']) {
          assert.ok(lines.includes(line), `the window does not say "${line}": ${JSON.stringify(lines)}`);
        }
        assert.ok(lines.some(line => line.startsWith('mod example.tidy waits for your review')), JSON.stringify(lines));
        assert.equal(await text(resolve(theirs.config, 'themes/harbor/crescent.toml')), THEME);
        assert.match(await text(resolve(theirs.config, 'superboosts/mail.example.com/boost.toml')), /enabled = false/);
        assert.match(await text(resolve(theirs.config, 'commands.jsonc')), /\/\/ my own[\s\S]*user\.shared|user\.shared[\s\S]*\/\/ my own/);
        const keys = await text(resolve(theirs.config, 'keybindings.toml'));
        assert.ok(keys.startsWith('# mine\n') && keys.includes('"settings.open"') && keys.includes('"user.shared"'));
        assert.deepEqual((await readdir(resolve(theirs.config, 'themes'))), ['harbor'], 'a hidden folder is left over');
      });
      await check('keyRunsTheCommand', async () => {
        assert.ok(!(await targets(theirs)).some(one => one.url === target));
        await waitFor(async () => {
          await pressKey(theirs, 'F8');
          await sleep(1500);
          return (await targets(theirs)).some(one => one.url === target);
        }, 'The new key does not open the address of the new command');
      });
      await check('modWaits', async () => {
        assert.ok(!await there(resolve(theirs.config, 'mods')), 'the mod is in the config folder');
        const waiting = await readdir(resolve(theirs.data, 'Crescent Sync/incoming/mod.example.tidy'));
        assert.equal(waiting.filter(name => name.endsWith('.origin.json')).length, 1);
        assert.match(await text(resolve(theirs.data, 'Crescent Sync/incoming/mod.example.tidy', waiting.find(name => name.endsWith('.origin.json')))), /My Crescent setup\.crescent-bundle/);
        await sleep(3000);
        assert.ok(!(await targets(theirs)).some(one => /Tidy|panel\.html/.test(one.title + one.url)), 'something of the mod runs');
      });
      await check('onceMore', async () => {
        for (const node of await views.nodes()) {
          if (node.name === 'MdTextButton' && await views.property(node.id, 'Text') === 'Close') await views.press(node.id);
        }
        await waitFor(async () => { await views.again(); return !await views.has('OpenSharedFileView'); }, 'Close did not close the window');
        await views.pressButton('Open a shared file…', 'SettingsView');
        await views.waitForView('OpenSharedFileView', 'The window did not open again');
        const items = await views.items();
        for (const id of IDS.filter(one => one !== 'example.tidy')) {
          const item = called(items, id);
          assert.ok(!item.box && item.texts.includes('is here already'), `${id}: ${JSON.stringify(item.texts)}`);
        }
      });
    });
  } finally { await end(second); }

  // ---- Something changes while the window is open ----
  for (const wait of [500, 6000]) {
    const late = await makeWorld('late-' + wait, start2);
    const third = start(late, ['--crescent-test-open-from=' + shared]);
    try {
      await withViews(late, async views => {
        await openAdvanced(late, views);
        await views.pressButton('Open a shared file…', 'SettingsView');
        await views.waitForView('OpenSharedFileView', 'The window of the shared file did not open');
        await check(`changedMeanwhile (${wait} ms)`, async () => {
          await views.press(called(await views.items(), 'harbor').box);
          await mkdir(resolve(late.config, 'themes/harbor'), {recursive: true});
          await writeFile(resolve(late.config, 'themes/harbor/crescent.toml'), 'name = "Mine"\nbase = "lumen"\n');
          await sleep(wait);
          await views.pressButton('Add', 'OpenSharedFileView');
          const lines = await waitFor(async () => {
            const now = await views.texts('OpenSharedFileView');
            return now.some(line => line.startsWith('Done.')) && now;
          }, 'Adding did not end');
          assert.ok(lines.some(line => line.startsWith('theme harbor ') && !line.includes('was added')), JSON.stringify(lines));
          assert.equal(await text(resolve(late.config, 'themes/harbor/crescent.toml')), 'name = "Mine"\nbase = "lumen"\n');
          assert.ok(!await there(resolve(late.config, 'superboosts')) && await text(resolve(late.config, 'keybindings.toml')) === start2['keybindings.toml'], 'something that was not ticked is there');
        });
      });
    } finally { await end(third); }
  }
} catch (error) {
  if (Object.keys(failures).length === 0) failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...running]) await end(browser);
  server.closeAllConnections();
  server.close();
  await rm(scratch, {recursive: true, force: true, maxRetries: 5, retryDelay: 200}).catch(() => {});
}

const names = ['shareShowsAndTicksNothing', 'textOnAClick', 'savedAsShown', 'openShowsTheGroups', 'added', 'keyRunsTheCommand', 'modWaits', 'onceMore', 'changedMeanwhile (500 ms)',
  'changedMeanwhile (6000 ms)'];
const pass = names.every(name => name in results) && Object.keys(failures).length === 0;
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({pass, failures, ...results}, null, 2));
if (pass) console.log('BUNDLE_LIVE_PASS');
else {
  console.error('BUNDLE_LIVE_FAIL ' + JSON.stringify(failures));
  process.exitCode = 1;
}
