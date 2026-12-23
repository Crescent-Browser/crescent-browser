// The person's secrets at their two uses, in an isolated packaged macOS development browser.
// node tools/chromium-secrets-live-smoke.mjs <packaged binary> [report]
//
// A secret is set by a person in Settings, which a headless run cannot do. So this run makes the file itself before the browser starts, sealed the way
// chromium/crescent/secrets_store.h and sync_sealed_store.cc seal it, with the key that Chromium's mock keychain gives (never the real one). That the browser opens it is
// also the check that a file of this version stays readable.
//
//   nothingBeforeConsent   the page with the secret calendar is open and no server was asked; the page names the secret and not its address.
//   filledForTheRequest    after the click on Allow the server is asked for the whole address, and today's event shows.
//   echoIsLeftOut          an event that repeats the address the calendar was asked for shows words in place of its title, and no place.
//   redirectStaysHome      an address that is a secret and redirects to another host: that host is never asked, and the section says so without naming either.
//   pageIsToldNothing      the page's document holds no part of either address.
//   onlyItsOwnNames        a script's run has the values of the names its section declares and no other secret; one that declares none has none.
//   notSetSaysWhich        a section that names a secret that is not set does not run, and says its name.
//   lookingChangesNothing  the file of the secrets, made by another SQLite in another journal mode, has the bytes it had, and nothing is left beside it.
//   inNoFile               no value is in any file of the data folder, the home folder and the config folder, nor in what the browser printed, while it runs and after it.
// Not reached here: Settings > Advanced > Secrets itself (add, replace, remove, the password field), the system's own keychain prompt, and a command's or a provider's run.
//
// Rules of the run: always --headless=new; HOME, the browser's data folder and the config folder are made new in a temporary folder and removed at the end; the browser
// reaches this computer only; only browsers this run started are ended.
import assert from 'node:assert/strict';
import {createCipheriv, createHash, pbkdf2Sync, randomBytes, X509Certificate} from 'node:crypto';
import {execFile} from 'node:child_process';
import {createServer as createHttpsServer} from 'node:https';
import {access, chmod, mkdir, mkdtemp, readdir, readFile, realpath, rm, stat, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, relative, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, onlyLocalHosts} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
const report = resolve(process.argv[3] || 'build/chromium-secrets-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-secrets-live-'));
const home = resolve(scratch, 'home');
await mkdir(home);

const NAMES = ['nothingBeforeConsent', 'filledForTheRequest', 'echoIsLeftOut', 'redirectStaysHome', 'pageIsToldNothing', 'onlyItsOwnNames', 'notSetSaysWhich', 'lookingChangesNothing', 'inNoFile'];

// Made for this run. Letters and digits only, so that no escaping can hide one from the search.
const made = () => randomBytes(24).toString('hex');
const VALUES = {calendar: made(), moved: made(), token: made(), other: made()};

// ---- The file of the secrets ----

// Chromium's mock keychain: this password, and for a data folder that is not the default one the tag "v11" and this salt (chromium/crescent/keychain_retry.cc, MakeAsker).
function sealWithMockKeychain(plain) {
  const cipher = createCipheriv('aes-128-cbc', pbkdf2Sync('mock_password', 'pepper', 1003, 16, 'sha1'), Buffer.alloc(16, ' '));
  return Buffer.concat([Buffer.from('v11'), cipher.update(plain), cipher.final()]);
}
const dataKey = randomBytes(32);
function sealValue(space, name, value) {
  const nonce = randomBytes(12);
  const cipher = createCipheriv('aes-256-gcm', dataKey, nonce);
  cipher.setAAD(Buffer.from(`crescent.sealed.v2\0${space}\0${name}`));
  return Buffer.concat([Buffer.from([2]), nonce, cipher.update(value, 'utf8'), cipher.final(), cipher.getAuthTag()]);
}
async function makeSecrets(folder, secrets) {
  await mkdir(folder, {recursive: true, mode: 0o700});
  const file = resolve(folder, 'secrets');
  const row = (space, key, value) => `INSERT INTO kv VALUES('${space}',X'${Buffer.from(key).toString('hex')}',X'${Buffer.from(value).toString('hex')}');`;
  await exec('/usr/bin/sqlite3', [file, 'CREATE TABLE kv (space TEXT NOT NULL, key BLOB NOT NULL, value BLOB NOT NULL, PRIMARY KEY (space, key)) WITHOUT ROWID;' +
    row('host.dek', 'v1', Buffer.concat([Buffer.from([1]), sealWithMockKeychain(dataKey)])) + row('secrets.about', 'version', '1') +
    Object.entries(secrets).map(([name, value]) => row('secrets', name, sealValue('secrets', name, value))).join('')]);
  await chmod(file, 0o600);
}

