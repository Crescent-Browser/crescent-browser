// Copyright 2026 Crescent Authors. MIT License.
// Windows only. What the headless dev Hub (native/core/sync/tools/dev_hub.cc, POSIX only) is to chromium-archive-elsewhere-qa.mjs: the Hub is the browser under test itself, headless, on 127.0.0.1, in a data folder
// it marked for a test run; the computer that asks is played here by a member that pairs with that Hub as a phone does, with the JavaScript of the protocol (packages/protocol/src). Its commands and its reading of the
// library go over the Hub's own transport. What the other computers reach the Hub by is a door of this script's, so that they can be cut off from it while this member still talks to it.
import {spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {access, mkdir, readFile, rename, rm, writeFile} from 'node:fs/promises';
import {connect, createServer} from 'node:net';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {b64} from '../packages/protocol/src/b64.mjs';
import {generateKeypair, randomBytes} from '../packages/protocol/src/crypto.mjs';
import {openCommand, openSnapshot, sealCommand, verifyEnvelope} from '../packages/protocol/src/envelope.mjs';
import {deviceIdOf} from '../packages/protocol/src/ids.mjs';
import {applyRecord, revokeRecord, unwrapVaultKey, verifyChain} from '../packages/protocol/src/membership.mjs';
import {Replica, requiredReaderVersion, serializeState} from '../packages/protocol/src/model.mjs';
import {parseQr, pairKey, qrText, requestMac, verifyApproval} from '../packages/protocol/src/pairing.mjs';
import {requestHeaders, signRequest, verifyResponse} from '../packages/protocol/src/transport.mjs';
import {connectCDP} from './chromium-cdp-client.mjs';
import {ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
import {killTree, leftOver} from './windows-qa-processes.mjs';

// What keeps a test browser on this computer and Windows Firewall from asking anything (looking for cast devices opens a listener).
export const WINDOWS_OFFLINE = [ONLY_LOCAL_HOSTS, '--disable-component-update', '--media-router=0', '--no-proxy-server'];
export const WINDOWS_FEATURES_OFF = ['MediaRouter', 'DialMediaRouteProvider'];
// Chromium honours the last --disable-features alone: all of them as one.
export function oneFeatureList(args, more = WINDOWS_FEATURES_OFF) {
  const off = new Set(more), out = [];
  for (const arg of args) {
    if (arg.startsWith('--disable-features=')) for (const name of arg.slice('--disable-features='.length).split(',')) off.add(name);
    else out.push(arg);
  }
  return [...out, '--disable-features=' + [...off].join(',')];
}
export const inRun = (data, file) => join(data, 'Crescent Sync QA', file);

async function until(look, why, ms = 60000, step = 200) {
  const deadline = Date.now() + ms;
  for (;;) { const value = await Promise.resolve().then(look).catch(() => undefined); if (value) return value; if (Date.now() > deadline) throw Error('Timed out: ' + why); await pause(step); }
}

// The first start of a data folder, on nothing: the browser marks it as a test run's. Without the mark no sync switch of a test is honoured. `switches`: a QA switch of sync among them.
export async function markDataFolder(binary, data, switches) {
  await mkdir(data, {recursive: true});
  const child = spawn(binary, oneFeatureList(['--user-data-dir=' + data, '--use-mock-keychain', '--headless=new', '--disable-gpu', '--no-first-run', '--no-default-browser-check', '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
    '--disable-background-networking', '--crescent-safe-browsing-proxy=off', '--crescent-config-dir=' + data + '-mark-config', ...WINDOWS_OFFLINE, ...switches, 'about:blank']), {stdio: 'ignore'});
  try {
    await until(() => access(inRun(data, 'mark')).then(() => true), `the browser marked ${data}`);
    await quitByDebugger(child, data);
  } finally {
    await killTree(child, data);
    await rm(data + '-mark-config', {recursive: true, force: true}).catch(() => {});
  }
  for (const file of ['client-trace.jsonl', 'hub-trace.jsonl', 'DevToolsActivePort']) await rm(file === 'DevToolsActivePort' ? join(data, file) : inRun(data, file), {force: true});
}

// Asks a browser to quit and waits for it. False: it did not.
export async function quitByDebugger(child, data, ms = 30000) {
  const exited = new Promise(done => { if (child.exitCode !== null || child.signalCode !== null) done(true); else child.once('exit', () => done(true)); });
  try {
    const [port, path] = (await until(() => readFile(join(data, 'DevToolsActivePort'), 'utf8').then(text => text.includes('\n') && text), 'the debugger', 20000)).trim().split('\n');
    const cdp = await connectCDP(`ws://127.0.0.1:${port}${path}`);
    cdp.send('Browser.close').catch(() => {});
    const done = await Promise.race([exited, pause(ms).then(() => false)]);
    cdp.close();
    return done;
  } catch { return false; }
}

export class WindowsHub {
  // `name`: what the member that asks is called in the library; `space`: the Space of the Hub's own Profile.
  constructor({binary, dir, name = 'Kitchen Mac', space = 'Garden'}) {
    Object.assign(this, {binary, name, spaceName: space, data: join(dir, 'hub-data'), config: join(dir, 'hub-config'), sockets: new Set(), queue: Promise.resolve(), deviceSeq: 0, failed: null});
  }

  async start() {
    const switches = ['--crescent-phone-sync-qa', '--crescent-phone-sync-qa-secrets', '--crescent-phone-sync-qa-edits', '--crescent-phone-sync-qa-state', '--crescent-join-prompt-qa=allow'];
    await markDataFolder(this.binary, this.data, switches);
    await mkdir(join(this.data, 'Default'), {recursive: true});
    await writeFile(join(this.data, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: this.spaceName}]}}}));
    // The Hub's computer shares no open tabs: it says nothing of being able to archive one, and acts on no request. Only the computer under test does.
    await mkdir(join(this.data, 'Crescent Share'), {recursive: true});
    await writeFile(join(this.data, 'Crescent Share', 'share.json'), JSON.stringify({open_tabs: false, name: 'Hub Mini'}));
    this.child = spawn(this.binary, oneFeatureList(['--user-data-dir=' + this.data, '--use-mock-keychain', '--headless=new', '--disable-gpu', '--no-first-run', '--no-default-browser-check', '--disable-background-networking', '--crescent-safe-browsing-proxy=off',
      '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--crescent-config-dir=' + this.config, ...WINDOWS_OFFLINE, ...switches, 'about:blank']), {stdio: 'ignore'});
    await this.edit({op: 'turn-on'});
    await this.edit({op: 'confirm-kit'});
    this.code = await this.newCode();
    await this.#join();
    await this.#openDoor();
  }

  // ---- the Hub's computer, asked by its QA edits ----
  async edit(one) {
    const file = inRun(this.data, 'hub-edits.json'), taken = () => access(file).then(() => false, () => true);
    await until(taken, 'the Hub took the last change', 90000);
    await writeFile(file + '.tmp', JSON.stringify([one]));
    await rename(file + '.tmp', file);
    await until(taken, 'the Hub took ' + one.op, 90000);
  }
  async newCode() {
    const secrets = async () => (await readFile(inRun(this.data, 'hub-secrets.jsonl'), 'utf8').catch(() => '')).split('\n').filter(Boolean).flatMap(line => { try { return [JSON.parse(line)]; } catch { return []; } }).filter(e => e.event === 'pairing-url');
    const before = (await secrets()).length;
    await this.edit({op: 'pair'});
    return (await until(async () => (await secrets())[before], 'the Hub made a pairing code', 90000)).url;
  }
  // A code for another browser, written where that one reads it. Its route is the door, not the Hub's own port.
  async codeFor(data) {
    const payload = parseQr(await this.newCode());
    await writeFile(inRun(data, 'join-code.txt'), qrText({...payload, routes: [{k: 'ip', host: '127.0.0.1', port: this.doorPort}]}));
  }

  // ---- the door ----
  async #openDoor() {
    this.door = createServer(near => {
      const far = connect({host: '127.0.0.1', port: this.hubPort});
      for (const [a, b] of [[near, far], [far, near]]) { this.sockets.add(a); a.on('error', () => b.destroy()); a.on('close', () => { this.sockets.delete(a); b.destroy(); }); a.pipe(b); }
    });
    await new Promise((done, fail) => { this.door.once('error', fail); this.door.listen(this.doorPort ?? 0, '127.0.0.1', done); });
    this.doorPort = this.door.address().port;
  }
  // No other computer reaches the Hub; this member still does.
  async cut() {
    if (!this.door) return;
    const door = this.door, closed = new Promise(done => door.close(done));
    this.door = null;
    for (const socket of this.sockets) socket.destroy();
    await closed;
  }
  async back() { if (!this.door) await this.#openDoor(); }

  // ---- the member that asks ----
  async #request(method, path, body) {
    const text = body === undefined ? '' : JSON.stringify(body), timestamp = Date.now(), nonce = b64(randomBytes(16));
    const signature = signRequest(this.key, {method, path, body: Buffer.from(text), timestamp, nonce, device: this.device});
    const answer = await fetch(`http://127.0.0.1:${this.hubPort}${path}`, {method, headers: requestHeaders({timestamp, nonce, device: this.device}, signature), ...(body === undefined ? {} : {body: text})});
    const bytes = Buffer.from(await answer.arrayBuffer()), proof = answer.headers.get('crescent-hub-signature');
    if (!proof || !verifyResponse(this.hubPublic, {requestSignature: signature, status: answer.status, body: bytes}, proof)) throw Error(`${method} ${path}: an answer the Hub did not sign (${answer.status} ${bytes.toString().slice(0, 200)})`);
    return {status: answer.status, body: JSON.parse(bytes.toString() || '{}')};
  }
  async #join() {
    const payload = parseQr(this.code), secret = Buffer.from(payload.s, 'base64');
    this.hubPublic = Buffer.from(payload.hub, 'base64');
    this.hubPort = payload.routes.find(route => route.host === '127.0.0.1')?.port;
    if (!this.hubPort) throw Error('the code names no Hub on 127.0.0.1: ' + JSON.stringify(payload.routes));
    this.vaultId = payload.vault;
    this.key = generateKeypair();
    this.device = deviceIdOf(this.key.publicKey);
    const request = {v: 2, vault: payload.vault, device: this.device, publicKey: b64(this.key.publicKey), name: this.name, platform: 'windows', nonce: b64(randomBytes(16))};
    const post = await fetch(`http://127.0.0.1:${this.hubPort}/v2/pair/request`, {method: 'POST', body: JSON.stringify({...request, mac: requestMac(pairKey(secret, payload.vault), request)})});
    let response = await post.json();
    if (post.status !== 200) throw Error('the Hub refused to pair: ' + JSON.stringify(response));
    const {pairingId} = response;
    response = await until(async () => {
      if (response.state === 'approved') return response;
      response = await (await fetch(`http://127.0.0.1:${this.hubPort}/v2/pair/status?id=${pairingId}`)).json();
      return response.state === 'approved' && response;
    }, 'the Hub approved the pairing', 90000, 500);
    const {vaultKey, epoch} = verifyApproval({response, secret, vault: payload.vault, hubPublic: this.hubPublic, own: this.key});
    this.keys = new Map([[epoch, vaultKey]]);
    await this.#bootstrap();
  }
  async #bootstrap() {
    const {status, body} = await this.#request('GET', '/v2/bootstrap');
    if (status !== 200) throw Error('bootstrap: ' + JSON.stringify(body));
    this.records = body.membership;
    this.chain = verifyChain(this.records);
    for (const record of this.records) this.#learnKey(record);
    const snapshot = body.snapshot ? {state: openSnapshot({vaultKey: this.keys.get(body.snapshot.keyEpoch), snapshot: body.snapshot}), upTo: body.snapshot.upTo, minReaderVersion: body.snapshot.minReaderVersion} : null;
    this.replica = new Replica(this.device, snapshot, {
      open: envelope => {
        const author = this.chain.members.get(envelope.device);
        if (!author || !verifyEnvelope(envelope, author.publicKey)) throw Object.assign(Error('not signed by a member'), {code: 'BAD_SIGNATURE'});
        return openCommand({vaultKey: this.keys.get(envelope.keyEpoch), envelope, readerVersion: 4});
      },
      onMember: record => {
        if (record.index <= this.chain.index) return;  // (the bootstrap had it)
        this.chain = applyRecord(this.chain, record);
        this.records.push(record);
        this.#learnKey(record);
      },
    });
  }
  #learnKey(record) {
    const wrap = record.type === 'member.add' && record.device === this.device ? record.wrap : record.type === 'member.revoke' ? record.wraps.find(w => w.device === this.device)?.wrap : null;
    if (wrap) this.keys.set(record.epoch, unwrapVaultKey({vault: this.vaultId, epoch: record.epoch, device: this.device, key: this.key, wrap}));
  }
  async #pull() {
    for (;;) {
      const {status, body} = await this.#request('GET', `/v2/ops?after=${this.replica.cursor}&limit=1000`);
      if (status === 410) { await this.#bootstrap(); continue; }
      if (status !== 200) throw Error('pull: ' + JSON.stringify(body));
      this.replica.remote(body.entries);
      if (this.replica.blocked) throw Error('the journal could not be read: ' + JSON.stringify(this.replica.blocked));
      for (const entry of body.entries) if (entry.kind === 'op' && entry.envelope.device === this.device) this.deviceSeq = Math.max(this.deviceSeq, entry.envelope.deviceSeq);
      if (this.replica.cursor >= body.head || !body.entries.length) break;
    }
    await this.#request('POST', '/v2/ack', {seq: this.replica.cursor});
  }
  // One thing at a time, in the order asked: a command sent before the library is read is in what is read.
  #then(work) {
    const done = this.queue.then(work);
    this.queue = done.catch(error => { this.failed ??= error; });
    return done;
  }
  command(ops) {
    return this.#then(async () => {
      await this.#pull();
      const id = randomUUID(), command = {v: 2, id, actor: {type: 'user', name: 'archive-request'}, cause: id, at: Date.now(), ops};
      const envelope = sealCommand({vaultKey: this.keys.get(this.chain.epoch), vault: this.vaultId, device: this.device, key: this.key, deviceSeq: this.deviceSeq + 1, keyEpoch: this.chain.epoch, baseSeq: this.replica.cursor,
        minReaderVersion: requiredReaderVersion(command), command});
      const {status, body} = await this.#request('POST', '/v2/ops', envelope);
      if (status !== 200) throw Error('the Hub refused a command: ' + status + ' ' + JSON.stringify(body));
      this.deviceSeq++;
    }).catch(error => { console.log('     the member that asks: ' + error.message); });
  }
  vault() {
    return this.#then(async () => {
      if (this.failed) { const error = this.failed; this.failed = null; throw error; }
      await this.#pull();
      const state = serializeState(this.replica.view());
      return {nodes: state.nodes, settings: Object.fromEntries(Object.entries(state.collections.settings ?? {}).map(([k, r]) => [k, r.value]))};
    });
  }
  // A device is removed from the library (the dev Hub's `revoke`).
  revoke(target) {
    return this.#then(async () => {
      await this.#pull();
      const newEpoch = this.chain.epoch + 1, newVaultKey = randomBytes(32);
      const remaining = [...this.chain.members].filter(([device, member]) => member.active && device !== target).map(([device, member]) => ({device, publicKey: member.publicKey}));
      const record = revokeRecord({vault: this.vaultId, prev: this.records.at(-1), index: this.records.length + 1, newEpoch, signerKey: this.key, device: target, remaining, newVaultKey});
      const {status, body} = await this.#request('POST', '/v2/members', record);
      if (status !== 200) throw Error('the Hub refused the removal: ' + status + ' ' + JSON.stringify(body));
    });
  }

  async quit() {
    await this.cut();
    if (!this.child) return;
    const child = this.child;
    this.child = null;
    await quitByDebugger(child, this.data, 20000);
    await killTree(child, this.data);
    await leftOver(this.data, 5000);
  }
}
