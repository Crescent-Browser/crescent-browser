// Copyright 2026 Crescent Authors. MIT License.
// Windows only. Which ports the browser opens to the network after a start and while a page uses WebRTC: never the mDNS port (5353), for which Windows asks the person, and the page still gets a name
// (….local) in place of this computer's address. No window is shown.
// Usage: node tools/windows-mdns-port-qa.mjs <chrome.exe>
import assert from 'node:assert/strict';
import {execFileSync, spawn} from 'node:child_process';
import {mkdtemp, readFile, rm} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';

if (process.platform !== 'win32' || !process.argv[2]) throw Error('Usage (Windows): node tools/windows-mdns-port-qa.mjs <chrome.exe>');
const data = await mkdtemp(join(tmpdir(), 'crescent-mdns-'));
const site = createServer((request, response) => response.writeHead(200, {'content-type': 'text/html'}).end('<title>call</title>'));
await new Promise(done => site.listen(0, '127.0.0.1', done));
const url = `http://127.0.0.1:${site.address().port}/`;
const browser = spawn(process.argv[2], ['--user-data-dir=' + data, '--crescent-config-dir=' + join(data, 'config'), '--headless=new', '--no-first-run', '--remote-debugging-port=0', url], {stdio: 'ignore'});
try {
  let port, path;
  for (let i = 0; i < 300 && !path; i++, await pause(100)) [port, path] = (await readFile(join(data, 'DevToolsActivePort'), 'utf8').catch(() => '')).trim().split('\n');
  assert.ok(path, 'no debugger');
  const cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
  const open = () => execFileSync('powershell', ['-NoProfile', '-Command', `$ids = (Get-CimInstance Win32_Process -Filter "ParentProcessId=${browser.pid} OR ProcessId=${browser.pid}").ProcessId
    Get-NetUDPEndpoint -ErrorAction SilentlyContinue | Where-Object { $ids -contains $_.OwningProcess } | ForEach-Object { "$($_.LocalAddress):$($_.LocalPort)" }`]).toString().trim().split(/\r?\n/).filter(Boolean);
  const none = when => { const ports = open(); assert.ok(!ports.some(p => p.endsWith(':5353')), `${when} the mDNS port is open: ${ports.join(', ')}`); console.log(`ok   ${when}: ${ports.join(', ') || 'no UDP port'}`); };
  await pause(12000);
  none('after the start');
  const page = (await cdp.send('Target.getTargets')).targetInfos.find(t => t.url === url);
  const {sessionId} = await cdp.send('Target.attachToTarget', {targetId: page.targetId, flatten: true});
  const {result} = await cdp.send('Runtime.evaluate', {awaitPromise: true, returnByValue: true, expression: `new Promise(async done => {
    const call = window.call = new RTCPeerConnection(), found = [];
    call.createDataChannel('x');
    call.onicecandidate = e => e.candidate ? found.push(e.candidate.address) : done(found);
    await call.setLocalDescription(await call.createOffer());
    setTimeout(() => done(found), 10000);
  })`}, sessionId);
  assert.ok(result.value.length && result.value.every(a => a.endsWith('.local')), 'the page was given: ' + JSON.stringify(result.value));
  console.log('ok   the page is given a name, not an address');
  none('while a page uses WebRTC');
  await cdp.send('Browser.close').catch(() => {});
  console.log('WINDOWS_MDNS_PORT_PASS');
} finally {
  for (let i = 0; i < 60 && browser.exitCode === null; i++) await pause(250);
  if (browser.exitCode === null) browser.kill();
  site.close();
  await rm(data, {recursive: true, force: true, maxRetries: 20, retryDelay: 250}).catch(() => {});
}
