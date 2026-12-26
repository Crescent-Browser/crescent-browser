// Copyright 2026 Crescent Authors. MIT License.
// macOS only. A joined Mac finds its Hub again by itself when the Hub's address changes (issue #377; chromium/crescent/hub_rediscovery.h). The real browser as a JOINED Mac against headless test Hubs
// (native/core/sync/tools/dev_hub.cc) on this computer's private address, each with its own state folder, ports and Bonjour advertisement; no account, and nobody's real Hub.
//   1. the browser pairs with Hub A and pulls it;
//   2. Hub A is stopped and started again on a DIFFERENT port with the same state (what a new address looks like: Bonjour advertises the new one, the saved route answers nothing). With no one
//      typing anything the browser must pull A again on the new port within 60 s;
//   3. meanwhile it must not adopt anything else on the network: a foreign Hub B (its own vault and Hub key, its own TXT: never even connected to), a LIAR L (it advertises Hub A's TXT record and
//      answers hello with Hub A's public key, which anyone can copy, but cannot sign), and a RELAY R (a TCP forwarder on another port, advertised with Hub A's TXT, that forwards every byte to Hub A, so
//      that the genuine Hub answers through it with its genuine signature): L and R are tried, in front of A's new address, and refused. R is refused because Hub A signs the addresses it listens on (SPEC
//      10.7) and R's is not one of them; and nothing of this browser (its device id, its cursor) ever reached L or R: the only requests they saw were anonymous (hello and the locate challenge).
//      Whatever else runs on this network (a real Hub on this computer, other people's) is a service this test never connects to and the browser's TXT filter refuses;
//   4. the new address is saved: after quitting and starting the browser again it pulls at once with no look for the Hub;
//   5. with Hub A gone altogether, the browser keeps looking, backing off (at most four looks in 70 s), and adopts nobody else.
// Usage: node tools/chromium-hub-rediscovery-qa.mjs <browser binary> --dev-hub <crescent_dev_hub binary>
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {createServer as createHttpServer} from 'node:http';
import {mkdtemp, mkdir, readFile, rm, writeFile} from 'node:fs/promises';
import {connect, createServer} from 'node:net';
import {networkInterfaces, tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {findTestBrowser, launchTestBrowser, markTestDataFolder} from './chromium-test-process.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const devHub = flag('--dev-hub');
if (!devHub) throw Error('Give --dev-hub <crescent_dev_hub binary> (cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync --target crescent_dev_hub).');
const headed = process.argv.includes('--headed');
// (a Wi-Fi or Ethernet port, en<N>: a VPN's or a bridge's private address is not one the Hub signs as where it listens, and not a network the browser looks on)
const lan = Object.entries(networkInterfaces()).filter(([name]) => /^en\d+$/.test(name)).flatMap(([, list]) => list).find(a => a.family === 'IPv4' && !a.internal && /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.)/.test(a.address));
if (!lan) throw Error('This test needs a private IPv4 address on this computer.');
const freePort = () => new Promise(done => { const s = createServer().listen(0, '0.0.0.0', () => { const {port} = s.address(); s.close(() => done(port)); }); });

const dir = await mkdtemp(join(tmpdir(), 'crescent-rediscovery-'));
const files = {code: join(dir, 'code.txt'), trace: join(dir, 'trace.jsonl'), edits: join(dir, 'edits.json')};
const profile = join(dir, 'profile');
const log = [];
const children = new Set();   // the processes this script started, and only those
let browser, liar, liarAd, relay, relayAd;

async function until(check, why, ms = 90000) {
  const deadline = Date.now() + ms;
  for (;;) {
    const value = await check();
    if (value) return value;
    if (Date.now() > deadline) throw Error('Timed out: ' + why);
    await pause(250);
  }
}
const trace = async () => (await readFile(files.trace, 'utf8').catch(() => '')).split('\n').filter(Boolean).map(line => JSON.parse(line));
const rediscovery = async () => (await trace()).filter(e => e.event === 'rediscovery');
const pulls = async () => (await trace()).filter(e => e.event === 'pull');

