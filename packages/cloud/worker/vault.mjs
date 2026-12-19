// Copyright 2026 Crescent Authors. MIT License.
import { DurableObject } from 'cloudflare:workers';
import { Buffer } from 'node:buffer';
import { b64, unb64 } from '../../protocol/src/b64.mjs';
import { encode, encodeBytes, parse } from '../../protocol/src/cjson.mjs';
import { generateKeypair, verify } from '../../protocol/src/crypto.mjs';
import { checkSnapshot, MAX_ENVELOPE_BYTES, ProtocolError, verifySnapshot } from '../../protocol/src/envelope.mjs';
import { verifyHostingReceiptAuthorities } from '../../protocol/src/hosting-transfer.mjs';
import { deviceIdOf } from '../../protocol/src/ids.mjs';
import { applyRecord, checkRecordShape, recordHash } from '../../protocol/src/membership.mjs';
import { MAX_BLOB_BYTES } from '../../protocol/src/refhub.mjs';
import { PROTOCOL, verifyRequest } from '../../protocol/src/transport.mjs';
import { PLANS } from '../plans.mjs';
import { openJournal } from './journal.mjs';
import { recordRetirement, VaultObjects } from './objects.mjs';
import { accountHashOf, HOSTING_BLOB, HostedTransfer, OPEN } from './hosting.mjs';
import { checkSweepReport, FileSweep, MAX_SWEEP_HTTP } from './sweep.mjs';
import {
  acceptsCompletedBody, answered, authenticate, fail, MAX_TRANSFER_MS, proofHeaders, readBody, RETIRED_SIGNATURE_MS,
  RETIREMENT_WINDOW_MS, route, signed, unsigned,
} from './transport.mjs';

const MiB = 1024 * 1024;
const MAX_CHECKPOINT_HTTP = 48 * MiB;
const MEMBERSHIP_HTTP = 32 * 1024;
// The provider limits SQLite to 10 GB. Keep headroom for WAL/indexes,
// membership history, and accepting a checkpoint that can compact the tail.
const MAX_JOURNAL_BYTES = 8_000_000_000;
const BLOB_PATH = /^\/v2\/blob\/([0-9a-f]{64})$/;
const EMPTY = Buffer.alloc(0);
const CLOSE_JSON = Buffer.from('}');
const paid = (account, now) => account.state === 'active' && account.paid_through > now;
// Routes about one move, not about the live hosting: they answer after its retirement, its purge and account erasure, to
// the original computer only (#moveScoped).
const MOVE_SCOPED = new Set(['/v2/hosting/switch', '/v2/hosting/outcome', '/v2/hosting/acknowledge']);
const integer = (params, name, fallback) => {
  const value = params.get(name);
  if (value === null) return fallback;
  return /^\d{1,16}$/.test(value) ? Number(value) : NaN;
};

function bodyLimit(method, path) {
  if (method === 'GET' || method === 'DELETE') return 0;
  if (path === '/v2/snapshot' || path === '/v2/recover' ||
      ['/v2/hosting/prepare', '/v2/hosting/preflight'].includes(path)) return MAX_CHECKPOINT_HTTP;
  if (path === '/v2/ops/batch') return MiB;
  if (path === '/v2/ops') return MAX_ENVELOPE_BYTES;
  if (path === '/v2/sweep') return MAX_SWEEP_HTTP;
  if (BLOB_PATH.test(path) || HOSTING_BLOB.test(path)) return MAX_BLOB_BYTES;
  return MEMBERSHIP_HTTP;
}

export class HostedVault extends DurableObject {
  #store;
  #objects;
  #transfer;
  #sweep;
  #refs = new WeakMap();
  #waiters = new Set();
  #reservedBytes = 0;
  #requests = 0;

