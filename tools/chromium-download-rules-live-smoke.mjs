// downloads.toml in an isolated packaged macOS development browser, with a local server: node tools/chromium-download-rules-live-smoke.mjs <packaged binary>
//
// ruleFolderAndName     a download from a rule's site lands in the rule's folder under the rule's name, and another file in the download folder as always.
// dangerousStillWarns   a file of a dangerous type goes to the rule's folder and stays held there: no file appears under its final name.
// folderThatBecameALink a rule's folder that is a link out of the home folder is not used: the file lands in the download folder, nothing is written through it.
// extensionOverwrite    an extension that names another file and asks to overwrite it, for a download a rule named, does not get to write over that file, and the
//                       file it named is not one the rule cleans up.
// privateWindow         a private window's download ignores the rules and is in no record.
// cleanAfter            with a day made 4 seconds long (--crescent-test-download-day, which an official build does not have) and a folder standing for the Trash
//                       (--crescent-test-download-trash), an untouched file of a rule with clean_after_days = 1 is moved there, and one that was edited stays.
// Not reached here: the macOS Trash itself, the Library's mark, "Ask where to save". `open_with` is not built.
//
// HOME, the browser's data folder and the config folder are made new for the run and removed at the end. The browser reaches this computer only.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, mkdir, mkdtemp, readdir, readFile, realpath, rm, symlink, writeFile} from 'node:fs/promises';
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
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(dirname(binary), '..', 'Info.plist')])).stdout.trim(),
  'com.crescentbrowser.macos.dev');

// Not under a name that starts with a dot: the folder rules refuse those.
const scratch = await realpath(await mkdtemp(resolve(tmpdir(), 'crescent-download-rules-')));
const home = resolve(scratch, 'home');
const data = resolve(scratch, 'data');
const config = resolve(scratch, 'config');
const downloads = resolve(home, 'Downloads');
const trash = resolve(scratch, 'trash');
const outside = resolve(scratch, 'outside');
const extension = resolve(scratch, 'extension');
for (const path of [home, config, downloads, trash, outside, extension, resolve(data, 'Default')]) await mkdir(path, {recursive: true});
// Names mine.txt for every text file and asks to write over what is there.
await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'overwrites', version: '1', permissions: ['downloads'],
  background: {service_worker: 'worker.js'}}));
await writeFile(resolve(extension, 'worker.js'), `chrome.downloads.onDeterminingFilename.addListener((item, suggest) => {
  if (item.filename.endsWith('.txt')) suggest({filename: 'mine.txt', conflictAction: 'overwrite'});
  else suggest();
});`);
await writeFile(resolve(downloads, 'mine.txt'), 'the person\'s own file');
await symlink(outside, resolve(home, 'Away'));
await writeFile(resolve(data, 'Default', 'Preferences'), JSON.stringify({download: {default_directory: downloads, prompt_for_download: false}}));
await writeFile(resolve(config, 'downloads.toml'), `
[download.pdf]
type = "pdf"
folder = "~/Rule"
name = "kept-{name}"

[download.danger]
type = "command"
folder = "~/Rule"

[download.text]
type = "txt"
name = "named-{name}"
clean_after_days = 1

[download.away]
type = "csv"
folder = "~/Away"

[download.clean]
type = "zip"
folder = "~/Clean"
clean_after_days = 1
`);

