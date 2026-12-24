// The verbs that act on a page, on a packaged macOS development browser and local fixture pages.
//   node tools/chromium-page-act-live-smoke.mjs <packaged binary> [report]              headless: no window, no click
//   node tools/chromium-page-act-live-smoke.mjs <packaged binary> [report] --assisted   one window: a person allows the site once
//   node tools/chromium-page-act-live-smoke.mjs <any Chromium binary> [report] --blink   headless, the checks of the page only: no tool, no product
// It needs the core build (build/core), for crescent_dump_read_functions.
//
// Only a person can allow a script to act on a site, in Crescent's own window, so the headless run cannot send an act through the tool. It proves instead:
//   refusedWithoutAGrant   `click` through the tool, with nobody to allow it, is refused and the page is not touched.
//   pageFunctions          the fixed functions of page_act.cc in an isolated world of a real page: where to press, covered, moved under the pointer, hidden, off
//                          screen, a frame, a file input and its label, a shadow root, a password field, a list, what `find` matches.
//   inputRules             what the rules for input rest on in real Blink: the browser's hit test inside closed shadow roots and frames, a page whose names
//                          shadow properties, a release outside the window that clicks nothing, and a key sent without its text with the text put in after.
//   backgroundInput        the input messages reach a page that is not in front. (This goes through the debugger port, not the product's client: that the
//                          product keeps such a tab drawing is checked only by the assisted run.)
//   openedByAnother        a page that a click opens in a tab the script holds is no tab of the session when the script did not send the click. (The click is the
//                          debugger port's: another client of the protocol, which counts as the person.)
// The assisted run sends every verb through the tool, to a tab behind the person's, and checks each documented error, a page that moves an element, a page that
// covers it, a frame, a password field, a download, a site that changes under the act, the channel turned off in the middle of typing, and last a dialog. Only it
// reaches a page that a script's own click opens in the person's Profile (pagesAScriptOpens): that it is a tab of the session, behind, up to the bound, with no
// address of a site that was not allowed, and that a window with a size of its own is not. Keep your hands off the test window's pages while it runs: a click
// of yours in one keeps what opens there for five seconds out of the session, as it should. What it cannot check is in the status document.
//
// Rules of the run: HOME, the data folder and the config folder are made new in a temporary folder and removed at the end. The browser reaches this computer
// only. Only the browser this run started is ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
const words = process.argv.slice(2).filter(a => a !== '--assisted' && a !== '--blink');
const assisted = process.argv.includes('--assisted');
const blink = process.argv.includes('--blink');
assert.ok(!(assisted && blink), '--blink has no window');
assert.ok(words[0], 'A packaged development browser binary is required');
const binary = resolve(words[0]);
const contents = resolve(dirname(binary), '..');
if (!blink) assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const cli = resolve(contents, 'MacOS/crescent');
const dumper = resolve('build/core/native/core/control/crescent_dump_read_functions');
await access(dumper);
const functions = JSON.parse((await exec(dumper, [], {maxBuffer: 4 << 20})).stdout);
const report = resolve(words[1] || 'build/chromium-page-act-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-act-live-'));
const home = resolve(scratch, 'home');
const data = resolve(scratch, 'data');
const config = resolve(scratch, 'config');
for (const folder of [home, resolve(data, 'Default'), config]) await mkdir(folder, {recursive: true});
const settings = control => writeFile(resolve(config, 'settings.toml'), `[scripts]\ncontrol = ${control}\n`);
await settings(true);

// ---- The pages ----

