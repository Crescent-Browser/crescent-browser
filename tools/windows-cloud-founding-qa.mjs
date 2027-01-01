// Copyright 2026 Crescent Authors. MIT License.
// Windows only. A PC buys a Crescent Cloud plan and makes its account's library from Welcome, end to end, with everything on this computer: the accounts Worker (crescent-cloud/apps/accounts, only read)
// and the sync Worker under local workerd behind two servers on 127.0.0.1 (windows-cloud-qa-services.mjs), with an account made up for each case. Stripe is played by this file: its API by what answers the
// accounts Worker's requests, in the same process, and its payment page by a server on 127.0.0.1 that the browser is told checkout.stripe.com is (its certificate is made for the run and accepted by
// --ignore-certificate-errors-spki-list). No host name resolves and nothing listens anywhere but 127.0.0.1. A build that is not official only (--crescent-sync-origin-qa).
// One stand-in besides: a PC signs in with an email and a password here, which makes no computer session (a real one signs in through the system's browser), so after the check of that refusal the run's
// database records every session as a computer's.
// What it checks:
//   refusal   a sign-in that cannot set up Crescent Cloud is told so, and no payment page opens;
//   payment   the payment page opens in a small window of its own, carries nothing of the account, and is brought forward rather than opened twice; closed, cancelled and paid are each said, a wrong
//             address opens nothing, and the library is made once the accounts service reports the plan;
//   found     a PC with a plan makes the library from Welcome, its content arrives, a second PC of the account joins and both sides sync;
//   allow     a second PC of the account joins only once the person at the first says so: the window that asks shows the same number as the PC that waits; not answered, the PC goes on waiting and has nothing
//             of the library; turned away, it says so and does not ask again by itself; after "Check again" there is a new question, and Allow lets it in. (The accounts service has to know the answer
//             "denied"; the window's own buttons are pressed, through UI Automation.)
//   kill      the browser ended by force at each request of the founding (held before the service sees it, and held with the service's answer not yet sent), with the payment page open, and right after the
//             click: the next start finishes the library, there is one, and nothing of the PC's is gone;
//   others    another computer makes the library first: while this one's claim or look is under way, while this one is dead, and with a file of this one's unused founding held open: this PC joins it;
//   hub       an account with a Personal Hub is not sent to pay.
//
// Usage: node tools/windows-cloud-founding-qa.mjs <chrome.exe> <scratch folder> <crescent_hosted_replica.exe> <crescent-cloud apps/accounts folder> <deps> [checks, comma-separated]
// <deps> as for windows-cloud-sync-qa.mjs. openssl is needed (Git for Windows has one; CRESCENT_QA_OPENSSL names another). CRESCENT_QA_HEADLESS=1: no window is shown, for a run beside a person at
// the computer. The run's folder is left in the scratch folder.
import assert from 'node:assert/strict';
import {execFile, execFileSync, spawn} from 'node:child_process';
import {createHash, randomUUID, X509Certificate} from 'node:crypto';
import {createWriteStream} from 'node:fs';
import {access, mkdir, mkdtemp, readdir, readFile, rename, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:https';
import {join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {promisify} from 'node:util';
import {UiaServer} from './chromium-archive-elsewhere-window.mjs';
import {cloudServices, devtools, nativeDriver, SYNC, testAccount} from './windows-cloud-qa-services.mjs';

const [browserArg, scratchArg, replicaArg, accountsArg, depsArg, onlyArg] = process.argv.slice(2);
if (process.platform !== 'win32' || !depsArg) {
  console.error('Usage (Windows): node tools/windows-cloud-founding-qa.mjs <chrome.exe> <scratch folder> <crescent_hosted_replica.exe> <accounts app folder> <deps folder> [checks]');
  process.exit(2);
}
const binary = resolve(browserArg), driverBinary = resolve(replicaArg), accounts = resolve(accountsArg), deps = resolve(depsArg);
for (const path of [binary, driverBinary, join(accounts, 'src', 'index.ts'), join(accounts, 'public', 'checkout-complete.html'), join(deps, 'node_modules')]) await access(path);
const wanted = onlyArg?.split(',');
await mkdir(resolve(scratchArg), {recursive: true});
const dir = await mkdtemp(join(resolve(scratchArg), 'cloud-founding-qa-'));
const at = (...parts) => join(dir, ...parts);
const run = promisify(execFile);
const {startWorkers, front} = await cloudServices({accounts, deps, output: at('services-output.txt')});

let workers, accountsFront, syncFront, driver, payments;
const note = text => console.log('     ' + text);
let progress = () => {};  // what a case has got to (CRESCENT_QA_STEPS=1 prints each)
const lines = async file => (await readFile(file, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(line => { try { return JSON.parse(line); } catch { return {}; } });
const there = path => access(path).then(() => true, () => false);

// ---- Stripe, played here ----

// The API, as far as selling a subscription goes. It is asked by the accounts Worker's own outgoing request, which never leaves this process.
const STRIPE_API = 'http://127.0.0.1:1', PAYMENT_HOST = 'checkout.stripe.com';
const stripe = {sessions: [], customers: 0, unknown: [], wrongAddress: false};
async function stripeApi(request) {
  const url = new URL(request.url);
  if (url.origin !== STRIPE_API) return new Response('No outside requests in a test', {status: 599});
  const answer = value => Response.json(value);
  const list = data => answer({object: 'list', data, has_more: false});
  const path = url.pathname;
  if (request.method === 'POST' && path === '/v1/customers') return answer({id: 'cus_qa' + ++stripe.customers});
  if (request.method === 'GET' && path === '/v1/subscriptions') return list([]);
  if (request.method === 'GET' && path === '/v1/checkout/sessions') return list(stripe.sessions.filter(one => one.open && one.customer === url.searchParams.get('customer')));
  if (request.method === 'POST' && path === '/v1/checkout/sessions') {
    const form = new URLSearchParams(await request.text());
    const id = 'cs_qa_' + (stripe.sessions.length + 1);
    // (the service gives an open page out again for the same order: one with a wrong address is not kept open)
    const session = {id, open: !stripe.wrongAddress, customer: form.get('customer'), account: form.get('client_reference_id'), success: form.get('success_url'), cancel: form.get('cancel_url'),
      url: stripe.wrongAddress ? `https://${PAYMENT_HOST}.example.invalid/c/pay/${id}` : `https://${PAYMENT_HOST}/c/pay/${id}`,
      metadata: {crescentCheckout: form.get('metadata[crescentCheckout]')}};
    stripe.sessions.push(session);
    return answer(session);
  }
  const expire = path.match(/^\/v1\/checkout\/sessions\/(cs_qa_\d+)\/expire$/);
  if (request.method === 'POST' && expire) {
    const session = stripe.sessions.find(one => one.id === expire[1]);
    if (session) session.open = false;
    return answer({id: expire[1]});
  }
  stripe.unknown.push(`${request.method} ${path}`);
  return answer({object: 'list', data: [], has_more: false});
}
// The accounts service's own pages that Stripe sends the person back to.
async function assets(request) {
  const page = new URL(request.url).pathname.match(/^\/(checkout-complete|checkout-cancelled)(?:\.html)?$/);
  return page ? new Response(await readFile(join(accounts, 'public', page[1] + '.html')), {headers: {'Content-Type': 'text/html; charset=utf-8'}}) : new Response('', {status: 404});
}
// The payment page.
async function paymentPage() {
  const openssl = process.env.CRESCENT_QA_OPENSSL || 'openssl';
  const keyPath = at('payment-key.pem'), certPath = at('payment-cert.pem');
  execFileSync(openssl, ['req', '-x509', '-nodes', '-newkey', 'rsa:2048', '-keyout', keyPath, '-out', certPath, '-days', '1', '-subj', '/CN=' + PAYMENT_HOST], {stdio: 'ignore'});
  const [key, cert] = [await readFile(keyPath), await readFile(certPath)];
  const asked = [];
  const server = createServer({key, cert}, (request, response) => {
    asked.push({host: request.headers.host, path: request.url, headers: request.headers});
    response.writeHead(200, {'Content-Type': 'text/html; charset=utf-8'}).end('<!doctype html><title>Stand-in payment page</title><h1>Stand-in payment page</h1>');
  });
  await new Promise((done, fail) => { server.once('error', fail); server.listen(0, '127.0.0.1', done); });
  return {asked, server, at: '127.0.0.1:' + server.address().port, pin: createHash('sha256').update(new X509Certificate(cert).publicKey.export({type: 'spki', format: 'der'})).digest('base64')};
}

// ---- the accounts ----

async function newAccount({plan = false} = {}) {
  const account = testAccount(() => accountsFront.origin);
  await account.make(workers.database);
  if (plan) await grant(account);
  return account;
}
// The plan, as a payment leaves it (the webhook's part, which is the accounts service's own business). The larger one: a run's library is read by more than two computers.
async function grant(account) {
  await workers.database.prepare(`INSERT INTO hostedGrant(userId,revision,plan,interval,state,paidThrough,source) VALUES(?1,1,'cloud-plus','month','active',?2,'operator')
    ON CONFLICT(userId) DO UPDATE SET plan='cloud-plus', state='active', paidThrough=?2, revision=revision+1`).bind(account.account.id, Date.now() + 30 * 86400_000).run();
}
const vaultsOf = async account => (await workers.database.prepare('SELECT vault FROM hostedHub WHERE userId=?').bind(account.account.id).all()).results.map(row => row.vault);
const computersSession = () => workers.database.prepare('CREATE TRIGGER IF NOT EXISTS qaComputerSession AFTER INSERT ON session BEGIN INSERT OR IGNORE INTO desktopSession(sessionId, userId, createdAt) VALUES (NEW.id, NEW.userId, ' + Date.now() + '); END').run();

// ---- the browsers ----

const inside = (name, file) => at(name + '-data', 'Crescent Sync QA', file);
const sides = [];
let computers = 0;
function computer(label, spaces) {
  const name = `pc-${++computers}-${label}`;
  const pc = {name, spaces, data: at(name + '-data'), welcome: true, client: {trace: inside(name, 'client-trace.jsonl'), edits: inside(name, 'client-edits.json')}};
  sides.push(pc);
  return pc;
}
const switches = pc => [
  ...(process.env.CRESCENT_QA_HEADLESS ? ['--headless=new'] : []), '--user-data-dir=' + pc.data, '--crescent-config-dir=' + at(pc.name + '-config'), '--use-mock-keychain', '--no-default-browser-check',
  '--disable-background-networking', '--disable-component-update', '--media-router=0', '--disable-features=MediaRouter,DialMediaRouteProvider',  // (looking for cast devices opens a listener, which the firewall asks about)
  '--no-proxy-server', '--crescent-safe-browsing-proxy=off', `--host-resolver-rules=MAP ${PAYMENT_HOST} ${payments.at}, MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost`,
  '--ignore-certificate-errors-spki-list=' + payments.pin, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--enable-logging=stderr',
  '--crescent-import-source-root=' + at('no-other-browsers'), '--crescent-accounts-origin=' + accountsFront.origin, '--crescent-sync-origin-qa=' + syncFront.origin,
  '--crescent-mac-sync-qa', '--crescent-mac-sync-qa-edits', ...(pc.person ? [] : ['--crescent-join-prompt-qa=allow']),
];
const running = child => child && child.exitCode === null && child.signalCode === null;

async function launch(pc) {
  await rm(join(pc.data, 'DevToolsActivePort'), {force: true});
  const log = createWriteStream(at(pc.name + '-output.txt'), {flags: 'a'});
  const child = spawn(binary, [...switches(pc), ...(pc.welcome ? ['--force-first-run'] : ['--no-first-run', '--profile-directory=Default']), 'about:blank'], {stdio: ['ignore', 'pipe', 'pipe']});
  child.stdout.pipe(log, {end: false});
  child.stderr.pipe(log, {end: false});
  pc.child = child;
  pc.exited = new Promise(done => { child.once('exit', done); child.once('error', done); });
  const [port, path] = (await until(() => readFile(join(pc.data, 'DevToolsActivePort'), 'utf8').then(text => text.includes('\n') && text, () => ''), `no DevTools of ${pc.name}`)).trim().split('\n');
  pc.devtools = await devtools(`ws://127.0.0.1:${Number(port)}${path.trim()}`);
}

// Ends all of the browser's processes at once: nothing is saved on the way out.
async function kill(pc) {
  const child = pc.child;
  if (!child) return;
  pc.child = undefined;
  pc.welcomePage = undefined;
  pc.devtools?.close();
  if (running(child)) {
    await run('taskkill', ['/PID', String(child.pid), '/T', '/F']).catch(() => {});
    await Promise.race([pc.exited, pause(10000)]);
  }
  await pause(3000);  // (its other processes let go of the folder)
}
// Closes the browser as quitting does (it saves), then ends whatever is left of its processes.
async function stop(pc) {
  if (running(pc.child) && pc.devtools) {
    await Promise.race([pc.devtools.send('Browser.close').catch(() => {}), pause(20000)]);  // (a connection that is gone never answers)
    await Promise.race([pc.exited, pause(20000)]);
  }
  await kill(pc);
}

// (a look that never answers fails too, shortly after the time is up)
async function until(look, why, ms = 120000) {
  const limit = new AbortController(), deadline = Date.now() + ms;
  const stuck = pause(ms + 60000, undefined, {signal: limit.signal}).then(() => { throw Error(`a look never answered${typeof why === 'string' ? ': ' + why : ''}`); });
  stuck.catch(() => {});
  try {
    return await Promise.race([looking(look, why, deadline), stuck]);
  } finally {
    limit.abort();
  }
}
async function looking(look, why, deadline) {
  for (;;) {
    for (const pc of sides) if (pc.child && !running(pc.child)) throw Error(`${pc.name} is gone (see ${at(pc.name + '-output.txt')})`);
    const found = await look();
    if (found) return found;
    if (Date.now() > deadline) throw Error(typeof why === 'function' ? await why() : why);
    await pause(500);
  }
}

const WATCH = `(() => { if (window.qaAnswers || !window.cr?.webUIResponse) return; window.qaAnswers = []; const inner = window.cr.webUIResponse;
  window.cr.webUIResponse = (id, ok, value) => { if (value && value.state !== undefined) window.qaAnswers.push(JSON.stringify([window.crescentWelcome?.step, value.state, value.hosted, value.hostedFounder, value.hostedAvailable, value.hostedProblem])); inner(id, ok, value); }; })()`;
async function page(pc, expression) {
  if (!pc.welcomePage) {
    const target = await until(async () => (await pc.devtools.send('Target.getTargets')).targetInfos.find(t => t.url === 'chrome://crescent-welcome/'), `${pc.name} shows no Welcome window`);
    pc.welcomeTarget = target.targetId;
    pc.welcomePage = (await pc.devtools.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
  }
  // What the browser answers the page about the account's setup is kept, for a failure's report (once per page).
  await pc.devtools.send('Runtime.evaluate', {expression: WATCH}, pc.welcomePage);
  const answer = await pc.devtools.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true, awaitPromise: true}, pc.welcomePage);
  assert.ok(!answer.exceptionDetails, `Welcome of ${pc.name} could not be driven: ${expression}: ${answer.exceptionDetails?.exception?.description}`);
  return answer.result.value;
}
const welcomeSays = pc => page(pc, `(() => {
  const text = id => document.getElementById(id)?.textContent || '';
  const step = window.crescentWelcome?.step;
  return JSON.stringify({step, ...(step === 15 ? {title: text('title-15'), lede: text('cloud-lede')} : step === 11 ? {title: text('title-11'), message: text('client-message')} : {setup: text('setup-message')})});
})()`).catch(() => 'nothing');
const welcomeUntil = (pc, expression, why, ms) => until(() => page(pc, expression), async () => `${why}; Welcome of ${pc.name}: ${await welcomeSays(pc)}`, ms);

// The first start of a data folder is on nothing: the browser marks it as a test run's (chromium/crescent/sync_qa_folder.h), and honours no QA switch in any other.
async function seed(pc) {
  await mkdir(pc.data, {recursive: true});
  pc.welcome = false;
  await launch(pc);
  await until(() => there(inside(pc.name, 'mark')), `${pc.name} did not mark its data folder`, 60000);
  await stop(pc);
  pc.welcome = true;
  for (const file of Object.values(pc.client)) await rm(file, {force: true});
  await mkdir(join(pc.data, 'Default'), {recursive: true});
  await writeFile(join(pc.data, 'Default', 'Preferences'), JSON.stringify({crescent: {workspace_registry: {version: 1, spaces: pc.spaces.map(name => ({id: randomUUID(), name}))}}}));
}
async function newPc(label, spaces) {
  const pc = computer(label, spaces);
  await seed(pc);
  return pc;
}

const signInReady = `window.crescentWelcome?.step === 1 && !document.getElementById('setup-signin').closest('[hidden]') && !document.getElementById('setup-email-fields').disabled`;
// The check and the sending in one step: a look at the account that starts between the two would drop the form.
const signInNow = account => `(() => {
  if (!(${signInReady})) return false;
  document.getElementById('setup-email-address').value = ${JSON.stringify(account.account.email)};
  document.getElementById('setup-password').value = ${JSON.stringify(account.account.password)};
  document.getElementById('setup-email').requestSubmit();
  return true;
})()`;
const signIn = (pc, account) => welcomeUntil(pc, signInNow(account), 'no sign-in form');

// Page 2 with a Crescent Cloud card that can be pressed.
const cardReady = id => `window.crescentWelcome?.step === 9 && !!document.getElementById('plan-go-${id}') && !document.getElementById('plan-go-${id}').disabled && !document.getElementById('use-devices').hidden`;
const press = id => `(() => { if (document.getElementById('devices-panel').hidden) document.getElementById('use-devices').click(); document.getElementById('plan-go-${id}').click(); return true; })()`;
async function choose(pc, plan = 'cloud') {
  await welcomeUntil(pc, `${cardReady(plan)} && (${press(plan)})`, 'page 2 never offered the plan', 120000);
}
const onPc = async pc => {
  const said = await page(pc, "document.querySelector('.step:not([hidden])')?.innerText || ''");
  assert.ok(!/\bMacs?\b/.test(said), `Welcome of ${pc.name} speaks of a Mac: ${said}`);
};
// The library is made: Welcome has gone on past every step of the account and the library.
const gone = "![undefined, 1, 9, 10, 11, 13, 14, 15].includes(window.crescentWelcome?.step)";

// Welcome is over: from here the PC starts with its library in front.
async function finishWelcome(pc) {
  await stop(pc);
  const file = join(pc.data, 'Default', 'Preferences');
  const preferences = JSON.parse(await readFile(file, 'utf8'));
  preferences.crescent = {...preferences.crescent, onboarding: {...preferences.crescent?.onboarding, completed: true}};
  await writeFile(file, JSON.stringify(preferences));
  pc.welcome = false;
  await launch(pc);
}

// Whatever Welcome shows after a start, the obvious next thing is done, as a person would, until the library is there. Returns what had to be done. Waiting as a computer that joins is its own end:
// `joins` says whether that is what should happen.
async function carryOn(pc, account, {joins = false, ms = 300000} = {}) {
  const done = [];
  let acted = 0, waiting = 0;
  const end = await until(async () => {
    const step = await page(pc, 'window.crescentWelcome?.step').catch(() => undefined);
    if (await page(pc, gone).catch(() => false)) return 'library';
    if (step === 11) {
      waiting ||= Date.now();
      if (joins) return 'joining';
      // A computer that made the library never waits to be let into it.
      assert.ok(Date.now() - waiting < 60000, `${pc.name} waits to be let into a library: ${await welcomeSays(pc)}`);
    } else waiting = 0;
    if (Date.now() - acted < 6000) return false;
    const act = async (what, expression) => {
      if (!await page(pc, expression).catch(() => false)) return false;
      done.push(what);
      progress(what);
      acted = Date.now();
      return true;
    };
    if (step === 1) await act('signed in', signInNow(account));
    else if (step === 9) await act('chose Crescent Cloud', `${cardReady('cloud')} && (${press('cloud')})`);
    else if (step === 15) await act('pressed the button of the checkout step', `(() => { const b = document.getElementById('cloud-primary'); if (b.hidden || b.disabled) return false; b.click(); return true; })()`);
    return false;
  }, async () => `the library was never made; done: ${done.join(', ') || 'nothing'}; Welcome of ${pc.name}: ${await welcomeSays(pc)}`, ms);
  return {end, done};
}

// ---- what a library holds ----

let readers = 0;
// Crescent Cloud's copy, read by a computer of the native driver that the account's computers let in (the PC does it by itself; `approver` is a driver computer that does). Returns a way to read it again.
async function reader(account, approver) {
  const name = `reader-${++readers}`;
  const identity = await driver.hosted(name, 'prepare');
  const asked = await account.api('POST', '/api/hosted-hub/enroll', {device: identity.device, publicKey: identity.publicKey, nonce: identity.nonce});
  assert.equal(asked.status, 200, 'the reading computer asks to join: ' + asked.text);
  const answer = await until(async () => {
    if (approver) await approve(account, approver);
    const got = await account.api('GET', '/api/hosted-hub/enroll/' + asked.json.id);
    assert.notEqual(got.json.state, 'refused', got.text);
    return got.json.state === 'ready' && got.json;
  }, 'the reading computer was never let in', 300000);
  await driver.hosted(name, 'bind', (await account.api('GET', '/api/hosted-hub')).json);
  // An answer the service gives unsigned (too many at once, not ready) is asked for again, as the browser does at its next look (the driver's output says which it was).
  const accepted = await until(async () => {
    const got = await driver.send({client: name, do: 'hosted', action: 'accept', args: answer});
    if (got.error !== 'UNAVAILABLE') return got;
    note('the reading computer asks again: ' + got.message);
    return false;
  }, 'the reading computer never got an answer', 60000);
  assert.equal(accepted.ok && accepted.complete, true, JSON.stringify(accepted));
  return async () => {
    await driver.sync(name, 'pull');
    return (await driver.call(name, 'tree')).state.nodes;
  };
}
const named = (nodes, type) => nodes.filter(node => node.type === type).map(node => node.name ?? node.meta?.name);
const nodesOf = async pc => (await lines(pc.client.trace)).filter(e => e.event === 'state').at(-1)?.nodes;
const sees = (pc, test, why, ms = 240000) => until(async () => { const nodes = await nodesOf(pc); return nodes && test(new Map(nodes.map(n => [n.id, n])), nodes) && nodes; }, why, ms);
async function ask(pc, edits) {
  await until(async () => !await there(pc.client.edits), `${pc.name} did not take the last changes`);
  await writeFile(pc.client.edits + '.tmp', JSON.stringify(edits));
  await rename(pc.client.edits + '.tmp', pc.client.edits);
}
// The PC's own Spaces are in Crescent Cloud, once each, and still on the PC.
async function arrived(pc, read) {
  let last = [];
  const nodes = await until(async () => { const got = await read(); last = named(got, 'space'); return pc.spaces.every(name => last.includes(name)) && got; },
    () => `${pc.name}'s Spaces ${pc.spaces.join(', ')} did not all reach Crescent Cloud; it has ${last.join(', ')}`, 300000);
  for (const name of pc.spaces) assert.equal(named(nodes, 'space').filter(one => one === name).length, 1, `${name} is in Crescent Cloud twice`);
  await sees(pc, (_, mine) => pc.spaces.every(name => named(mine, 'space').includes(name)), `${pc.name} lost a Space of its own`);
  return nodes;
}
// The folders of the browser's data folder that hold a library of Crescent Cloud, or one set aside.
const folders = async pc => (await readdir(pc.data, {withFileTypes: true})).filter(one => one.isDirectory() && /^Crescent (Sync Client |Retired )/.test(one.name)).map(one => one.name);

// ---- another computer that makes the library first ----

let founders = 0;
async function elsewhere(account) {
  const name = `elsewhere-${++founders}`, profile = randomUUID();
  const identity = await driver.hosted(name, 'prepare', {founder: true});
  const {ok: _, ...claim} = await driver.hosted(name, 'proof', {account: account.account.id, installation: account.account.installation});
  const claimed = await account.api('POST', '/api/hosted-hub', claim);
  assert.equal(claimed.status, 200, 'the other computer\'s claim: ' + claimed.text);
  assert.equal(claimed.json.vault, identity.vault);
  progress('the other computer claimed');
  await driver.hosted(name, 'bind', claimed.json);
  const linked = {local: 'Default', profile, name: 'Default'};
  for (const action of ['setup', 'recoveryKit', 'setup', 'confirmKit']) await driver.hosted(name, action, action === 'recoveryKit' ? {} : linked);
  const space = `${profile}_${randomUUID()}`;
  await driver.sync(name, 'pull');
  await driver.call(name, 'command', {command: {id: 'qa-' + randomUUID(), actor: {type: 'user'}, ops: [{op: 'node.create', id: space, type: 'space', parent: profile, pos: 'm', meta: {name: 'Made elsewhere'}}]}});
  await driver.sync(name);
  progress('the other computer made the library');
  return {name, profile, vault: identity.vault};
}
// The other computer lets whoever asks in (as a computer of the library does in the background).
async function approve(account, founder) {
  const request = (await account.api('GET', '/api/hosted-hub/enroll')).json.requests?.[0];
  if (!request) return false;
  await driver.sync(founder.name, 'pull');
  const {ok: _, ...answer} = await driver.hosted(founder.name, 'approve', {device: request.device, publicKey: request.publicKey});
  const put = await account.api('PUT', '/api/hosted-hub/enroll/' + request.id, answer);
  assert.equal(put.status, 200, 'letting the computer in: ' + put.text);
  return true;
}
// A PC that finds the library made joins it: it is let in, is asked what to do with its own Spaces, and after "merge" both libraries are one. Nothing of either is gone.
async function joinsTheOthers(pc, account, other) {
  const choiceShown = "!document.getElementById('mac-sync-choice').hidden && !document.getElementById('client-continue').hidden";
  progress('joining');
  await welcomeUntil(pc, 'window.crescentWelcome?.step === 11', `${pc.name} did not go to join`, 180000);
  progress('on the page that joins');
  await onPc(pc);
  await pc.devtools.send('Target.createTarget', {url: 'about:blank', newWindow: true});  // (a window of the Profile, so that its library can be read)
  await until(async () => { await approve(account, other); return page(pc, choiceShown); }, async () => `${pc.name} was never asked about its own Spaces: ${await welcomeSays(pc)}`, 240000);
  progress('it is asked about its Spaces');
  const read = await reader(account, other);
  let held = named(await read(), 'space');
  assert.deepEqual(held, ['Made elsewhere'], 'something of this PC was sent before it answered');
  await page(pc, "document.querySelector('input[name=\"mac-sync-choice\"][value=\"merge\"]').checked = true; document.getElementById('client-continue').click(); true");
  const nodes = await arrived(pc, read);
  assert.ok(named(nodes, 'space').includes('Made elsewhere'), 'the other computer\'s Space is gone');
  await sees(pc, (_, mine) => named(mine, 'space').includes('Made elsewhere'), 'the other computer\'s Space did not reach this PC');
  assert.deepEqual(await vaultsOf(account), [other.vault], 'the account has another library than the one made first');
}

// ---- the cases ----

// Nothing a case waits for may hang the run: a call to a Worker or to the driver has no deadline of its own.
const CASE_MS = 15 * 60_000;
let failed = false;
async function check(group, name, body) {
  if (wanted && !wanted.includes(group)) return;
  const started = Date.now(), from = [accountsFront?.log.length ?? 0, syncFront?.log.length ?? 0];
  const limit = new AbortController();
  let last = 'started';
  progress = what => { last = what; if (process.env.CRESCENT_QA_STEPS) note(`${Math.round((Date.now() - started) / 1000)} s: ${what}`); };
  try {
    await Promise.race([body(), pause(CASE_MS, undefined, {signal: limit.signal}).then(() => { throw Error(`the case did not end; last done: ${last}`); })]);
    console.log(`PASS ${group}: ${name} (${Math.round((Date.now() - started) / 1000)} s)`);
  } catch (error) {
    failed = true;
    process.exitCode = 1;
    console.log(`FAIL ${group}: ${name}: ${error.message}`);
    for (const pc of sides.filter(one => one.child)) {
      note(`Welcome of ${pc.name}: ${await welcomeSays(pc).catch(() => 'nothing')}`);
      note('the browser\'s last answers [step, state, hosted, founder, may choose, problem]: ' + await page(pc, "(window.qaAnswers || []).filter((a, i, all) => a !== all[i - 1]).slice(-12).join(' ')").catch(() => 'nothing'));
      note(`its last events: ` + (await lines(pc.client.trace)).filter(e => e.event !== 'state').slice(-8).map(e => JSON.stringify(e)).join('\n       '));
    }
    note('requests to accounts: ' + accountsFront.log.slice(from[0]).slice(-25).join(', '));
    note('requests to sync: ' + syncFront.log.slice(from[1]).slice(-15).join(', '));
  } finally {
    limit.abort();
    await Promise.all(sides.map(stop));
  }
}

async function services() {
  workers = await startWorkers({
    bindings: {HOSTED_PREVIEW: false, STRIPE_SECRET_KEY: 'sk_test_made_up_for_this_run', STRIPE_PRICE_CLOUD_MONTH: 'price_qa_cloud_month', STRIPE_PRICE_CLOUD_YEAR: 'price_qa_cloud_year',
      STRIPE_PRICE_CLOUD_PLUS_MONTH: 'price_qa_plus_month', STRIPE_PRICE_CLOUD_PLUS_YEAR: 'price_qa_plus_year', LOCAL_INSTANCE_ID: 'qa-founding-instance-1', STRIPE_API_BASE: STRIPE_API},
    outbound: stripeApi, assets,
  });
  accountsFront = front((url, init) => workers.accountsWorker.fetch(accountsFront.origin + url, init));
  syncFront = front((url, init) => workers.mf.dispatchFetch(SYNC + url, init), (url, init) => workers.mf.dispatchFetch(SYNC + url, init));
  await accountsFront.open();
  await syncFront.open();
  payments = await paymentPage();
  driver = nativeDriver(driverBinary, at('driver-output.txt'), workers.mf);
  await mkdir(at('no-other-browsers'), {recursive: true});
}

const asked = () => accountsFront.log.filter(line => line.startsWith('POST /api/computers/checkout')).length;
const paymentWindows = async pc => (await pc.devtools.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page' && t.url.startsWith('https://'));
const paymentShows = (pc, session) => until(async () => (await paymentWindows(pc)).find(t => t.url.endsWith('/' + session)), `the payment page ${session} never showed`);
const titled = (pc, title) => welcomeUntil(pc, `document.getElementById('title-15').textContent === ${JSON.stringify(title)}`, `Welcome never said "${title}"`, 60000);
const reopen = pc => page(pc, "document.getElementById('cloud-reopen').click(); true");
async function inPage(pc, target, expression) {
  const {sessionId} = await pc.devtools.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
  return (await pc.devtools.send('Runtime.evaluate', {expression, returnByValue: true}, sessionId)).result.value;
}
const goTo = (pc, target, address) => inPage(pc, target, `location.href = ${JSON.stringify(address)}`).catch(() => {});
const lede = pc => page(pc, "document.getElementById('cloud-lede').textContent");

// An email and a password make no computer session, and no plan is sold to a sign-in that could not set up the library.
async function refusal() {
  await check('refusal', 'a sign-in that cannot set up Crescent Cloud is told so, and nothing opens', async () => {
    const account = await newAccount(), pc = await newPc('refused', ['Desk']);
    await launch(pc);
    await signIn(pc, account);
    await choose(pc);
    await titled(pc, 'Sign in another way for Crescent Cloud.');
    await onPc(pc);
    assert.equal((await paymentWindows(pc)).length, 0, 'a payment window opened');
    assert.equal(stripe.sessions.length, 0);
    assert.deepEqual(await vaultsOf(account), []);
  });
}

async function payment() {
  await check('payment', 'the payment page in its own window: closed, cancelled, paid, and then the library', async () => {
    const account = await newAccount(), pc = await newPc('buyer', ['Desk']);
    await launch(pc);
    await signIn(pc, account);
    await welcomeUntil(pc, cardReady('cloud'), 'page 2 never offered the plan');
    await onPc(pc);

    stripe.wrongAddress = true;
    await choose(pc);
    await titled(pc, 'Checkout couldn’t open.');
    assert.equal((await paymentWindows(pc)).length, 0, 'a page that is not Stripe’s was opened');
    assert.equal(payments.asked.length, 0);
    stripe.wrongAddress = false;

    const before = stripe.sessions.length;
    await page(pc, "document.getElementById('cloud-primary').click(); true");
    await titled(pc, 'Finish paying in the checkout window.');
    assert.equal(stripe.sessions.length, before + 1);
    let session = stripe.sessions.at(-1);
    assert.equal(session.success, accountsFront.origin + '/checkout-complete');
    assert.equal(session.cancel, accountsFront.origin + '/checkout-cancelled');
    let shown = await paymentShows(pc, session.id);
    // Welcome is in the first run's own window, which DevTools counts as no browser window; the payment page is in one, with nothing else in it, smaller than the screen.
    const windowOf = targetId => pc.devtools.send('Browser.getWindowForTarget', {targetId}).then(window_ => window_, () => undefined);
    const small = await windowOf(shown.targetId);
    assert.ok(small, 'the payment page is not in a browser window');
    for (const target of (await pc.devtools.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page' && t.targetId !== shown.targetId))
      assert.notEqual((await windowOf(target.targetId))?.windowId, small.windowId, 'the payment page shares its window with ' + target.url);
    const screen = await inPage(pc, shown, '[screen.availWidth, screen.availHeight]');
    note(`the payment page's window is ${small.bounds.width}x${small.bounds.height} on a screen of ${screen.join('x')}`);
    assert.ok(small.bounds.width < screen[0], 'the payment page fills the screen');
    await until(async () => payments.asked.length, 'the payment page was never asked for');
    for (const request of payments.asked) {
      assert.equal(request.host, PAYMENT_HOST);
      assert.equal(request.headers.authorization, undefined, 'the session token went to the payment page');
      assert.equal(request.headers['crescent-installation'], undefined);
    }
    const sold = asked();
    await reopen(pc);
    await titled(pc, 'Finish paying in the checkout window.');
    await pause(3000);
    assert.equal(asked(), sold, 'a second checkout was asked for while the page is open');
    assert.equal((await paymentWindows(pc)).length, 1);

    await pc.devtools.send('Target.closeTarget', {targetId: shown.targetId});
    await titled(pc, 'Checkout isn’t finished.');
    assert.match(await lede(pc), /window was closed/);
    await onPc(pc);

    await reopen(pc);
    await until(async () => stripe.sessions.at(-1) !== session || (await paymentWindows(pc)).length, 'checkout did not open again');
    await until(async () => (await paymentWindows(pc)).length === 1, 'checkout did not open again');
    [shown] = await paymentWindows(pc);
    await goTo(pc, shown, accountsFront.origin + '/checkout-cancelled');
    await until(async () => !(await paymentWindows(pc)).length && !(await pc.devtools.send('Target.getTargets')).targetInfos.some(t => t.url.endsWith('/checkout-cancelled')), 'the cancelled window did not close');
    await titled(pc, 'Checkout isn’t finished.');
    assert.match(await lede(pc), /weren’t charged/);

    await reopen(pc);
    await until(async () => (await paymentWindows(pc)).length === 1, 'checkout did not open again');
    [shown] = await paymentWindows(pc);
    await goTo(pc, shown, accountsFront.origin + '/checkout-complete');
    await until(async () => !(await pc.devtools.send('Target.getTargets')).targetInfos.some(t => t.url.endsWith('/checkout-complete') || t.url.startsWith('https://')), 'the paid window did not close');
    await titled(pc, 'Confirming your payment…');
    await pause(5000);
    assert.equal(await page(pc, 'window.crescentWelcome.step'), 15, 'Welcome went on before the account had the plan');
    assert.deepEqual(await vaultsOf(account), [], 'a library was made before the account had the plan');
    await grant(account);
    await welcomeUntil(pc, gone, 'the library was not made after the plan arrived', 240000);
    await onPc(pc);
    assert.equal((await vaultsOf(account)).length, 1);
    await finishWelcome(pc);
    await arrived(pc, await reader(account));
  });
}

// The requests of one founding, in the order they were first made, as "server METHOD path" with every identifier left out: what the kill cases stop at.
const requests = new Map();
const shape = path => path.replace(/[A-Za-z0-9_-]{16,}/g, '*');
function note_requests(from) {
  for (const [server, front_, start] of [['accounts', accountsFront, from[0]], ['sync', syncFront, from[1]]]) {
    for (const line of front_.log.slice(start)) {
      const [method, path] = line.split(' ');
      if (method === 'WATCH' || (server === 'accounts' && !path.startsWith('/api/hosted-hub'))) continue;
      requests.set(`${server} ${method} ${shape(path)}`, {server, method, path: shape(path)});
    }
  }
}

let observed = false;
async function found() {
  await check('found', 'a PC with a plan makes the library from Welcome, a second PC joins it, and both sides sync', async () => {
    const account = await newAccount({plan: true}), first = await newPc('founder', ['Desk', 'Desk two']), second = await newPc('second', ['Home', 'Home two']);  // (one empty Space alone is a new browser's own, and is not brought along)
    const from = [accountsFront.log.length, syncFront.log.length], paid = stripe.sessions.length;
    await launch(first);
    await signIn(first, account);
    await choose(first);
    await welcomeUntil(first, gone, 'the library was never made', 240000);
    await onPc(first);
    assert.equal(stripe.sessions.length, paid, 'a plan that is there was sold again');
    assert.equal((await vaultsOf(account)).length, 1);
    note(`Welcome went on to step ${await page(first, 'window.crescentWelcome.step')}`);
    progress('the library is made');
    await finishWelcome(first);
    progress('the founder starts with it');
    const read = await reader(account);
    progress('a reading computer is in');
    const nodes = await arrived(first, read);
    progress('its content arrived');
    note_requests(from);
    observed = true;
    assert.equal((await folders(first)).length, 1, 'folders: ' + await folders(first));

    await launch(second);
    await signIn(second, account);
    progress('the second PC signed in');
    await welcomeUntil(second, 'window.crescentWelcome?.step === 11', 'the second PC did not go to join', 180000);
    progress('it joins');
    await second.devtools.send('Target.createTarget', {url: 'about:blank', newWindow: true});
    await welcomeUntil(second, "!document.getElementById('mac-sync-choice').hidden && !document.getElementById('client-continue').hidden", 'the second PC was never asked about its own Spaces', 300000);
    progress('it is asked about its Spaces');
    await page(second, "document.querySelector('input[name=\"mac-sync-choice\"][value=\"merge\"]').checked = true; document.getElementById('client-continue').click(); true");
    await arrived(second, read);
    progress('its Spaces arrived');
    await sees(second, (_, mine) => first.spaces.every(name => named(mine, 'space').includes(name)), 'the library did not reach the second PC', 300000);
    await sees(first, (_, mine) => named(mine, 'space').includes('Home'), 'the second PC\'s Space did not reach the first');
    progress('both have each other\'s Spaces');
    const profile = nodes.find(node => node.type === 'profile').id, desk = nodes.find(node => node.type === 'space' && (node.name ?? node.meta?.name) === 'Desk').id;
    for (const [from_, to, title] of [[first, second, 'From the founding PC'], [second, first, 'From the second PC']]) {
      const id = `${profile}_${randomUUID()}`;
      await ask(from_, [{op: 'create', type: 'pin', id, parent: desk, url: 'https://example.com/' + from_.name, title}]);
      await sees(to, mine => mine.has(id), `the pin of ${from_.name} did not reach ${to.name}`);
      await until(async () => (await read()).some(node => node.id === id), `the pin of ${from_.name} did not reach Crescent Cloud`, 240000);
    }
  });
}

async function allowed() {
  await check('allow', 'a second PC joins only after Allow: not answered, turned away, asked again, let in', async () => {
    const account = await newAccount({plan: true}), first = await newPc('asked', ['Desk', 'Desk two']), second = await newPc('asks', ['Home', 'Home two']);
    first.person = true;
    const uia = new UiaServer();
    try {
      await launch(first);
      await signIn(first, account);
      await choose(first);
      await welcomeUntil(first, gone, 'the library was never made', 240000);
      await finishWelcome(first);
      await sees(first, (_, mine) => first.spaces.every(name => named(mine, 'space').includes(name)), 'the first PC has no library');
      progress('the first PC has the library');

      const TITLE = 'Let a new device into your library?', NUMBER = /\b\d{3} \d{3}\b/;
      const question = async () => (await uia.ask({do: 'windows', pid: first.child.pid})).find(w => w.title === TITLE);
      const says = async window => (await uia.ask({do: 'elements', window: window.id, query: ''})).map(e => e.label).join('\n');
      // (a question just shown takes no press for half a second)
      const answer = async (window, button) => { await pause(1000); await uia.ask({do: 'invoke', window: window.id, name: button, role: 'Button'}); await until(async () => !await question(), 'the question stayed after ' + button, 20000); };
      const waiting = async () => (await account.api('GET', '/api/hosted-hub/enroll')).json.requests ?? [];
      const message = () => page(second, "document.getElementById('client-message').textContent");
      const outside = async why => {
        assert.ok(!await page(second, "!document.getElementById('mac-sync-choice').hidden && !document.getElementById('client-continue').hidden"), 'the second PC is in ' + why);
        assert.ok(!named(await nodesOf(second) ?? [], 'space').some(name => first.spaces.includes(name)), 'the second PC has the library ' + why);
      };
      const asks = async () => {
        const window = await until(question, 'the first PC never asked', 180000), text = await says(window);
        const here = NUMBER.exec(text)?.[0], there = await until(async () => NUMBER.exec(await message())?.[0], async () => 'the second PC shows no number: ' + await message(), 60000);
        note(`the question: ${text.replace(/\s+/g, ' ').slice(0, 420)}`);
        note(`the second PC: ${await message()}`);
        assert.equal(here, there, 'the two PCs show different numbers');
        assert.ok(text.includes(account.account.email), 'the question does not say whose account');
        return window;
      };

      await launch(second);
      await signIn(second, account);
      await welcomeUntil(second, 'window.crescentWelcome?.step === 11', 'the second PC did not go to join', 180000);
      await onPc(second);
      await second.devtools.send('Target.createTarget', {url: 'about:blank', newWindow: true});
      let window = await asks();
      progress('asked');
      await pause(75000);  // (longer than the minute between two looks)
      await outside('before anybody answered');
      assert.ok(await question(), 'the question went away by itself');
      assert.equal((await waiting()).length, 1, 'the request ended by itself');
      progress('not answered: it waits');

      await answer(window, 'Don\u2019t Allow');
      await until(async () => /didn\u2019t let this PC in/.test(await message()), async () => 'the second PC does not say that it was turned away: ' + await message(), 180000);
      note(`turned away: ${await message()}`);
      await pause(75000);
      await outside('after it was turned away');
      assert.ok(!await question(), 'the first PC asks again though nobody at the second one did anything');
      assert.equal((await waiting()).length, 0, 'the second PC asked again by itself');
      progress('turned away: it does not ask again by itself');

      await page(second, "document.getElementById('client-retry').hidden ? (() => { throw Error('no Check again'); })() : document.getElementById('client-retry').click()");
      window = await asks();
      await outside('before the second answer');
      await answer(window, 'Allow');
      await welcomeUntil(second, "!document.getElementById('mac-sync-choice').hidden && !document.getElementById('client-continue').hidden", 'the second PC was let in and never asked about its own Spaces', 300000);
      await page(second, "document.querySelector('input[name=\"mac-sync-choice\"][value=\"merge\"]').checked = true; document.getElementById('client-continue').click(); true");
      await sees(second, (_, mine) => first.spaces.every(name => named(mine, 'space').includes(name)), 'the library did not reach the second PC', 300000);
      await sees(first, (_, mine) => named(mine, 'space').includes('Home'), 'the second PC\'s Space did not reach the first');
      progress('let in');
    } finally {
      uia.end();
    }
  });
}

// One founding that is ended by force at `cut`, then finished by the next start.
async function killedAt(what, cut, {paid = true} = {}) {
  await check('kill', what, async () => {
    const account = await newAccount({plan: paid}), pc = await newPc('killed', ['Desk', 'Desk two']);
    await launch(pc);
    await signIn(pc, account);
    await welcomeUntil(pc, cardReady('cloud'), 'page 2 never offered the plan');
    const hold = cut.server ? (cut.server === 'accounts' ? accountsFront : syncFront).hold((method, path) => method === cut.method && shape(path) === cut.path, {after: cut.after}) : undefined;
    let held = false;
    hold?.arrived.then(() => { held = true; });
    await choose(pc);
    if (cut.paying) {
      await titled(pc, 'Finish paying in the checkout window.');
      await paymentShows(pc, stripe.sessions.at(-1).id);
    } else if (cut.ms !== undefined) await pause(cut.ms);
    else {
      let finished = false;
      await until(async () => {
        if (held) return true;
        if (!finished && await page(pc, gone).catch(() => false)) { await finishWelcome(pc); finished = true; }
        return false;
      }, `the founding never made the request ${cut.method} ${cut.path}`, 180000);
    }
    await kill(pc);
    hold?.drop();
    if (cut.paying) await grant(account);  // the payment went through while the PC was off
    const made = (await vaultsOf(account)).length;
    await launch(pc);
    if (pc.welcome) {
      const {done} = await carryOn(pc, account);
      note(`the service had ${made ? 'the library' : 'nothing'} at the end; after the start: ${done.join(', ') || 'it finished by itself'}`);
      await finishWelcome(pc);
    } else note('Welcome was over: nothing to do but to go on');
    assert.equal((await vaultsOf(account)).length, 1, 'the account\'s libraries');
    await arrived(pc, await reader(account));
    assert.equal((await folders(pc)).length, 1, 'folders: ' + await folders(pc));
  });
}

async function kills() {
  if (wanted && !wanted.includes('kill')) return;
  // (run by itself, the case learns the requests from a founding of its own)
  if (!observed) {
    await check('kill', 'a founding, to learn the requests it makes', async () => {
      const account = await newAccount({plan: true}), pc = await newPc('learn', ['Desk']);
      const from = [accountsFront.log.length, syncFront.log.length];
      await launch(pc);
      await signIn(pc, account);
      await choose(pc);
      await welcomeUntil(pc, gone, 'the library was never made', 240000);
      await finishWelcome(pc);
      await arrived(pc, await reader(account));
      note_requests(from);
      // (the reading computer's own requests are not the founding's)
      for (const key of requests.keys()) if (key.includes('/enroll')) requests.delete(key);
    });
  }
  for (const key of requests.keys()) if (key.includes('/enroll')) requests.delete(key);
  note('requests of a founding: ' + [...requests.keys()].join('; '));
  await killedAt('ended right after the card was pressed', {ms: 0});
  await killedAt('ended with the payment page open', {paying: true}, {paid: false});
  for (const [key, cut] of requests) {
    await killedAt(`ended before the service saw ${key}`, {...cut, after: false});
    await killedAt(`ended with the answer to ${key} not yet sent`, {...cut, after: true});
  }
}

async function others() {
  const cases = [
    ['while this PC’s claim is on its way', 'POST'],
    ['while this PC looks for a library', 'GET'],
  ];
  for (const [when, method] of cases) {
    await check('others', `another computer makes the library ${when}: this PC joins it`, async () => {
      const account = await newAccount({plan: true}), pc = await newPc('second-founder', ['Desk']);
      await launch(pc);
      await signIn(pc, account);
      await welcomeUntil(pc, cardReady('cloud'), 'page 2 never offered the plan');
      const hold = accountsFront.hold((asked_, path) => asked_ === method && path === '/api/hosted-hub');
      await choose(pc);
      await hold.arrived;
      progress('the request is held');
      const other = await elsewhere(account);
      hold.release();
      progress('it is let through');
      const {done} = await carryOn(pc, account, {joins: true});
      assert.deepEqual(done, [], 'something had to be pressed on the way to joining');
      await joinsTheOthers(pc, account, other);
    });
  }
  await check('others', 'another computer makes the library while this PC is dead with its claim unsent: the next start joins it', async () => {
    const account = await newAccount({plan: true}), pc = await newPc('dead-founder', ['Desk']);
    await launch(pc);
    await signIn(pc, account);
    await welcomeUntil(pc, cardReady('cloud'), 'page 2 never offered the plan');
    const hold = accountsFront.hold((method, path) => method === 'POST' && path === '/api/hosted-hub');
    await choose(pc);
    await hold.arrived;
    await pause(15000);  // (what the browser writes down by itself is written by now)
    await kill(pc);
    hold.drop();
    const other = await elsewhere(account);
    await launch(pc);
    const {done} = await carryOn(pc, account, {joins: true});
    note(`to get there: ${done.join(', ') || 'nothing to do'}`);
    await joinsTheOthers(pc, account, other);
  });
  await check('others', 'another computer makes it first while a file of this PC’s unused founding is held open: nothing is half moved, and it joins once the file is let go', async () => {
    const account = await newAccount({plan: true}), pc = await newPc('locked-founder', ['Desk']);
    await launch(pc);
    await signIn(pc, account);
    await welcomeUntil(pc, cardReady('cloud'), 'page 2 never offered the plan');
    const hold = accountsFront.hold((method, path) => method === 'GET' && path === '/api/hosted-hub');
    await choose(pc);
    await hold.arrived;
    const other = await elsewhere(account);
    const before = await folders(pc);
    assert.equal(before.length, 1, 'folders: ' + before);
    // (another program's hold on a file in the folder, as an indexer's or a scanner's: Windows then lets nobody rename the folder)
    const held = join(pc.data, before[0], 'held-by-another-program');
    await writeFile(held, 'held');
    const holder = await holdOpen(held);
    try {
      hold.release();
      await pause(30000);
      assert.deepEqual(await folders(pc), before, 'the folder was moved or copied while a file in it was held');
      assert.ok(await there(join(pc.data, before[0], 'replica.sqlite')), 'the unused founding is not whole');
      note(`Welcome meanwhile: ${await welcomeSays(pc)}`);
    } finally {
      holder.kill();
    }
    const {done} = await carryOn(pc, account, {joins: true});
    note(`to get there: ${done.join(', ') || 'nothing to do'}`);
    await joinsTheOthers(pc, account, other);
    const after = await folders(pc);
    assert.ok(after.some(name => name.startsWith('Crescent Retired Client ')), 'the unused founding was not kept aside: ' + after);
  });
  await check('others', 'this PC’s own library cannot be read at a start (a file held open): nothing new is made, and it goes on once the file is let go', async () => {
    const account = await newAccount({plan: true}), pc = await newPc('unreadable', ['Desk']);
    await launch(pc);
    await signIn(pc, account);
    await welcomeUntil(pc, cardReady('cloud'), 'page 2 never offered the plan');
    const hold = accountsFront.hold((method, path) => method === 'POST' && path === '/api/hosted-hub', {after: true});
    await choose(pc);
    await hold.arrived;
    await pause(15000);
    await kill(pc);
    hold.drop();
    const [vault] = await vaultsOf(account);
    const [folder] = await folders(pc);
    const holder = await holdOpen(join(pc.data, folder, 'replica.sqlite'));
    const from = accountsFront.log.length;
    try {
      await launch(pc);
      await pause(45000);
      assert.deepEqual(await vaultsOf(account), [vault]);
      assert.ok(!accountsFront.log.slice(from).some(line => line.startsWith('POST /api/hosted-hub ')), 'a library was claimed while this PC could not read its own');
      assert.deepEqual(await folders(pc), [folder]);
      note(`Welcome meanwhile: ${await welcomeSays(pc)}`);
    } finally {
      holder.kill();
    }
    const {done} = await carryOn(pc, account);
    note(`after the file was let go: ${done.join(', ') || 'it finished by itself'}`);
    await finishWelcome(pc);
    await arrived(pc, await reader(account));
    assert.deepEqual(await vaultsOf(account), [vault]);
  });
}

// Holds a file as a program that lets no other read, write or rename it, until the returned process is ended.
const holders = [];
async function holdOpen(file) {
  const child = spawn('powershell', ['-NoProfile', '-NonInteractive', '-Command',
    '$held = [System.IO.File]::Open($env:CRESCENT_QA_HELD, "Open", "ReadWrite", "None"); Write-Output held; Start-Sleep -Seconds 3600'],
    {stdio: ['ignore', 'pipe', 'inherit'], env: {...process.env, CRESCENT_QA_HELD: file}});
  holders.push(child);
  await new Promise((done, fail) => {
    child.stdout.once('data', done);
    child.once('exit', code => fail(Error(`could not hold ${file} (${code})`)));
  });
  return child;
}

async function hub() {
  await check('hub', 'an account that got a Personal Hub meanwhile is told there is nothing to pay', async () => {
    const account = await newAccount(), pc = await newPc('has-hub', ['Desk']);
    await launch(pc);
    await signIn(pc, account);
    await welcomeUntil(pc, cardReady('cloud'), 'page 2 never offered the plan');
    const claimed = await account.api('POST', '/api/hub-setup', {action: 'claim'});
    assert.equal(claimed.status, 200, claimed.text);
    const sold = asked(), sessions = stripe.sessions.length;
    await choose(pc);
    await titled(pc, 'You already have a Personal Hub.');
    await onPc(pc);
    await pause(3000);
    assert.deepEqual([asked(), stripe.sessions.length, (await paymentWindows(pc)).length], [sold, sessions, 0], 'it was sent to pay');
    assert.deepEqual(await vaultsOf(account), []);
  });
  await check('hub', 'a PC that signs in to an account with a Personal Hub is never offered a plan', async () => {
    const account = await newAccount(), pc = await newPc('joins-hub', ['Desk']);
    const claimed = await account.api('POST', '/api/hub-setup', {action: 'claim'});
    assert.equal(claimed.status, 200, claimed.text);
    const sold = asked();
    await launch(pc);
    await signIn(pc, account);
    await welcomeUntil(pc, 'window.crescentWelcome?.step === 11', 'the PC did not go to the Hub');
    await pause(5000);
    assert.equal(await page(pc, 'window.crescentWelcome.step'), 11);
    assert.equal(asked(), sold);
  });
}

let closing;
const close = () => closing ??= (async () => {
  await Promise.all(sides.map(stop));
  for (const child of holders) child.kill();
  driver?.child.kill();
  payments?.server.close();
  await accountsFront?.close();
  await syncFront?.close();
  await workers?.mf.dispose();
})();
for (const signal of ['SIGINT', 'SIGTERM', 'SIGBREAK']) process.on(signal, () => close().finally(() => process.exit(130)));

console.log('Run folder: ' + dir);
try {
  await services();
  await refusal();
  await computersSession();  // (the stand-in for signing in as a computer does, from here on)
  await payment();
  await found();
  await allowed();
  await kills();
  await others();
  await hub();
  if (stripe.unknown.length) note('Stripe was asked what this check does not play: ' + [...new Set(stripe.unknown)].join(', '));
  if (!failed) console.log('WINDOWS_CLOUD_FOUNDING_QA_PASS');
} catch (error) {
  process.exitCode = 1;
  console.log('FAIL ' + error.stack);
} finally {
  await close();
}