  initialize() {
    if (this.#store) return;
    this.#store = openJournal(this.ctx.storage, (snapshot) => {
      const ref = this.#refs.get(snapshot);
      if (!ref) throw new Error('snapshot bytes were not staged');
      return JSON.stringify(ref);
    });
    this.#objects = new VaultObjects(this.ctx, this.env.FILES, this.#store);
    this.#transfer = new HostedTransfer({ store: this.#store, objects: this.#objects, refs: this.#refs,
      account: () => this.account() });
    this.#sweep = new FileSweep(this.#store);
  }

  account() {
    if (!this.#store) {
      const exists = this.ctx.storage.sql.exec(
        "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'hosted_account'",
      ).toArray().length > 0;
      if (!exists) return null;
      this.initialize();
    }
    return this.#store.one('SELECT * FROM hosted_account WHERE id = 1');
  }

  // Hosting generations. Crescent Cloud can host a vault again after its copy was retired: the vault moved to one of the
  // account's computers when a plan ended, and the account pays again (the accounts service's hosting generation, 1 the
  // first time). This Durable Object stays the vault's one object, so the public routes and discovery stay as they are.
  // The tombstone (hosted_retirement) holds the newest retired generation, and every older one is retired with it. A
  // private call names its generation, 1 when it names none, and reaches only the hosting of that generation: one the
  // tombstone covers answers as a retired vault (VAULT_RETIRED, NOT_FOUND, UNAUTHORIZED), an old retirement answers ok
  // without touching the newer hosting, and a newer one than the live hosting answers GENERATION_CONFLICT. Without a live
  // hosting only the next generation, the one after the tombstone's, can be booked, cancelled or retired. It starts only
  // through a move to Crescent Cloud, only once nothing of the retired hosting is left (RETIREMENT_PENDING until then,
  // see alarm), and only from the receipt the vault left with (#startFrom). The two generations never share a row, an R2
  // object, a request nonce or a signed request: the newer one refuses every request signed before the retirement and
  // starts only after any of them could pass (transport.mjs, RETIREMENT_WINDOW_MS), and a request goes on only while the
  // hosting it reached is the live one (#gone).

  // The newest retired generation, the last retired hosting's key, receipt and retirement time, and whether anything of
  // it is left. Read from storage, which opens first: a call that is the first after a restart sees the tombstone too.
  #tombstone() {
    this.account();
    return this.#store?.one(`SELECT account_hash, generation, hub_key, receipt, replay_until, retired_at, cleared
      FROM hosted_retirement WHERE id = 1`);
  }

  // The generation that can start when no hosting is live: the one after the newest retired, else the first.
  #next() {
    return (this.#tombstone()?.generation ?? 0) + 1;
  }

  // The tombstone, unless a newer hosting is live. Every public route and private call answers as for a retired vault then.
  #retired() {
    const account = this.account();
    const tombstone = this.#tombstone();
    if (!tombstone) return null;
    return account && account.generation > tombstone.generation ? null : tombstone;
  }

  // The live hosting, when it is the one a private call names.
  #hosting(accountId, vault, generation) {
    const account = this.account();
    return account && !this.#retired() && account.account === accountId && account.vault === vault &&
      account.generation === generation ? account : null;
  }

  // Whether the hosting a signed request reached is not the live one any more. A request is about the hosting it reached:
  // after each await (its body, R2, a long poll, the queue of file operations) it goes on only while that hosting is
  // live. That hosting can be retired meanwhile, and a newer generation made after it.
  #gone(hosting) {
    const account = this.account();
    return !account || Boolean(this.#retired()) || account.generation !== hosting.generation;
  }

  // A newer hosting waits until nothing of the retired one is left, which the alarm sees to. Keep it running.
  async #continuePurge() {
    await this.#objects.arm(Date.now() + 1_000);
  }

  // This RPC is only reachable through the Durable Object namespace, which is private to the Worker.
  provision(input) {
    this.initialize();
    return this.#store.atomic(() => this.#provision(input));
  }

  // Provisioning names its generation. One the tombstone covers stays retired, so a stale provisioning request can never
  // reopen it. Only the next generation can start: a later one would leave the accounts service's booking of the next
  // one with no hosting to make. A newer one after a retirement is made only by a move to Crescent Cloud that brings
  // the vault's chain and receipts: provisioned empty, it could be given a second vault.create for the same vault ID.
  #provision({ accountId, vault, founder, entitlement, generation = 1 }, startFrom) {
    const tombstone = this.#tombstone();
    if (tombstone && generation <= tombstone.generation) return fail('VAULT_RETIRED');
    const current = this.account();
    if (current && !this.#retired()) {
      if (current.account !== accountId || current.vault !== vault || current.founder !== founder)
        return fail('VAULT_BINDING_CONFLICT');
      if (current.generation !== generation) return fail('GENERATION_CONFLICT');
      const updated = this.#update(current, entitlement);
      if (!updated.ok) return updated;
      return { ok: true, vault, hubPublicKey: current.public_key };
    }
    if (generation !== this.#next()) return fail('GENERATION_CONFLICT');
    let anchor = null;
    if (tombstone) {
      if (!startFrom) return fail('VAULT_RETIRED');
      if (tombstone.account_hash !== accountHashOf(accountId)) return fail('VAULT_BINDING_CONFLICT');
      if (!tombstone.cleared || current) return fail('RETIREMENT_PENDING');
      anchor = startFrom(tombstone);
      if (!anchor) return fail('UNAUTHORIZED');
    }
    // A new hosting gets a new transport key: the accounts service publishes it, and clients pin it from the receipt.
    const key = generateKeypair();
    const hubPublicKey = b64(key.publicKey);
    this.#store.query(`INSERT INTO hosted_account (id, account, vault, founder, private_key, public_key,
      revision, plan, interval, state, paid_through, generation) VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
      accountId, vault, founder, b64(key.privateKey), hubPublicKey,
      entitlement.revision, entitlement.plan, entitlement.interval, entitlement.state, entitlement.paidThrough, generation);
    if (anchor) this.#transfer.startFrom(anchor);
    return { ok: true, vault, hubPublicKey };
  }

  // A new hosting starts from the receipt the vault left with: the last host.transfer receipt the accounts service
  // published for it (previousReceipt). Both transport authorities' signatures must hold, and it must name the computer
  // that books this move as its destination: that Hub alone may upload. When the tombstone knows the hosting it retired,
  // the receipt must be the one that hosting accepted last, and must not name that hosting itself as the Hub: a vault
  // retired while Crescent Cloud was its Hub, or before it ever moved, has no computer to come back from. (The tombstone
  // of a vault retired before it was ever provisioned knows neither.) The member's consent is checked against the chain the upload brings, which continues the receipt's chain (hosting.mjs, #incomingExpect).
  #startFrom({ vault, source, previousReceipt }, tombstone) {
    if (!previousReceipt || typeof previousReceipt !== 'object' || Array.isArray(previousReceipt)) return null;
    try {
      verifyHostingReceiptAuthorities(previousReceipt);
      const anchor = parse(encode(previousReceipt));
      if (anchor.payload.vault !== vault || anchor.payload.destination !== source) return null;
      if (tombstone?.hub_key && (tombstone.receipt !== encode(anchor) || anchor.payload.destination === tombstone.hub_key))
        return null;
      return anchor;
    } catch (error) {
      if (error instanceof ProtocolError) return null;
      throw error;
    }
  }

  // A device of the account asks to join: the members that are connected look at the accounts service's requests now. It
  // says nothing about the device, and letting it in is still a member's signed record.
  announceJoin(accountId, vault, generation = 1) {
    if (!this.#hosting(accountId, vault, generation)) return fail('NOT_FOUND');
    this.#tell('joining');
    return { ok: true };
  }

  updateEntitlement(accountId, vault, entitlement, generation = 1) {
    const current = this.#hosting(accountId, vault, generation);
    if (!current) return fail('NOT_FOUND');
    return this.#store.atomic(() => this.#update(current, entitlement));
  }

  // A move id names one booking forever. Once it has an outcome it is answered that, before any check of the hosting or
  // the generation: MOVE_CANCELLED if it was refused (also when the stop came before its booking, or the hosting it named
  // is gone), MOVE_FINISHED with the outcome if it committed. Neither provisions anything.
  async prepareTransfer(input) {
    this.initialize();
    const { accountId, vault, generation = 1 } = input;
    const answer = this.#store.atomic(() => {
      const finished = this.#transfer.outcome(input.moveId);
      if (finished) {
        if (!this.#transfer.belongs(finished, accountId, vault)) return fail('NOT_FOUND');
        return finished.result === 'refused' ? fail('MOVE_CANCELLED')
          : { ...fail('MOVE_FINISHED'), outcome: this.#transfer.view(finished) };
      }
      if (input.direction === 'to-cloud') {
        const provisioned = this.#provision(input, (tombstone) => this.#startFrom(input, tombstone));
        if (!provisioned.ok) return provisioned;
      }
      const account = this.#hosting(accountId, vault, generation);
      if (!account) return fail(generation <= (this.#tombstone()?.generation ?? 0) ? 'VAULT_RETIRED' : 'NOT_FOUND');
      return this.#transfer.reserve(input, account);
    });
    if (answer.error === 'RETIREMENT_PENDING') await this.#continuePurge();
    return answer;
  }

  // The private calls about one move (hosting.mjs). stop closes a move unless it already ended, and answers its terminal
  // outcome: the first terminal transaction wins, so a stop after the switch or the activation answers committed. A stop
  // for a move id this hosting has no booking for, before its booking arrived or for a hosting that is gone, refuses
  // that move id for good (fence). It runs in the queue of file operations, as activation does.
  async stop({ accountId, vault, generation = 1, moveId, direction, reason }) {
    this.initialize();
    const answer = await this.#objects.run(async () => {
      await this.#objects.schedule();
      return this.#store.atomic(() => {
        const accountHash = accountHashOf(accountId);
        const finished = this.#transfer.outcome(moveId);
        if (finished) return this.#transfer.belongs(finished, accountId, vault) && finished.direction === direction
          ? { ok: true, outcome: this.#transfer.view(finished) } : fail('NOT_FOUND');
        const live = this.#live();
        const tombstone = this.#tombstone();
        if (live ? live.account !== accountId || live.vault !== vault : tombstone && tombstone.account_hash !== accountHash)
          return fail('NOT_FOUND');
        if (generation > (live ? live.generation : this.#next())) return fail('GENERATION_CONFLICT');
        const booking = live && this.#transfer.registration();
        if (booking?.move_id === moveId && OPEN.has(booking.state)) {
          // Only a stop that names the move as booked closes it; one naming another generation fences nothing.
          if (booking.direction !== direction || live.generation !== generation) return fail('NOT_FOUND');
          return { ok: true, outcome: this.#transfer.close(booking, reason), closed: true };
        }
        return { ok: true, outcome: this.#transfer.fence({ accountHash, vault, generation, moveId, direction, reason }) };
      });
    });
    if (!answer.closed) return answer;
    this.#change();
    return { ok: true, outcome: answer.outcome };
  }

  // A move's outcome by its id alone: it outlives later bookings, its hosting's retirement and purge, and the account.
  outcome({ accountId, vault, moveId }) {
    if (!this.#opened()) return fail('NOT_FOUND');
    this.#closeStalled();
    return this.#store.atomic(() => {
      const live = this.#live();
      const finished = this.#transfer.outcome(moveId);
      if (finished) return this.#transfer.belongs(finished, accountId, vault)
        ? { ok: true, outcome: this.#transfer.view(finished) } : fail('NOT_FOUND');
      const booking = this.#open(moveId);
      return booking && live.account === accountId && live.vault === vault
        ? { ok: true, outcome: this.#transfer.openView(booking, live.generation) } : fail('NOT_FOUND');
    });
  }

  // The accounts service recorded a move's outcome. Its evidence stays until the computer acknowledged it too.
  ack({ accountId, vault, moveId }) {
    if (!this.#opened()) return fail('NOT_FOUND');
    return this.#store.atomic(() => {
      const finished = this.#transfer.outcome(moveId);
      if (!finished) return fail(this.#open(moveId) ? 'NOT_READY' : 'NOT_FOUND');
      if (!this.#transfer.belongs(finished, accountId, vault)) return fail('NOT_FOUND');
      this.#transfer.acknowledge(moveId, 'recorded');
      return { ok: true };
    });
  }

  #opened() {
    this.account();
    return Boolean(this.#store);
  }

  #live() {
    const account = this.account();
    return account && !this.#retired() ? account : null;
  }

  // Closes a move home paused past its deadline, in a transaction of its own (hosting.mjs, closeStalled), and tells the
  // members that Cloud serves again.
  #closeStalled() {
    if (!this.#live()) return;
    if (this.#store.atomic(() => this.#transfer.closeStalled(Date.now())).closed) this.#change();
  }

  // The live hosting's open booking, if it is the move named.
  #open(moveId) {
    const booking = this.#live() && this.#transfer.registration();
    return booking?.move_id === moveId && OPEN.has(booking.state) ? booking : null;
  }

  verifyMoveMember({ accountId, vault, moveId, installation, sourcePublicKey, destinationPublicKey, device, proof, generation = 1 }) {
    const account = this.#hosting(accountId, vault, generation);
    const denied = fail('UNAUTHORIZED');
    if (!account || account.public_key !== sourcePublicKey) return denied;
    const phase = this.#transfer.state()?.phase;
    if (phase && phase !== 'active' && (phase !== 'paused' || this.#transfer.registration()?.move_id !== moveId)) return denied;
    const member = this.#store.hub.memberForAuthentication(device);
    if (!member?.active || member.role !== 'member') return denied;
    const challenge = Buffer.concat([Buffer.from('crescent/v2/hosted-move\0'), encodeBytes({
      account: accountId, destination: destinationPublicKey, device, installation, moveId, source: sourcePublicKey, vault,
    })]);
    return verify(member.publicKey, challenge, unb64(proof, { exact: 64 })) ? { ok: true } : denied;
  }

  // Retiring a generation retires every older one, and a retired generation never serves again. Storage opens first, and
  // the tombstone, the live hosting and the generation are read in the transaction that changes them: a stale retry of
  // an older generation's retirement, also the first call after a restart, never lowers the tombstone or reaches the
  // hosting that replaced it. The answer, in this order:
  // - NOT_FOUND: another account or vault than the live hosting's, or than the tombstone's.
  // - GENERATION_CONFLICT: a newer generation than the live one, or with no live hosting than the next one: it has not
  //   started, so its retirement is not this hosting's.
  // - reason 'moved' (with moveId): ok only if this generation left with that move: Sync's outcome of the move is a
  //   committed move home of this account, vault and generation. Its switch recorded the retirement already (#switch);
  //   this changes nothing. Otherwise VAULT_NOT_MOVED, for every generation: a hosting's phase or receipt, inherited by a
  //   newer hosting, never counts.
  // - reason 'purge' (the day-90 deletion of an unmoved vault, or the account's erasure): the live generation closes any
  //   open move inside Sync, in the transaction that retires it (hosting.mjs, close). With no live hosting, the next
  //   generation (booked, not provisioned yet) is retired before it starts. An older generation is retired already: ok.
  // A retry while the retired hosting's purge has not finished arms the purge again, in case the arm after the
  // retirement's commit never ran.
  async retire(accountId, vault, generation = 1, reason, moveId) {
    this.initialize();
    if (reason === 'purge') await this.#objects.schedule();
    const answer = this.#store.atomic(() => this.#retire(accountId, vault, generation, reason, moveId));
    if (!answer.ok) return answer;
    if (answer.retired) await this.#afterRetire();
    else if (answer.purging) await this.#continuePurge();
    return { ok: true };
  }

  #retire(accountId, vault, generation, reason, moveId) {
    const accountHash = accountHashOf(accountId);
    const tombstone = this.#tombstone();
    const live = this.#live();
    if (tombstone && tombstone.account_hash !== accountHash) return fail('NOT_FOUND');
    if (live && (live.account !== accountId || live.vault !== vault)) return fail('NOT_FOUND');
    if (generation > (live ? live.generation : this.#next())) return fail('GENERATION_CONFLICT');
    const retried = { ok: true, purging: Boolean(!live && tombstone && !tombstone.cleared) };
    if (reason === 'moved') {
      const left = this.#transfer.outcome(moveId);
      return left && this.#transfer.belongs(left, accountId, vault) && left.generation === generation &&
        left.direction === 'to-personal' && left.result === 'committed' ? retried : fail('VAULT_NOT_MOVED');
    }
    if (live?.generation === generation) {
      const booking = this.#transfer.registration();
      if (booking && OPEN.has(booking.state)) this.#transfer.close(booking, 'purge');
      this.#recordRetirement(live, accountHash, generation, { receipt: this.#transfer.state()?.receipt ?? null });
      return { ok: true, retired: true };
    }
    if (!live && generation === this.#next()) {
      // The accounts service can retire a reserved vault, or a booked next hosting, before provisioning starts. The key,
      // receipt and retirement time stay those of the last hosting retired.
      this.#recordRetirement(null, accountHash, generation, {});
      return { ok: true, retired: true };
    }
    return retried;
  }

  // The tombstone keeps the retired hosting's key, the receipt it left with (the anchor of any later hosting, #startFrom),
  // and when it was retired: a later hosting refuses the requests signed before then, and starts only once neither those
  // nor any request whose nonce the purge takes could still pass (replay_until). It only ever goes up: an older or equal
  // generation never replaces it. Retiring a booked next generation (no live hosting) keeps the last retired hosting's
  // unfinished purge as it is (objects.mjs, recordRetirement). Call inside a transaction.
  #recordRetirement(live, accountHash, generation, { receipt = null }, now = Date.now()) {
    recordRetirement(this.#store, { accountHash, generation, hubKey: live?.public_key ?? null, receipt,
      replayFrom: live ? now + RETIREMENT_WINDOW_MS : 0, now });
  }

  // After a retirement commits: its sockets close, its long polls end, and its purge starts.
  async #afterRetire() {
    for (const socket of this.ctx.getWebSockets()) {
      if (socket.readyState !== WebSocket.READY_STATE_OPEN) continue;
      try {
        socket.send('revoked');
        socket.close(1008, 'Vault retired');
      } catch {
        // The client may have already gone offline.
      }
    }
    for (const wake of this.#waiters) wake();
    this.initialize();
    await this.#objects.arm(Date.now() + 1_000);
    await this.ctx.storage.sync();
  }

  #update(current, next) {
    if (current.revision > next.revision) return { ok: true, applied: false };
    if (current.revision === next.revision) {
      const identical = current.plan === next.plan && current.interval === next.interval &&
        current.state === next.state && current.paid_through === next.paidThrough;
      return identical ? { ok: true, applied: false } : fail('BILLING_REVISION_CONFLICT');
    }
    this.#store.query('UPDATE hosted_account SET revision=?, plan=?, interval=?, state=?, paid_through=? WHERE id=1',
      next.revision, next.plan, next.interval, next.state, next.paidThrough);
    return { ok: true, applied: true };
  }

  #recorded(record) {
    const row = this.#store.one('SELECT seq, body FROM records WHERE idx = ?', record.index);
    return row?.body === encode(record)
      ? { ok: true, seq: row.seq, epoch: record.epoch, duplicate: true }
      : null;
  }

  #creationKey(account, proof, record) {
    try {
      checkRecordShape(record);
      if (record.type !== 'vault.create' || record.vault !== account.vault ||
          record.device !== account.founder || record.signer !== proof.device) return null;
      applyRecord(null, record);
      return unb64(record.publicKey, { exact: 65 });
    } catch (error) {
      if (error instanceof ProtocolError) return null;
      throw error;
    }
  }

  #admit(hosting, member, { ordinary = true, write = false, mutate = write, addedBytes = 0 } = {}) {
    if (this.#gone(hosting)) return fail('NOT_FOUND');
    if (!member?.active) return fail('DEVICE_REVOKED');
    if (ordinary && member.role !== 'member') return fail('UNAUTHORIZED');
    const fenced = mutate && this.#transfer.writeRefusal();
    if (fenced) return fenced;
    const account = this.account();
    if (write && !paid(account, Date.now())) return fail('ENTITLEMENT_INACTIVE');
    if (addedBytes && this.#store.usage() + addedBytes > PLANS[account.plan].bytes) return fail('STORAGE_FULL');
    return null;
  }

  // A sweep is admitted as PUT /v2/blob is: never while the vault is lapsed or refuses writes, because then no member
  // could put a file back and files would age that nobody can renew. Never while a move of the vault is under way in
  // any state, registered, paused or staged (MOVING).
  #sweepAdmission(hosting, member) {
    if (this.#transfer.underWay()) return this.#admit(hosting, member) ?? fail('MOVING');
    return this.#admit(hosting, member, { write: true });
  }

  #snapshotAdmission(hosting, member, snapshot) {
    const denied = this.#admit(hosting, member, { mutate: true });
    if (denied) return denied;
    return paid(this.account(), Date.now()) || this.#transfer.allowsExportCheckpoint(snapshot)
      ? null : fail('ENTITLEMENT_INACTIVE');
  }

  #quotaWrite(call, { compact = false } = {}) {
    return this.#store.atomic(() => {
      const account = this.account();
      const ceiling = Math.max(PLANS[account.plan].bytes, this.#store.usage());
      const result = call();
      if (!result.ok) return result;
      const fits = () => this.#store.usage() <= ceiling && this.#store.journalBytes() <= MAX_JOURNAL_BYTES;
      if (compact || !fits()) this.#store.hub.compact(Date.now());
      return fits() ? result : fail('STORAGE_FULL');
    });
  }

  #membership(device, record) {
    checkRecordShape(record);
    if (record.signer !== device || record.type === 'vault.create') return fail('UNAUTHORIZED');
    return this.#store.atomic(() => {
      const previous = this.#recorded(record);
      if (previous) return previous;
      const account = this.account();
      // While lapsed: revocations, and only for the member taking the vault home, a Recovery Kit when the vault has none
      // (every transfer needs one). No ordinary seat is added. A lost member is replaced with the Kit (#recovery).
      const repair = record.type === 'member.add' && record.role === 'recovery' && this.#transfer.allowsRecoveryRepair(device);
      if (record.type !== 'member.revoke' && !repair && !paid(account, Date.now())) return fail('ENTITLEMENT_INACTIVE');
      const result = this.#store.hub.appendMember(record, Date.now());
      if (result.ok && record.type === 'member.add' && record.role === 'member' &&
          this.#store.seats() > PLANS[account.plan].devices) return fail('DEVICE_LIMIT');
      return result;
    });
  }

  #change(revoked) {
    if (revoked) {
      for (const socket of this.ctx.getWebSockets(revoked)) {
        if (socket.readyState !== WebSocket.READY_STATE_OPEN) continue;
        try {
          socket.send('revoked');
          socket.close(1008, 'Device revoked');
        } catch {
          // A peer can disconnect independently of the committed membership change.
        }
      }
    }
    this.#tell('changed', revoked);
    for (const wake of this.#waiters) wake();
  }

  #tell(hint, except) {
    for (const socket of this.ctx.getWebSockets()) {
      if (socket.readyState !== WebSocket.READY_STATE_OPEN || (except && this.ctx.getTags(socket).includes(except))) continue;
      try {
        socket.send(hint);
      } catch {
        // Hints can be missed. The next authoritative pull supplies the journal.
      }
    }
  }

  #wait(seconds) {
    if (this.#waiters.size >= 128) return Promise.resolve();
    return new Promise((resolve) => {
      const wake = () => {
        clearTimeout(timer);
        this.#waiters.delete(wake);
        resolve();
      };
      const timer = setTimeout(wake, 1000 * seconds);
      this.#waiters.add(wake);
    });
  }

  async #recovery(hosting, device, { record, revoke, checkpoint } = {}) {
    const { hub } = this.#store;
    checkRecordShape(record);
    checkRecordShape(revoke);
    checkSnapshot(checkpoint);
    if (record.signer !== device || record.type !== 'member.add' || record.role !== 'member' ||
        revoke.type !== 'member.revoke' || revoke.signer !== record.device || revoke.device === record.device ||
        revoke.vault !== record.vault || revoke.index !== record.index + 1 || revoke.prev !== recordHash(record))
      return fail('BAD_MEMBERSHIP');
    if (checkpoint.device !== record.device || !verifySnapshot(checkpoint, unb64(record.publicKey, { exact: 65 })))
      return fail('BAD_SIGNATURE');
    return this.#objects.run(async () => {
      if (this.#gone(hosting)) return fail('NOT_FOUND');
      const member = hub.memberForAuthentication(device);
      if (!member?.active) return fail('DEVICE_REVOKED');
      if (member.role !== 'recovery') return fail('UNAUTHORIZED');
      // A retry is answered as done only once the revocation and a checkpoint covering it are stored (sql-hub.mjs). When
      // the checkpoint committed is this retry's own and its R2 object is missing or unreadable, the retry's bytes repair
      // it first, as an exact PUT /v2/snapshot retry does (objects.mjs, checkpointWrite), so "done" means the
      // replacement can bootstrap. A newer checkpoint that covers the revocation is never replaced. The repair changes
      // no logical state (the same bytes), so it is made also while the vault is lapsed.
      if (this.#recorded(record)) {
        return this.#objects.checkpointWrite(checkpoint, this.#refs, () => this.#gone(hosting) ? fail('NOT_FOUND') :
          hub.replacedMember(record, revoke) ?? fail('UNAVAILABLE'), { repairOnly: true });
      }
      return this.#objects.checkpointWrite(checkpoint, this.#refs, () =>
        this.#gone(hosting) ? fail('NOT_FOUND') : hub.replaceMember(record, revoke, checkpoint, Date.now()));
    });
  }

  async #readCheckpoint(hosting, device, path, respond) {
    return this.#objects.run(async () => {
      if (this.#gone(hosting)) return respond(fail('NOT_FOUND'));
      const result = this.#store.atomic(() => this.#store.hub.bootstrap(device, Date.now()),
        { readOnly: !paid(this.account(), Date.now()) });
      if (!result.ok) return respond(result);
      if (!result.snapshot) return respond(path === '/v2/snapshot' ? fail('NOT_FOUND') : result);
      const { ok, snapshot, ...details } = result;
      const bytes = await this.#objects.read(snapshot);
      if (this.#gone(hosting)) return respond(fail('NOT_FOUND'));
      if (!this.#store.hub.memberForAuthentication(device)?.active) return respond(fail('DEVICE_REVOKED'));
      if (!bytes) return respond(fail('UNAVAILABLE'));
      const prefix = Buffer.from(JSON.stringify(details).slice(0, -1) + ',"snapshot":');
      const raw = path === '/v2/snapshot' ? bytes : Buffer.concat([prefix, bytes, CLOSE_JSON]);
      return respond({ ok }, { raw, rawType: 'application/json' });
    });
  }

  async fetch(request) {
    const url = new URL(request.url);
    const target = route(url);
    const account = this.account();
    const method = request.method;
    if (target && method === 'POST' && MOVE_SCOPED.has(target.path)) {
      return this.#store ? this.#moveScoped(target, request, url, Date.now()) : unsigned(404, 'NOT_FOUND');
    }
    if (!target || !account || this.#retired() || target.vault !== account.vault) return unsigned(404, 'NOT_FOUND');
    const { path } = target;
    if (path === '/v2/hello' && method === 'GET') {
      // This compatibility endpoint advertises the key. The account discovery response pins it.
      return Response.json({
        v: 2, protocol: PROTOCOL, time: Date.now(),
        hub: { device: deviceIdOf(unb64(account.public_key)), publicKey: account.public_key, software: 'Crescent Cloud' },
      }, { headers: { 'Cache-Control': 'no-store' } });
    }
    const arrived = Date.now();
    const proof = proofHeaders(request, url, arrived);
    if (!proof) return unsigned(401, 'UNAUTHORIZED');
    return this.#admitted({ request, proof, arrived, account, path, url });
  }

  // POST switch {ready}, outcome {moveId} and acknowledge {moveId}: signed by the computer's own transport key, the pin
  // its booking gave it (an upload's source, a move home's destination), with Crescent-Device its device id. They are
  // idempotent, so no nonce is kept, and they answer unsigned (transport.mjs, answered).
  async #moveScoped(target, request, url, arrived) {
    return this.#reserved(MEMBERSHIP_HTTP, async () => {
      const proof = proofHeaders(request, url, arrived);
      if (!proof) return unsigned(401, 'UNAUTHORIZED');
      let body;
      try {
        body = await readBody(request, MEMBERSHIP_HTTP);
      } catch {
        // A body that stalled or broke off: the client sends the same request again (UNAVAILABLE is retried, SPEC 10.5).
        return unsigned(503, 'UNAVAILABLE');
      }
      if (!body) return unsigned(413, 'TOO_LARGE');
      let input;
      try {
        input = parse(body);
      } catch {
        return unsigned(400, 'BAD_REQUEST');
      }
      const operation = target.path.slice('/v2/hosting/'.length);
      const moveId = operation === 'switch' ? input?.ready?.payload?.moveId : input?.moveId;
      if (typeof moveId !== 'string') return unsigned(400, 'BAD_REQUEST');
      const finished = this.#transfer.outcome(moveId);
      const booking = !finished && this.#live()?.vault === target.vault && this.#open(moveId);
      const computer = finished ? this.#transfer.belongs(finished, null, target.vault) && finished.computer :
        booking && (booking.direction === 'to-cloud' ? booking.source : booking.destination);
      if (!computer) return unsigned(404, 'NOT_FOUND');
      const key = unb64(computer, { exact: 65 });
      if (proof.device !== deviceIdOf(key) || !acceptsCompletedBody(proof, arrived, Date.now(), false) ||
          !verifyRequest(key, { ...proof, body }, proof.signature)) return unsigned(401, 'UNAUTHORIZED');
      try {
        if (operation === 'switch') return answered(await this.#switch(input.ready));
        this.#closeStalled();
        return answered(this.#store.atomic(() => {
          const row = this.#transfer.outcome(moveId);
          if (operation === 'acknowledge') {
            if (!row) return fail('NOT_READY');
            this.#transfer.acknowledge(moveId, 'acknowledged');
            return { ok: true };
          }
          if (row) return { ok: true, outcome: this.#transfer.view(row) };
          const open = this.#open(moveId);
          return open ? { ok: true, outcome: this.#transfer.openView(open, this.account().generation) } : fail('NOT_FOUND');
        }));
      } catch (error) {
        return answered(fail(error instanceof ProtocolError ? error.code : 'UNAVAILABLE'));
      }
    });
  }

  // Move home, the switch (hosting.mjs, switch). The receipt, the move's committed outcome and the hosting's retirement
  // commit in one transaction: the switch is what confirms the move, and every move home retires Cloud's copy. A retry
  // answers the stored receipt, also after the retirement and its purge. A pause past its deadline is closed instead.
  async #switch(ready) {
    const moveId = ready?.payload?.moveId;
    // Once both sides acknowledged the outcome its evidence is gone: the computer has it already.
    const terminal = (row) => {
      const { receipt, refusal } = this.#transfer.view(row);
      if (row.result === 'refused') return { ...fail('MOVE_CANCELLED'), ...(refusal ? { refusal } : {}) };
      return receipt ? { ok: true, receipt } : fail('MOVE_IN_PROGRESS');
    };
    const answer = this.#store.atomic(() => {
      const finished = this.#transfer.outcome(moveId);
      if (finished) return { ok: true, answer: terminal(finished) };
      const live = this.#live();
      if (!live) return fail('NOT_FOUND');
      const now = Date.now();
      const switched = this.#transfer.switch(ready, now);
      if (!switched.ok) return switched;
      if (switched.closed) return { ok: true, answer: terminal(this.#transfer.outcome(moveId)), closed: true };
      this.#recordRetirement(live, accountHashOf(live.account), live.generation, { receipt: switched.receipt }, now);
      return { ok: true, answer: { ok: true, receipt: switched.receipt }, retired: true };
    });
    if (!answer.ok) return answer;
    if (answer.retired) await this.#afterRetire();
    if (answer.closed) this.#change();
    return answer.answer;
  }

  // Requests share 32 slots and MAX_CHECKPOINT_HTTP of reserved body bytes.
  async #reserved(bytes, call) {
    if (this.#requests >= 32 || this.#reservedBytes + bytes > MAX_CHECKPOINT_HTTP) return unsigned(429, 'RATE_LIMITED');
    this.#reservedBytes += bytes;
    this.#requests++;
    try {
      return await call();
    } finally {
      this.#reservedBytes -= bytes;
      this.#requests--;
    }
  }

  // A signed request to the live hosting.
  #admitted({ request, proof, arrived, account, path, url }) {
    const { device, method } = proof;
    // With a live hosting, a tombstone is of an older generation: a request signed before it was retired was signed for
    // that hosting, not this one (transport.mjs, RETIRED_SIGNATURE_MS).
    const retiredAt = this.#tombstone()?.retired_at;
    if (retiredAt != null && proof.timestamp <= retiredAt + RETIRED_SIGNATURE_MS) return unsigned(401, 'UNAUTHORIZED');
    const creation = method === 'POST' && path === '/v2/vault' && device === account.founder;
    const isHosting = path.startsWith('/v2/hosting/');
    const incomingPrepare = method === 'POST' && ['/v2/hosting/prepare', '/v2/hosting/preflight'].includes(path) &&
      this.#transfer.hasIncomingAuthority();
    const member = (isHosting && this.#transfer.stagedMember(device)) || this.#store.hub.memberForAuthentication(device);
    if (!member && !creation && !incomingPrepare) return unsigned(401, 'UNAUTHORIZED');
    const limit = bodyLimit(method, path);
    const input = { request, proof, arrived, member, creation, incomingPrepare, account, path, url, limit };
    // Reserve before the first await so slow R2 calls cannot accumulate file bodies in memory.
    // Use the route maximum even for chunked uploads. Reserve reads that materialize large responses too.
    const checkpointRead = (method === 'GET' && (path === '/v2/bootstrap' || path === '/v2/snapshot')) ||
      (method === 'POST' && ['/v2/hosting/pause', '/v2/hosting/activate'].includes(path));
    const reservation = checkpointRead ? MAX_CHECKPOINT_HTTP : BLOB_PATH.test(path) ? MAX_BLOB_BYTES : limit;
    return this.#reserved(reservation, () => this.#authenticated(input));
  }

  async #authenticated({ request, proof, arrived, member, creation, incomingPrepare, account, path, url, limit }) {
    const { device, method } = proof;
    const transfer = method === 'PUT' && (path === '/v2/snapshot' || HOSTING_BLOB.test(path)) ||
      method === 'POST' && ['/v2/hosting/prepare', '/v2/hosting/preflight'].includes(path);
    let body;
    try {
      body = await readBody(request, limit, transfer ? MAX_TRANSFER_MS : 0);
    } catch {
      // A body that stalled past its time or broke off: the client sends the same request again (UNAVAILABLE is retried,
      // SPEC 10.5). Unsigned, as every answer before the request is verified.
      return unsigned(503, 'UNAVAILABLE');
    }
    if (!body) return unsigned(413, 'TOO_LARGE');
    if (this.#gone(account)) return unsigned(404, 'NOT_FOUND');
    let verified = false;
    let parsed;
    const json = () => {
      if (parsed === undefined) {
        try {
          parsed = parse(body);
          if (verified) body = undefined;
        } catch {
          throw new ProtocolError('BAD_REQUEST', 'invalid JSON');
        }
        if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed))
          throw new ProtocolError('BAD_REQUEST', 'expected a JSON object');
      }
      return parsed;
    };
    const respond = (answer, options) => signed(account, proof, answer, options);
    try {
      const key = member?.publicKey ?? (creation ? this.#creationKey(account, proof, json()) :
        incomingPrepare ? this.#transfer.candidate(device, json())?.publicKey : null);
      const now = Date.now();
      if (!key || !acceptsCompletedBody(proof, arrived, now, transfer) ||
          !authenticate(this.#store, proof, body, key, now, transfer)) return unsigned(401, 'UNAUTHORIZED');
      verified = true;
      if (parsed !== undefined) body = undefined;
      if (this.#gone(account)) return respond(fail('NOT_FOUND'));
      const active = this.#store.hub.memberForAuthentication(device);
      if (active && !active.active) return respond(fail('DEVICE_REVOKED'));
      if (creation) {
        const record = json();
        if (!this.#creationKey(account, proof, record)) return respond(fail('BAD_MEMBERSHIP'));
        return respond(this.#store.atomic(() => this.#recorded(record) ??
          (paid(this.account(), now) ? this.#store.hub.createVault(record, now) : fail('ENTITLEMENT_INACTIVE'))));
      }
      // JSON routes consume the body through the parser. Only blob operations retain raw bytes.
      return await this.#request({ request, method, path, query: url.searchParams, device, hosting: account,
        body: BLOB_PATH.test(path) || HOSTING_BLOB.test(path) ? body : undefined, json, respond });
    } catch (error) {
      if (!verified) return unsigned(401, 'UNAUTHORIZED');
      if (error instanceof ProtocolError) return respond(fail(error.code));
      if (error?.message?.includes('SQLITE_FULL')) return respond(fail('STORAGE_FULL'));
      return respond(fail('UNAVAILABLE'));
    }
  }

  async #request({ request, method, path, query, device, hosting, body, json, respond }) {
    const { hub } = this.#store;
    const member = () => hub.memberForAuthentication(device);
    const admit = (who, options) => this.#admit(hosting, who, options);
    const gone = () => this.#gone(hosting);
    if (path === '/v2/hosting/status' && method === 'GET') return respond(this.#transfer.status(device));
    // Move home, the pause (hosting.mjs, pause): also while lapsed, since the vault must be able to leave. A repeated pause
    // past its deadline closes the move first, and is answered MOVE_CANCELLED.
    if (path === '/v2/hosting/pause' && method === 'POST') {
      this.#closeStalled();
      const denied = admit(member());
      if (denied) return respond(denied);
      const result = await this.#transfer.pause(device, json().intent, gone);
      if (result.ok) this.#change();
      return respond(result);
    }
    if (path === '/v2/hosting/prepare' && method === 'POST') return respond(await this.#transfer.prepare(device, json(), gone));
    if (path === '/v2/hosting/preflight' && method === 'POST') return respond(this.#transfer.preflight(device, json()));
    if (path === '/v2/hosting/activate' && method === 'POST') {
      const result = await this.#transfer.activate(device, json(), gone);
      if (result.ok) this.#change();
      return respond(result);
    }
    const transferFile = HOSTING_BLOB.exec(path);
    if (transferFile && ['PUT', 'DELETE'].includes(method)) {
      return respond(await this.#transfer.file(device, transferFile[1], transferFile[2], method, body, gone));
    }
    if (path === '/v2/watch' && method === 'GET' && request.headers.get('Upgrade')?.toLowerCase() === 'websocket') {
      const denied = admit(member());
      if (denied) return respond(denied);
      const [client, server] = Object.values(new WebSocketPair());
      this.ctx.acceptWebSocket(server, [device]);
      return respond({ ok: true }, { raw: EMPTY, webSocket: client });
    }
    if (path === '/v2/status' && method === 'GET') {
      const account = this.account();
      const plan = PLANS[account.plan];
      return respond({ ok: true, plan: account.plan, interval: account.interval,
        state: paid(account, Date.now()) ? 'active' : 'lapsed', paidThrough: account.paid_through,
        seats: this.#store.seats(), seatLimit: plan.devices, bytes: this.#store.usage(), byteLimit: plan.bytes });
    }
    if (path === '/v2/bootstrap' && method === 'GET' || path === '/v2/snapshot' && method === 'GET') {
      return this.#readCheckpoint(hosting, device, path, respond);
    }
    if (path === '/v2/handover' && method === 'GET') {
      // The body is versioned (SPEC 8.9): {v:2, moves, membership}.
      const answer = this.#store.atomic(() => hub.handover(device, Date.now()), { readOnly: !paid(this.account(), Date.now()) });
      return respond(answer.ok ? { ok: true, v: 2, ...answer } : answer);
    }
    if (path === '/v2/ops' && method === 'GET') {
      const after = integer(query, 'after', 0);
      const limit = integer(query, 'limit', 100);
      const wait = Math.min(integer(query, 'wait', 0), 30);
      if (!Number.isSafeInteger(wait)) return respond(fail('BAD_REQUEST'));
      const pull = () => gone() ? fail('NOT_FOUND') : this.#store.atomic(() => hub.pull(device, after, limit, Date.now()),
        { readOnly: !paid(this.account(), Date.now()) });
      const first = pull();
      if (!first.ok || !wait || first.entries.length) return respond(first);
      await this.#wait(wait);
      return respond(pull());
    }
    if (path === '/v2/members' && method === 'POST') {
      const record = json();
      const result = this.#membership(device, record);
      if (result.ok && !result.duplicate) this.#change(record.type === 'member.revoke' ? record.device : null);
      return respond(result);
    }
    if (path === '/v2/recover' && method === 'POST') {
      if (member()?.role !== 'recovery') return respond(fail('UNAUTHORIZED'));
      const recovery = json();
      const result = await this.#recovery(hosting, device, recovery);
      if (result.ok && !result.duplicate) this.#change(recovery.revoke.device);
      return respond(result);
    }
    if (path === '/v2/snapshot' && method === 'PUT') {
      const denied = admit(member(), { mutate: true });
      if (denied) return respond(denied);
      const snapshot = json();
      if (snapshot.device !== device || snapshot.vault !== this.account().vault) return respond(fail('UNAUTHORIZED'));
      checkSnapshot(snapshot);
      const entitlement = this.#snapshotAdmission(hosting, member(), snapshot);
      if (entitlement) return respond(entitlement);
      if (!verifySnapshot(snapshot, member().publicKey)) return respond(fail('BAD_SIGNATURE'));
      const result = await this.#objects.run(() => this.#objects.checkpointWrite(snapshot, this.#refs, () => {
        const refused = this.#snapshotAdmission(hosting, member(), snapshot);
        if (refused) return refused;
        if (!paid(this.account(), Date.now())) return hub.putSnapshot(snapshot, Date.now());
        return this.#quotaWrite(() => hub.putSnapshot(snapshot, Date.now()), { compact: true });
      }));
      return respond(result);
    }
    if (path === '/v2/ack' && method === 'POST') {
      const denied = admit(member(), { ordinary: false, write: true });
      if (denied) return respond(denied);
      const result = this.#store.atomic(() => {
        const acked = hub.ack(device, json().seq, Date.now());
        if (acked.ok) hub.compact(Date.now());
        return acked;
      });
      return respond(result);
    }
    if ((path === '/v2/ops' || path === '/v2/ops/batch') && method === 'POST') {
      const denied = admit(member(), { write: true });
      if (denied) return respond(denied);
      const batch = path.endsWith('/batch');
      const envelopes = batch ? json().envelopes : [json()];
      if (!Array.isArray(envelopes) || envelopes.length > 100) return respond(fail('BAD_REQUEST'));
      if (envelopes.some((e) => e?.device !== device)) return respond(fail('UNAUTHORIZED'));
      const append = (entry) => this.#quotaWrite(() => hub.append(entry, Date.now()));
      if (!batch) {
        const answer = append(envelopes[0]);
        if (answer.ok && !answer.duplicate) this.#change();
        return respond(answer);
      }
      const receipts = [];
      let refusal;
      for (const entry of envelopes) {
        const { ok, ...result } = append(entry);
        if (!ok) {
          refusal = result;
          break;
        }
        receipts.push(result);
      }
      if (receipts.some((r) => !r.duplicate)) this.#change();
      return respond({ ok: true, receipts, ...refusal });
    }
    // The sweep of unused files (sweep.mjs, SPEC 8.8). The vault cannot read sealed commands, so a member reports which
    // stored files the tree does not name; the vault keeps the notes and the clock and decides what goes.
    if (path === '/v2/sweep' && method === 'GET') {
      // Admitted as the report is, except that a move under way answers `due: false, moving: true`.
      const moving = this.#transfer.underWay();
      const denied = moving ? admit(member()) : this.#sweepAdmission(hosting, member());
      return respond(denied ?? this.#sweep.status(Date.now(), { moving }));
    }
    if (path === '/v2/sweep' && method === 'POST') {
      const denied = this.#sweepAdmission(hosting, member());
      if (denied) return respond(denied);
      const report = checkSweepReport(json());
      return respond(await this.#objects.run(async () => {
        // Reclamation is armed before the transaction that may queue objects, as DELETE /v2/blob does: whenever the
        // report could delete something (it lists a file and does not count every file as named). A spare alarm costs
        // one empty collect; a second pass to learn whether anything goes would read and write every note twice.
        if (report.unnamed.size && !report.touchedAll) await this.#objects.schedule();
        return this.#store.atomic(() => this.#sweepAdmission(hosting, member()) ?? this.#sweep.run(report, device, Date.now()));
      }));
    }
    if (path === '/v2/blobs' && method === 'GET') {
      return respond(admit(member()) ?? this.#objects.list(query.get('after') ?? '', integer(query, 'limit', 1000)));
    }
    const file = BLOB_PATH.exec(path);
    if (file && ['GET', 'PUT', 'DELETE'].includes(method)) {
      const hash = file[1];
      return this.#objects.run(async () => {
        const denied = admit(member(), { write: method === 'PUT', mutate: method !== 'GET' });
        if (denied) return respond(denied);
        if (method === 'PUT') {
          return respond(await this.#objects.put(hash, body, (addedBytes) => admit(member(), { write: true, addedBytes })));
        }
        if (method === 'DELETE') {
          return respond(await this.#objects.delete(hash, () => admit(member(), { mutate: true })));
        }
        const ref = this.#objects.manifest(hash);
        const bytes = ref && await this.#objects.read(ref);
        const refused = admit(member());
        if (refused) return respond(refused);
        return bytes ? respond({ ok: true }, { raw: bytes }) : respond(fail('NOT_FOUND'));
      });
    }
    return respond(fail('NOT_FOUND'));
  }

  alarm() {
    this.account();
    if (!this.#objects) return;
    return this.#objects.run(() => this.#objects.firing(async () => {
      try {
        await this.#due();
      } catch {
        // Re-arm after provider failures even beyond the platform's finite automatic retries. If this write fails too,
        // the handler fails and the platform retries the alarm.
        await this.#objects.arm(Date.now() + 60_000);
      }
    }));
  }

  // Everything the alarm does. Each task arms the alarm for when it is due next, and the earliest wins (objects.mjs, arm).
  async #due() {
    // A move home paused past its deadline closes, and Cloud serves again.
    this.#closeStalled();
    const deadline = this.#transfer.pauseDeadline();
    if (deadline !== null) await this.#objects.arm(deadline);
    const tombstone = this.#retired();
    if (!tombstone) return this.#objects.collect();
    if (tombstone.cleared) return;
    // Keep the retirement tombstone and the moves' outcomes. A crash between batches resumes from the remaining rows.
    // Delete journal children before their parent membership records. The records go newest first: what a batch
    // leaves is the start of the chain, which the Hub verifies whenever the object opens (sql-hub.mjs, #loadChain).
    const tables = ['journal', 'snapshot', 'wraps', 'records', 'last_seen', 'acks', 'counters',
      'request_nonce', 'file_manifest', 'file_note', 'file_sweep', 'blobs', 'hosted_transfer_file', 'hosted_transfer_member', 'hosted_transfer',
      'collect_object', 'hosted_account'];
    const remaining = this.#store.atomic(() => {
      let budget = 128;
      for (const table of tables) {
        const primary = table === 'request_nonce' ? '(device, nonce)' : 'rowid';
        const columns = table === 'request_nonce' ? 'device, nonce' : 'rowid';
        const order = table === 'records' ? ' ORDER BY idx DESC' : '';
        const removed = this.#store.query(`DELETE FROM ${table} WHERE ${primary} IN
          (SELECT ${columns} FROM ${table}${order} LIMIT ?) RETURNING 1 AS removed`, budget);
        budget -= removed.length;
        if (budget === 0) return true;
      }
      this.#store.query('UPDATE hub_state SET head=0, compacted_through=0, epoch_start=0 WHERE id=1');
      this.#store.query("DELETE FROM hub_meta WHERE key='hosting_authority'");
      this.#store.query('UPDATE hosted_usage SET journal_bytes=0, file_bytes=0 WHERE id=1');
      return false;
    });
    if (remaining) {
      await this.#objects.arm(Date.now() + 1_000);
      return;
    }
    // The R2 objects go a page at a time, from where the last page stopped. A deletion that fails is passed over, and
    // the pass starts over a minute after its last deletion settled, kept in the tombstone: an alarm armed earlier for
    // another task (a booking's RETIREMENT_PENDING, a retirement's retry, reclamation) wakes it to wait (objects.mjs,
    // purge). The alarm is armed for exactly the time stored. Only a pass from the first key that finds nothing ends it.
    const due = await this.#objects.purge();
    if (due !== null) {
      await this.#objects.arm(due);
      return;
    }
    // The rows and R2 objects are gone. A newer hosting has the same members and the same request targets, so it
    // waits until no signed request of the retired one could pass the nonce check it no longer has.
    if (Date.now() < tombstone.replay_until) {
      await this.#objects.arm(tombstone.replay_until + 1);
      return;
    }
    // Nothing of the retired hosting is left: a newer one may start (#provision). A retirement that raised the
    // tombstone meanwhile needs its own pass, so it stays as it is.
    this.#store.query('UPDATE hosted_retirement SET cleared = 1 WHERE id = 1 AND generation = ?', tombstone.generation);
  }

  webSocketMessage(socket) {
    socket.close(1008, 'Receive only');
  }

  webSocketClose(socket, code, reason) {
    socket.close(code, reason);
  }
}
