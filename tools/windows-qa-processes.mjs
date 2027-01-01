// Copyright 2026 Crescent Authors. MIT License.
// Windows only. The processes of a test browser, found by its data folder on their command lines, and how they are ended. The data folder of a test run is made for that run, so nothing else names it.
import {execFile, spawn} from 'node:child_process';
import {setTimeout as pause} from 'node:timers/promises';
import {promisify} from 'node:util';

const run = promisify(execFile);

// (The whole name: `…/a` does not find the browser of `…/a2`.)
// The process ids whose command line holds `--user-data-dir=<folder>` (a browser quotes it for its own processes, and a space in the path makes node quote it too).
export async function processesOf(folder) {
  const {stdout} = await run('powershell', ['-NoProfile', '-NonInteractive', '-Command',
    "[Console]::OutputEncoding = [Text.Encoding]::UTF8; $f = [regex]::Escape($env:QA_DATA); $q = [char]34; $a = '--user-data-dir='; $folder = $q + $a + $f + $q + '|' + $a + $q + $f + $q + '|(?<!' + $q + ')' + $a + $f + '(\\s|$)'; Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -and $_.CommandLine -match $folder -and $_.Name -eq $env:QA_IMAGE } | ForEach-Object { $_.ProcessId }"],
    {env: {...process.env, QA_DATA: folder, QA_IMAGE: process.env.QA_IMAGE || 'chrome.exe'}, windowsHide: true});
  return stdout.split(/\s+/).filter(Boolean).map(Number);
}

// How many processes of the folder are still there after at most `ms` (0: none is left).
export async function leftOver(folder, ms = 15000) {
  const deadline = Date.now() + ms;
  for (;;) {
    const left = await processesOf(folder);
    if (!left.length || Date.now() > deadline) return left;
    await pause(500);
  }
}

// Ends the browser at once, as a crash does: the main process first, then whatever it had started. Returns when none of them is left.
export async function killTree(child, folder) {
  if (child.exitCode === null && child.signalCode === null) {  // (the id of one that has ended may be another program's by now)
    try { process.kill(child.pid, 'SIGKILL'); } catch {}
    await run('taskkill', ['/PID', String(child.pid), '/T', '/F'], {windowsHide: true}).catch(() => {});
  }
  for (let i = 0; i < 40; i++) {
    const left = await processesOf(folder);
    if (!left.length) return true;
    if (i > 4) for (const pid of left) await run('taskkill', ['/PID', String(pid), '/T', '/F'], {windowsHide: true}).catch(() => {});
    await pause(500);
  }
  return false;
}

// A file held by another program until the function that this gives is called. `share`: what that program still lets others do with it (.NET FileShare: 'None', the default: nobody else can open it; 'Read': it can be
// read, but not written, renamed or replaced, as a program that reads it without care holds it).
export async function holdFile(file, share = 'None') {
  const child = spawn('powershell', ['-NoProfile', '-NonInteractive', '-Command',
    "$f = [IO.File]::Open($env:QA_HELD, 'Open', 'Read', $env:QA_SHARE); [Console]::Out.WriteLine('held'); [Console]::In.ReadLine() | Out-Null; $f.Close()"], {env: {...process.env, QA_HELD: file, QA_SHARE: share}, stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true});
  const exited = new Promise(done => child.once('exit', done));
  await new Promise((done, fail) => { child.stdout.on('data', data => { if (String(data).includes('held')) done(); }); child.once('exit', () => fail(Error('could not hold ' + file))); });
  let released = false;
  return async () => { if (released) return; released = true; child.stdin.end('\n'); await exited; };
}
