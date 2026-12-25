// Copyright 2026 Crescent Authors. MIT License.
// "Sync my customizations" between two real browsers, in an isolated packaged macOS development browser. Both have joined a headless Hub (native/core/sync/tools/dev_hub.cc) on this
// computer's private address, as in tools/chromium-mac-sync-qa.mjs. No account and no real Hub.
// node tools/chromium-entry-sync-live-smoke.mjs <packaged binary> --dev-hub <crescent_dev_hub binary> [report]
//
//   offAtFirst       joined and with the switch off, an edited settings.toml sends nothing and changes nothing on the other computer.
//   switchedOn       the switch in Settings > Account, pressed on both: the one setting both have is in the Hub, and both say it is synced.
//   editArrives      a setting edited on one side arrives on the other: only its value changes there, the old file is in config-backups/ and the history has it as sync's.
//   bothEdited       edited on both sides: one of them asks, with both values, and no file changes. (Twice: at the same moment, and with 4 seconds between.)
//   answered         "Use the others’" on the one that asks: exactly the value that was shown is written there, and the other file stays.
//   undoTravels      Settings > Advanced > Changes undoes what arrived, and the undo goes to the other computer as an edit does. After that nothing goes back and forth.
//   goneIsAsked      a setting taken out of the file asks; "Remove on all computers" takes it out of the other file too.
//   programStays     of the menu entries of one computer, the one whose command runs a program there stays there, and Settings' status says why. The others are sent.
//   menuArrives      those are in the other's menus.toml, below what the person wrote there, and in its command bar.
//   ruleArrives      a rule written on one side arrives on the other and works there: a Shift-click that opens in Peek without it adds a tab (chromium-rules-live-smoke.mjs has the control).
//   becomesProgram   the command of an arrived menu entry is made one that runs a program: the row in the open command bar says that it may not.
//   commandStays     the command that runs a program stays, and Settings' status says why. So does the row for the one that became a program on the other computer: that file is not touched.
//   commandWaits     a command written on one side is not in the other's file, and a key that is bound to it there opens nothing, until the person has read it in Settings and presses.
//   commandAdded     "Add" writes it there, below what the person wrote, and the key opens its page.
//   commandLeft      changed, it waits again and the old one goes on. "Leave it as it is": the file stays, and it is not asked again.
//   commandChanged   changed once more, it asks again. "Change" writes that version, and the key opens it.
//   commandGoes      taken out on one side and "Remove on all computers" there: it goes from the other file without a click, and the key opens nothing.
//   panelArrives     a mod's panel written on one side arrives on the other without open_at_start, and so does a mod's widget.
//   widgetStays      a widget with exec stays, and Settings' status says why.
//   modeArrives      a file in modes/ arrives as a file, and is not on there.
//   modeIsOn         a key turns it on there, an edit of it on the other side shows in the mode that is on, and the other side stays without a mode.
//   modeGoes         the file deleted on one side is asked about; "Remove on all computers" takes it out on the other, where the mode goes off, and keeps a copy.
//   restarted        what was edited while a browser was closed arrives after its next start.
//   offStopsIt       switched off on one side: nothing arrives there any more, and nothing leaves it.
//   nothingElse      all the time, the Hub had the rows of this run and no other, and no comment, no other setting, nothing of local/ and no path of either computer.
// Not reachable here: a browser that is the Hub itself, an account link that pauses, a Move, and how the card looks (docs/implementation-status.md).
//
// Rules of the run: each browser is --headless=new with a HOME, a data folder and a config folder of its own, new and removed at the end. The browsers reach this computer only. Only
// what this run started is ended.
import assert from 'node:assert/strict';
import {execFile, spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {copyFile, mkdir, mkdtemp, readdir, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {createServer as createPages} from 'node:http';
import {createServer} from 'node:net';
import {networkInterfaces, tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
const words = process.argv.slice(2);
const hubAt = words.indexOf('--dev-hub');
const [devHub] = hubAt < 0 ? [] : words.splice(hubAt, 2).slice(1);
assert.ok(words[0], 'A packaged development browser binary is required');
assert.ok(devHub, 'Give --dev-hub <crescent_dev_hub binary> (cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync --target crescent_dev_hub)');
const binary = resolve(words[0]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const report = resolve(words[1] || 'build/chromium-entry-sync-live-result.json');
// A joining computer never uses loopback.
const lan = Object.values(networkInterfaces()).flat().find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.)/.test(a.address));
assert.ok(lan, 'This test needs a private IPv4 address on this computer');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '127.0.0.1', () => { const {port} = s.address(); s.close(() => done(port)); }); });
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-entry-sync-live-'));

async function waitFor(check, description, timeout = 30000) {
  const end = Date.now() + timeout;
  let last = '';
  do {
    try {
      const result = await check();
      if (result) return result;
    } catch (error) { last = error.message; }
    await sleep(250);
  } while (Date.now() < end);
  throw new Error(description + (last ? ' (' + last + ')' : ''));
}
// Long enough for the quiet time of a file (10 s), a look (30 s), the send, and the other computer's look and write.
const TRAVEL = 150000;
const SETTLED = 75000;

