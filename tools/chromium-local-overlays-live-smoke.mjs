// The files of this computer alone, in an isolated packaged macOS development browser: local/commands.jsonc, local/live-folders.toml and local/downloads.toml.
// node tools/chromium-local-overlays-live-smoke.mjs <packaged binary> [report]
//
// What the two files of a pair come to is one function for the browser and `crescent config check` (native/core/config), with its own tests, and config_service_smoke has
// the reading, the status and the last good entries. This run is what those cannot reach: a key that is pressed, a page that opens, a download that lands in a folder.
//
//   aKeyRunsALocalCommand     a key of keybindings.toml that names an id only local/commands.jsonc has opens its page.
//   aLocalCommandTakesPlace   a key that names an id both files have opens the local entry's page, and never the shared one's.
//   anEditApplies             an edit of local/commands.jsonc changes what that key opens, with no restart.
//   aLocalDownloadRuleWins    a download goes to the folder of the rule in local/downloads.toml, not to that of the shared rule with the same id.
//   aLocalLiveFolderRuns      the program of an entry of local/live-folders.toml ran, and the shared one that it replaces did not; config-status.json has the run, the item that
//                             the program printed, and the file that declares it.
//   anEqualEntryIsAnother     the shared table's very words in local/live-folders.toml: its program runs at once, declared by that file.
//   theSharedOnesComeBack     with the three local files deleted, and no restart: the key opens the shared page, the key of the local command opens nothing, a download goes
//                             to the shared rule's folder, and the shared Live Folder's program runs again, though the words are the same.
//   aLiveFolderWaitsForItsPlace  a Live Folder whose program is {path:tools}/placed says which place it waits for and runs nothing; with the place in local/paths.toml, and no
//                             other change, its program runs.
//   nothingWasWritten         the shared files are byte for byte what they were.
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a temporary
// folder for the run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only (ONLY_LOCAL_HOSTS). Run my programs
// is on, and the only programs are three scripts of this run, which leave a file in that folder and print one address of this computer. No hub and no other computer takes part.
// Only the browser this run started is ended, also when the run is stopped (SIGINT, SIGTERM).
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {access, chmod, mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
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
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-',
  resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
const report = resolve(process.argv[3] || 'build/chromium-local-overlays-live-result.json');
// The real path (/var and /private/var are one folder), and a name that does not start with a dot: the folder rules of downloads refuse those.
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-local-overlays-'));
const home = resolve(scratch, 'home');
const data = resolve(scratch, 'data');
const config = resolve(scratch, 'config');
const downloads = resolve(home, 'Downloads');
for (const path of [downloads, resolve(data, 'Default'), resolve(config, 'local'), resolve(config, 'scripts')]) await mkdir(path, {recursive: true});

// Every path the browser asks for, in order. A .pdf is a download, the rest are pages.
const served = [];
const server = createServer((request, response) => {
  served.push(request.url);
  const name = request.url.slice(1);
  if (name.endsWith('.pdf')) return response.writeHead(200, {'content-type': 'application/pdf', 'content-disposition': 'attachment; filename="' + name + '"'}).end('%PDF-1.4\n%%EOF\n');
  response.writeHead(200, {'content-type': 'text/html'}).end('<!doctype html><title>' + name + '</title>');
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const url = name => `http://127.0.0.1:${server.address().port}/${name}`;

const commands = entries => JSON.stringify({commands: entries}) + '\n';
const liveFolder = (id, program) => `[live.${id}]\nname = "${id}"\nspace = "Work"\nrun = ["scripts/${program}"]\n`;
const rule = folder => `[download.papers]\ntype = "pdf"\nfolder = "~/${folder}"\n`;
// Each program of a Live Folder says that it ran, and prints one page.
const ran = program => resolve(scratch, program + '-ran');
const tools = resolve(scratch, 'tools');  // outside the config folder: a place of local/paths.toml
await mkdir(tools);
for (const program of ['shared', 'local', 'placed']) {
  const path = resolve(program === 'placed' ? tools : resolve(config, 'scripts'), program);
  await writeFile(path, `#!/bin/sh\ntouch "${ran(program)}"\necho '${JSON.stringify([{title: program, url: url('live-' + program)}])}'\n`);
  await chmod(path, 0o755);
}
const SHARED = {
  'commands.jsonc': commands([{id: 'user.board', title: 'Board', url: url('board-shared')}]),
  'keybindings.toml': '[all]\n"Ctrl+Shift+F9" = "user.here"\n"Ctrl+Shift+F10" = "user.board"\n',
  'live-folders.toml': liveFolder('review', 'shared'),
  'downloads.toml': rule('Shared'),
};
const here = {id: 'user.here', title: 'Here', url: url('only-here')};
const LOCAL = {
  'local/commands.jsonc': commands([here, {id: 'user.board', title: 'Board', url: url('board-local')}]),
  'local/live-folders.toml': liveFolder('review', 'local'),
  'local/downloads.toml': rule('Here'),
};
const save = async files => { for (const [name, text] of Object.entries(files)) await writeFile(resolve(config, name), text); };
await save(SHARED);
await save(LOCAL);
await writeFile(resolve(data, 'Default', 'Preferences'), JSON.stringify({
  download: {default_directory: downloads, prompt_for_download: false},
  crescent: {workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Work'}]}},
}));
await writeFile(resolve(data, 'Local State'), JSON.stringify({crescent: {programs: {allowed: true}}}));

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
const exists = path => access(path).then(() => true, () => false);
const status = async () => JSON.parse(await readFile(resolve(data, 'config-status.json'), 'utf8'));
const listed = async () => (await status()).files.map(file => file.name).filter(name => name in LOCAL);
const liveProgram = async () => {
  const found = ((await status()).programs || []).filter(program => program.kind === 'live_folder' && program.id === 'review');
  return found.map(program => program.file + ' ' + program.program).join(', ');
};
// The run of the Live Folder that the browser recorded: an answer that was taken, after `since`.
const liveRun = async (since = '') => {
  const folder = ((await status()).liveFolders || []).find(each => each.id === 'review');
  return folder && !folder.problem && folder.lastRun && folder.lastOk > since && folder.items === 1 && folder;
};

const environment = {...process.env, HOME: home};
for (const name of Object.keys(environment)) if (name.startsWith('CRESCENT_')) delete environment[name];

const results = {}, failures = {};
async function check(name, body) {
  try { results[name] = await body(); } catch (error) { failures[name] = error.message; }
}

let child = null, cdp = null;
let ending = null;
const cleanUp = () => ending ??= endAll();
async function endAll() {
  try { cdp?.close(); } catch {}
  await child?.stop().catch(() => {});
  server.closeAllConnections();
  server.close();
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}
// The browser is in a process group of its own, so a signal to this run does not reach it. Another signal does not end this run before the browser is ended.
for (const [signal, code] of [['SIGINT', 130], ['SIGTERM', 143]]) process.on(signal, () => cleanUp().finally(() => process.exit(code)));
try {
  child = launchTestBrowser(binary, data, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config], ['about:blank'], environment);
  const endpoint = await waitFor(async () => {
    const [port, path] = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && path && 'ws://127.0.0.1:' + port + path;
  }, 'No loopback debugger');
  cdp = await connectCDP(endpoint);
  const {send} = cdp;
  const blank = (await waitFor(async () => (await send('Target.getTargets')).targetInfos.find(t => t.type === 'page' && t.url === 'about:blank'), 'No tab')).targetId;
  const {sessionId} = await send('Target.attachToTarget', {targetId: blank, flatten: true});
  // The entries of a file, and the keys that name them, are in use a moment after the file is read, and nothing outside says when. So a key is pressed again until it opens `page`.
  const pressed = async (name, page) => {
    const [windows, native] = name === 'F9' ? [120, 101] : [121, 109];
    const seen = [], until = Date.now() + 25000;
    for (let attempt = 0; Date.now() < until; ++attempt) {
      const from = served.length;
      await send('Target.activateTarget', {targetId: blank});
      for (const type of ['rawKeyDown', 'keyUp']) {
        await send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: windows, nativeVirtualKeyCode: native, key: name, code: name}, sessionId);
      }
      const end = Date.now() + 2500;
      const opened = () => served.slice(from).filter(path => path !== '/favicon.ico');
      while (Date.now() < end && !opened().length) await sleep(100);
      seen.push(...opened());
      if (page && opened().includes('/' + page)) return seen;
      if (!page && attempt === 2) return seen;
      await sleep(500);  // the page as it was before the edit opens at once
    }
    throw new Error(`Ctrl+Shift+${name} did not open ${page}; it opened ${JSON.stringify(seen)}`);
  };
  const download = async (name, folder) => {
    await send('Target.createTarget', {url: url(name)});
    await waitFor(async () => await exists(resolve(home, 'Here', name)) || await exists(resolve(home, 'Shared', name)) || await exists(resolve(downloads, name)), name + ' was not downloaded');
    assert.ok(await exists(resolve(home, folder, name)), `${name} is not in ~/${folder}`);
  };
  await waitFor(async () => (await listed()).length === 3, 'config-status.json does not list the three local files');

  await check('aKeyRunsALocalCommand', async () => ({opened: await pressed('F9', 'only-here')}));
  await check('aLocalCommandTakesPlace', async () => {
    const opened = await pressed('F10', 'board-local');
    assert.ok(!opened.includes('/board-shared'), 'the shared entry was used: ' + JSON.stringify(opened));
    return {opened};
  });
  await check('anEditApplies', async () => {
    await save({'local/commands.jsonc': commands([here, {id: 'user.board', title: 'Board', url: url('board-edited')}])});
    return {opened: await pressed('F10', 'board-edited')};
  });
  await check('aLocalDownloadRuleWins', async () => {
    await download('first.pdf', 'Here');
    return true;
  });
  let localRun = null;
  await check('aLocalLiveFolderRuns', async () => {
    await waitFor(async () => await liveProgram() === 'local/live-folders.toml scripts/local', 'the local entry\'s program is not listed as its own');
    localRun = await waitFor(liveRun, 'no run of the local entry\'s program is recorded', 90000);
    assert.ok(await exists(ran('local')), 'the local program did not run');
    assert.ok(!await exists(ran('shared')), 'the shared program ran');
    return {program: await liveProgram(), items: localRun.items};
  });
  // The interval is 30 minutes, so each of these runs is there for the change of the file alone.
  await check('anEqualEntryIsAnother', async () => {
    await save({'local/live-folders.toml': SHARED['live-folders.toml']});
    await waitFor(async () => await liveProgram() === 'local/live-folders.toml scripts/shared', 'the program is not listed as the local file\'s');
    localRun = await waitFor(() => liveRun(localRun?.lastOk), 'no run of the equal local entry is recorded', 90000);
    return {program: await liveProgram()};
  });
  await check('theSharedOnesComeBack', async () => {
    for (const name of Object.keys(LOCAL)) await rm(resolve(config, name));
    await waitFor(async () => (await listed()).length === 0, 'config-status.json still lists a local file that is gone');
    const opened = await pressed('F10', 'board-shared');
    const nothing = await pressed('F9', null);
    assert.deepEqual(nothing, [], 'the key of a command that is gone opened something');
    await download('second.pdf', 'Shared');
    await waitFor(async () => await liveProgram() === 'live-folders.toml scripts/shared', 'the shared entry\'s program is not listed again');
    await waitFor(() => liveRun(localRun?.lastOk), 'no run of the shared entry\'s program is recorded', 90000);
    assert.ok(await exists(ran('shared')), 'the shared program did not run');
    return {opened};
  });
  await check('aLiveFolderWaitsForItsPlace', async () => {
    const said = async () => ((await status()).programs || []).find(program => program.kind === 'live_folder' && program.id === 'placed')?.skipped;
    await save({'local/live-folders.toml': '[live.placed]\nname = "placed"\nspace = "Work"\nrun = ["{path:tools}/placed"]\n'});
    const waits = await waitFor(said, 'the program that waits for a place is not listed as one');
    assert.equal(waits, 'choose a folder for `tools` on this computer');
    assert.ok(!await exists(ran('placed')), 'the program ran with no place');
    await save({'local/paths.toml': `[paths]\ntools = ${JSON.stringify(tools)}\n`});
    await waitFor(() => exists(ran('placed')), 'the program did not run from its place', 90000);
    await waitFor(async () => !await said(), 'the program is still said to wait');
    for (const name of ['local/live-folders.toml', 'local/paths.toml']) await rm(resolve(config, name));
    return {waits};
  });
  await check('nothingWasWritten', async () => {
    for (const [name, text] of Object.entries(SHARED)) assert.equal(await readFile(resolve(config, name), 'utf8'), text, name + ' changed');
    return true;
  });
} catch (error) {
  failures.harness = (error.stack || error.message) + (child ? '\nbrowser output: ' + child.output().slice(-600) : '');
} finally {
  await cleanUp();
}

const names = ['aKeyRunsALocalCommand', 'aLocalCommandTakesPlace', 'anEditApplies', 'aLocalDownloadRuleWins', 'aLocalLiveFolderRuns', 'anEqualEntryIsAnother', 'theSharedOnesComeBack', 'aLiveFolderWaitsForItsPlace', 'nothingWasWritten'];
const pass = names.every(name => name in results) && Object.keys(failures).length === 0;
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({pass, failures, ...results}, null, 2));
if (pass) console.log('LOCAL_OVERLAYS_LIVE_PASS');
else {
  console.error('LOCAL_OVERLAYS_LIVE_FAIL ' + JSON.stringify(failures));
  process.exitCode = 1;
}