// ---- The servers ----

await exec('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '2', '-subj', '/CN=calendar.test', '-addext', 'subjectAltName=DNS:calendar.test,DNS:elsewhere.test',
  '-keyout', resolve(scratch, 'key.pem'), '-out', resolve(scratch, 'cert.pem')]);
const key = await readFile(resolve(scratch, 'key.pem'));
const cert = await readFile(resolve(scratch, 'cert.pem'));
const spki = createHash('sha256').update(new X509Certificate(cert).publicKey.export({type: 'spki', format: 'der'})).digest('base64');
const today = new Date();
const day = `${today.getFullYear()}${String(today.getMonth() + 1).padStart(2, '0')}${String(today.getDate()).padStart(2, '0')}`;
const ICS = `BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\nUID:1\r\nSUMMARY:Today's event\r\nDTSTART;VALUE=DATE:${day}\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n`;
// As a server might that writes what it was asked for into an event.
const echoing = request => ICS.replace('END:VCALENDAR', `BEGIN:VEVENT\r\nUID:2\r\nSUMMARY:You asked for ${request.url}\r\nLOCATION:https://${request.headers.host}${request.url}\r\n` +
  `DESCRIPTION:${encodeURIComponent(request.url)}\r\nURL:https://${request.headers.host}${request.url}\r\nDTSTART;VALUE=DATE:${day}\r\nEND:VEVENT\r\nEND:VCALENDAR`);
const asked = {calendar: [], elsewhere: []};
let ports;
const listen = server => new Promise(r => server.listen(0, '127.0.0.1', () => r(server.address().port)));
const calendar = createHttpsServer({key, cert}, (request, response) => {
  asked.calendar.push(request.url);
  if (request.url === `/${VALUES.calendar}/basic.ics?key=${VALUES.calendar}`) response.writeHead(200, {'content-type': 'text/calendar'}).end(echoing(request));
  else if (request.url === `/${VALUES.moved}/basic.ics`) response.writeHead(302, {location: `https://elsewhere.test:${ports.elsewhere}/${VALUES.moved}`}).end();
  else response.writeHead(404).end();
});
const elsewhere = createHttpsServer({key, cert}, (request, response) => { asked.elsewhere.push(request.url); response.writeHead(200).end(ICS); });
ports = {calendar: await listen(calendar), elsewhere: await listen(elsewhere)};

async function waitFor(check, description, timeout = 30000) {
  const end = Date.now() + timeout;
  let last;
  do {
    try {
      const result = await check();
      if (result) return result;
    } catch (error) { last = error.message; }
    await sleep(100);
  } while (Date.now() < end);
  throw new Error(description + (last ? ' (' + last + ')' : ''));
}

// The browser's own environment has something under the name of a secret, which no program may get.
const childEnvironment = () => {
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  return {...env, CRESCENT_SECRET_INHERITED: 'x'};
};

// ---- The Profile and the config folder ----

const profile = {path: resolve(scratch, 'profile'), config: resolve(scratch, 'config')};
await mkdir(resolve(profile.path, 'Default'), {recursive: true});
await mkdir(resolve(profile.config, 'pages/morning'), {recursive: true});
await mkdir(resolve(profile.config, 'scripts'), {recursive: true});
await writeFile(resolve(profile.path, 'Default/Preferences'), JSON.stringify({session: {restore_on_startup: 1}}));
await writeFile(resolve(profile.path, 'Local State'), JSON.stringify({crescent: {programs: {allowed: true}}}));
await makeSecrets(resolve(profile.path, 'Crescent Secrets'), {
  CAL: `https://calendar.test:${ports.calendar}/${VALUES.calendar}/basic.ics?key=${VALUES.calendar}`,
  MOVED: `https://calendar.test:${ports.calendar}/${VALUES.moved}/basic.ics`,
  TOKEN: VALUES.token,
  OTHER: VALUES.other,
});
const secretsFolder = resolve(profile.path, 'Crescent Secrets');
const secretsAsMade = await readFile(resolve(secretsFolder, 'secrets'));
await writeFile(resolve(profile.config, 'pages/morning/page.toml'), `v = 1
title = "Morning"
[[section]]
id = "days"
kind = "calendar"
ics = "{secret:CAL}"
[[section]]
id = "moved"
kind = "calendar"
ics = "{secret:MOVED}"
[[section]]
id = "one"
kind = "script"
run = "shows"
secrets = ["TOKEN"]
[[section]]
id = "none"
kind = "script"
run = "shows"
[[section]]
id = "unset"
kind = "script"
run = "shows"
secrets = ["TOKEN", "NOT_SET"]
`);
// It says the names it was given and what the first value hashes to, never the value.
await writeFile(resolve(profile.config, 'scripts/shows'), `#!/bin/sh
names=$(/usr/bin/env | /usr/bin/sed -n 's/^\\(CRESCENT_SECRET_[A-Za-z0-9_]*\\)=.*/\\1/p' | /usr/bin/sort | /usr/bin/tr '\\n' ' ')
hash=$(printf %s "$CRESCENT_SECRET_TOKEN" | /usr/bin/shasum -a 256 | /usr/bin/cut -c1-64)
printf '{"v":1,"layout":"text","text":"names: %s hash: %s"}' "$names" "$hash"
`);
await chmod(resolve(profile.config, 'scripts/shows'), 0o755);