// A headless test Hub. Its own state folder keeps the vault and the Hub key across a restart.
function startHub(name, state, port, {bonjour = true, codeFile} = {}) {
  const hub = spawn(devHub, ['--state', state, '--host', lan.address, '--port', String(port), '--auto-approve', ...(bonjour ? [] : ['--no-bonjour']), '--hub-mac-profile', P, '--hub-mac-name', 'Hub ' + name,
    ...(codeFile ? ['--code-file', codeFile] : [])], {stdio: ['pipe', 'pipe', 'pipe']});
  children.add(hub);
  const lines = [];
  hub.stdout.on('data', d => { lines.push(d.toString()); log.push(`[${name}] ${d}`); });
  hub.stderr.on('data', d => { lines.push(d.toString()); log.push(`[${name}] ${d}`); });
  const exited = new Promise(done => hub.once('exit', code => { children.delete(hub); done(code); }));
  return {name, hub, port, lines, exited, say: line => hub.stdin.write(line + '\n'), async quit() { try { this.say('quit'); } catch {} await Promise.race([exited, pause(5000)]); if (children.has(hub)) hub.kill('SIGTERM'); await exited; }};
}
const P = randomUUID();
const dns = (args, seconds) => new Promise(done => {
  const child = spawn('/usr/bin/dns-sd', args, {stdio: ['ignore', 'pipe', 'ignore']});
  children.add(child);
  let out = '';
  child.stdout.on('data', d => { out += d; });
  setTimeout(() => { child.kill('SIGTERM'); }, seconds * 1000);
  child.once('exit', () => { children.delete(child); done(out); });
});