// ---- The Hub ----
let hub;
const hubFiles = {code: resolve(scratch, 'code.txt'), tree: resolve(scratch, 'hub-tree.json')};
const hubSay = line => hub.stdin.write(line + '\n');
async function hubState() {
  await rm(hubFiles.tree, {force: true});
  hubSay('dump ' + hubFiles.tree);
  return await waitFor(async () => JSON.parse(await readFile(hubFiles.tree, 'utf8')).state, 'The Hub did not dump its tree', 10000);
}
const SIZE = 'cfg.set.appearance.tab_size';
const entryRows = async () => Object.fromEntries(Object.entries((await hubState()).collections?.settings ?? {}).filter(([key]) => key.startsWith('cfg.')).map(([key, row]) => [key, row.value]));
const hubHas = value => waitFor(async () => { const row = (await entryRows())[SIZE]; return row && (value === null ? row.deleted === true : row.value === value); }, `The Hub does not have ${value}`, TRAVEL);

// ---- The computers ----
const KEYBINDINGS = '[all]\n"Ctrl+Shift+F7" = { command = "user.sign", priority = "browser" }\n"Ctrl+Shift+F8" = { command = "user.page", priority = "browser" }\n"Ctrl+Shift+F9" = { command = "settings.open", priority = "browser" }\n"Ctrl+Shift+F10" = { command = "mode.show", priority = "browser" }\n"Ctrl+Shift+F11" = { command = "mode:focus", priority = "browser" }\n';
const LOCAL = 'words-of-local-alone';
const SIGN = 'sign';
const canary = name => `words-of-${name}-alone`;
const settings = (name, size) => `# ${canary(name)}\n[appearance]\n${size ? `tab_size = "${size}"  # the tabs\n` : ''}\n[scripts]\ncontrol = false\n`;
async function makeComputer(name) {
  const root = resolve(scratch, name);
  const computer = {name, root, data: resolve(root, 'data'), config: resolve(root, 'config'), home: resolve(root, 'home'), code: resolve(root, 'code.txt'), trace: resolve(root, 'trace.jsonl'), browser: null};
  for (const folder of [computer.data, computer.config, computer.home, resolve(computer.data, 'Default')]) await mkdir(folder, {recursive: true, mode: 0o700});
  await writeFile(resolve(computer.data, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}}}));
  await writeFile(resolve(computer.config, 'keybindings.toml'), KEYBINDINGS);
  await writeFile(resolve(computer.config, 'settings.toml'), settings(name, 'compact'));
  // What stays, on both: a comment of the person's in each file, and what is in local/.
  for (const other of ['rules.toml', 'menus.toml', 'layout.toml']) await writeFile(resolve(computer.config, other), `# ${canary(name)}\n`);
  await mkdir(resolve(computer.config, 'local'), {mode: 0o700});
  await writeFile(resolve(computer.config, 'local', 'rules.toml'), `[rule.stays]\ncontains = "/${LOCAL}"\npeek = false\n`);
  await writeFile(resolve(computer.config, 'local', 'menus.toml'), `[menu.stays]\ncommand = "tab.duplicate"\ntitle = "${LOCAL}"\n`);
  await writeFile(resolve(computer.config, 'commands.jsonc'), commands(computer, DOCUMENTS));
  return computer;
}
const DOCUMENTS = {title: 'Documents', url: 'https://docs.example.com/'};
// What the key after another one opens, as the sign that the first one was handled (`opens`). It stays on its computer: a word with a dot can pass for an address.
const sign = () => ({id: 'user.sign', title: LOCAL, url: address + SIGN, aliases: ['sign.here']});
// `docs`: what user.docs is. The comment stays, as in every file.
const commands = (computer, docs, ...more) => `// ${canary(computer.name)}\n` + JSON.stringify({commands: [{id: 'user.docs', ...docs}, {id: 'user.build', title: 'Build', run: ['/usr/bin/true']}, sign(), ...more]}, null, 2) + '\n';
const commandsFile = computer => resolve(computer.config, 'commands.jsonc');
const file = computer => resolve(computer.config, 'settings.toml');
const textOf = computer => readFile(file(computer), 'utf8');
const save = (computer, size) => writeFile(file(computer), settings(computer.name, size));
const has = (computer, size) => waitFor(async () => { assert.equal(await textOf(computer), settings(computer.name, size)); return true; }, `${computer.name} does not have ${size}`, TRAVEL);
const status = async computer => JSON.parse(await readFile(resolve(computer.data, 'config-status.json'), 'utf8'));
const entrySync = async computer => (await status(computer)).entrySync;
const changes = async computer => (await readFile(resolve(computer.data, 'config-history', 'index.jsonl'), 'utf8')).trim().split('\n').map(line => JSON.parse(line));
const isSynced = computer => waitFor(async () => (await entrySync(computer))?.entries?.some(entry => entry.id === 'appearance.tab_size' && entry.synced), `${computer.name} does not say that it is synced`, TRAVEL);