// ---- Where a value may be found ----

async function filesUnder(folder) {
  const files = [];
  for (const entry of await readdir(folder, {withFileTypes: true}).catch(() => [])) {
    const path = resolve(folder, entry.name);
    if (entry.isDirectory()) files.push(...await filesUnder(path));
    else if (entry.isFile()) files.push(path);
  }
  return files;
}
const holds = (bytes, text) => bytes.includes(Buffer.from(text, 'utf8')) || bytes.includes(Buffer.from(text, 'utf16le'));
// The files that hold `text`, and how many were read. A file that goes away meanwhile is not one.
async function filesWith(texts) {
  const found = [];
  let read = 0;
  for (const file of await filesUnder(scratch)) {
    let bytes;
    try {
      if ((await stat(file)).size > 512 * 1024 * 1024) throw new Error('too large to read: ' + file);
      bytes = await readFile(file);
    } catch (error) {
      if (error.code === 'ENOENT') continue;
      throw error;
    }
    read += 1;
    if (texts.some(text => holds(bytes, text))) found.push(relative(scratch, file));
  }
  return {found, read};
}

const switches = ['--headless=new', '--no-proxy-server', '--enable-logging=stderr', onlyLocalHosts(['MAP calendar.test 127.0.0.1', 'MAP elsewhere.test 127.0.0.1']),
  `--ip-address-space-overrides=127.0.0.1:${ports.calendar}=public,127.0.0.1:${ports.elsewhere}=public`, '--ignore-certificate-errors-spki-list=' + spki,
  '--crescent-config-dir=' + profile.config];

const results = {};
const failures = {};
async function check(name, body) {
  try {
    results[name] = await body();
  } catch (error) {
    failures[name] = error.message;
  }
}