const page = body => `<!doctype html><meta charset=utf-8><title>act</title><style>body{margin:8px;font:16px sans-serif}button,input,select{margin:4px}</style>${body}
<script>window.log=[];for(const t of ['click','dblclick','keydown','input','change','mouseover'])addEventListener(t,e=>log.push(t+':'+(e.target.id||e.target.tagName)),true);</script>`;
let other = '';
const FIXTURE = () => page(`
<button id=go>Go</button><button id=twice>Twice</button><div id=hover style="width:90px;height:20px;background:#eee">hover me</div>
<input id=name placeholder="Your name" data-testid=name><label>Full name <input id=full></label><textarea id=note></textarea>
<input id=pw type=password><input id=card autocomplete=cc-number><input id=ro readonly value=fixed><input id=num type=number>
<input id=agree type=checkbox><label for=agree>I agree</label><input id=r1 type=radio name=r><input id=stuck type=checkbox onclick="return false">
<select id=list><option value="">—</option><option value=de>Germany</option><option value=no disabled>Norway</option></select>
<button id=off disabled>Off</button><button id=gone style="display:none">Gone</button>
<div style="position:relative;width:120px;height:40px"><button id=under>Under</button><div style="position:absolute;inset:0;background:rgba(0,0,0,.2)"></div></div>
<div><button id=runs onmouseover="this.style.marginLeft='300px'">Runs away</button></div>
<label id=upload>Upload<input type=file id=file style="display:none"></label>
<iframe id=frame srcdoc="<button>inside</button>" style="width:200px;height:60px"></iframe>
<div id=host></div><script>host.attachShadow({mode:'open'}).innerHTML='<button id=inner onclick="window.inner=(window.inner||0)+1">In a shadow</button>';</script>
<button id=popup onclick="window.open('/plain')">New tab</button><a id=link target=_blank href="/plain?link">Link</a>
<a id=foreign target=_blank href="${other}/plain?foreign">Foreign</a><button id=sized onclick="window.open('/plain?sized','','width=300,height=200')">Sized</button>
<button id=later onclick="setTimeout(() => window.open('/plain?later'), 800)">Later</button><a id=get href="/file">Download</a><a id=away href="${other}/plain">Away</a>
<button id=swap onclick="this.outerHTML='<button id=swap>Swapped</button>'">Swap</button><button id=talk onclick="alert('hi')">Talk</button>
<div style="height:3000px"></div><button id=low>Low</button>`);

// Its own names must not answer for properties (`form.tagName`, `document.activeElement`), and it hides things in closed shadow roots.
const RULES = () => page(`
<img name=activeElement><img name=elementFromPoint><img name=body>
<form id=clobber><input name=tagName><input name=parentNode><input name=shadowRoot><input name=getAttribute><input name=isContentEditable><button id=in type=button>In a form</button></form>
<form id=send onsubmit="window.sent=(window.sent||0)+1;return false"><input id=line></form>
<input id=agree type=checkbox><input id=turns onkeydown="this.type='password'"><button id=hold onclick="window.held=1">Hold</button>
<button id=pseudo style="padding:0">&#8203;</button><style>#pseudo::before{content:'';display:inline-block;width:90px;height:24px;background:#ccc}</style>
<div id=editor contenteditable>edit</div><div id=deepHost></div><script>deepHost.attachShadow({mode:'open'}).innerHTML='<div id=deep contenteditable>deep</div>';</script>
<div id=shut style="width:220px;height:60px"></div><div id=chooser style="width:220px;height:30px"></div>
<iframe id=near srcdoc="<input>" style="width:200px;height:50px"></iframe><iframe id=far src="${other}/plain" style="width:200px;height:50px"></iframe>
<script>shut.attachShadow({mode:'closed'}).innerHTML='<iframe srcdoc="<button>x</button>" style="width:200px;height:50px"></iframe>';
chooser.attachShadow({mode:'closed'}).innerHTML='<input type=file style="width:200px">';</script><div style="height:2000px"></div>`);

const serve = (request, response) => {
  if (request.url === '/file') {
    response.writeHead(200, {'content-type': 'application/octet-stream', 'content-disposition': 'attachment; filename="fixture.bin"'});
    return response.end('x');
  }
  response.writeHead(200, {'content-type': 'text/html'});
  response.end(/^\/plain(\?|$)/.test(request.url) ? page('<p>plain</p>') : request.url === '/rules' ? RULES() : FIXTURE());
};
const server = createServer(serve);
await new Promise(r => server.listen(0, '127.0.0.1', r));
const port = server.address().port;
const origin = 'http://127.0.0.1:' + port;
other = 'http://localhost:' + port;  // another site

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

const child = launchTestBrowser(binary, data, null, 'Default', [...(assisted ? [] : ['--headless=new']), ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config],
  ['about:blank'], env);