function start(computer) {
  const env = {...process.env, HOME: computer.home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  computer.browser = launchTestBrowser(binary, computer.data, null, 'Default', ['--headless=new', `${ONLY_LOCAL_HOSTS}, EXCLUDE ${lan.address}`, '--crescent-config-dir=' + computer.config,
    '--crescent-join-hub-qa', '--crescent-join-hub-qa-pair=' + computer.code, '--crescent-mac-sync-qa=' + computer.trace, '--enable-ui-devtools=0',
    '--enable-features=ui-debug-tools-enable-synthetic-events', '--disable-features=SystemNotifications,MacAppCodeSignClone'], ['about:blank'], env);
}
async function end(computer) {
  const browser = computer.browser;
  computer.browser = null;
  if (!browser) return;
  try { await browser.stop(); } catch {}
  for (const name of ['DevToolsActivePort', 'UIDevToolsActivePort']) await rm(resolve(computer.data, name), {force: true});
}
const isLinked = computer => waitFor(async () => (await readFile(computer.trace, 'utf8')).split('\n').slice(0, -1).some(line => line && JSON.parse(line).event === 'link'), computer.name + ' did not join', 120000);

const KEYS = {F7: [118, 98], F8: [119, 100], F9: [120, 101], F10: [121, 109], F11: [122, 103]};
async function withPages(computer, action) {
  const [port, path] = await waitFor(async () => {
    const lines = (await readFile(resolve(computer.data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return lines.length === 2 && /^\d+$/.test(lines[0]) && lines;
  }, 'No loopback debugger');
  const cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
  try {
    const target = await waitFor(async () => (await cdp.send('Target.getTargets')).targetInfos.find(one => one.type === 'page'), 'No tab');
    const attach = async targetId => (await cdp.send('Target.attachToTarget', {targetId, flatten: true})).sessionId;
    return await action(cdp, target.targetId, attach);
  } finally { cdp.close(); }
}
const pressKey = (computer, key) => withPages(computer, async (cdp, page, attach) => sendKey(cdp, await attach(page), key));
async function sendKey(cdp, session, key) {
  const [windows, native] = KEYS[key];
  for (const type of ['rawKeyDown', 'keyUp']) {
    await cdp.send('Input.dispatchKeyEvent', {type, key, code: key, windowsVirtualKeyCode: windows, nativeVirtualKeyCode: native, modifiers: 2 | 8}, session);
  }
}

// The browser's own views, over the Views debugger, with Settings open. Or with what `key` opens.
async function withSettings(computer, action, key = null) {
  const port = await waitFor(async () => {
    const said = (await readFile(resolve(computer.data, 'UIDevToolsActivePort'), 'utf8')).trim();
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
  const textOfNode = async id => {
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
  const labels = async inSettings => {
    const said = [];
    for (const node of await nodes()) {
      if (node.name === 'Label' && node.inside.some(one => one.name === 'SettingsView') === inSettings) said.push(await textOfNode(node.id));
    }
    return said;
  };
  // The control of class `kind` in the row of Settings whose title `matches`.
  const inRow = async (matches, kind) => {
    const all = await nodes();
    for (const node of all) {
      if (node.name !== 'Label') continue;
      const row = node.inside.findLast(one => one.name === 'SettingsRow' || one.name === 'SettingsTabButton');
      if (!row || !matches(await textOfNode(node.id))) continue;
      if (kind === row.name) return row;
      const control = all.find(one => one.name === kind && one.inside.some(parent => parent.id === row.id));
      if (control) return control;
    }
    return null;
  };
  const dialogButton = async label => {
    for (const node of await nodes()) if (node.name === 'MdTextButton' && await textOfNode(node.id) === label) return node;
    return null;
  };
  const views = {
    labels,
    // The card is drawn anew when something of it changes, so what was found may be gone when it is pressed: it is looked for again.
    pressInRow: (title, kind) => waitFor(async () => {
      const found = await views.find(title, kind);
      if (!found) return false;
      await press(found.id);
      return true;
    }, 'Settings has no ' + title),
    find: (title, kind) => inRow(typeof title === 'string' ? said => said === title : title, kind),
    // A label outside Settings: a row of the command bar, whose list is drawn anew when a file changes.
    shows: (what, timeout) => waitFor(async () => (await labels(false)).find(said => said === what), 'The command bar does not show ' + what, timeout),
    says: (what, timeout) => waitFor(async () => (await labels(true)).find(said => said.includes(what)), 'Settings does not say ' + what, timeout),
    page: async (tab, heading) => {
      await views.pressInRow(tab, 'SettingsTabButton');
      await waitFor(async () => (await labels(true)).includes(heading), 'Settings has no ' + heading);
    },
    // Waits for the dialog that has `button`, and gives its texts. A dialog takes no press in its first half second.
    dialog: async button => {
      await waitFor(async () => {
        await again();
        return dialogButton(button);
      }, 'No dialog with ' + button);
      await sleep(1000);
      return (await labels(false)).join('\n');
    },
    pressDialog: async label => press((await waitFor(() => dialogButton(label), 'No button ' + label)).id),
  };
  try {
    if (key) {
      await pressKey(computer, key);
      await sleep(1000);
      await again();
      return await action(views);
    }
    await waitFor(async () => {
      await pressKey(computer, 'F9');  // just after a start the key may not be bound yet; once Settings is open the key only shows it
      await sleep(1000);
      await again();
      return views.find('Advanced', 'SettingsTabButton');
    }, 'Settings did not open', 60000);
    return await action(views);
  } finally { ui.close(); }
}
const SWITCH = 'Sync my customizations';
const pressSwitch = computer => withSettings(computer, async views => {
  await views.page('Account', 'Customizations');
  await views.pressInRow(SWITCH, 'SettingsSwitch');
});

const results = {}, failures = {}, began = Date.now();
// A run takes about half an hour, and its report comes at the end.
const say = (name, how) => console.error(`${Math.round((Date.now() - began) / 1000)} s  ${name}: ${how}`);
async function check(name, body) {
  try { results[name] = (await body()) ?? true; } catch (error) { failures[name] = error.message; say(name, 'failed'); throw error; }
  // After every check: what the Hub holds of either computer.
  const state = await hubState(), text = JSON.stringify(state);
  const keys = Object.keys(state.collections?.settings ?? {}).filter(key => key.startsWith('cfg.'));
  try {
    assert.ok(keys.every(key => ROWS.includes(key)), 'rows ' + keys.join(', '));
    for (const secret of [canary('one'), canary('two'), LOCAL, 'user.build', 'the tabs', 'open_at_start', '/usr/bin/true', '"control"', scratch]) assert.ok(!text.includes(secret), 'the Hub has ' + secret);
  } catch (error) { failures.nothingElse = `after ${name}: ${error.message}`; say(name, 'failed, in what the Hub has'); throw error; }
  say(name, 'ok');
}

const ROWS = [SIZE, 'cfg.rule.quiet', 'cfg.cmd.user.docs', 'cfg.cmd.user.page', 'cfg.menu.arrived', 'cfg.menu.documents', 'cfg.panel.notes', 'cfg.widget.timer', 'cfg.mode.focus'];
const NAMES = ['offAtFirst', 'switchedOn', 'editArrives', 'bothEdited (0 ms)', 'answered (0 ms)', 'bothEdited (4000 ms)', 'answered (4000 ms)', 'undoTravels', 'goneIsAsked', 'programStays', 'menuArrives', 'ruleArrives', 'becomesProgram', 'commandStays', 'commandWaits', 'commandAdded', 'commandLeft', 'commandChanged', 'commandGoes', 'panelArrives', 'widgetStays', 'modeArrives', 'modeIsOn', 'modeGoes', 'restarted', 'offStopsIt'];
const all = [];
// Every path is a page with one link that fills it.
const pages = createPages((request, response) => {
  response.setHeader('content-type', 'text/html');
  response.end(`<!doctype html><title>${request.url.slice(1)}</title><a href="/linked" style="position:fixed;inset:0">link</a>`);
});
await new Promise(done => pages.listen(0, '127.0.0.1', done));
const address = `http://127.0.0.1:${pages.address().port}/`;
try {
  const port = await freePort();
  const profile = randomUUID();
  hub = spawn(devHub, ['--state', resolve(scratch, 'hub'), '--host', lan.address, '--port', String(port), '--auto-approve', '--no-bonjour', '--hub-mac-profile', profile, '--hub-mac-name', 'Hub',
    '--code-file', hubFiles.code], {stdio: ['pipe', 'ignore', 'ignore']});
  const firstCode = await waitFor(() => readFile(hubFiles.code, 'utf8'), 'The Hub made no pairing code', 20000);
  hubSay('command ' + JSON.stringify({actor: {type: 'user', name: 'hub-mac'}, ops: [
    {op: 'node.create', id: profile, type: 'profile', parent: 'root', pos: 'i', meta: {name: 'Work'}},
    {op: 'node.create', id: `${profile}_${randomUUID()}`, type: 'space', parent: profile, pos: 'i', meta: {name: 'Home'}}]}));
  const one = await makeComputer('one'), two = await makeComputer('two');
  all.push(one, two);
  await copyFile(hubFiles.code, one.code);
  start(one);
  await isLinked(one);
  hubSay('pair');
  await waitFor(async () => { const code = await readFile(hubFiles.code, 'utf8'); return code.trim() && code !== firstCode; }, 'The Hub made no second pairing code', 20000);
  await copyFile(hubFiles.code, two.code);
  start(two);
  await isLinked(two);

  await check('offAtFirst', async () => {
    await save(one, 'large');
    await sleep(SETTLED);
    assert.deepEqual(await entryRows(), {});
    assert.equal(await textOf(two), settings('two', 'compact'));
    assert.equal(await entrySync(one), undefined);
    await save(one, 'compact');
  });
  await check('switchedOn', async () => {
    await pressSwitch(one);
    await hubHas('compact');
    await isSynced(one);
    assert.equal(await entrySync(two), undefined, 'the other computer is not asked to join in');
    await pressSwitch(two);
    await isSynced(two);
    assert.equal(await textOf(one), settings('one', 'compact'));
    assert.equal(await textOf(two), settings('two', 'compact'));
    await withSettings(one, async views => {
      await views.page('Account', 'Customizations');
      await views.says('Settings: 1 synced');
    });
  });
  // The change is noted just after the file has its new text.
  const newestIsSync = computer => waitFor(async () => {
    const change = (await changes(computer)).at(-1);
    return change?.source === 'sync' && change;
  }, 'The newest change is not from sync');
  await check('editArrives', async () => {
    await save(one, 'large');
    await has(two, 'large');
    const change = await newestIsSync(two);
    assert.deepEqual(change.files.map(entry => entry.path), ['settings.toml']);
    const kept = await readdir(resolve(two.config, 'config-backups'), {recursive: true});
    assert.ok(kept.length > 0, 'no copy of the old file');
    await isSynced(two);
  });

  // `mine` and `others`: the texts of the two at the question; the one that asks is whoever looked second.
  let asks, other;
  let sizes = {one: 'compact', two: 'default'};
  for (const wait of [0, 4000]) {
    await check(`bothEdited (${wait} ms)`, async () => {
      await save(one, sizes.one);
      await sleep(wait);
      await save(two, sizes.two);
      asks = await waitFor(async () => {
        for (const computer of all) if ((await entrySync(computer))?.differs?.includes('appearance.tab_size')) return computer;
        return null;
      }, 'Neither computer asks', TRAVEL);
      other = asks === one ? two : one;
      await sleep(SETTLED);
      for (const computer of all) assert.equal(await textOf(computer), settings(computer.name, sizes[computer.name]), 'a file changed before anyone answered');
      assert.deepEqual((await entryRows())[SIZE], {v: 1, value: sizes[other.name]});
    });
    await check(`answered (${wait} ms)`, async () => {
      await withSettings(asks, async views => {
        await views.page('Account', 'Customizations');
        const question = await views.says('different on this computer and on your others');
        assert.ok(question.includes(`appearance.tab_size (“${sizes[asks.name]}” here, “${sizes[other.name]}” on your others)`), question);
        await views.pressInRow('Change them on this computer.', 'LabelButton');
      });
      await has(asks, sizes[other.name]);
      assert.equal(await textOf(other), settings(other.name, sizes[other.name]));
      await newestIsSync(asks);
      await isSynced(asks);
    });
    if (wait === 0) {
      // Another start for the second time: both agree on `sizes[other]`, so the two new values are the two others.
      const left = ['compact', 'default', 'large'].filter(size => size !== sizes[other.name]);
      sizes = {one: left[0], two: left[1]};
    }
  }
  await check('undoTravels', async () => {
    const back = sizes[asks.name];
    await withSettings(asks, async views => {
      await views.page('Advanced', 'Changes');
      await views.pressInRow(said => said.endsWith(' · settings.toml · sync'), 'LabelButton');
      await views.dialog('Undo this change…');
      await views.pressDialog('Undo this change…');
      await views.dialog('Undo');
      await views.pressDialog('Undo');
      await waitFor(async () => await textOf(asks) === settings(asks.name, back), 'The undo did not put the value back');
      await views.dialog('Done');
      await views.pressDialog('Done');
    });
    await has(other, back);
    await newestIsSync(other);
    const counts = [(await changes(one)).length, (await changes(two)).length];
    await sleep(SETTLED);
    assert.deepEqual([(await changes(one)).length, (await changes(two)).length], counts, 'it goes back and forth');
    for (const computer of all) assert.equal(await textOf(computer), settings(computer.name, back));
  });
  await check('goneIsAsked', async () => {
    const before = await textOf(two);
    await save(one, null);
    await waitFor(async () => (await entrySync(one))?.gone?.includes('appearance.tab_size'), 'It is not asked', TRAVEL);
    await sleep(SETTLED);
    assert.equal(await textOf(two), before, 'the other file changed before anyone answered');
    await withSettings(one, async views => {
      await views.page('Account', 'Customizations');
      await views.says('gone from settings.toml here');
      await views.pressInRow('Take them out of settings.toml everywhere.', 'LabelButton');
    });
    await hubHas(null);
    await waitFor(async () => !(await textOf(two)).includes('tab_size'), 'It is still in the other file', TRAVEL);
    assert.ok((await textOf(two)).includes('control = false'), 'something else went too');
  });
  await check('programStays', async () => {
    await writeFile(resolve(one.config, 'menus.toml'), `# ${canary('one')}
[menu.arrived]
command = "tab.duplicate"
title = "Mode: Arrived"  # the tabs

[menu.documents]
command = "user.docs"
title = "Mode: Documents"

[menu.build]
command = "user.build"
title = "Mode: Build"
`);
    const held = await waitFor(async () => (await entrySync(one))?.entries?.find(entry => entry.id === 'menu.build'), 'The status does not name it', TRAVEL);
    assert.deepEqual([held.synced, held.reason], [false, 'NAMES_PROGRAM']);
    await waitFor(async () => { const rows = await entryRows(); return rows['cfg.menu.arrived'] && rows['cfg.menu.documents']; }, 'The other two are not in the Hub', TRAVEL);
    await sleep(SETTLED);
    assert.equal((await entryRows())['cfg.menu.build'], undefined);
  });
  const inBar = (computer, action) => withSettings(computer, action, 'F10');
  await check('menuArrives', async () => {
    const text = await waitFor(async () => { const now = await readFile(resolve(two.config, 'menus.toml'), 'utf8'); return now.includes('[menu.arrived]') && now.includes('[menu.documents]') && now; }, 'They are not in the file', TRAVEL);
    assert.ok(text.startsWith(`# ${canary('two')}\n`), text);
    assert.ok(!text.includes('menu.build') && !text.includes('the tabs') && !text.includes(LOCAL), text);
    await newestIsSync(two);
  });
  await check('ruleArrives', async () => {
    await writeFile(resolve(one.config, 'rules.toml'), `# ${canary('one')}\n[rule.quiet]\ncontains = "/nopeek"  # the tabs\npeek = false\n`);
    const text = await waitFor(async () => { const now = await readFile(resolve(two.config, 'rules.toml'), 'utf8'); return now.includes('[rule.quiet]') && now; }, 'It is not in the file', TRAVEL);
    assert.ok(text.startsWith(`# ${canary('two')}\n`) && !text.includes('the tabs') && !text.includes(LOCAL), text);
    // The tabs are counted by the `crescent` tool, which this computer lets in for that long.
    const before = await textOf(two);
    await writeFile(file(two), before.replace('control = false', 'control = true'));
    const tabs = async () => JSON.parse((await exec(resolve(contents, 'MacOS/crescent'), ['tabs', 'list', '--json'],
      {env: {...process.env, HOME: two.home, CRESCENT_USER_DATA_DIR: two.data, CRESCENT_CONFIG_DIR: two.config}})).stdout).data.tabs.length;
    await waitFor(tabs, 'The tool is not let in');
    await withPages(two, async (cdp, first, attach) => {
      const {targetId} = await cdp.send('Target.createTarget', {url: address + 'nopeek'});
      await cdp.send('Target.activateTarget', {targetId});
      const session = await attach(targetId);
      await waitFor(async () => (await cdp.send('Runtime.evaluate', {expression: "document.title === 'nopeek'", returnByValue: true}, session)).result.value, 'The page did not load');
      await sleep(1000);
      const count = await tabs();
      for (const type of ['mousePressed', 'mouseReleased']) await cdp.send('Input.dispatchMouseEvent', {type, x: 200, y: 200, button: 'left', clickCount: 1, modifiers: 8}, session);
      await sleep(3000);
      assert.equal(await tabs() - count, 1, 'the Shift-click opened no tab');
      for (const one of (await cdp.send('Target.getTargets')).targetInfos) if (one.type === 'page' && one.url.startsWith(address)) await cdp.send('Target.closeTarget', {targetId: one.targetId});
      await cdp.send('Target.activateTarget', {targetId: first});
    });
    await writeFile(file(two), before);
  });
  await check('becomesProgram', async () => {
    await inBar(two, async views => {
      await views.shows('Mode: Arrived');
      await views.shows('Mode: Documents');
      await writeFile(resolve(two.config, 'commands.jsonc'), commands(two, {title: 'Documents', run: ['/usr/bin/true']}));
      await views.shows('Mode: Documents: came from another computer, so it may not start a program');
      assert.ok((await views.shows('Mode: Arrived')));
    });
  });
  // The pages that a press of the key opened on `two`, by name. They are closed again. Another key is pressed after it, whose page always opens: once that one is there, what the first key does was done.
  // Both go to the tab that was there before, and a new tab counts when it has its address.
  const opens = () => withPages(two, async (cdp, page, attach) => {
    const tabs = async () => (await cdp.send('Target.getTargets')).targetInfos.filter(each => each.type === 'page');
    const before = (await tabs()).map(each => each.targetId), session = await attach(page);
    const added = async () => (await tabs()).filter(each => !before.includes(each.targetId));
    await sendKey(cdp, session, 'F8');
    // A key that comes while the tabs change places can be lost, so the second one is pressed again when nothing it could have opened is there or on its way.
    let pressed = 0;
    const opened = await waitFor(async () => {
      const now = await added();
      if (Date.now() - pressed > 4000 && now.every(each => each.url.startsWith(address) && each.url !== address + SIGN)) {
        pressed = Date.now();
        await cdp.send('Target.activateTarget', {targetId: page});
        await sendKey(cdp, session, 'F7');
        return false;
      }
      return now.some(each => each.url === address + SIGN) && now.every(each => each.url.startsWith(address)) && now;
    }, 'The key after it opened nothing');
    for (const each of opened) await cdp.send('Target.closeTarget', {targetId: each.targetId});
    await waitFor(async () => (await added()).length === 0, 'The pages did not close');
    return opened.map(each => each.url.slice(address.length)).filter(name => name !== SIGN);
  });
  const page = name => ({id: 'user.page', title: 'The page', url: address + name});
  const arrived = async () => ((await entrySync(two))?.arrived ?? []).includes('cmd.user.page');
  const waits = name => waitFor(async () => (await entryRows())['cfg.cmd.user.page']?.value?.url === address + name && await arrived(), `${name} does not wait`, TRAVEL);
  const writePage = name => writeFile(commandsFile(one), commands(one, DOCUMENTS, ...(name ? [page(name)] : [])));
  const pressCard = (row, ...texts) => withSettings(two, async views => {
    await views.page('Account', 'Customizations');
    for (const text of texts) await views.says(text);
    await views.pressInRow(row, 'LabelButton');
  });
  const alone = commands(two, {title: 'Documents', run: ['/usr/bin/true']});
  await check('commandStays', async () => {
    const held = await waitFor(async () => (await entrySync(one))?.entries?.find(entry => entry.id === 'cmd.user.build'), 'The status does not name it', TRAVEL);
    assert.deepEqual([held.synced, held.reason], [false, 'NAMES_PROGRAM']);
    await waitFor(async () => (await entrySync(two))?.entries?.some(entry => entry.id === 'cmd.user.docs' && !entry.synced && entry.reason === 'NAMES_PROGRAM'), 'The status of the other does not name the one that became a program', TRAVEL);
    await sleep(SETTLED);
    const rows = await entryRows();
    assert.equal(rows['cfg.cmd.user.build'], undefined);
    assert.deepEqual(rows['cfg.cmd.user.docs'], {v: 1, value: DOCUMENTS});
    assert.equal(await readFile(commandsFile(one), 'utf8'), commands(one, DOCUMENTS));
    assert.equal(await readFile(commandsFile(two), 'utf8'), alone);
  });
  await check('commandWaits', async () => {
    await writePage('first');
    await waits('first');
    await sleep(SETTLED);
    assert.equal(await readFile(commandsFile(two), 'utf8'), alone, 'the file changed before anyone answered');
    assert.deepEqual(await opens(), []);
  });
  await check('commandAdded', async () => {
    await pressCard('Write it into commands.jsonc here.', '“The page” (user.page) is a command on your other computers. It is not on this one until you add it:', `Opens ${address}first`, 'keybindings.toml here has a key for it.');
    const text = await waitFor(async () => { const now = await readFile(commandsFile(two), 'utf8'); return now.includes('user.page') && now; }, 'It is not in the file');
    assert.ok(text.startsWith(`// ${canary('two')}\n`) && text.includes('"/usr/bin/true"') && !text.includes(canary('one')), text);
    assert.ok(text.indexOf('user.build') < text.indexOf('user.page'), text);
    const change = await newestIsSync(two);
    assert.deepEqual(change.files.map(entry => entry.path), ['commands.jsonc']);
    await waitFor(async () => !await arrived(), 'It still waits');
    await waitFor(async () => (await opens()).join() === 'first', 'The key does not open it');
  });
  await check('commandLeft', async () => {
    const before = await readFile(commandsFile(two), 'utf8');
    await writePage('second');
    await waits('second');
    assert.deepEqual(await opens(), ['first']);
    await pressCard('Crescent asks again when it changes.', 'was changed on your other computers. It would be:', `Opens ${address}second`, 'Here it is still:', `Opens ${address}first`);
    await waitFor(async () => (await entrySync(two))?.entries?.some(entry => entry.id === 'cmd.user.page' && entry.reason === 'LEFT_OUT') && !await arrived(), 'It is not left', TRAVEL);
    await sleep(SETTLED);
    assert.equal(await arrived(), false, 'it is asked again');
    assert.equal(await readFile(commandsFile(two), 'utf8'), before);
    assert.equal((await entryRows())['cfg.cmd.user.page'].value.url, address + 'second', 'leaving it wrote something for the others');
  });
  await check('commandChanged', async () => {
    await writePage('third');
    await waits('third');
    assert.deepEqual(await opens(), ['first']);
    await pressCard('Change it on this computer too.', `Opens ${address}third`);
    await waitFor(async () => (await readFile(commandsFile(two), 'utf8')).includes(address + 'third'), 'It is not in the file');
    await waitFor(async () => (await opens()).join() === 'third', 'The key does not open it');
  });
  await check('commandGoes', async () => {
    await waitFor(async () => (await entrySync(two))?.entries?.some(entry => entry.id === 'cmd.user.page' && entry.synced), 'The other does not say that it is synced', TRAVEL);
    await writePage(null);
    await waitFor(async () => (await entrySync(one))?.gone?.includes('cmd.user.page'), 'It is not asked', TRAVEL);
    await withSettings(one, async views => {
      await views.page('Account', 'Customizations');
      await views.says('is gone from commands.jsonc here');
      await views.pressInRow('Take it out of commands.jsonc everywhere.', 'LabelButton');
    });
    await waitFor(async () => !(await readFile(commandsFile(two), 'utf8')).includes('user.page'), 'It is still in the other file', TRAVEL);
    assert.ok((await readFile(commandsFile(two), 'utf8')).includes('user.build'), 'something else went too');
    assert.deepEqual(await opens(), []);
  });
  await check('panelArrives', async () => {
    await writeFile(resolve(one.config, 'layout.toml'), `# ${canary('one')}
[panel.notes]
mod = "alex.notes"
open_at_start = true  # the tabs
side = "left"

[widget.timer]
slot = "sidebar.top"
source = "mod:alex.pomodoro/timer"

[widget.build]
slot = "sidebar.top"
exec = ["/usr/bin/true"]
`);
    const text = await waitFor(async () => { const now = await readFile(resolve(two.config, 'layout.toml'), 'utf8'); return now.includes('[panel.notes]') && now.includes('[widget.timer]') && now; }, 'They are not in the file', TRAVEL);
    assert.ok(text.startsWith(`# ${canary('two')}\n`) && text.includes('mod = "alex.notes"\nside = "left"') && text.includes('source = "mod:alex.pomodoro/timer"'), text);
    assert.ok(!text.includes('open_at_start') && !text.includes('exec') && !text.includes('the tabs'), text);
    assert.deepEqual((await entryRows())['cfg.panel.notes'], {v: 1, value: {mod: 'alex.notes', side: 'left'}});
  });
  await check('widgetStays', async () => {
    const held = await waitFor(async () => (await entrySync(one))?.entries?.find(entry => entry.id === 'widget.build'), 'The status does not name it', TRAVEL);
    assert.deepEqual([held.synced, held.reason], [false, 'STAYS_HERE']);
    await sleep(SETTLED);
    assert.equal((await entryRows())['cfg.widget.build'], undefined);
  });
  const mode = title => `# ${canary('one')}\ntitle = "${title}"  # the tabs\n\n[settings.sidebar]\nside = "right"\n`;
  const modeFile = computer => resolve(computer.config, 'modes', 'focus.toml');
  const missing = path => readFile(path).then(() => false, error => error.code === 'ENOENT');
  await check('modeArrives', async () => {
    await mkdir(resolve(one.config, 'modes'), {mode: 0o700});
    await writeFile(modeFile(one), mode('Focus'));
    const text = await waitFor(() => readFile(modeFile(two), 'utf8'), 'It has no file there', TRAVEL);
    assert.ok(text.endsWith('\ntitle = "Focus"\n\n[settings.sidebar]\nside = "right"\n') && !text.includes('the tabs') && !text.includes(canary('one')), text);
    // The history is written after the file.
    await waitFor(async () => (await changes(two)).at(-1)?.files.map(entry => entry.path).join() === 'modes/focus.toml', 'The history does not have it');
    await waitFor(async () => (await status(two)).files.some(each => each.name === 'modes/focus.toml'), 'The browser has not read it');
    assert.equal((await status(two)).mode, undefined, 'a mode is on');
  });
  await check('modeIsOn', async () => {
    await pressKey(two, 'F11');
    await waitFor(async () => { const now = (await status(two)).mode; return now?.on && now.selected === 'focus' && now.title === 'Focus'; }, 'The key did not turn it on');
    await writeFile(modeFile(one), mode('Focused'));
    await waitFor(async () => { const now = (await status(two)).mode; return now?.on && now.title === 'Focused'; }, 'The mode that is on did not change', TRAVEL);
    assert.equal((await status(one)).mode, undefined, 'a mode went on on the other side');
  });
  await check('modeGoes', async () => {
    await rm(modeFile(one));
    await waitFor(async () => (await entrySync(one))?.gone?.includes('mode.focus'), 'It is not asked', TRAVEL);
    await sleep(SETTLED);
    assert.ok((await readFile(modeFile(two), 'utf8')).includes('Focused'), 'it went before anyone answered');
    await withSettings(one, async views => {
      await views.page('Account', 'Customizations');
      await views.says('gone from modes/ here');
      await views.pressInRow('Take them out of modes/ everywhere.', 'LabelButton');
    });
    await waitFor(() => missing(modeFile(two)), 'It is still there', TRAVEL);
    await waitFor(async () => !(await status(two)).mode?.on, 'The mode is still on');
    const kept = await readdir(resolve(two.config, 'config-backups', 'replaced', 'modes', 'focus.toml'), {recursive: true});
    assert.ok(kept.some(name => name.endsWith('focus.toml')), 'its file was not kept');
  });
  await check('restarted', async () => {
    await save(two, 'compact');
    await writeFile(file(one), settings('one', null));
    await end(two);
    await start(two);
    await waitFor(async () => (await textOf(one)).includes('tab_size = "compact"'), 'It did not arrive after the start', TRAVEL + 60000);
  });
  await check('offStopsIt', async () => {
    await isSynced(two);
    await pressSwitch(two);
    await waitFor(async () => await entrySync(two) === undefined, 'It is still on');
    const before = await textOf(two);
    await writeFile(file(one), settings('one', 'large'));
    await hubHas('large');
    await sleep(SETTLED);
    assert.equal(await textOf(two), before, 'something arrived');
    await save(two, 'default');
    await sleep(SETTLED);
    assert.deepEqual((await entryRows())[SIZE], {v: 1, value: 'large'}, 'something left');
    assert.equal(await textOf(one), settings('one', 'large'));
  });
  results.nothingElse = true;
} catch (error) {
  failures.run ??= error.stack;
} finally {
  for (const computer of all) await end(computer);
  pages.close();
  if (hub) {
    hub.kill('SIGTERM');
  }
  if (!process.env.CRESCENT_QA_KEEP) await rm(scratch, {recursive: true, force: true});
}
const missed = [...NAMES, 'nothingElse'].filter(name => !results[name]);
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({results, failures, missed}, null, 2) + '\n');
console.log(JSON.stringify({results, failures, missed}, null, 2));
process.exitCode = missed.length || Object.keys(failures).length ? 1 : 0;