let browser;
let whileRunning;
let printed = '';
try {
  browser = {child: launchTestBrowser(binary, profile.path, null, 'Default', switches, ['about:blank'], childEnvironment())};
  const endpoint = await waitFor(async () => {
    const [port, pathPart] = (await readFile(resolve(profile.path, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(port) && pathPart && 'ws://127.0.0.1:' + port + pathPart;
  }, 'No loopback debugger');
  browser.cdp = await connectCDP(endpoint);
  const {send} = browser.cdp;
  const page = (await send('Target.createTarget', {url: 'chrome://crescent-page/morning'})).targetId;
  await send('Target.activateTarget', {targetId: page});
  const session = (await send('Target.attachToTarget', {targetId: page, flatten: true})).sessionId;
  const evaluate = async (expression, userGesture = false) => {
    const value = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture}, session);
    if (value.exceptionDetails) throw new Error(JSON.stringify(value.exceptionDetails).slice(0, 400));
    return value.result.value;
  };
  const read = () => evaluate(`(() => ({
    consent: document.getElementById('consent')?.textContent,
    sections: Object.fromEntries([...document.querySelectorAll('#sections > section')].map(s => [s.dataset.id, {state: s.dataset.state, text: s.textContent}])),
  }))()`);
  const settled = (id, state) => waitFor(async () => {
    const now = await read();
    return now.sections[id]?.state === state && now;
  }, `The section ${id} did not come to ${state}`).catch(async error => { throw new Error(error.message + ': ' + JSON.stringify((await read()).sections[id])); });

  await check('nothingBeforeConsent', async () => {
    const seen = await settled('days', 'waiting');
    assert.match(seen.consent, /the address in your secret CAL and the address in your secret MOVED/);
    assert.match(seen.sections.days.text, /the address in your secret CAL/);
    await sleep(8000);  // past a tick of the service
    assert.deepEqual(asked, {calendar: [], elsewhere: []});
    return {requests: 0};
  });

  await evaluate(`(document.querySelector('#consent button').click(), true)`, true);
  await check('filledForTheRequest', async () => {
    const seen = await settled('days', 'ok');
    assert.match(seen.sections.days.text, /Today's event/);
    assert.equal(asked.calendar.filter(url => url === `/${VALUES.calendar}/basic.ics?key=${VALUES.calendar}`).length, 1);
    return {requests: 1};
  });
  await check('echoIsLeftOut', async () => {
    const {text} = (await settled('days', 'ok')).sections.days;
    assert.match(text, /\(not shown: it repeats the calendar's secret address\)/);
    assert.ok(!text.includes(VALUES.calendar) && !text.includes('calendar.test') && !text.includes('You asked for'), 'the page shows the address');
    return {events: 2};
  });
  await check('redirectStaysHome', async () => {
    const seen = await settled('moved', 'error');
    assert.match(seen.sections.moved.text, /the address in your secret MOVED.*another site/);
    assert.doesNotMatch(seen.sections.moved.text, /\.test/);
    assert.ok(asked.calendar.includes(`/${VALUES.moved}/basic.ics`), 'the first address was not asked');
    assert.deepEqual(asked.elsewhere, [], 'the other host was asked');
    return {elsewhere: 0};
  });
  await check('onlyItsOwnNames', async () => {
    const one = await settled('one', 'ok');
    const hash = createHash('sha256').update(VALUES.token).digest('hex');
    assert.ok(one.sections.one.text.includes(`names: CRESCENT_SECRET_TOKEN  hash: ${hash}`) || one.sections.one.text.includes(`names: CRESCENT_SECRET_TOKEN hash: ${hash}`),
      one.sections.one.text);
    const none = await settled('none', 'ok');
    assert.doesNotMatch(none.sections.none.text, /CRESCENT_SECRET_/, none.sections.none.text);
    return {runs: 2};
  });
  await check('notSetSaysWhich', async () => {
    const seen = await settled('unset', 'error');
    assert.match(seen.sections.unset.text, /NOT_SET, which is not set/);
    assert.doesNotMatch(seen.sections.unset.text, /TOKEN/, 'one that is set is named too');
    return {ran: false};
  });
  await check('pageIsToldNothing', async () => {
    const markup = await evaluate(`document.documentElement.outerHTML + JSON.stringify(performance.getEntries())`);
    for (const value of Object.values(VALUES)) assert.ok(!markup.includes(value), 'a value is in the page');
    assert.doesNotMatch(markup, /calendar\.test|elsewhere\.test/, 'a host is in the page');
    return {characters: markup.length};
  });
  await sleep(3000);  // what is saved a moment after a change
  whileRunning = await filesWith(Object.values(VALUES));
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  try { browser?.cdp?.close(); } catch {}
  await browser?.child.stop().catch(() => {});
  printed = browser?.child.output() ?? '';
  for (const server of [calendar, elsewhere]) { server.closeAllConnections(); server.close(); }
}

if (!failures.harness) {
  await check('lookingChangesNothing', async () => {
    assert.deepEqual(await readdir(secretsFolder), ['secrets']);
    assert.ok(secretsAsMade.equals(await readFile(resolve(secretsFolder, 'secrets'))), 'the file was changed');
    return {bytes: secretsAsMade.length};
  });
  await check('inNoFile', async () => {
    const after = await filesWith(Object.values(VALUES));
    // The search itself: it finds what is known to be there, in the config folder and in the sealed file.
    const known = (await filesWith(['NOT_SET', 'secrets.about'])).found;
    assert.ok(known.includes('config/pages/morning/page.toml') && known.includes('profile/Crescent Secrets/secrets'), 'the search does not find what is there: ' + known.join(', '));
    assert.deepEqual(whileRunning.found, [], 'found while the browser ran');
    assert.deepEqual(after.found, [], 'found after it ended');
    for (const value of Object.values(VALUES)) assert.ok(!printed.includes(value), 'the browser printed a value');
    // Known and reported, not a failure: Chromium may keep the name of a host it talked to (docs/manual/secrets.md).
    return {filesRead: after.read, hostNameIn: (await filesWith(['calendar.test'])).found.filter(file => !file.endsWith('.pem'))};
  });
}
await rm(scratch, {recursive: true, force: true}).catch(() => {});

for (const name of NAMES) if (!(name in results) && !(name in failures)) failures[name] = 'did not run (an earlier step failed)';
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('SECRETS_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  await writeFile(report, JSON.stringify({pass: false, failures, ...results}, null, 2));
  console.error('SECRETS_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
