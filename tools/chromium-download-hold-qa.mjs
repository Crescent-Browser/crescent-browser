#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Live check of which downloads the browser holds back, in a test copy with a new Profile: a person clicks a link on a site first visited a moment ago (the case in
// which Chromium, without Safe Browsing, holds a file for its type alone).
//
//   node tools/chromium-download-hold-qa.mjs [<browser executable>] [<result.json>]
//
// Disk images, installers, scripts and an archive are saved under their own names and are quarantined, so macOS checks them when they are opened. A disk image its server
// calls a PDF is still held, and so is nothing else. Files are small made-up bytes from a loopback server; the downloads go to a scratch folder, which is removed.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {mkdir, mkdtemp, readdir, readFile, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

const run = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const app = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3];

// name, the type its server declares, whether the browser must hold it, whether the page starts it by itself (no click)
const FILES = [
  {name: 'app.dmg', type: 'application/octet-stream', held: false},
  {name: 'image.dmg', type: 'application/x-apple-diskimage', held: false},
  {name: 'setup.pkg', type: 'application/octet-stream', held: false},
  {name: 'run.command', type: 'application/octet-stream', held: false},
  {name: 'install.sh', type: 'application/x-sh', held: false},
  {name: 'tool.jar', type: 'application/java-archive', held: false},
  {name: 'files.zip', type: 'application/zip', held: false},
  {name: 'auto.dmg', type: 'application/octet-stream', held: false, auto: true},
  {name: 'statement.dmg', type: 'application/pdf', held: true},
];
// What a program is depends on the system: a disk image is only a file on Windows, whatever its server calls it, and a program there is an .exe or .msi.
if (process.platform === 'win32') {
  FILES.find(f => f.name === 'statement.dmg').held = false;
  FILES.push({name: 'setup.exe', type: 'application/octet-stream', held: false},
    {name: 'setup.msi', type: 'application/x-msi', held: false},
    {name: 'auto.exe', type: 'application/octet-stream', held: false, auto: true},
    {name: 'statement.exe', type: 'application/pdf', held: true});
}
const BODY = Buffer.alloc(4096, 'crescent download fixture\n');
const server = createServer((req, res) => {
  const name = decodeURIComponent(new URL(req.url, 'http://x').pathname.slice(1));
  const file = FILES.find(f => f.name === name);
  if (file) {
    res.writeHead(200, {'content-type': file.type, 'content-disposition': `attachment; filename="${file.name}"`, 'content-length': BODY.length});
    return res.end(BODY);
  }
  const wanted = FILES.find(f => name === `page-${f.name}`);
  res.writeHead(200, {'content-type': 'text/html'});
  res.end(!wanted ? '<!doctype html><title>none</title>' : wanted.auto
    ? `<!doctype html><title>page</title><p>Your download starts by itself.</p><script>setTimeout(() => { location.href = '/${wanted.name}'; }, 300);</script>`
    : `<!doctype html><title>page</title><a id="get" href="/${wanted.name}" style="position:absolute;left:40px;top:40px;width:200px;height:60px;background:#ddd">Download</a>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;

const work = await mkdtemp(join(tmpdir(), 'crescent-download-hold-'));
const data = join(work, 'data');
const folder = join(work, 'downloads');
await mkdir(join(data, 'Default'), {recursive: true});
await mkdir(folder);
await writeFile(join(data, 'Default', 'Preferences'), JSON.stringify({
  download: {default_directory: folder, prompt_for_download: false, directory_upgrade: true},
  profile: {default_content_setting_values: {automatic_downloads: 1}},
}));

const browser = launchTestBrowser(app, data, null, 'Default', [ONLY_LOCAL_HOSTS]);
const report = {app, files: []};
let client;
let failed;
try {
  let port;
  for (let i = 0; i < 150 && !port; ++i) {
    port = await readFile(join(data, 'DevToolsActivePort'), 'utf8').then(t => t.trim().split('\n'), () => null);
    if (!port) await Promise.race([sleep(200), browser.exited.then(e => { throw new Error(JSON.stringify(e)); })]);
  }
  assert.ok(port, 'the browser gave no debugging port');
  client = await connectCDP(`ws://127.0.0.1:${port[0]}${port[1]}`);
  for (const file of FILES) {
    // Opened by the test, not typed into the address bar, and the page's own site has no visit before today.
    const {targetId} = await client.send('Target.createTarget', {url: `${origin}/page-${file.name}`});
    const {sessionId} = await client.send('Target.attachToTarget', {targetId, flatten: true});
    for (let i = 0; i < 50; ++i) {
      const {result} = await client.send('Runtime.evaluate', {expression: 'document.readyState + document.title'}, sessionId);
      if (result.value === 'completepage') break;
      await sleep(100);
    }
    if (!file.auto) {
      await client.send('Page.bringToFront', {}, sessionId);
      for (const type of ['mousePressed', 'mouseReleased'])
        await client.send('Input.dispatchMouseEvent', {type, x: 100, y: 70, button: 'left', clickCount: 1}, sessionId);
    }
    // Saved: the file under its own name. Held: it stays "Unconfirmed <n>.crdownload" (Chromium's name for a file that waits for an answer).
    const seen = {name: file.name, type: file.type, held: null};
    for (let i = 0; i < 80 && seen.held === null; ++i) {
      await sleep(150);
      const names = await readdir(folder);
      if (names.includes(file.name)) seen.held = false;
      else if (i > 20 && names.some(n => n.startsWith('Unconfirmed '))) seen.held = true;
    }
    if (seen.held === false && process.platform === 'darwin')
      seen.quarantined = await run('xattr', ['-p', 'com.apple.quarantine', join(folder, file.name)]).then(r => r.stdout.trim().length > 0, () => false);
    report.files.push(seen);
    await client.send('Target.closeTarget', {targetId}).catch(() => {});
  }
  for (const [i, file] of FILES.entries()) {
    assert.equal(report.files[i].held, file.held, `${file.name} as ${file.type}: held ${report.files[i].held}, expected ${file.held}`);
    if (!file.held && process.platform === 'darwin') assert.equal(report.files[i].quarantined, true, `${file.name} is not quarantined`);
  }
  report.pass = true;
} catch (error) {
  failed = error;
  report.pass = false;
  report.error = String(error?.message ?? error);
} finally {
  client?.close();
  await browser.stop();
  server.close();
  report.cleaned = (await removeAfterExit(data)).removed;
  await rm(work, {recursive: true, force: true}).catch(() => {});
}
if (reportPath) await writeFile(reportPath, JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify(report, null, 2));
process.exit(failed ? 1 : 0);