const server = createServer((request, response) => {
  const name = decodeURIComponent(request.url.slice(1));
  // A program its server calls a PDF is always held (crescent/download_names.h).
  response.writeHead(200, {'content-type': name.endsWith('.command') ? 'application/pdf' : 'application/octet-stream', 'content-disposition': 'attachment; filename="' + name + '"'});
  response.end('body of ' + name);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const url = name => `http://127.0.0.1:${server.address().port}/${name}`;

async function waitFor(check, description, timeout = 20000) {
  const end = Date.now() + timeout;
  do {
    const result = await check().catch(() => false);
    if (result) return result;
    await sleep(100);
  } while (Date.now() < end);
  throw new Error(description);
}
const exists = path => access(path).then(() => true, () => false);
const files = path => readdir(path).catch(() => []);

const env = {...process.env, HOME: home};
for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
const child = launchTestBrowser(binary, data, extension, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config,
  '--crescent-test-download-day=4', '--crescent-test-download-trash=' + trash], ['about:blank'], env);
let cdp;
try {
  const endpoint = await waitFor(async () => {
    const [port, path] = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && path && 'ws://127.0.0.1:' + port + path;
  }, 'No loopback debugger');
  cdp = await connectCDP(endpoint);
  const {send} = cdp;
  const download = (name, browserContextId) => send('Target.createTarget', {url: url(name), ...(browserContextId ? {browserContextId} : {})});
  await sleep(4000);  // the first window has set the rules up

  await download('report.pdf');
  await waitFor(() => exists(resolve(home, 'Rule', 'kept-report.pdf')), 'ruleFolderAndName: no file in the rule\'s folder');
  await download('other.bin');
  await waitFor(() => exists(resolve(downloads, 'other.bin')), 'ruleFolderAndName: a file no rule matches is not in the download folder');
  await download('report.pdf');
  await waitFor(() => exists(resolve(home, 'Rule', 'kept-report (1).pdf')), 'ruleFolderAndName: a second file replaced the first');

  await download('run.command');
  await waitFor(async () => (await files(resolve(home, 'Rule'))).some(f => f.endsWith('.crdownload')), 'dangerousStillWarns: nothing held in the rule\'s folder');
  await sleep(2000);
  assert.equal(await exists(resolve(home, 'Rule', 'run.command')), false, 'dangerousStillWarns: the file got its name without a choice');

  await download('table.csv');
  await waitFor(() => exists(resolve(downloads, 'table.csv')), 'folderThatBecameALink: not in the download folder');
  assert.deepEqual(await files(outside), [], 'folderThatBecameALink: something was written through the link');

  await download('note.txt');
  await waitFor(() => exists(resolve(downloads, 'mine (1).txt')), 'extensionOverwrite: no second file under the extension\'s name');
  assert.equal(await readFile(resolve(downloads, 'mine.txt'), 'utf8'), 'the person\'s own file', 'extensionOverwrite: a file was written over');

  const {browserContextId} = await send('Target.createBrowserContext', {});
  await send('Browser.setDownloadBehavior', {behavior: 'allow', browserContextId, downloadPath: downloads}).catch(() => {});
  await download('secret.pdf', browserContextId);
  await waitFor(() => exists(resolve(downloads, 'secret.pdf')), 'privateWindow: not in the download folder');
  assert.equal(await exists(resolve(home, 'Rule', 'kept-secret.pdf')), false, 'privateWindow: a rule applied');
  await download('secret.zip', browserContextId);
  await waitFor(() => exists(resolve(downloads, 'secret.zip')), 'privateWindow: the zip is not in the download folder');

  await download('old.zip');
  await download('edited.zip');
  await waitFor(() => exists(resolve(home, 'Clean', 'edited.zip')), 'cleanAfter: no download');
  await waitFor(() => exists(resolve(home, 'Clean', 'old.zip')), 'cleanAfter: no download');
  await writeFile(resolve(home, 'Clean', 'edited.zip'), 'the person\'s own change');
  await waitFor(() => exists(resolve(trash, 'old.zip')), 'cleanAfter: the untouched file was not moved', 40000);
  await sleep(10000);
  assert.equal(await exists(resolve(home, 'Clean', 'edited.zip')), true, 'cleanAfter: an edited file was moved');
  assert.ok(!(await readFile(resolve(data, 'Default', 'Crescent Download Cleanup'), 'utf8')).includes('secret'), 'privateWindow: in a record');
  assert.equal(await exists(resolve(downloads, 'mine (1).txt')), true, 'extensionOverwrite: a file an extension named was cleaned up');
  console.log('DOWNLOAD_RULES_LIVE_PASS');
} catch (error) {
  console.error(error.message + '\nbrowser output: ' + child.output().slice(-600));
  process.exitCode = 1;
} finally {
  cdp?.close();
  await child.stop();
  server.close();
  await rm(scratch, {recursive: true, force: true});
}
