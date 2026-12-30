import {execFile, spawn} from 'node:child_process';
import {mkdtempSync} from 'node:fs';
import {access, mkdir, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {promisify} from 'node:util';

const execFileAsync = promisify(execFile);
const WINDOWS = process.platform === 'win32';

export async function findTestBrowser(requested) {
  if (requested) { const path = resolve(requested); await access(path); return path; }
  for (const path of [
    '.cache/chromium/src/out/Crescent/Crescent Browser.app/Contents/MacOS/Crescent Browser',
    '.cache/chromium/src/out/Crescent/Chromium.app/Contents/MacOS/Chromium',
    '.cache/chromium/src/out/Crescent/chrome.exe',
  ]) {
    try { const binary = resolve(path); await access(binary); return binary; } catch {}
  }
  throw new Error('Build the full Chromium browser first, or provide an explicit test-browser path.');
}

// The mark of a data folder that was made for a test run (chromium/crescent/sync_qa_folder.h): without it a macOS browser makes no QA edit of a joined computer's library and
// writes none of its trace, whatever its switches say. Only for a folder the caller made itself. (On Windows the browser writes its own mark, and a mark written here is refused.)
export async function markTestDataFolder(userDataDir) {
  await mkdir(join(userDataDir, 'Crescent Sync QA'), {recursive: true});
  await writeFile(join(userDataDir, 'Crescent Sync QA', 'mark'), 'test run\n');
}

// Callers supply only their newly-created test data directory. The fixture uses
// a mock keychain and a loopback-only debugger, without changing browser defaults.
// Automated runs never touch macOS Notification Center, so no system
// authorization prompt can appear. Only the last --disable-features switch is
// honoured, so merge into a caller-supplied one instead of adding a second.
export function withoutSystemNotifications(extraArguments = []) {
  const index = extraArguments.findIndex(a => a.startsWith('--disable-features='));
  if (index < 0) return [...extraArguments, '--disable-features=SystemNotifications'];
  const merged = [...extraArguments];
  if (!merged[index].split('=')[1].split(',').includes('SystemNotifications')) merged[index] += ',SystemNotifications';
  return merged;
}

// For a smoke test that serves its own pages: every other host name resolves to nothing, so the browser under test
// reaches only this computer. The sentinel is Chromium's "^NOTFOUND" (net/base/host_mapping_rules.cc). Any other spelling (a tilde in
// place of the caret was used here until 2026-12-02) is read as a host name and handed on to the real resolver, so the browser may
// then ask the network; tests/offline_rules.test.mjs fails on every other spelling in the repository.
export const NOT_FOUND = '^NOTFOUND';
// `mapped`: rules before the catch-all, such as 'MAP *.test 127.0.0.1' (the first rule that matches wins).
export function onlyLocalHosts(mapped = []) {
  return `--host-resolver-rules=${[...mapped, `MAP * ${NOT_FOUND}`, 'EXCLUDE 127.0.0.1', 'EXCLUDE localhost'].join(', ')}`;
}
export const ONLY_LOCAL_HOSTS = onlyLocalHosts();

// `profile`: null for a start as the person's own, which opens the Profiles that were open last.
// `addresses`: what the command line asks the browser to open; none for a start that only restores its session.
//
// The config folder (settings.toml and the other files of ~/.config/crescent) belongs to the person, not to a data directory, and a test with its own
// --user-data-dir would otherwise read and write the real one. So a test browser gets a folder of its own, made new and removed when the browser is stopped,
// unless the caller names one (--crescent-config-dir, or CRESCENT_CONFIG_DIR in the environment it passes).
// Safe Browsing is off (--crescent-safe-browsing-proxy=off) unless the caller chooses a proxy, so automated runs never ask Crescent's dev proxy,
// whose count measures what one person's browsing costs (docs/plans/safe-browsing.md).
// `options.backgroundNetworking`: leave out --disable-background-networking, which also stops Safe Browsing's list updates (for a test of them;
// its host rules must still keep the browser on this computer).
export function launchTestBrowser(app, dataDirectory, extension, profile = 'Default', extraArguments = [],
    addresses = ['about:blank'], childEnvironment = process.env, options = {}) {
  extraArguments = withoutSystemNotifications(extraArguments);
  // (with the graphics card in use, Windows takes up to a minute to let go of a browser that has ended; without, three seconds)
  if (WINDOWS && extraArguments.includes('--headless=new') && !extraArguments.includes('--disable-gpu')) extraArguments.push('--disable-gpu');
  if (!extraArguments.some(a => a.startsWith('--crescent-safe-browsing-proxy='))) extraArguments.push('--crescent-safe-browsing-proxy=off');
  let ownConfigDirectory = null;
  if (!extraArguments.some(a => a.startsWith('--crescent-config-dir=')) && childEnvironment.CRESCENT_CONFIG_DIR === undefined) {
    ownConfigDirectory = mkdtempSync(join(tmpdir(), 'crescent-test-config-'));
    childEnvironment = {...childEnvironment, CRESCENT_CONFIG_DIR: ownConfigDirectory};
  }
  const removeConfigDirectory = () => ownConfigDirectory ? rm(ownConfigDirectory, {recursive: true, force: true}).catch(() => {}) : Promise.resolve();
  const child = spawn(app, [
    `--user-data-dir=${dataDirectory}`, ...(profile ? [`--profile-directory=${profile}`] : []),
    ...(extension ? [`--load-extension=${extension}`] : []), '--remote-debugging-port=0',
    '--remote-debugging-address=127.0.0.1', '--use-mock-keychain',
    '--no-first-run', '--no-default-browser-check', ...(options.backgroundNetworking ? [] : ['--disable-background-networking']),
    ...extraArguments, ...addresses,
  ], {detached: true, stdio: ['ignore', 'pipe', 'pipe'], env: childEnvironment});
  let output = '';
  const collect = data => { output = (output + data.toString()).slice(-1000000); };
  child.stdout?.on('data', collect);
  child.stderr?.on('data', collect);
  const exited = new Promise(r => {
    child.once('exit', (code, signal) => r({pass: false, error: 'Browser exited before the probe', code, signal}));
    child.once('error', error => r({pass: false, error: error.message}));
  });
  async function closeGracefully() {
    try {
      const [port, path] = (await readFile(resolve(dataDirectory, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      if (!/^\d+$/.test(port) || Number(port) < 1 || Number(port) > 65535 || !/^\/devtools\/browser\/[a-zA-Z0-9-]+$/.test(path)) return;
      const socket = new WebSocket(`ws://127.0.0.1:${port}${path}`);
      await new Promise(r => {
        const finish = () => { clearTimeout(timer); try { socket.close(); } catch {} r(); };
        const timer = setTimeout(finish, 1500);
        socket.addEventListener('open', () => {
          try { socket.send(JSON.stringify({id: 1, method: 'Browser.close'})); } catch {}
          finish();
        });
        socket.addEventListener('error', finish);
      });
    } catch {}
  }
  return {
    pid: child.pid,
    configDirectory: ownConfigDirectory,
    exited,
    output: () => output,
    // Ends every process of the browser at once, as a crash does: nothing is saved on the way out.
    async kill() {
      if (!child.pid) return;
      await endGroup(child.pid, 'SIGKILL');
      await groupGone(child.pid, WINDOWS ? 30000 : 5000);  // (on a busy PC, Windows takes its time to end a process)
      await removeConfigDirectory();
    },
    // Closes the browser, then ends its process group and waits until no
    // process in it is left (the helpers too), so its Profile folder is free.
    async stop() {
      if (child.pid) {
        await closeGracefully();
        const done = await Promise.race([exited.then(() => true), new Promise(r => setTimeout(() => r(false), 3000))]);
        await endGroup(child.pid, done ? 'SIGTERM' : 'SIGKILL');
        if (!await groupGone(child.pid, 5000)) {
          await endGroup(child.pid, 'SIGKILL');
          await groupGone(child.pid, 2000);
        }
      }
      child.stdout?.destroy(); child.stderr?.destroy();
      await removeConfigDirectory();
    },
  };
}

// Ends the browser with its helpers. Windows has no process groups: the browser's process tree is ended there, all of it at once.
async function endGroup(pid, signal) {
  if (WINDOWS) await execFileAsync('taskkill', ['/PID', String(pid), '/T', '/F'], {windowsHide: true}).catch(() => {});
  else try { process.kill(-pid, signal); } catch {}
}

// Whether no process is left in the group led by `pid` (the browser is
// started detached, so its helpers share its group), polling until `ms`.
async function groupGone(pid, ms) {
  const deadline = Date.now() + ms;
  for (;;) {
    try {
      process.kill(WINDOWS ? pid : -pid, 0);
    } catch (error) {
      if (error.code === 'ESRCH') return true;
    }
    if (Date.now() >= deadline) return false;
    await new Promise(r => setTimeout(r, 100));
  }
}

// Whether a process launched on a data folder under `directory` is still
// running. Chromium's macOS code-sign-clone cleanup helper is started
// detached, outside the browser's process group, with the browser's
// --user-data-dir, and recreates that folder as it starts.
async function processesUsing(directory) {
  if (WINDOWS) {
    const {stdout} = await execFileAsync('powershell', ['-NoProfile', '-Command', '(Get-CimInstance Win32_Process).CommandLine'], {windowsHide: true, maxBuffer: 1 << 26});
    return stdout.includes(`--user-data-dir=${directory}`);
  }
  const {stdout} = await execFileAsync('ps', ['-axww', '-o', 'args=']);
  return stdout.split('\n').some(line => line.includes(`--user-data-dir=${directory}`));
}

// Removes a test Profile folder after `stop()`. Never throws, so cleanup
// can't fail a run: returns whether the folder is gone, and the error if not.
// It waits (up to 15 s) until no process launched on the folder is left. A
// straggler writing into it makes rm fail with ENOTEMPTY, so rm retries.
export async function removeAfterExit(directory) {
  try {
    const deadline = Date.now() + 15000;
    while (await processesUsing(directory)) {
      if (Date.now() >= deadline) throw new Error('A process still uses the Profile folder');
      await new Promise(r => setTimeout(r, 200));
    }
    await rm(directory, {recursive: true, force: true, maxRetries: 5, retryDelay: 200});
    await new Promise(r => setTimeout(r, 300));
    await access(directory).then(() => { throw new Error('Profile folder came back after removal'); }, () => {});
    return {removed: true};
  } catch (error) {
    return {removed: false, error: error.message};
  }
}
