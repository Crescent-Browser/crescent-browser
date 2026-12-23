// Throwaway sessions of scripts, `eval`, `screenshot`, and autofill off in a tab a script holds, on a packaged macOS development browser and local pages.
//   node tools/chromium-page-isolated-live-smoke.mjs <packaged binary> [report]              headless: no window, no click
//   node tools/chromium-page-isolated-live-smoke.mjs <packaged binary> [report] --assisted   one window: a person answers three questions
//
// Nobody is asked about anything in a throwaway session, so the headless run sends every kind of verb there through the tool. It proves:
//   evalRefusedInTheProfile   `eval` in the person's Profile is `eval_not_allowed` and nothing runs, with a session, without one, and with a private window open.
//   nothingOfThePerson        a throwaway page has no cookie, storage or extension of the Profile's, also an extension that is allowed in private windows, whose
//                             tabs.query does not list it either; the Profile's pages have nothing of it.
//   pageVerbs, evalBounds     reading, acting and `eval` work there, with its limits; a pop-up is a tab of the session.
//   screenshots               a picture shows the page, `--full` all of it, the page has its size back, and a file that is there is not written over. In the
//                             Profile it needs the site.
//   passwordNotFilled         a saved password fills a sign-in form of the person's tab, and not one of a tab a script holds; again after the script let go.
//   nothingSavedFromATab      what is typed in a form and sent goes to the browser's list of earlier entries from the person's tab, and not from a tab a script
//                             holds; again after the script let go. Addresses and cards are taken from a sent form after the same question.
//   noDownloadWithoutAFolder  no file is written while a session has no folder of its own, nor by a download that Chromium starts again after an error.
//   endings                   it ends with its last tab, `close` and the channel, and its name does not go on in the Profile.
//   nothingKept               after it ended, and after the browser quit, no file has a word of it: address, title, cookie, storage, text, download. The same
//                             search finds a word of a page of the Profile.
//   afterACrash               the download folder of a session that a crash ended is removed at the next start.
// The assisted run adds what needs a person: a picture of a page of the Profile, a tab that is handed over after its form was found, and Stop. It has the lists of
// suggestions too (suggestionsNotTaken), which open in no headless window: a saved address and a card are taken with Down and Enter in a tab after a script let go
// of it, and not before.
//
// Rules of the run: HOME, the data folder and the config folder are made new in a temporary folder and removed at the end. The keychain is a mock. The browser
// reaches this computer only. Only the browser this run started is ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {randomBytes} from 'node:crypto';
import {access, mkdir, mkdtemp, readdir, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, join, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
const words = process.argv.slice(2).filter(a => a !== '--assisted');
const assisted = process.argv.includes('--assisted');
assert.ok(words[0], 'A packaged development browser binary is required');
const binary = resolve(words[0]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(words[1] || 'build/chromium-page-isolated-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-isolated-live-'));
const home = join(scratch, 'home');
const data = join(scratch, 'data');
const config = join(scratch, 'config');
const shots = join(scratch, 'shots');
const extension = join(scratch, 'extension');
const downloads = join(scratch, 'downloads');
for (const folder of [home, join(data, 'Default'), config, shots, extension, downloads]) await mkdir(folder, {recursive: true});
// The Profile's own folder for downloads: what a session wrote there would be found by the search below, and HOME does not say where it is on macOS.
await writeFile(join(data, 'Default', 'Preferences'), JSON.stringify({download: {default_directory: downloads, prompt_for_download: false}}));
const settings = control => writeFile(join(config, 'settings.toml'), `[scripts]\ncontrol = ${control}\n`);
await settings(true);
await writeFile(join(extension, 'manifest.json'), JSON.stringify({
  manifest_version: 3, name: 'Seen', version: '1', permissions: ['tabs'], host_permissions: ['http://127.0.0.1/*'], background: {service_worker: 'worker.js'},
  content_scripts: [{matches: ['http://127.0.0.1/*'], js: ['seen.js'], run_at: 'document_start'}],
}));
await writeFile(join(extension, 'worker.js'), 'chrome.runtime.onInstalled.addListener(() => {});\n');
await writeFile(join(extension, 'seen.js'), 'document.documentElement.dataset.seen = "1";\n');

// What the files are searched for: words that are nowhere else.
const gone = 'throwaway' + randomBytes(8).toString('hex');
const kept = 'profile' + randomBytes(8).toString('hex');
const secret = 'pw' + randomBytes(6).toString('hex');

// ---- The pages ----

const cookies = [];  // [path, the Cookie header]
const again = new Map();  // how often each /again/ file was asked for
const html = (title, body) => `<!doctype html><meta charset=utf-8><title>${title}</title><style>body{margin:0;background:rgb(200,30,60)}</style>${body}`;
const LOGIN = '<form action="/done"><input name=username autocomplete=username><input name=password type=password autocomplete=current-password><button>Sign in</button></form>';
const line = (name, word) => `<input name="${name}" autocomplete="${word}">`;
const ADDRESS = '<form onsubmit="return false">' + line('name', 'name') + line('street-address', 'street-address') + line('city', 'address-level2') + line('state', 'address-level1') +
  line('zip', 'postal-code') + line('country', 'country') + '<button>Send</button></form>';
const CARD = '<form onsubmit="return false">' + line('cardnumber', 'cc-number') + line('ccname', 'cc-name') + line('ccmonth', 'cc-exp-month') + line('ccyear', 'cc-exp-year') + '<button>Pay</button></form>';
const server = createServer((request, response) => {
  const {pathname} = new URL(request.url, 'http://x');
  cookies.push([pathname, request.headers.cookie ?? '']);
  if (pathname === '/file/' + gone) {
    response.writeHead(200, {'content-type': 'application/octet-stream', 'content-disposition': `attachment; filename="${gone}.bin"`});
    return response.end(gone.repeat(50));
  }
  // An error first and the file after: Chromium asks for such a download again by itself.
  if (pathname.startsWith('/again/')) {
    const word = pathname.slice(7), times = (again.get(word) ?? 0) + 1;
    again.set(word, times);
    response.writeHead(times === 1 ? 416 : 200, {'content-type': 'application/octet-stream', 'content-disposition': `attachment; filename="${word}.again"`});
    return response.end(times === 1 ? '' : word.repeat(50));
  }
  response.writeHead(200, {'content-type': 'text/html'});
  if (pathname === '/login') return response.end(html('login', LOGIN));
  if (pathname === '/address') return response.end(html('address', ADDRESS));
  if (pathname === '/card') return response.end(html('card', CARD));
  if (pathname === '/entry') return response.end(html('entry', '<form action="/done" method=post><input name=nickname><button>Send</button></form>'));
  if (pathname === '/late-login') return response.end(html('late', '<div id=place></div>'));
  if (pathname === '/tall') return response.end(html('tall', '<div style="height:2500px"></div><div id=end style="height:500px;background:rgb(10,200,90)"></div>'));
  if (pathname.startsWith('/page/')) {
    const title = pathname.slice(6);
    return response.end(html(title, `<h1>${title}</h1><button id=go onclick="this.textContent='pressed'">Go</button><input id=text aria-label=Text>
      <button id=popup onclick="window.open('/plain')">New</button>${title.includes(gone) ? `<a id=get href="/file/${gone}">Get</a>` : ''}`));
  }
  response.end(html('plain', '<p>plain</p>'));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const origin = 'http://127.0.0.1:' + server.address().port;

// ---- The browser and the tool ----

const env = {...process.env, HOME: home};
for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
env.CRESCENT_USER_DATA_DIR = data;
env.CRESCENT_CONFIG_DIR = config;

async function waitFor(check, description, timeout = 20000) {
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

// The reply of the tool, whatever its exit code: {success, data} or {success: false, code, error}.
async function crescent(...args) {
  try {
    const {stdout} = await exec(cli, [...args, '--json'], {env, timeout: 180000});
    return {exit: 0, ...JSON.parse(stdout)};
  } catch (error) {
    return {exit: error.code, ...JSON.parse(error.stdout)};
  }
}
const ok = async (...args) => {
  const reply = await crescent(...args);
  assert.equal(reply.success, true, args.join(' ') + ': ' + JSON.stringify(reply));
  return reply.data;
};
const refused = async (code, ...args) => {
  const reply = await crescent(...args);
  assert.equal(reply.code, code, args.join(' ') + ': ' + JSON.stringify(reply));
  return reply;
};
const evaluated = async (script, session) => (await ok('eval', script, '--session', session)).result;

// Every file below `folder` that holds `word`, as UTF-8 or as UTF-16.
async function filesWith(word, folder) {
  const found = [];
  for (const entry of await readdir(folder, {withFileTypes: true, recursive: true})) {
    if (!entry.isFile()) continue;
    const path = join(entry.parentPath, entry.name);
    if (entry.name.includes(word)) found.push(path);
    const bytes = await readFile(path).catch(() => Buffer.alloc(0));
    if (bytes.includes(word) || bytes.includes(Buffer.from(word, 'utf16le'))) found.push(path);
  }
  return found;
}
const sessionsFolder = join(data, 'Crescent Control/sessions');
const downloaded = async () => (await readdir(sessionsFolder, {withFileTypes: true, recursive: true}).catch(() => [])).filter(e => e.isFile() && e.name === gone + '.bin');
const sessionFolders = async () => (await readdir(sessionsFolder).catch(() => []));

const launch = () => launchTestBrowser(binary, data, null, 'Default',
  [...(assisted ? [] : ['--headless=new']), ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config, '--enable-unsafe-extension-debugging'], ['about:blank'], env);
let child = launch();
let cdp;
const connect = async () => {
  const endpoint = await waitFor(async () => {
    const [p, path] = (await readFile(join(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(p) && path && 'ws://127.0.0.1:' + p + path;
  }, 'No loopback debugger');
  cdp = await waitFor(() => connectCDP(endpoint), 'No answer from the debugger');
  await waitFor(async () => (await crescent('status')).success, 'The browser does not answer the tool');
};
const targets = async () => (await cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
const attach = async targetId => (await cdp.send('Target.attachToTarget', {targetId, flatten: true})).sessionId;
const run = async (session, expression) => {
  const reply = await cdp.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true}, session);
  assert.ok(!reply.exceptionDetails, expression + ': ' + JSON.stringify(reply.exceptionDetails));
  return reply.result.value;
};
const loaded = session => waitFor(() => run(session, 'document.readyState === "complete" && location.href !== "about:blank"'), 'The page does not load');
// A tab of the person's, that no script holds.
const personsTab = async (url, background = false) => {
  const {targetId} = await cdp.send('Target.createTarget', {url, background});
  const session = await attach(targetId);
  await loaded(session);
  return {targetId, session};
};
const pressBody = async session => {
  for (const type of ['mousePressed', 'mouseReleased']) await cdp.send('Input.dispatchMouseEvent', {type, x: 300, y: 300, button: 'left', clickCount: 1}, session);
};
// A tab that was opened behind has drawn nothing yet, and takes no press.
const inFront = async session => {
  await cdp.send('Page.bringToFront', {}, session);
  await waitFor(async () => { await pressBody(session); return run(session, 'navigator.userActivation.hasBeenActive'); }, 'The tab takes no press');
};
const pressOn = async (session, selector) => {
  const [x, y] = await run(session, `(() => { const box = document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect(); return [box.x + box.width / 2, box.y + box.height / 2]; })()`);
  for (const type of ['mousePressed', 'mouseReleased']) await cdp.send('Input.dispatchMouseEvent', {type, x, y, button: 'left', clickCount: 1}, session);
};
// The colours of a picture at some places, read by a page of the person's: [[x, y], …] as parts of its size.
const coloursOf = async (path, places) => {
  const bytes = await readFile(path);
  assert.equal(bytes.subarray(1, 4).toString(), 'PNG');
  const {targetId, session} = await personsTab(origin + '/plain');
  const read = await run(session, `(async () => {
    const image = new Image(); image.src = 'data:image/png;base64,${bytes.toString('base64')}'; await image.decode();
    const canvas = new OffscreenCanvas(image.width, image.height), context = canvas.getContext('2d'); context.drawImage(image, 0, 0);
    return ${JSON.stringify(places)}.map(([x, y]) => [...context.getImageData(Math.floor(x * (image.width - 1)), Math.floor(y * (image.height - 1)), 1, 1).data].slice(0, 3));
  })()`);
  await cdp.send('Target.closeTarget', {targetId});
  return read;
};
const near = (colour, want) => colour.every((c, i) => Math.abs(c - want[i]) <= 25);  // the screen's colour profile moves them a little
const RED = [200, 30, 60], GREEN = [10, 200, 90];

const results = {};
const check = async (name, body) => {
  try {
    await body();
    results[name] = 'passed';
  } catch (error) {
    results[name] = 'FAILED: ' + error.message.slice(0, 600);
    // What it left open fails no other check.
    for (const session of ['second', 'third', 'files', 'off', 'again', 'crash']) if (cdp) await crescent('close', '--session', session).catch(() => {});
  }
  console.log(name + ': ' + results[name]);
};

try {
  await connect();
  // What the person's Profile has: a cookie, storage, an extension allowed in private windows, and a saved password.
  const mine = await personsTab(origin + '/page/' + kept);
  await run(mine.session, `document.cookie = 'mine=${kept}; path=/; max-age=9999'; localStorage.setItem('mine', '${kept}')`);
  const savePassword = async () => {
    const {targetId, session} = await personsTab('chrome://password-manager/passwords');
    await run(session, `chrome.passwordsPrivate.addPassword({url: ${JSON.stringify(origin + '/login')}, username: 'someone', password: '${secret}', note: '', useAccountStore: false})`);
    await cdp.send('Target.closeTarget', {targetId});
  };
  const passwordOf = session => run(session, 'document.querySelector("input[type=password]").value');
  const filled = async session => {
    await cdp.send('Page.bringToFront', {}, session);
    await waitFor(async () => { await pressBody(session); return await passwordOf(session) === secret; }, 'The saved password is not filled', 15000);
  };

  if (!assisted) {
    await check('evalRefusedInTheProfile', async () => {
      await refused('eval_not_allowed', 'eval', 'document.title = "ran"');
      const opened = await ok('open', origin + '/page/' + kept);
      env.CRESCENT_SESSION_KEY = opened.sessionKey;
      const reply = await refused('eval_not_allowed', 'eval', 'document.title = "ran"');
      assert.equal(reply.exit, 4);
      // A private window, which no script reaches, changes nothing.
      const {browserContextId} = await cdp.send('Target.createBrowserContext');
      const {targetId} = await cdp.send('Target.createTarget', {url: origin + '/page/private', browserContextId});
      await refused('eval_not_allowed', 'eval', 'document.title = "ran"');
      await refused('eval_not_allowed', 'eval', 'document.title = "ran"', '--session', 'other');
      assert.ok(!JSON.stringify(await ok('tab')).includes('/page/private'));
      const all = await targets();
      assert.ok(all.some(t => t.targetId === targetId), 'the private window is still there');
      assert.ok(all.every(t => t.title !== 'ran'), 'no page ran it');
      await cdp.send('Target.disposeBrowserContext', {browserContextId});
      await refused('bad_args', 'open', '--isolated', origin + '/');  // the name is a session of the Profile's
      await ok('close', '--tabs');
      delete env.CRESCENT_SESSION_KEY;
    });

    await check('nothingOfThePerson', async () => {
      const {id} = await cdp.send('Extensions.loadUnpacked', {path: extension, enableInIncognito: true});
      const ordinary = await personsTab(origin + '/page/ordinary');
      assert.equal(await run(ordinary.session, 'document.documentElement.dataset.seen'), '1', 'the extension runs in the Profile');
      const at = cookies.length;
      await ok('open', '--isolated', origin + '/page/' + gone, '--session', 'own');
      assert.deepEqual(cookies.slice(at).filter(([path]) => path === '/page/' + gone), [['/page/' + gone, '']], 'the page is asked for once, with no cookie');
      assert.deepEqual(await evaluated('[document.cookie, localStorage.length, document.documentElement.dataset.seen ?? null]', 'own'), ['', 0, null]);
      const worker = await waitFor(async () => (await cdp.send('Target.getTargets')).targetInfos.find(t => t.type === 'service_worker' && t.url.includes(id)), 'The worker of the extension');
      const seen = await run(await attach(worker.targetId), 'chrome.tabs.query({}).then(tabs => tabs.map(t => t.url))');
      assert.ok(seen.some(url => url.includes('/page/ordinary')), 'the extension lists the tabs of the Profile');
      assert.ok(!JSON.stringify(seen).includes(gone), 'and none of the session');
      await evaluated(`document.cookie = 'own=${gone}; path=/; max-age=9999'; localStorage.setItem('own', '${gone}'); 1`, 'own');
      assert.equal(await run(ordinary.session, 'document.cookie + JSON.stringify(localStorage)').then(text => text.includes(gone)), false, 'the Profile has nothing of it');
      await cdp.send('Target.closeTarget', {targetId: ordinary.targetId});
    });

    await check('pageVerbs', async () => {
      const snapshot = await ok('snapshot', '-i', '--session', 'own');
      assert.ok(snapshot.snapshot.includes('"Go"'), JSON.stringify(snapshot));
      const ref = '@' + /"Go" \[ref=(e\d+)/.exec(snapshot.snapshot)[1];
      await ok('click', ref, '--session', 'own');
      assert.equal((await ok('get', 'text', '#go', '--session', 'own')).text, 'pressed');
      await ok('fill', '#text', gone, '--session', 'own');
      assert.equal(await evaluated('document.querySelector("#text").value', 'own'), gone);
      await ok('wait', 'h1', '--session', 'own');
      await ok('click', '#popup', '--session', 'own');
      const tabs = await waitFor(async () => { const list = (await ok('tab', '--session', 'own')).tabs; return list.length === 2 && list; }, 'the pop-up is a tab of the session');
      assert.ok(tabs.some(t => t.url?.endsWith('/plain')), JSON.stringify(tabs));
      await ok('tab', 'close', 't2', '--session', 'own');
      await refused('bad_args', 'tab', 'adopt', 'active', '--session', 'own');
      assert.ok((await targets()).some(t => t.targetId === mine.targetId), 'the tabs of the person are there');
    });

    await check('evalBounds', async () => {
      assert.equal(await evaluated('Promise.resolve(1.5)', 'own'), 1.5);
      await refused('eval_failed', 'eval', 'throw new Error("no")', '--session', 'own');
      await refused('eval_failed', 'eval', 'NaN', '--session', 'own');
      await refused('too_large', 'eval', '"a".repeat(2000000)', '--session', 'own');
      await refused('too_large', 'eval', 'a'.repeat(300000), '--session', 'own');
      const from = Date.now();
      await refused('timeout', 'eval', 'new Promise(() => {})', '--session', 'own');
      await refused('timeout', 'eval', 'while (true);', '--session', 'own');
      assert.ok(Date.now() - from < 40000, 'each ends after ten seconds');
      assert.equal(await evaluated('1 + 1', 'own'), 2, 'and the page goes on');
    });

    await check('screenshots', async () => {
      const file = join(shots, 'view.png');
      const taken = await ok('screenshot', file, '--session', 'own');
      assert.equal(taken.path, file);
      assert.ok(near((await coloursOf(file, [[0.98, 0.9]]))[0], RED), 'the picture is of the page');
      const before = await readFile(file);
      assert.equal((await refused('bad_args', 'screenshot', file, '--session', 'own')).exit, 2);
      assert.ok(before.equals(await readFile(file)), 'a file that is there is not written over');
      await ok('open', origin + '/tall', '--session', 'own');
      const size = await evaluated('[innerWidth, innerHeight, devicePixelRatio]', 'own');
      const whole = await ok('screenshot', join(shots, 'whole.png'), '--full', '--session', 'own');
      assert.ok(Math.abs(whole.height - 3000 * size[2]) <= 2, 'all of the page: ' + JSON.stringify([whole, size]));
      const [top, bottom] = await coloursOf(join(shots, 'whole.png'), [[0.5, 0.1], [0.5, 0.98]]);
      assert.ok(near(top, RED) && near(bottom, GREEN), JSON.stringify([top, bottom]));
      await waitFor(async () => JSON.stringify(await evaluated('[innerWidth, innerHeight, devicePixelRatio]', 'own')) === JSON.stringify(size), 'the page has its size back');
      const view = await ok('screenshot', join(shots, 'again.png'), '--session', 'own');
      assert.deepEqual([view.width, view.height], [taken.width, taken.height], 'and the next picture is as large as the first');
      // In the Profile it needs the site, and nobody is there to allow it.
      const opened = await ok('open', origin + '/plain');
      env.CRESCENT_SESSION_KEY = opened.sessionKey;
      const reply = await crescent('screenshot', join(shots, 'profile.png'));
      assert.equal(reply.exit, 4, JSON.stringify(reply));
      await assert.rejects(access(join(shots, 'profile.png')));
      await ok('close', '--tabs');
      delete env.CRESCENT_SESSION_KEY;
    });

    await check('passwordNotFilled', async () => {
      await savePassword();
      const control = await personsTab(origin + '/login', true);
      await filled(control.session);  // the test Profile does fill one
      const opened = await ok('open', origin + '/login');
      env.CRESCENT_SESSION_KEY = opened.sessionKey;
      const held = await waitFor(async () => (await targets()).find(t => t.url === origin + '/login' && t.targetId !== control.targetId), 'the tab of the script');
      const session = await attach(held.targetId);
      await loaded(session);
      await inFront(session);  // a filled password is shown to the page after a press only
      for (const wait of [100, 700, 1500, 3000]) {
        await sleep(wait);
        await pressBody(session);
        assert.equal(await passwordOf(session), '', 'not filled while a script holds the tab');
      }
      // The person's own tab is filled all the while.
      await cdp.send('Page.reload', {}, control.session);
      await loaded(control.session);
      await filled(control.session);
      await ok('close');
      delete env.CRESCENT_SESSION_KEY;
      await cdp.send('Page.reload', {}, session);
      await loaded(session);
      await filled(session);
      for (const {targetId} of [control, held]) await cdp.send('Target.closeTarget', {targetId});
    });

    await check('nothingSavedFromATab', async () => {
      const words = [1, 2, 3].map(() => 'entry' + randomBytes(6).toString('hex'));
      // The file the browser keeps earlier entries, addresses and cards in.
      const saved = async word => {
        const names = (await readdir(join(data, 'Default'))).filter(name => name.startsWith('Web Data'));
        assert.ok(names.length > 0, 'the browser has the file');
        return (await Promise.all(names.map(name => readFile(join(data, 'Default', name)).catch(() => Buffer.alloc(0))))).some(bytes => bytes.includes(word));
      };
      const send = async (session, word) => {
        await cdp.send('Page.navigate', {url: origin + '/entry'}, session);
        await waitFor(() => run(session, 'location.pathname === "/entry" && document.readyState === "complete"'), 'The form does not load');
        await inFront(session);
        await pressOn(session, 'input');
        for (const text of word) for (const type of ['keyDown', 'keyUp']) await cdp.send('Input.dispatchKeyEvent', {type, key: text, ...(type === 'keyDown' ? {text} : {})}, session);
        assert.equal(await run(session, 'document.querySelector("input").value'), word);
        await sleep(500);
        await pressOn(session, 'button');
        await waitFor(() => run(session, 'location.pathname === "/done"'), 'The form is not sent');
      };
      const control = await personsTab(origin + '/plain');
      const opened = await ok('open', origin + '/entry');
      env.CRESCENT_SESSION_KEY = opened.sessionKey;
      const held = await waitFor(async () => (await targets()).find(t => t.url === origin + '/entry'), 'the tab of the script');
      const session = await attach(held.targetId);
      await loaded(session);
      await send(session, words[0]);
      // Sent later, and kept: by then the first would be too.
      await send(control.session, words[1]);
      await waitFor(() => saved(words[1]), 'What the person typed is not kept');
      await sleep(3000);
      assert.equal(await saved(words[0]), false, 'what was sent from a tab a script holds is not kept');
      await ok('close');
      delete env.CRESCENT_SESSION_KEY;
      await send(session, words[2]);
      await waitFor(() => saved(words[2]), 'The tab does not keep what is typed after the script let go');
      assert.equal(await saved(words[0]), false);
      for (const {targetId} of [control, held]) await cdp.send('Target.closeTarget', {targetId});
    });

    await check('endings', async () => {
      const of = async url => (await targets()).filter(t => t.url === url);
      // Its last tab closed: its name does not go on in the Profile.
      await ok('open', '--isolated', origin + '/page/' + gone + 'a', '--session', 'second');
      for (const {targetId} of await of(origin + '/page/' + gone + 'a')) await cdp.send('Target.closeTarget', {targetId});
      await waitFor(async () => (await crescent('snapshot', '--session', 'second')).code === 'tab_gone', 'its last tab ends it');
      await refused('tab_gone', 'open', origin + '/', '--session', 'second');
      await refused('tab_gone', 'eval', '1', '--session', 'second');
      await ok('close', '--session', 'second');
      // `close` takes its window, and the name is free.
      await ok('open', '--isolated', origin + '/page/' + gone + 'b', '--session', 'second');
      await ok('close', '--session', 'second');
      await waitFor(async () => (await of(origin + '/page/' + gone + 'b')).length === 0, 'its window closes');
      // The channel turned off ends it.
      await ok('open', '--isolated', origin + '/page/' + gone + 'c', '--session', 'third');
      await settings(false);
      await waitFor(async () => (await of(origin + '/page/' + gone + 'c')).length === 0, 'the channel turned off closes it');
      assert.ok((await targets()).some(t => t.targetId === mine.targetId), 'and leaves the tabs of the person');
      await settings(true);
      await waitFor(async () => (await crescent('status')).success, 'the channel is back');
      await refused('tab_gone', 'eval', '1', '--session', 'third');  // it ended by something else than `close`
      await ok('close', '--session', 'third');
      await refused('eval_not_allowed', 'eval', '1', '--session', 'third');
    });

    await check('nothingKept', async () => {
      await ok('open', '--isolated', origin + '/page/' + gone, '--session', 'files');
      await evaluated(`document.cookie = 'own=${gone}; path=/; max-age=9999'; localStorage.setItem('own', '${gone}'); 1`, 'files');
      await ok('fill', '#text', gone, '--session', 'files');
      await waitFor(async () => (await sessionFolders()).length > 0, 'its folder is made');
      const got = await ok('click', '#get', '--session', 'files');
      assert.equal(got.download?.name, gone + '.bin', JSON.stringify(got));
      await waitFor(async () => (await downloaded()).length === 1, 'the download is in its own folder');
      await sleep(3000);  // what a Profile writes late, it writes now
      await ok('close', '--session', 'files');
      await waitFor(async () => (await sessionFolders()).length === 0, 'its folder goes with it');
      assert.deepEqual(await filesWith(gone, scratch), [], 'no file has a word of it');
      const log = await readFile(join(data, 'Crescent Control/script-log.jsonl'), 'utf8');
      assert.ok(log.includes('"throwaway":true'), 'the log says that there was one');
    });

    await check('noDownloadWithoutAFolder', async () => {
      // A folder in the place of the record: the session gets none of its own, so its downloads stay off.
      const record = join(data, 'Crescent Control/throwaway-sessions');
      await waitFor(async () => (await readFile(record, 'utf8').catch(() => '')) === '', 'the sessions before are off the record');
      await rm(record, {force: true});
      await mkdir(record);
      try {
        // A session for each: a page's second download with no press needs the person. A link with `download`: going to the
        // address would show the error as a page.
        const get = path => `{ const a = document.createElement('a'); a.href = '${path}'; a.download = ''; document.body.append(a); a.click(); 1 }`;
        for (const [session, path] of [['off', '/file/'], ['again', '/again/']]) {
          await ok('open', '--isolated', origin + '/page/' + gone, '--session', session);
          await sleep(1000);
          const at = cookies.length;
          await evaluated(get(path + gone), session);
          await waitFor(() => cookies.slice(at).some(([asked]) => asked === path + gone), path + ' is asked for');
        }
        // The same from the person's tab, so that it is known that Chromium asks again, and that it has by now.
        const {targetId, session: person} = await personsTab(origin + '/plain');
        await run(person, get('/again/' + kept));
        await waitFor(async () => (await readdir(downloads)).includes(kept + '.again'), 'The download of the person is there');
        assert.equal(again.get(kept), 2);
        await sleep(2000);
        await cdp.send('Target.closeTarget', {targetId});
        assert.equal(again.get(gone), 1, 'a download of the session that failed does not start again');
        assert.deepEqual(await readdir(downloads), [kept + '.again'], 'nothing of the session is in the folder of the person');
        assert.deepEqual(await sessionFolders(), []);
        for (const session of ['off', 'again']) await ok('close', '--session', session);
      } finally {
        await rm(record, {recursive: true, force: true});
      }
    });

    await check('afterACrash', async () => {
      await ok('open', '--isolated', origin + '/page/' + gone, '--session', 'crash');
      await waitFor(async () => (await sessionFolders()).length === 1, 'its folder is made');
      await ok('click', '#get', '--session', 'crash');
      await waitFor(async () => (await downloaded()).length === 1, 'the download is there');
      try { cdp.close(); } catch {}
      await child.kill();
      assert.equal((await downloaded()).length, 1, 'the crash left it');
      await rm(join(data, 'DevToolsActivePort'), {force: true});
      child = launch();
      await connect();
      await waitFor(async () => (await sessionFolders()).length === 0, 'the next start removes it');
      await refused('eval_not_allowed', 'eval', '1', '--session', 'crash');
      assert.ok((await targets()).every(t => !t.url.includes(gone)), 'and no page of it comes back');
    });

    // The browser quits with one open.
    const last = await crescent('open', '--isolated', origin + '/page/' + gone, '--session', 'quit');
    await sleep(1500);
    try { cdp.close(); } catch {}
    cdp = null;
    await child.stop();
    await check('nothingKeptAfterQuit', async () => {
      assert.equal(last.success, true, JSON.stringify(last));
      assert.deepEqual(await sessionFolders(), [], 'its folder is gone');
      assert.deepEqual(await filesWith(gone, scratch), [], 'no file has a word of it');
      assert.ok((await filesWith(kept, data)).length > 0, 'the search does find a page of the Profile');
    });
  } else {
    await savePassword();
    const opened = await ok('open', origin + '/tall');
    env.CRESCENT_SESSION_KEY = opened.sessionKey;
    console.log('\n>>> In the test window, Crescent asks about ' + origin + '. Choose READ ONLY and UNTIL YOU QUIT. <<<\n');
    await check('pictureInTheProfile', async () => {
      const first = await ok('screenshot', join(shots, 'one.png'));
      assert.ok(near((await coloursOf(first.path, [[0.5, 0.5]]))[0], RED));
      const whole = await ok('screenshot', join(shots, 'all.png'), '--full');
      assert.ok(whole.height > first.height);
      const view = await ok('screenshot', join(shots, 'two.png'));
      assert.deepEqual([view.width, view.height], [first.width, first.height], 'the page has its size back');
      await refused('eval_not_allowed', 'eval', '1');
    });

    // A sign-in form that comes after the tab was handed over: the tab filled one before.
    const late = await personsTab(origin + '/late-login');
    const addForm = `place.innerHTML = ${JSON.stringify(LOGIN)}; 1`;
    await run(late.session, addForm);
    await check('handedOverTabIsNotFilled', async () => {
      await filled(late.session);
      console.log('\n>>> In the test window, let the script USE THIS TAB. <<<\n');
      const adopted = await crescent('tab', 'adopt', 'active');
      assert.equal(adopted.success, true, JSON.stringify(adopted));
      for (const wait of [300, 1500, 3000]) {
        await run(late.session, 'place.innerHTML = ""; 1');
        await run(late.session, addForm);
        await sleep(wait);
        await pressBody(late.session);
        assert.equal(await passwordOf(late.session), '', 'a form of a tab a script holds is not filled');
      }
      await ok('close');
      await cdp.send('Page.reload', {}, late.session);
      await loaded(late.session);
      await run(late.session, addForm);
      await filled(late.session);
      delete env.CRESCENT_SESSION_KEY;
    });

    await check('suggestionsNotTaken', async () => {
      const {targetId, session: seed} = await personsTab('chrome://settings/addresses');
      const field = (type, value) => ({type, value});
      const address = [field('NAME_FULL', 'Ada Tester'), field('ADDRESS_HOME_STREET_ADDRESS', '12 Sample Street'), field('ADDRESS_HOME_CITY', 'Springfield'),
        field('ADDRESS_HOME_STATE', 'CA'), field('ADDRESS_HOME_ZIP', '94043'), field('ADDRESS_HOME_COUNTRY', 'US')];
      const list = () => run(seed, 'chrome.autofillPrivate.getAddressList().then(list => list.map(a => a.fields.map(f => f.value).join("|")))');
      await run(seed, `chrome.autofillPrivate.saveAddress({fields: ${JSON.stringify(address)}, languageCode: 'en'})`);
      await run(seed, `chrome.autofillPrivate.saveCreditCard({name: 'Ada Tester', cardNumber: '4111111111111111', expirationMonth: '12', expirationYear: '2033'})`);
      await waitFor(async () => (await list()).length === 1, 'The address is not saved');
      const values = session => run(session, '[...document.querySelectorAll("input")].map(i => i.value).join("")');
      // Down opens the list or goes to its first row, and Enter takes that one, once the list has been there for a moment.
      const take = async session => {
        await cdp.send('Page.bringToFront', {}, session);
        await sleep(700);
        await pressOn(session, 'input');
        for (const [key, code] of [['ArrowDown', 40], ['ArrowDown', 40], ['Enter', 13]]) {
          await sleep(1200);
          if (await values(session)) return;
          for (const type of ['rawKeyDown', 'keyUp']) await cdp.send('Input.dispatchKeyEvent', {type, key, code: key, windowsVirtualKeyCode: code}, session);
        }
        await sleep(1000);
      };
      for (const [path, word] of [['/address', 'Springfield'], ['/card', '4111']]) {
        const opened = await ok('open', '--focus', origin + path);
        env.CRESCENT_SESSION_KEY = opened.sessionKey;
        const held = await waitFor(async () => (await targets()).find(t => t.url === origin + path), 'the tab of the script');
        const session = await attach(held.targetId);
        await loaded(session);
        for (let i = 0; i < 2; ++i) {
          await take(session);
          assert.equal(await values(session), '', path + ': nothing is taken while a script holds the tab');
        }
        await ok('close');
        delete env.CRESCENT_SESSION_KEY;
        // The same tab, in the same window: now there is a list, so the checks above could have failed.
        await waitFor(async () => { await take(session); return (await values(session)).includes(word); }, path + ': nothing is taken after the script let go: is the window in front?', 30000);
        await cdp.send('Target.closeTarget', {targetId: held.targetId});
      }
      assert.equal((await list()).length, 1);
      await cdp.send('Target.closeTarget', {targetId});
    });

    await check('stopEndsAThrowawaySession', async () => {
      await ok('open', '--isolated', '--focus', origin + '/page/' + gone, '--session', 'stop');
      console.log('\n>>> The window in front says "Script session" in its title and in the bar above the page. Press STOP in that bar. <<<\n');
      await waitFor(async () => (await targets()).every(t => !t.url.includes(gone)), 'Stop closes the window', 120000);
      await refused('tab_gone', 'eval', '1', '--session', 'stop');
      await ok('close', '--session', 'stop');
    });
  }
} catch (error) {
  results.run = 'FAILED: ' + error.message.slice(0, 600);
  console.log('run: ' + results.run);
} finally {
  await writeFile(report, JSON.stringify({assisted, results}, null, 2) + '\n').catch(() => {});
  try { cdp?.close(); } catch {}
  await child.stop();
  server.close();
  const removed = await removeAfterExit(data);
  if (!removed.removed) console.log('The data folder is left: ' + removed.error);
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}
const failed = Object.values(results).filter(r => r !== 'passed').length;
console.log(failed ? failed + ' check(s) failed' : 'all checks passed');
process.exit(failed ? 1 : 0);
