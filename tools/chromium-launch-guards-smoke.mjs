#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// What another program can do to a person's own data folder by starting the browser with switches (chromium/patches/0014-launch-switch-guards.patch).
//
//   python3 tools/package-macos-dev.py --qa --qa-suffix guards --output 'build/qa/Crescent QA guards.app'
//   node tools/chromium-launch-guards-smoke.mjs 'build/qa/Crescent QA guards.app'
//
//   node tools/chromium-launch-guards-smoke.mjs out/Crescent/chrome.exe     (Windows)
//
// Four starts, all headless, with a mock keychain and pages from this computer only:
//   own      a folder of its own: remote debugging and --load-extension work (or the checks below would prove nothing)
//   default  the app's default data folder, asked for both: neither works
//   again    the default folder once more, with no such switch: the sign-in cookie is still there
//   copy     a copy of the default folder, opened elsewhere with the separate key switched off by name: that cookie stays shut. Not on Windows, where every program of
//            the signed-in person can open the key (chromium/patches/README.md, "Launch switches")
// It needs a copy of the app whose name nobody uses (--qa-suffix), because the default folder is a real one in ~/Library/Application Support: the check refuses to
// start when that folder exists, and removes it at the end. On Windows the folder's name is compiled in (%LOCALAPPDATA%\Crescent Dev\User Data for a development
// build): there the check refuses to start when anything but an empty Crashpad folder is in it. Exit status 1 when a check fails. An unbranded Chromium without the patch fails the last three rules.
import {execFileSync, spawn} from 'node:child_process';
import {cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, realpathSync, rmSync, writeFileSync} from 'node:fs';
import {createServer} from 'node:http';
import {homedir, tmpdir} from 'node:os';
import {join, resolve} from 'node:path';

const WINDOWS = process.platform === 'win32';
if (process.platform !== 'darwin' && !WINDOWS) { console.error('This check is for macOS and Windows.'); process.exit(2); }
const bundle = resolve(process.argv[2] ?? '');
const read = key => execFileSync('/usr/bin/plutil', ['-extract', key, 'raw', join(bundle, 'Contents/Info.plist')], {encoding: 'utf8'}).trim();
const app = WINDOWS ? bundle : join(bundle, 'Contents/MacOS', read('CFBundleExecutable'));
const own = WINDOWS ? join(process.env.LOCALAPPDATA, 'Crescent Dev/User Data') : join(homedir(), 'Library/Application Support', read('CrProductDirName'));
const unused = () => WINDOWS && readdirSync(own).every(name => name === 'Crashpad' && !readdirSync(join(own, name)).length);
if (existsSync(own) && !unused()) { console.error(`${own} exists. This check only runs on a copy of the app that has never run: package one with its own --qa-suffix.`); process.exit(2); }
const work = realpathSync(mkdtempSync(join(tmpdir(), 'crescent-launch-guards-')));
const folders = {own: join(work, 'own'), default: own, copy: join(work, 'copy')};
const extension = join(work, 'extension');
for (const path of [folders.own, folders.default, extension]) mkdirSync(path, {recursive: true});

// The page sets a sign-in cookie once; the server notes the cookie each later visit brings, and each time the extension calls home.
const seen = {cookie: {}, extension: new Set()};
const server = createServer((request, response) => {
  const url = new URL(request.url, 'http://127.0.0.1');
  if (url.pathname === '/extension') seen.extension.add(url.searchParams.get('run'));
  if (url.pathname === '/page') seen.cookie[url.searchParams.get('run')] = /session=secret/.test(request.headers.cookie ?? '');
  response.writeHead(200, {'content-type': 'text/html', 'cache-control': 'no-store',
    ...(url.searchParams.has('sign-in') ? {'set-cookie': 'session=secret; Max-Age=86400; HttpOnly; Path=/'} : {})});
  response.end('<!doctype html><title>page</title>');
});
await new Promise(done => server.listen(0, '127.0.0.1', done));
const origin = `http://127.0.0.1:${server.address().port}`;

