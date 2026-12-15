// node run.mjs <app.app> <user data dir> <fake home> <report.json> [profile dirs...]
// Replays scenario.mjs into one browser, one launch per Profile, isolated by a
// fake home (CFFIXED_USER_HOME), a throwaway data folder and the mock keychain.
import {execFileSync, spawn} from 'node:child_process';
import {mkdir, readFile, writeFile} from 'node:fs/promises';
import {join, resolve} from 'node:path';
import {connectCDP} from '../chromium-cdp-client.mjs';
import {scenario} from './scenario.mjs';

const [app, dataDir, home, out, ...only] = process.argv.slice(2);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const plist = await readFile(join(app, 'Contents/Info.plist'), 'utf8');
const exec = plist.match(/<key>CFBundleExecutable<\/key>\s*<string>([^<]+)<\/string>/)[1];
const binary = join(app, 'Contents/MacOS', exec);
const driver = resolve(new URL('./driver', import.meta.url).pathname);
await mkdir(dataDir, {recursive: true});
const reports = {};

// Unpacked extensions only run with developer mode on, and some browsers (Edge)
// turn it off in every new Profile.
async function allowDriver(profile) {
  const dir = join(dataDir, profile.dir), file = join(dir, 'Preferences');
  await mkdir(dir, {recursive: true});
  let prefs = {};
  try { prefs = JSON.parse(await readFile(file, 'utf8')); } catch {}
  prefs.extensions ??= {};
  prefs.extensions.ui = {...prefs.extensions.ui, developer_mode: true};
  await writeFile(file, JSON.stringify(prefs));
}

// Whatever happened, no instance of this data folder may stay running: ask,
// wait, then insist.
let current;
async function stopAll() {
  // A browser that will not quit must not keep this script alive through its pipes.
  if (current) { current.stdout.destroy(); current.stderr.destroy(); current.unref(); current = undefined; }
  const running = () => { try { return execFileSync('pgrep', ['-f', '--', `--user-data-dir=${dataDir}`]).toString().trim(); } catch { return ''; } };
  spawn('pkill', ['-TERM', '-f', '--', `--user-data-dir=${dataDir}`]);
  for (let i = 0; i < 40 && running(); i++) await sleep(500);
  if (running()) { spawn('pkill', ['-KILL', '-f', '--', `--user-data-dir=${dataDir}`]); await sleep(2000); }
}

async function launchProfile(profile) {
  await allowDriver(profile);
  const portFile = join(dataDir, 'DevToolsActivePort');
  await writeFile(portFile, '').catch(() => {});
  // DRIVER_VIA_DEVTOOLS=1 loads the driver only over DevTools: Edge turns a
  // command-line extension off in every new Profile, and keeps it off.
  const viaDevTools = process.env.DRIVER_VIA_DEVTOOLS === '1';
  const args = [`--user-data-dir=${dataDir}`, `--profile-directory=${profile.dir}`, ...(viaDevTools ? [] : [`--load-extension=${driver}`]),
    '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--enable-unsafe-extension-debugging', '--use-mock-keychain', '--no-first-run',
    '--no-default-browser-check', '--disable-features=MediaRouter,DialMediaRouteProvider', '--disable-sync', 'about:blank'];
  const env = home === '-' ? process.env : {...process.env, CFFIXED_USER_HOME: home};
  const child = current = spawn(binary, args, {env, detached: true, stdio: ['ignore', 'pipe', 'pipe']});
  let log = '';
  child.stdout.on('data', d => { log = (log + d).slice(-20000); });
  child.stderr.on('data', d => { log = (log + d).slice(-20000); });
  const exited = new Promise(r => child.once('exit', code => r(code)));
  let port, path;
  for (let i = 0; i < 150 && !port; i++) {
    await sleep(200);
    try { [port, path] = (await readFile(portFile, 'utf8')).trim().split('\n'); } catch {}
  }
  if (!port) throw new Error(`no DevTools port\n${log.slice(-3000)}`);
  console.log(`  devtools ${port}`);
  // The driver's service worker is the one that defines runScenario.
  let worker;
  for (let i = 0; i < 200 && !worker; i++) {
    await sleep(300);
    // One loaded over DevTools is allowed even where command-line ones are not.
    if (i === (viaDevTools ? 0 : 40)) {
      const browser = await connectCDP(`ws://127.0.0.1:${port}${path}`);
      const r = await browser.send('Extensions.loadUnpacked', {path: driver}).catch(e => ({error: String(e.message || e)}));
      console.log(`  driver loaded over DevTools: ${JSON.stringify(r).slice(0, 120)}`);
      browser.close();
    }
    for (const t of await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()) {
      if (t.type !== 'service_worker' || !t.url.startsWith('chrome-extension://')) continue;
      const cdp = await connectCDP(t.webSocketDebuggerUrl);
      const r = await cdp.send('Runtime.evaluate', {expression: 'typeof runScenario', returnByValue: true}).catch(() => null);
      if (r?.result?.value === 'function') { worker = cdp; break; }
      cdp.close();
    }
  }
  if (!worker) {
    const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json().catch(() => []);
    throw new Error(`driver extension did not load; targets: ${JSON.stringify(targets.map(t => [t.type, t.url.slice(0, 80)]))}\n${log.slice(-1500)}`);
  }
  console.log('  driver ready; running scenario');
  // The CDP client allows 15 s per call: start the run, then poll for it.
  await worker.send('Runtime.evaluate', {expression: `globalThis.__result = undefined; runScenario(${JSON.stringify(profile)})
      .then(r => globalThis.__result = r, e => globalThis.__result = {exception: String(e && e.stack || e)}); 'started'`,
      returnByValue: true});
  let report;
  for (let i = 0; i < 300 && !report; i++) {
    await sleep(2000);
    const r = await worker.send('Runtime.evaluate', {expression: 'globalThis.__result', returnByValue: true}).catch(() => null);
    report = r?.result?.value;
  }
  worker.close();
  report ??= {fatal: 'scenario did not finish in 10 minutes'};
  console.log('  scenario done');
  await sleep(6000);  // Let the session service write its commands.
  const browser = await connectCDP(`ws://127.0.0.1:${port}${path}`);
  await browser.send('Browser.close').catch(() => {});
  const code = await Promise.race([exited, sleep(30000).then(() => 'timeout')]);
  if (code === 'timeout') { try { process.kill(-child.pid, 'SIGTERM'); } catch {} }
  report.exit = code;
  return report;
}

const profiles = scenario().profiles.filter(p => !only.length || only.includes(p.dir));
for (const profile of profiles) {
  console.log(`${app.split('/').pop()} ${profile.dir}…`);
  try { reports[profile.dir] = await launchProfile(profile); }
  catch (e) { reports[profile.dir] = {fatal: String(e.message || e)}; }
  await stopAll();
  console.log(JSON.stringify({bookmarks: reports[profile.dir].bookmarks, errors: reports[profile.dir].errors?.length, fatal: reports[profile.dir].fatal, exit: reports[profile.dir].exit}));
}
// Profile names, as a person would set them (Local State's info cache).
try {
  const statePath = join(dataDir, 'Local State');
  const state = JSON.parse(await readFile(statePath, 'utf8'));
  for (const p of profiles) {
    const entry = state.profile?.info_cache?.[p.dir];
    if (entry) { entry.name = p.name; entry.is_using_default_name = false; }
  }
  await writeFile(statePath, JSON.stringify(state));
} catch (e) { reports.localState = String(e.message || e); }
await writeFile(out, JSON.stringify(reports, null, 1));