try {
  await mkdir(join(profile, 'Default'), {recursive: true, mode: 0o700});
  await markTestDataFolder(profile);
  await writeFile(join(profile, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Home'}]}}}));

  // Ports: the liar's and the relay's are lower than Hub A's new one, so that they are tried first (candidates are ordered by address and port) and the refusals are seen before the adoption.
  const ports = [await freePort(), await freePort(), await freePort(), await freePort(), await freePort(), await freePort()].sort((a, b) => a - b);
  const [portL, portR, portB, portA1, portA2] = [ports[0], ports[1], ports[2], ports[3], ports[4]];
  assert.ok(new Set(ports).size === 6);

  // Hub A: the Hub this browser joins. Its library is one Space and a pin.
  const stateA = join(dir, 'hubA');
  let hubA = startHub('A', stateA, portA1, {codeFile: files.code});
  await until(() => readFile(files.code, 'utf8').catch(() => ''), 'Hub A made a pairing code', 20000);
  const S1 = `${P}_${randomUUID()}`, PIN = `${P}_${randomUUID()}`;
  hubA.say('command ' + JSON.stringify({actor: {type: 'user', name: 'hub-mac'}, ops: [
    {op: 'node.create', id: P, type: 'profile', parent: 'root', pos: 'i', meta: {name: 'Work'}},
    {op: 'node.create', id: S1, type: 'space', parent: P, pos: 'i', meta: {name: 'Home'}},
    {op: 'node.create', id: PIN, type: 'pin', parent: S1, pos: 'i', content: {url: 'https://example.com/a', title: 'A on the Hub'}}]}));
  await pause(1500);

  // Hub B: another Hub on the network (its own vault, key and TXT record).
  const hubB = startHub('B', join(dir, 'hubB'), portB, {codeFile: join(dir, 'codeB.txt')});
  await until(() => readFile(join(dir, 'codeB.txt'), 'utf8').catch(() => ''), 'Hub B made a pairing code', 20000);

  // The liar L: advertises Hub A's TXT record and answers hello with Hub A's public key (both are public), signs nothing.
  const seen = await dns(['-L', 'Crescent dev Hub', '_crescent-hub._tcp', 'local'], 4);
  const txtLine = seen.split('\n').find(l => l.includes('vh=') && l.includes('h=')) ?? '';
  const txt = [...txtLine.matchAll(/\b(v|min|max|vh|h)=(\S+)/g)].map(m => `${m[1]}=${m[2]}`);
  assert.ok(txt.some(t => t.startsWith('vh=')) && txt.some(t => t.startsWith('h=')), 'Hub A\'s TXT record was seen on Bonjour: ' + seen);
  const helloOfA = await (await fetch(`http://${lan.address}:${portA1}/v2/hello`)).text();
  let liarRequests = [], liarNamedDevice = false;
  liar = createHttpServer((request, response) => {
    liarRequests.push(request.method + ' ' + request.url);
    if (request.headers['crescent-device'] || request.headers['crescent-signature']) liarNamedDevice = true;
    // (with a Content-Length, as the Hub's own answers have: the browser's transport does not read chunked bodies)
    const answer = (status, body) => { response.writeHead(status, {'content-type': 'application/json', 'content-length': Buffer.byteLength(body), connection: 'close'}); response.end(body); };
    if (request.url === '/v2/hello') answer(200, helloOfA);
    else answer(401, '{"error":"UNSIGNED"}');
  }).listen(portL, '0.0.0.0');
  liarAd = spawn('/usr/bin/dns-sd', ['-R', 'Crescent liar', '_crescent-hub._tcp', 'local', String(portL), ...txt], {stdio: 'ignore'});
  children.add(liarAd);

  // The relay R: a plain TCP forwarder to wherever Hub A is now (the browser's own pairing never goes through it). Every byte goes both ways untouched, so what comes back is Hub A's own signed answer.
  let relayTarget = portA1;
  const relayRequests = [];   // the first line of each request it carried, and whether it named a device
  let relayNamedDevice = false;
  relay = createServer(client => {
    const upstream = connect(relayTarget, lan.address);
    let first = true;
    client.on('data', chunk => {
      if (first) { first = false; relayRequests.push(chunk.toString('latin1').split('\r\n')[0]); }
      if (/crescent-(device|signature)/i.test(chunk.toString('latin1'))) relayNamedDevice = true;
      upstream.write(chunk);
    });
    upstream.on('data', chunk => client.write(chunk));
    upstream.on('close', () => client.end());
    client.on('close', () => upstream.end());
    upstream.on('error', () => client.destroy());
    client.on('error', () => upstream.destroy());
  }).listen(portR, '0.0.0.0');
  relayAd = spawn('/usr/bin/dns-sd', ['-R', 'Crescent relay', '_crescent-hub._tcp', 'local', String(portR), ...txt], {stdio: 'ignore'});
  children.add(relayAd);

  // 1. Join A.
  browser = launchTestBrowser(binary, profile, null, 'Default', [
    '--crescent-join-hub-qa', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits,
    ...(headed ? [] : ['--headless=new']), '--disable-features=SystemNotifications,MacAppCodeSignClone', '--crescent-allow-welcome-tab']);
  await until(async () => (await pulls()).some(e => e.ok === true), 'the browser joined Hub A and pulled it', 120000);
  console.error('joined Hub A on port ' + portA1);
  assert.equal((await rediscovery()).filter(e => e.what === 'candidate').length, 0, 'nothing was looked for while the Hub answered');

  // 2. The Hub's address changes: stopped, started again on another port (same state: the same Hub).
  await hubA.quit();
  const stoppedAt = Date.now();
  hubA = startHub('A', stateA, portA2, {codeFile: join(dir, 'code2.txt')});
  relayTarget = portA2;
  console.error(`Hub A is back on port ${portA2} (was ${portA1}); waiting for the browser to find it by itself`);
  const adopted = await until(async () => (await rediscovery()).find(e => e.what === 'candidate' && e.result === 'adopted'), 'the browser adopted the Hub at its new port', 90000);
  const seconds = Math.round((Date.now() - stoppedAt) / 1000);
  assert.equal(adopted.port, portA2, 'it adopted the new port of Hub A: ' + JSON.stringify(adopted));
  assert.equal(adopted.host, lan.address, 'at its address');
  assert.ok(seconds <= 60, `the browser found its Hub again within 60 s (${seconds} s)`);
  const adoptedAt = (await trace()).findIndex(e => e.event === 'rediscovery' && e.what === 'candidate' && e.result === 'adopted');
  await until(async () => (await trace()).slice(adoptedAt).some(e => e.event === 'pull' && e.ok === true), 'the browser pulled Hub A again on its new port', 60000);
  console.error(`found again in ${seconds} s`);

  // 2b. The Hub signs only where it listens NOW (its Wi-Fi/Ethernet addresses, no stale host) and answers only so many anonymous questions: a flood is told to wait, ordinary routes are not touched.
  {
    // (the browser's own looks came from this same address: its share of the budget refills 1 per 2 s, so ask again until answered)
    let once;
    for (let i = 0; i < 6 && !once; i++) {
      const answer = await fetch(`http://${lan.address}:${portA2}/v2/locate?nonce=${'B'.repeat(22)}`);
      if (answer.status === 200) once = await answer.json(); else await pause(2500);
    }
    assert.ok(once && Array.isArray(once.endpoints) && once.endpoints.includes(`${lan.address}:${portA2}`), 'the Hub signs the address it listens on now: ' + JSON.stringify(once));
    assert.ok(once.endpoints.every(e => !/^(100\.|169\.254\.|127\.)/.test(e) && e.endsWith(':' + portA2)), 'and no tailnet, link-local or loopback address, nor another port: ' + JSON.stringify(once.endpoints));
    await pause(13000);  // (a full budget again)
    const statuses = [];   // one after the other: the test Hub's listener serves one connection at a time
    for (let i = 0; i < 20; i++) statuses.push((await fetch(`http://${lan.address}:${portA2}/v2/locate?nonce=${'A'.repeat(21)}${i % 10}`)).status);
    assert.ok(statuses.includes(200) && statuses.includes(429), 'a flood of locate questions is answered at first and then refused (429): ' + statuses.join(' '));
    assert.equal((await fetch(`http://${lan.address}:${portA2}/v2/hello`)).status, 200, 'and hello is still answered while locate is budgeted');
  }

  // 3. Nobody else was adopted. The liar was tried and refused, the foreign Hub was never a candidate.
  const after = await rediscovery();
  const candidates = after.filter(e => e.what === 'candidate');
  assert.ok(candidates.filter(e => e.result === 'adopted').every(e => e.port === portA2), 'only Hub A at its new port was adopted: ' + JSON.stringify(candidates));
  const liarTried = candidates.find(e => e.port === portL);
  // (a liar that answers hello with the real key and nothing signed is, from outside, a Hub that does not have the route yet: HUB_TOO_OLD. Either way it is not adopted, and not told who this browser is.)
  assert.ok(liarTried && ['NOT_THIS_HUB', 'HUB_TOO_OLD'].includes(liarTried.result), 'the liar (it has the TXT record and the public key, not the signature) was tried and refused: ' + JSON.stringify(candidates));
  const relayTried = candidates.find(e => e.port === portR);
  assert.ok(relayTried && relayTried.result === 'NOT_THIS_ADDRESS', 'the relay (it forwards to Hub A, whose own signature is genuine, but A does not list the relay\'s address) was tried and refused: ' + JSON.stringify(candidates));
  assert.ok(!relayRequests.some(r => !/^GET \/v2\/(hello|locate\?nonce=)/.test(r)), 'the relay carried only the anonymous questions: ' + JSON.stringify(relayRequests));
  assert.ok(relayRequests.some(r => r.startsWith('GET /v2/locate?nonce=')), 'and the locate challenge was one of them: ' + JSON.stringify(relayRequests));
  assert.ok(!relayNamedDevice && !liarNamedDevice, 'nothing that names this browser (its device id, a signed request, its cursor) went to the relay or the liar');
  assert.ok(candidates.every(e => e.result === 'adopted' ? e.port === portA2 : true), 'only Hub A at its new port was adopted');
  assert.ok(!candidates.some(e => e.port === portB), 'the foreign Hub B (another vault) was never connected to');
  assert.ok(liarRequests.includes('GET /v2/hello'), 'the liar was asked hello');
  assert.ok(liarRequests.some(r => r.startsWith('GET /v2/locate?nonce=')), 'and the locate challenge, with nothing else of this browser in it: ' + JSON.stringify(liarRequests));
  assert.ok(!liarRequests.some(r => r.startsWith('POST')), 'and nothing was sent to it');
  assert.ok(hubB.lines.join('').indexOf('PAIRING REQUEST') === -1, 'Hub B never saw a pairing request');

  // 4. The new address is saved: a fresh start pulls A with no look.
  await browser.stop();
  const before = (await trace()).length;
  browser = launchTestBrowser(binary, profile, null, 'Default', [
    '--crescent-join-hub-qa', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + files.trace, '--crescent-mac-sync-qa-edits=' + files.edits,
    ...(headed ? [] : ['--headless=new']), '--disable-features=SystemNotifications,MacAppCodeSignClone', '--crescent-allow-welcome-tab']);
  await until(async () => (await trace()).slice(before).some(e => e.event === 'pull' && e.ok === true), 'after a restart the browser pulled Hub A on the saved address', 90000);
  await pause(8000);
  assert.ok(!(await trace()).slice(before).some(e => e.event === 'rediscovery' && e.what === 'browsed'), 'the saved route needed no look for the Hub');
  console.error('the new address was saved');

  // 5. Hub A gone: the browser keeps looking, backing off, and adopts nobody else.
  await hubA.quit();
  const goneAt = (await trace()).length;
  await pause(70000);
  const looks = (await trace()).slice(goneAt).filter(e => e.event === 'rediscovery' && e.what === 'browsed');
  const adoptedLater = (await trace()).slice(goneAt).filter(e => e.event === 'rediscovery' && e.what === 'candidate' && e.result === 'adopted');
  assert.ok(looks.length >= 1 && looks.length <= 4, 'it looked for its Hub, with a back-off: ' + looks.length + ' looks in 70 s');
  assert.equal(adoptedLater.length, 0, 'and adopted nobody else');

  console.log(`HUB_REDISCOVERY_QA_PASS: Hub A restarted on another port (${portA1} -> ${portA2}) and the joined browser pulled it again by itself in ${seconds} s with no typing; a foreign Hub was never connected to, a liar with Hub A's TXT and public key and a relay that forwards to Hub A were refused (neither learned who the browser is), the new address was saved across a restart, and with Hub A gone it looked ${looks.length} time(s) in 70 s and adopted nobody`);
  await hubB.quit();
} catch (error) {
  process.exitCode = 1;
  console.error(log.join('').slice(-3000));
  console.error((await readFile(files.trace, 'utf8').catch(() => '')).split('\n').filter(l => !l.includes('"event":"state"')).slice(-40).join('\n'));
  console.error(String(browser?.output?.() ?? '').slice(-6000));
  throw error;
} finally {
  await browser?.stop().catch(() => {});
  for (const child of [...children]) { try { child.stdin?.write('quit\n'); } catch {} }
  await pause(1000);
  for (const child of [...children]) { try { child.kill('SIGTERM'); } catch {} }
  liar?.close();
  relay?.close();
  if (process.env.CRESCENT_QA_KEEP) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true});
}