function start(run, folder, address, switches = []) {
  writeFileSync(join(extension, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'guard', version: '1', host_permissions: ['http://127.0.0.1/*'], background: {service_worker: 'worker.js'}}));
  writeFileSync(join(extension, 'worker.js'), `fetch('${origin}/extension?run=${run}');`);
  const child = spawn(app, [`--user-data-dir=${folder}`, '--headless=new', '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
    '--crescent-safe-browsing-proxy=off', '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1', ...switches, address], {env: {...process.env, CRESCENT_CONFIG_DIR: join(work, 'config')}, stdio: 'ignore'});
  child.ended = new Promise(done => child.once('exit', done));
  return child;
}
const until = async (test, ms) => { for (const end = Date.now() + ms; Date.now() < end;) { if (test()) return true; await new Promise(r => setTimeout(r, 100)); } return test(); };
async function stop(child) {
  child.kill('SIGTERM');
  if (await Promise.race([child.ended.then(() => false), new Promise(r => setTimeout(r, 10000, true))])) { child.kill('SIGKILL'); await child.ended; }
}
// Whether the process has a listening TCP socket (this check's own server is another process).
function listens(child) {
  if (WINDOWS) return execFileSync('netstat', ['-ano', '-p', 'TCP'], {encoding: 'utf8'}).split(/\r?\n/).some(line => /LISTENING/.test(line) && line.trim().endsWith(' ' + child.pid));
  try { return execFileSync('/usr/sbin/lsof', ['-a', '-nP', '-p', String(child.pid), '-iTCP', '-sTCP:LISTEN'], {encoding: 'utf8'}).includes('LISTEN'); } catch { return false; }
}
// The key the sign-in cookie in the folder's file is sealed with ("v10": the default folder's), or '' while it is not there: Chromium writes it within 30 seconds, and not
// always when it is asked to quit sooner.
function sealed(folder) {
  try { return execFileSync('/usr/bin/sqlite3', [`file:${encodeURI(join(folder, 'Default/Cookies'))}?immutable=1`, "select substr(encrypted_value, 1, 3) from cookies where name = 'session'"], {encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore']}).trim(); } catch { return ''; }
}
const DEBUG = ['--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1'];
const checks = [];
const check = (ok, what) => { checks.push(ok); console.log(`${ok ? 'pass' : 'FAIL'}  ${what}`); };
try {
  let child = start('own', folders.own, `${origin}/page?run=own`, [...DEBUG, `--load-extension=${extension}`]);
  check(await until(() => existsSync(join(folders.own, 'DevToolsActivePort')) && listens(child), 20000), 'own folder: remote debugging works');
  check(await until(() => seen.extension.has('own'), 10000), 'own folder: --load-extension works');
  await stop(child);

  child = start('default', folders.default, `${origin}/page?run=default&sign-in`, [...DEBUG, `--load-extension=${extension}`]);
  const opened = await until(() => 'default' in seen.cookie, 20000);
  await new Promise(r => setTimeout(r, 4000));  // As long as either took above, and then some.
  check(opened, 'default folder: the browser still starts and opens the page');
  check(opened && !existsSync(join(folders.default, 'DevToolsActivePort')) && !listens(child), 'default folder: no remote debugging');
  check(opened && !seen.extension.has('default'), 'default folder: --load-extension loads nothing');
  if (WINDOWS) await new Promise(r => setTimeout(r, 35000));  // (a running browser keeps the cookies' file to itself)
  else await until(() => sealed(folders.default), 40000);
  if (!WINDOWS) check(sealed(folders.default) === 'v10', 'default folder: the browser takes it for its default one (its key seals the cookie)');
  await stop(child);

  child = start('again', folders.default, `${origin}/page?run=again`);
  check(await until(() => 'again' in seen.cookie, 20000) && seen.cookie.again, 'default folder: the sign-in is still there at the next start');
  await stop(child);
  if (!WINDOWS) {
  cpSync(folders.default, folders.copy, {recursive: true, filter: from => !/Singleton/.test(from)});
  child = start('copy', folders.copy, `${origin}/page?run=copy`, [...DEBUG, '--disable-features=KeychainKeyProviderUserDataDirProtection']);
  check(await until(() => 'copy' in seen.cookie, 20000) && !seen.cookie.copy, 'copied folder: the sign-in cookie does not open, whatever the switches say');
  await stop(child);
  }
} finally {
  server.close();
  for (const path of [work, folders.default]) rmSync(path, {recursive: true, force: true, maxRetries: 5, retryDelay: 200});
}
const failed = checks.filter(ok => !ok).length;
console.log(`${checks.length} checks, ${failed} failed`);
process.exit(failed ? 1 : 0);