const results = {};
let cdp;
try {
  const endpoint = await waitFor(async () => {
    const [p, path] = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return /^\d+$/.test(p) && path && 'ws://127.0.0.1:' + p + path;
  }, 'No loopback debugger');
  cdp = await connectCDP(endpoint);
  const attach = async targetId => (await cdp.send('Target.attachToTarget', {targetId, flatten: true})).sessionId;
  const run = async (session, expression) => (await cdp.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true}, session)).result.value;
  if (!blink) await waitFor(async () => (await crescent('status')).success, 'The browser does not answer the tool');

  const check = async (name, body) => {
    try {
      await body();
      results[name] = 'passed';
    } catch (error) {
      results[name] = 'FAILED: ' + error.message.slice(0, 600);
    }
    console.log(name + ': ' + results[name]);
  };

  if (!assisted) {
    if (!blink) await check('refusedWithoutAGrant', async () => {
      const opened = await crescent('open', origin + '/');
      assert.equal(opened.success, true, JSON.stringify(opened));
      const {targetInfos} = await cdp.send('Target.getTargets');
      const session = await attach(targetInfos.find(t => t.url.startsWith(origin)).targetId);
      env.CRESCENT_SESSION_KEY = opened.data.sessionKey;
      const clicked = await crescent('click', '#go');
      assert.equal(clicked.exit, 4, JSON.stringify(clicked));
      assert.deepEqual(await run(session, 'log'), []);
    });

    if (!blink) await check('openedByAnother', async () => {
      const {targetInfos} = await cdp.send('Target.getTargets');
      const {targetId} = targetInfos.find(t => t.url === origin + '/');
      const held = await attach(targetId);
      // The session's tab is behind and has no size yet: a person who clicks in it has it in front.
      await cdp.send('Target.activateTarget', {targetId});
      await waitFor(() => run(held, 'innerWidth > 0 && innerHeight > 0'), 'the tab in front has a size');
      const at = await run(held, '(r => ({x: Math.floor(r.x + r.width / 2), y: Math.floor(r.y + r.height / 2)}))((popup.scrollIntoView(), popup.getBoundingClientRect()))');
      for (const type of ['mousePressed', 'mouseReleased']) await cdp.send('Input.dispatchMouseEvent', {type, ...at, button: 'left', clickCount: 1}, held);
      await waitFor(async () => (await cdp.send('Target.getTargets')).targetInfos.some(t => t.url === origin + '/plain'), 'the click opens a page');
      const listed = await crescent('tab');
      assert.equal(listed.data.tabs.length, 1, 'it is not the session\'s: ' + JSON.stringify(listed));
    });

    const {targetId} = await cdp.send('Target.createTarget', {url: origin + '/', background: false});
    const session = await attach(targetId);
    await waitFor(() => run(session, 'document.readyState === "complete" && !!window.log'), 'The fixture does not load');
    const send = (method, params) => cdp.send(method, params, session);
    const frameId = (await send('Page.getFrameTree')).frameTree.frame.id;
    const context = (await send('Page.createIsolatedWorld', {frameId, worldName: 'crescent'})).executionContextId;
    const element = async expression => (await send('Runtime.evaluate', {expression, contextId: context})).result.objectId;
    const act = async (objectId, name, ...args) => {
      const reply = await send('Runtime.callFunctionOn', {objectId, functionDeclaration: functions['act.' + name], arguments: args.map(value => ({value})), returnByValue: true});
      assert.ok(!reply.exceptionDetails, name + ': ' + JSON.stringify(reply.exceptionDetails));
      return reply.result.value;
    };
    const at = async (selector, name = 'point') => {
      const objectId = await element(`document.querySelector(${JSON.stringify(selector)})`);
      // An element with no box cannot be scrolled to; the function says it is hidden.
      await send('DOM.scrollIntoViewIfNeeded', {objectId}).catch(() => {});
      return act(objectId, name);
    };
    const press = async ({x, y}) => {
      for (const type of ['mouseMoved', 'mousePressed', 'mouseReleased']) {
        await send('Input.dispatchMouseEvent', {type, x, y, ...(type === 'mouseMoved' ? {} : {button: 'left', clickCount: 1})});
      }
    };

    await check('pageFunctions', async () => {
      await press(await at('#go'));
      assert.ok((await run(session, 'log')).includes('click:go'), 'the point presses the element');
      await press(await at('label[for=agree]'));
      assert.equal(await run(session, 'agree.checked'), true, 'a label ticks its box');
      const placed = await at('#go');
      assert.ok(placed.dx === placed.x && placed.dy === placed.y, 'not scrolled');
      assert.deepEqual(await at('#under'), {covered: true});
      assert.deepEqual(await at('#off'), {disabled: true});
      assert.deepEqual(await at('#gone'), {hidden: true});
      assert.deepEqual(await at('#frame'), {frame: true});
      assert.deepEqual(await at('#upload'), {file: true});
      assert.deepEqual(await at('#list'), {popup: true});
      assert.ok((await at('#low')).y < 2000, 'an element below is scrolled into view');
      const shadow = await element(`document.getElementById('host').shadowRoot.getElementById('inner')`);
      await send('DOM.scrollIntoViewIfNeeded', {objectId: shadow});
      await press(await act(shadow, 'point'));
      assert.equal(await run(session, 'window.inner'), 1, 'into an open shadow root');
      const runs = await element(`document.getElementById('runs')`);
      await send('DOM.scrollIntoViewIfNeeded', {objectId: runs});
      const before = await act(runs, 'point');
      await send('Input.dispatchMouseEvent', {type: 'mouseMoved', x: before.x, y: before.y});
      await waitFor(() => run(session, `getComputedStyle(runs).marginLeft === '300px'`), 'it moves');
      assert.deepEqual(await act(runs, 'recheck', before.x, before.y), {covered: true}, 'what moved from under the pointer is not pressed');
      for (const [selector, secret] of [['#pw', true], ['#card', true], ['#name', false], ['#note', false]]) {
        assert.equal((await at(selector, 'probe')).secret, secret, 'secret ' + selector);
      }
      const list = await element('document.getElementById("list")');
      assert.deepEqual(await act(list, 'select_option', 'Germany'), {changed: true});
      assert.deepEqual(await act(list, 'select_option', 'no'), {disabled: true});
      assert.deepEqual(await act(list, 'select_option', 'xx'), {none: true});
      assert.ok((await run(session, 'log')).includes('change:list'), 'the page hears the choice');
      const global = await element('globalThis');
      const find = (by, q, name = '', exact = false) => act(global, 'find_count', by, q, name, exact);
      assert.equal((await find('role', 'button', 'Go', true)).n, 1);
      assert.equal((await find('label', 'full name')).n, 1);
      assert.equal((await find('placeholder', 'your')).n, 1);
      assert.equal((await find('testid', 'name')).n, 1);
      assert.equal((await find('text', 'hover me')).n, 1);
      assert.ok((await find('role', 'button')).n > 3);
    });

    await check('inputRules', async () => {
      const {targetId: rulesId} = await cdp.send('Target.createTarget', {url: origin + '/rules', background: false});
      const rules = await attach(rulesId);
      await waitFor(() => run(rules, 'document.readyState === "complete" && !!window.log'), 'The page of rules does not load');
      const send = (method, params) => cdp.send(method, params, rules);
      const mainFrame = (await send('Page.getFrameTree')).frameTree.frame.id;
      const world = (await send('Page.createIsolatedWorld', {frameId: mainFrame, worldName: 'crescent'})).executionContextId;
      const element = async expression => (await send('Runtime.evaluate', {expression, contextId: world})).result.objectId;
      const call = async (objectId, name, args = []) => {
        const reply = await send('Runtime.callFunctionOn', {objectId, functionDeclaration: functions['act.' + name], arguments: args, returnByValue: true});
        assert.ok(!reply.exceptionDetails, name + ': ' + JSON.stringify(reply.exceptionDetails));
        return reply.result.value;
      };
      const global = await element('globalThis');
      const byId = id => element(`Document.prototype.getElementById.call(document, ${JSON.stringify(id)})`);
      const point = async id => {
        const objectId = await byId(id);
        await send('DOM.scrollIntoViewIfNeeded', {objectId});
        return {objectId, at: await call(objectId, 'point')};
      };
      // As the product does it: the browser's own hit test by the place in the document, then up from what it found. `shift` moves to the middle of a frame or
      // a field that a function cannot name, inside a host.
      const under = async (at, objectId, shift = {x: 0, y: 0}) => {
        const hit = await send('DOM.getNodeForLocation', {x: at.dx + shift.x, y: at.dy + shift.y});
        if (hit.frameId !== mainFrame) return {frame: true};
        const node = (await send('DOM.resolveNode', {backendNodeId: hit.backendNodeId, executionContextId: world})).object.objectId;
        return call(node, 'under', objectId ? [{objectId}] : []);
      };
      const inside = async id => {
        const objectId = await byId(id);
        await send('DOM.scrollIntoViewIfNeeded', {objectId});
        const box = await run(rules, `(r => ({x: r.x + 20, y: r.y + 15, dx: Math.floor(r.x + 20 + scrollX), dy: Math.floor(r.y + 15 + scrollY)}))(Document.prototype.getElementById.call(document, '${id}').getBoundingClientRect())`);
        return {objectId, at: {...box, x: Math.floor(box.x), y: Math.floor(box.y)}};
      };

      const form = await point('in');
      assert.equal(form.at.x > 0, true, 'a form whose controls are named like properties: ' + JSON.stringify(form.at));
      assert.deepEqual(await under(form.at, form.objectId), {});
      for (const id of ['shut', 'chooser']) {
        const hidden = await inside(id);
        assert.deepEqual(await under(hidden.at, hidden.objectId), id === 'shut' ? {frame: true} : {file: true}, 'in a closed shadow root: ' + id);
      }
      for (const id of ['near', 'far']) {
        const frame = await inside(id);
        assert.deepEqual(await under(frame.at, null), {frame: true}, 'the wheel over a frame: ' + id);
      }
      const pseudo = await point('pseudo');
      assert.deepEqual(await under(pseudo.at, pseudo.objectId), {}, 'a pseudo element under the point');

      await run(rules, 'scrollTo(0, 0)');
      await run(rules, 'document.documentElement.style.paddingTop = "900px"; scrollTo(0, 800)');
      const scrolled = await point('hold');
      assert.ok(scrolled.at.dy > scrolled.at.y, 'the page is scrolled');
      assert.deepEqual(await under(scrolled.at, scrolled.objectId), {}, 'the hit test takes the place in the document');

      const mouse = (type, x, y, more = {button: 'left', clickCount: 1}) => send('Input.dispatchMouseEvent', {type, x, y, ...more});
      await run(rules, 'log.length = 0; window.clicks = []; for (const t of ["click", "auxclick"]) addEventListener(t, e => clicks.push(e.target.tagName), true)');
      await mouse('mouseMoved', scrolled.at.x, scrolled.at.y, {});
      await mouse('mousePressed', scrolled.at.x, scrolled.at.y);
      // What the reader sends to let a button go (PageReader::LetGoAll).
      for (const type of ['mousePressed', 'mouseReleased']) await mouse(type, -1, -1, {button: 'left', clickCount: 0});
      await sleep(200);
      assert.deepEqual(await run(rules, 'clicks'), [], 'a release outside the window clicks nothing');
      assert.equal(await run(rules, 'document.querySelector("#hold:active") === null'), true, 'and the button is up');
      await mouse('mousePressed', scrolled.at.x, scrolled.at.y);
      await mouse('mouseReleased', scrolled.at.x, scrolled.at.y);
      assert.equal(await run(rules, 'window.held'), 1, 'the next press is a press');

      const key = (type, name, code, more = {}) => send('Input.dispatchKeyEvent', {type, key: name, windowsVirtualKeyCode: code, ...more});
      const focus = async id => send('DOM.focus', {objectId: await byId(id)});
      await focus('line');
      assert.equal((await call(global, 'focused')).secret, false, 'a page whose images are named activeElement and body');
      await key('rawKeyDown', 'a', 65);
      assert.equal(await run(rules, 'line.value'), '', 'a key with no text writes nothing');
      await send('Input.insertText', {text: 'a'});
      await key('keyUp', 'a', 65);
      await key('rawKeyDown', 'Enter', 13);
      await key('char', 'Enter', 13, {text: '\r', unmodifiedText: '\r'});
      await key('keyUp', 'Enter', 13);
      assert.deepEqual([await run(rules, 'line.value'), await run(rules, 'window.sent')], ['a', 1], 'the character is put in, and Enter sends the form once');
      await key('rawKeyDown', 'Backspace', 8);
      await key('keyUp', 'Backspace', 8);
      assert.equal(await run(rules, 'line.value'), '', 'Backspace without text deletes');
      await focus('agree');
      const onBox = await call(global, 'focused');
      assert.equal(onBox.text, false, 'a box takes no text');
      await key('rawKeyDown', ' ', 32, {code: 'Space'});
      await key('char', ' ', 32, {code: 'Space', text: ' ', unmodifiedText: ' '});
      await key('keyUp', ' ', 32, {code: 'Space'});
      assert.equal(await run(rules, 'agree.checked'), true, 'Space ticks a box');
      // Why a character goes to a box or a button as a character event and never as inserted text: inserted text lands where the selection was left.
      await focus('line');
      assert.equal((await call(global, 'focused')).text, true, 'a field takes text');
      await focus('hold');
      await key('rawKeyDown', 'z', 90);
      await key('char', 'z', 90, {text: 'z', unmodifiedText: 'z'});
      await key('keyUp', 'z', 90);
      assert.equal(await run(rules, 'line.value'), '', 'a character event at a button writes nowhere');
      await send('Input.insertText', {text: 'z'});
      assert.equal(await run(rules, 'line.value'), 'z', 'inserted text goes to the last field: so it is not used there');
      await run(rules, 'line.value = ""');
      for (const [id, root] of [['editor', 'document'], ['deep', 'deepHost.shadowRoot']]) {
        const objectId = await element(`Document.prototype.getElementById.call(document, 'deepHost')` + (id === 'deep' ? `.shadowRoot.getElementById('deep')` : ''));
        const target = id === 'deep' ? objectId : await byId(id);
        await send('DOM.focus', {objectId: target});
        assert.equal((await call(target, 'focus_check')).same, true, 'editable text in ' + root + ' holds the selection once it has the keyboard');
      }
      await focus('turns');
      await key('rawKeyDown', 'x', 88);
      assert.equal((await call(global, 'focused')).secret, true, 'the field that turned into a password on the key is seen before the text');
      await key('keyUp', 'x', 88);

      await focus('pseudo');
      await run(rules, 'near.tabIndex = 0');
      await run(rules, 'document.getElementById("pseudo").after(document.getElementById("near"))');
      await waitFor(() => run(rules, 'near.contentDocument.readyState === "complete"'), 'the frame loads again');
      await focus('pseudo');
      await key('rawKeyDown', 'Tab', 9);
      assert.equal((await call(global, 'focused')).frame, true, 'Tab moved the keyboard into a frame, and it is seen before the keyup');
      await run(rules, 'near.blur(); shut.tabIndex = 0; shut.focus()');
      assert.equal((await call(global, 'focused')).hidden, true, 'a host of a closed root cannot be looked into');
      assert.equal((await call(global, 'find_count', ['role', 'button', 'In a form', true].map(value => ({value})))).n, 1, 'find reads past the names');
      await cdp.send('Target.closeTarget', {targetId: rulesId});
    });

    await check('backgroundInput', async () => {
      await cdp.send('Target.createTarget', {url: 'about:blank', background: false});
      await sleep(500);
      await run(session, 'log.length = 0');
      const name = await element('document.getElementById("name")');
      await press(await at('#twice'));
      await send('DOM.focus', {objectId: name});
      await send('Input.insertText', {text: 'behind'});
      assert.ok((await run(session, 'log')).includes('click:twice'), 'a press reaches a page behind');
      assert.equal(await run(session, 'document.getElementById("name").value'), 'behind');
    });
  } else {
    const opened = await crescent('open', origin + '/');
    assert.equal(opened.success, true, JSON.stringify(opened));
    env.CRESCENT_SESSION_KEY = opened.data.sessionKey;
    const {targetInfos} = await cdp.send('Target.getTargets');
    const session = await attach(targetInfos.find(t => t.url.startsWith(origin)).targetId);
    const value = expression => run(session, expression);
    const fresh = async () => {
      const reply = await crescent('open', origin + '/');
      assert.equal(reply.success, true, JSON.stringify(reply));
      await waitFor(() => value('document.readyState === "complete" && !!window.log'), 'The fixture does not load');
    };
    const ok = async (...args) => {
      const reply = await crescent(...args);
      assert.equal(reply.success, true, args.join(' ') + ': ' + JSON.stringify(reply));
      return reply.data;
    };
    const refused = async (code, ...args) => {
      const reply = await crescent(...args);
      assert.equal(reply.code, code, args.join(' ') + ': ' + JSON.stringify(reply));
    };
    console.log('\n>>> In the test window, Crescent asks about ' + origin + '. Choose to let it READ AND CONTROL the site UNTIL YOU QUIT. <<<\n');
    const first = await crescent('click', '#go');
    assert.equal(first.success, true, 'The site was not allowed: ' + JSON.stringify(first));

    await check('pointerVerbs', async () => {
      await fresh();
      await ok('click', '#go');
      assert.ok((await value('log')).includes('click:go'));
      await ok('dblclick', '#twice');
      assert.ok((await value('log')).includes('dblclick:twice'));
      await ok('hover', '#hover');
      assert.ok((await value('log')).includes('mouseover:hover'));
      await ok('focus', '#name');
      assert.equal(await value('document.activeElement.id'), 'name');
      assert.equal((await ok('check', '#agree')).checked, true);
      assert.equal((await ok('check', '#agree')).changed, false);
      assert.equal((await ok('uncheck', '#agree')).checked, false);
      await ok('check', '#r1');
      await ok('scroll', 'down', '500');
      await waitFor(() => value('scrollY > 0'), 'the wheel scrolls');
      await ok('scroll', 'up', '1000');
      await ok('scrollintoview', '#low');
      await waitFor(() => value('low.getBoundingClientRect().top < innerHeight'), 'it is in view');
    });

    await check('keyboardVerbs', async () => {
      await fresh();
      await ok('fill', '#name', 'first');
      await ok('fill', '#name', 'second');
      assert.equal(await value('document.getElementById("name").value'), 'second');
      await ok('type', '#name', ' Zé');
      assert.equal(await value('document.getElementById("name").value'), 'second Zé');
      await ok('press', 'Backspace');
      assert.equal(await value('document.getElementById("name").value'), 'second Z');
      await ok('press', 'Tab');
      assert.equal(await value('document.activeElement.id'), 'full');
      await ok('press', 'Shift+a');
      assert.equal(await value('full.value'), 'A');
      await ok('fill', '#name', '');
      assert.equal(await value('document.getElementById("name").value'), '');
      await ok('type', '#note', 'a\nb');
      assert.equal(await value('note.value'), 'a\nb');
      await ok('fill', '#num', '12.5');
      await ok('select', '#list', 'Germany');
      assert.equal(await value('list.value'), 'de');
    });

    await check('find', async () => {
      await fresh();
      await ok('find', 'role', 'button', 'click', '--name', 'Go', '--exact');
      assert.ok((await value('log')).includes('click:go'));
      await ok('find', 'text', 'In a shadow', 'click');
      assert.equal(await value('window.inner'), 1);
      await ok('find', 'label', 'Full name', 'fill', 'x');
      await ok('find', 'placeholder', 'Your name', 'type', 'y');
      await ok('find', 'testid', 'name', 'focus');
      await refused('not_found', 'find', 'text', 'no such thing', 'click');
      await refused('ambiguous', 'find', 'role', 'button', 'click');
    });

    await check('refusals', async () => {
      await fresh();
      await refused('element_covered', 'click', '#under');
      await refused('element_covered', 'click', '#runs');
      await refused('element_hidden', 'click', '#gone');
      await refused('disabled', 'click', '#off');
      await refused('not_found', 'click', '#nothing');
      await refused('secret_field', 'fill', '#pw', 'x');
      await refused('secret_field', 'type', '#card', '4');
      await refused('read_only', 'fill', '#ro', 'x');
      await refused('not_editable', 'fill', '#go', 'x');
      await refused('not_checkable', 'check', '#go');
      await refused('not_checkable', 'check', '#stuck');
      await refused('option_not_found', 'select', '#list', 'France');
      await refused('malformed_value', 'fill', '#num', 'twelve');
      await refused('unsupported', 'click', '#upload');
      await refused('unsupported', 'click', '#frame');
      await refused('unsupported', 'click', '#list');
      await refused('unsupported', 'press', 'Meta+w');
      await ok('focus', '#pw');
      await refused('secret_field', 'press', 'a');
      const log = await value('log');
      for (const id of ['under', 'runs', 'off', 'upload', 'file']) assert.ok(!log.includes('click:' + id), 'nothing was pressed: ' + id);
      assert.equal(await value('pw.value + card.value'), '');
      const snapshot = await ok('snapshot', '-i');
      const ref = Object.keys(snapshot.refs)[0];
      await fresh();
      await refused('unknown_ref', 'click', '@' + ref);
    });

    await check('refOfASwappedElement', async () => {
      await fresh();
      const snapshot = await ok('snapshot', '-i');
      const line = snapshot.snapshot.split('\n').find(l => l.includes('"Swap"'));
      const ref = '@' + /ref=(e\d+)/.exec(line)[1];
      await ok('click', ref);
      await refused('unknown_ref', 'click', ref);
    });

    await check('whatAnActCauses', async () => {
      await fresh();
      const download = await ok('click', '#get');
      assert.equal(download.download?.name, 'fixture.bin', JSON.stringify(download));
      const away = await ok('click', '#away');
      assert.equal(away.navigated, true, JSON.stringify(away));
      assert.equal(away.site, 'http://localhost', JSON.stringify(away));
      await fresh();
    });

    // What a script's own click opens is a tab of the session.
    await check('pagesAScriptOpens', async () => {
      await fresh();
      const tabs = async () => (await ok('tab')).tabs;
      const count = async (n, why) => waitFor(async () => (await tabs()).length === n, why);
      const opens = async (selector, path) => {
        const before = (await tabs()).length;
        assert.equal((await ok('click', selector)).newTab, true, selector);
        await count(before + 1, selector + ' opens a tab of the session');
        const newest = (await tabs()).at(-1);
        assert.deepEqual([newest.opened, newest.active], [true, false], 'the session opened it, and it is not the active one: ' + JSON.stringify(newest));
        const target = await waitFor(async () => (await cdp.send('Target.getTargets')).targetInfos.find(t => t.url.endsWith(path)), 'its page');
        const page = await attach(target.targetId);
        await waitFor(() => run(page, 'document.readyState === "complete"'), 'it loads');
        assert.equal(await run(page, 'document.visibilityState'), 'hidden', 'behind');
        return newest;
      };
      const first = await opens('#popup', '/plain');
      assert.ok(first.url.endsWith('/plain'), 'a site that was allowed: ' + JSON.stringify(first));
      await ok('tab', first.tab);
      assert.ok((await ok('snapshot')).snapshot.includes('plain'), 'it is read as any other');
      await ok('tab', 't1');
      await opens('#link', '/plain?link');
      await opens('#later', '/plain?later');
      const foreign = await opens('#foreign', '/plain?foreign');
      assert.ok(!('url' in foreign) && !('title' in foreign), 'nothing of a site that was not allowed: ' + JSON.stringify(foreign));

      const before = (await tabs()).length;
      assert.equal((await ok('click', '#sized')).newTab, true);
      await waitFor(async () => (await cdp.send('Target.getTargets')).targetInfos.some(t => t.url.endsWith('/plain?sized')), 'a window with a size of its own');
      assert.equal((await tabs()).length, before, 'is not the session\'s');
      for (const target of (await cdp.send('Target.getTargets')).targetInfos.filter(t => t.url.endsWith('/plain?sized'))) await cdp.send('Target.closeTarget', {targetId: target.targetId});

      for (let n = before; n < 20; ++n) await opens('#link', '/plain?link');
      assert.equal((await ok('click', '#link')).newTab, true);
      await sleep(1000);
      assert.equal((await tabs()).length, 20, 'past the bound a page opens as it does for the person');
      for (const tab of (await tabs()).slice(1)) await ok('tab', 'close', tab.tab);
      assert.equal((await tabs()).length, 1, 'the session closes them with no question');
    });

    await check('channelOffWhileTyping', async () => {
      await fresh();
      const typing = crescent('type', '#note', 'z'.repeat(4000));
      await waitFor(() => value('note.value.length > 20'), 'typing began');
      await settings(false);
      const reply = await typing;
      assert.equal(reply.success, false, JSON.stringify(reply));
      const length = await value('note.value.length');
      await sleep(1000);
      assert.equal(await value('note.value.length'), length, 'nothing more is typed');
      assert.ok(length < 4000);
      await settings(true);
      await waitFor(async () => (await crescent('status')).success, 'the channel is back');
    });

    await check('dialog', async () => {
      delete env.CRESCENT_SESSION_KEY;
      const reopened = await crescent('open', origin + '/');
      env.CRESCENT_SESSION_KEY = reopened.data.sessionKey;
      const talk = await ok('click', '#talk');
      assert.equal(talk.dialog, true, JSON.stringify(talk));
      await refused('busy', 'click', '#go');
    });
  }
} finally {
  await writeFile(report, JSON.stringify({assisted, blink, results}, null, 2) + '\n').catch(() => {});
  try { await cdp?.close(); } catch {}
  await child.stop();
  server.close();
  await rm(scratch, {recursive: true, force: true});
}
const failed = Object.values(results).filter(r => r !== 'passed').length;
console.log(failed ? failed + ' check(s) failed' : 'all checks passed');
process.exit(failed ? 1 : 0);
