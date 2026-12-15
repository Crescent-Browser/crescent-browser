// Copyright 2026 Crescent Authors. MIT License.
import { Buffer } from 'node:buffer';
import { b64, unb64 } from '../../protocol/src/b64.mjs';
import { encode, parse } from '../../protocol/src/cjson.mjs';
import { sha256 } from '../../protocol/src/crypto.mjs';
import { deviceIdOf } from '../../protocol/src/ids.mjs';
import { verifyChain } from '../../protocol/src/membership.mjs';
import {
  acceptHostingTransfer, EMPTY_HOSTING_HISTORY, hostingTransferHash, refuseHostingTransfer,
  switchHostingTransfer, verifyHostingCheckpoint, verifyHostingCopy, verifyHostingIntent, verifyHostingOffer, verifyHostingReceipt,
} from '../../protocol/src/hosting-transfer.mjs';
import { PLANS } from '../plans.mjs';
import { fail } from './transport.mjs';

export const HOSTING_BLOB = /^\/v2\/hosting\/([0-9a-f-]{36})\/blob\/([0-9a-f]{64})$/;
// The longest Crescent Cloud stays paused for a move home: the computer fetches what changed since its copy, installs
// and verifies it, and signs ready. Past it Sync closes the attempt by itself (reason `stalled`) and serves again, also
// when the alarm that does so has not run yet (switch).
export const PAUSE_MS = 15 * 60 * 1000;
// A booking is open until its terminal transaction: a move home is registered, then paused; an upload is registered,
// then staged.
export const OPEN = new Set(['registered', 'paused', 'staged']);
const same = (left, right) => left !== undefined && right !== undefined && encode(left) === encode(right);
const intentOf = ({ payload, memberSignature }) => ({ payload, memberSignature });
const offerOf = ({ payload, memberSignature, sourceSignature }) => ({ payload, memberSignature, sourceSignature });
const pin = (value) => unb64(value, { exact: 65 });
const headOf = (store) => store.one('SELECT head FROM hub_state WHERE id = 1').head;
const fileScope = (moveId) => 'hosting/' + moveId + '/files/';
const paid = (account, now) => account.state === 'active' && account.paid_through > now;
export const accountHashOf = (accountId) => sha256(Buffer.from(accountId)).toString('hex');
const baseline = (state) => state?.receipt
  ? { index: state.receipt.payload.index, hash: hostingTransferHash(state.receipt) }
  : EMPTY_HOSTING_HISTORY;
// The computer's side of a booking: its pin proves the original computer when it asks for the move's outcome.
const computerOf = (booking) => booking.direction === 'to-cloud' ? booking.source : booking.destination;

// SQLite serializes authority changes. R2 objects stay immutable and are only made visible by the final manifest
// promotion in the authority transaction. A signed request's `gone()` says whether the hosting it reached is not the live
// one any more (vault.mjs, #gone): checked again after every await, it keeps a request from acting on a hosting retired,
// or made, while it waited.
//
// One booking is open at a time (hosted_transfer). Every booking ends in exactly one terminal transaction, which also
// writes the move's outcome (hosted_outcome): committed with its receipt, or refused. The first terminal transaction wins:
// a stop that commits first fences the activation or switch, and an activation or switch that commits first makes the
// stop answer committed. Outcomes outlive later bookings, the hosting's retirement and its purge.
export class HostedTransfer {
  constructor({ store, objects, refs, account }) {
    Object.assign(this, { store, objects, refs, account });
  }

  registration() {
    return this.store.one('SELECT * FROM hosted_transfer WHERE id = 1');
  }

  outcome(moveId) {
    return typeof moveId === 'string' ? this.store.one('SELECT * FROM hosted_outcome WHERE move_id = ?', moveId) : null;
  }

  state() {
    const row = this.store.one("SELECT value FROM hub_meta WHERE key = 'hosting_authority'");
    return row && JSON.parse(row.value);
  }

  save(state) {
    this.store.query(`INSERT INTO hub_meta (key,value) VALUES ('hosting_authority',?)
      ON CONFLICT (key) DO UPDATE SET value = excluded.value`, encode(state));
  }

  #vacate(state) {
    this.save({ phase: 'vacant', receipt: state?.receipt ?? null });
  }

  // A new hosting of a vault whose earlier hosting was retired (vault.mjs) holds no data, only the receipt the vault left
  // with: only that receipt's destination may upload, and the upload continues the receipt's chain.
  startFrom(receipt) {
    this.#vacate({ receipt });
  }

  // A move of this vault that has started and not ended, in either direction.
  underWay() {
    return OPEN.has(this.registration()?.state);
  }

  writeRefusal() {
    const phase = this.state()?.phase;
    if (phase === 'moved') return fail('HUB_MOVED');
    if (phase && phase !== 'active') return fail('MOVE_IN_PROGRESS');
    return null;
  }

  // Whether an outcome is of this vault, and of this account unless accountId is null (the computer's own proof stands
  // for it, vault.mjs #moveScoped).
  belongs(row, accountId, vault) {
    return (accountId === null || row.account_hash === accountHashOf(accountId)) && row.vault === vault;
  }

  // The outcome as the accounts service and the computer read it. Once both have acknowledged it, the evidence (receipt
  // or refusal) reads null and everything else stays: the row is the move id's fence.
  view(row) {
    const evidence = row.evidence && JSON.parse(row.evidence);
    return {
      moveId: row.move_id, direction: row.direction, generation: row.generation, result: row.result,
      ...(row.result === 'committed' ? { receipt: evidence } : { refusal: evidence, reason: row.reason }),
      recorded: Boolean(row.recorded), acknowledged: Boolean(row.acknowledged), released: Boolean(row.released),
    };
  }

  // An open move has no outcome yet, so nobody has acknowledged one.
  openView(booking, generation) {
    return { moveId: booking.move_id, direction: booking.direction, generation, result: 'open', state: booking.state,
      ...(booking.state === 'paused' ? { deadline: booking.deadline } : {}), recorded: false, acknowledged: false, released: false };
  }

  // The terminal transaction's record. A move whose computer never got a booking has nobody to acknowledge it.
  #record(account, booking, result, evidence, reason = null) {
    const computer = computerOf(booking);
    this.store.query(`INSERT INTO hosted_outcome (move_id, account_hash, vault, generation, direction, result, evidence,
      computer, reason, recorded, acknowledged, released, at) VALUES (?,?,?,?,?,?,?,?,?,0,?,0,?)`,
    booking.move_id, accountHashOf(account.account), account.vault, account.generation, booking.direction, result,
    evidence ? encode(evidence) : null, computer, reason, computer ? 0 : 1, Date.now());
    return this.view(this.outcome(booking.move_id));
  }

  // A stop for a move this hosting has no booking for (yet): the move id is refused for good, before its booking arrives.
  // No computer holds a booking for it (the accounts service hands one out only after prepareTransfer answered), so no
  // evidence is needed.
  fence({ accountHash, vault, generation, moveId, direction, reason }) {
    this.store.query(`INSERT OR IGNORE INTO hosted_outcome (move_id, account_hash, vault, generation, direction, result,
      evidence, computer, reason, recorded, acknowledged, released, at) VALUES (?,?,?,?,?,'refused',NULL,NULL,?,0,1,0,?)`,
    moveId, accountHash, vault, generation, direction, reason, Date.now());
    return this.view(this.outcome(moveId));
  }

  // `who` is 'recorded' (the accounts service) or 'acknowledged' (the computer, once it applied the outcome durably).
  // When both have, in either order, the evidence goes and the row stays as the move id's fence.
  acknowledge(moveId, who) {
    this.store.query(`UPDATE hosted_outcome SET ${who === 'recorded' ? 'recorded' : 'acknowledged'} = 1 WHERE move_id = ?`, moveId);
    this.store.query(`UPDATE hosted_outcome SET evidence = NULL, released = 1
      WHERE move_id = ? AND recorded = 1 AND acknowledged = 1`, moveId);
  }

  // Closes the open booking: its terminal refusal. A move home that paused Cloud serves again; an upload's staged copy is
  // reclaimed. The refusal is signed by this hosting's key and covers the whole booking, so a source that froze for an
  // upload resumes on it whatever it offered (hosting-transfer.mjs, refuseHostingTransfer). Call inside a transaction.
  // A pause past its deadline (at `now`) is recorded as `stalled` whichever call closes it: the alarm, a pause, a
  // switch or an outcome that found it, an accounts service stop (its own reason is not used) or a purge. So the
  // recorded reason does not depend on which of them came first.
  close(booking, reason, now = Date.now()) {
    if (booking.direction === 'to-personal' && booking.state === 'paused' && now > booking.deadline) reason = 'stalled';
    const account = this.account();
    const state = this.state();
    if (booking.direction === 'to-cloud') {
      if (booking.checkpoint) this.store.query('INSERT OR IGNORE INTO collect_object VALUES (?)', JSON.parse(booking.checkpoint).object);
      this.store.query('INSERT OR IGNORE INTO collect_object SELECT object FROM hosted_transfer_file');
      this.store.query('DELETE FROM hosted_transfer_file; DELETE FROM hosted_transfer_member;');
      this.#vacate(state);
    } else if (state?.phase === 'paused') {
      this.save({ phase: 'active', receipt: state.receipt ?? null });
    }
    // An upload's member keeps its key, so that its steps are answered MOVE_CANCELLED (stagedMember).
    this.store.query(`UPDATE hosted_transfer SET state = 'closed', checkpoint = NULL, file_items = 0, file_bytes = 0,
      deadline = NULL WHERE id = 1`);
    const refusal = refuseHostingTransfer({ vault: account.vault, moveId: booking.move_id, direction: booking.direction },
      this.#authority(account));
    return this.#record(account, booking, 'refused', refusal, reason);
  }

  // A move home whose pause outlived its deadline closes. Call inside a transaction of its own, so that no refusal of
  // the request that noticed it rolls the closing back.
  closeStalled(now) {
    const booking = this.registration();
    const stalled = booking?.direction === 'to-personal' && booking.state === 'paused' && now > booking.deadline;
    if (stalled) this.close(booking, 'stalled');
    return { ok: true, closed: stalled };
  }

  // When the alarm must close a stalled pause (null if no move home is paused).
  pauseDeadline() {
    const booking = this.registration();
    return booking?.direction === 'to-personal' && booking.state === 'paused' ? booking.deadline + 1 : null;
  }

  // A new booking, or the exact retry of the open one. A move id with an outcome never gets here (vault.mjs,
  // prepareTransfer).
  reserve(input, account) {
    const { moveId, direction, source, founder, member } = input;
    const destination = direction === 'to-cloud' ? account.public_key : input.destination;
    if (source === destination || account.founder !== founder ||
        (direction === 'to-cloud' && input.destination && input.destination !== destination) ||
        (direction === 'to-personal' && (source !== account.public_key || typeof member !== 'string'))) return fail('UNAUTHORIZED');
    const current = this.registration();
    const state = this.state();
    if (current?.move_id === moveId) {
      if (current.direction !== direction || current.source !== source || current.destination !== destination ||
          (direction === 'to-personal' && current.member !== member)) return fail('VAULT_BINDING_CONFLICT');
      return { ok: true, vault: account.vault, hubPublicKey: account.public_key };
    }
    if (OPEN.has(current?.state)) return fail('MOVE_IN_PROGRESS');
    if (direction === 'to-cloud') {
      if (!paid(account, Date.now())) return fail('ENTITLEMENT_INACTIVE');
      // Every move home retires its hosting, so an upload goes only into an empty one: the first, or a new generation.
      if (headOf(this.store)) return fail('MOVE_IN_PROGRESS');
      if (state?.receipt && state.receipt.payload.destination !== source) return fail('UNAUTHORIZED');
      this.save({ phase: 'staged', receipt: state?.receipt ?? null });
    } else {
      if (!headOf(this.store) || (state && state.phase !== 'active')) return fail('NOT_READY');
      // The member the accounts service verified for this move (verifyMoveMember) pauses it, writes its export checkpoint
      // and may repair a missing Recovery Kit while lapsed (vault.mjs, #membership).
      const verified = this.store.hub.memberForAuthentication(member);
      if (!verified?.active || verified.role !== 'member') return fail('UNAUTHORIZED');
    }
    this.store.query(`INSERT INTO hosted_transfer (id,move_id,direction,source,destination,state,member)
      VALUES (1,?,?,?,?,'registered',?) ON CONFLICT (id) DO UPDATE SET
      move_id=excluded.move_id, direction=excluded.direction, source=excluded.source, destination=excluded.destination,
      state='registered', member=excluded.member, member_key=NULL, checkpoint=NULL, file_items=0, file_bytes=0, deadline=NULL`,
    moveId, direction, source, destination, direction === 'to-personal' ? member : null);
    return { ok: true, vault: account.vault, hubPublicKey: account.public_key };
  }

  // A first staged request has no live member lookup. A candidate key can authenticate only transfer requests that
  // independently verify the offer, or, once a stop closed the booking, are answered MOVE_CANCELLED.
  hasIncomingAuthority() {
    const booking = this.registration();
    return booking?.direction === 'to-cloud' && (OPEN.has(booking.state) || booking.state === 'closed');
  }

  candidate(device, bundle) {
    const registration = this.registration();
    const { intent, offer = intent, membership } = bundle ?? {};
    const moveId = offer?.payload?.moveId;
    const registered = registration?.direction === 'to-cloud' && moveId === registration.move_id &&
      (OPEN.has(registration.state) || registration.state === 'closed');
    if (!registered || offer?.payload?.member !== device || !Array.isArray(membership)) return null;
    const record = membership.find((item) => item?.device === device && typeof item.publicKey === 'string');
    if (!record) return null;
    try {
      const publicKey = pin(record.publicKey);
      return deviceIdOf(publicKey) === device ? { publicKey, active: true, role: 'member' } : null;
    } catch {
      return null;
    }
  }

  // The member uploading into this hosting, while its copy is staged and after a stop closed it.
  stagedMember(device) {
    const registration = this.registration();
    if (registration?.direction !== 'to-cloud' || !['staged', 'closed'].includes(registration.state) ||
        registration.member !== device || !registration.member_key) return null;
    return { publicKey: pin(registration.member_key), active: true, role: 'member' };
  }

  currentMembership() {
    return this.store.query('SELECT body FROM records ORDER BY idx').map((row) => JSON.parse(row.body));
  }

  stagedMembership() {
    return this.store.query('SELECT record FROM hosted_transfer_member ORDER BY idx').map((row) => JSON.parse(row.record));
  }

  *inventory(staged = false) {
    let cursor = '';
    for (;;) {
      const files = staged
        ? this.store.query('SELECT hash,bytes FROM hosted_transfer_file WHERE hash > ? ORDER BY hash LIMIT 256', cursor)
        : this.store.query('SELECT hash,bytes FROM file_manifest WHERE hash > ? ORDER BY hash LIMIT 256', cursor);
      if (!files.length) return;
      yield* files;
      cursor = files.at(-1).hash;
    }
  }

  #authority(account = this.account()) {
    return { publicKey: pin(account.public_key), privateKey: unb64(account.private_key, { exact: 32 }) };
  }

  // A signed request for a move that already ended: refused, or committed (and not the exact retry its answer is kept for).
  #ended(moveId) {
    const finished = this.outcome(moveId);
    return finished && fail(finished.result === 'refused' ? 'MOVE_CANCELLED' : 'MOVE_IN_PROGRESS');
  }

  #checkBooking(gone, direction, moveId, phase) {
    if (gone()) return fail('NOT_FOUND');
    const ended = this.#ended(moveId);
    if (ended) return ended;
    const registration = this.registration();
    if (registration?.move_id !== moveId || registration.direction !== direction) return fail('NOT_FOUND');
    return registration.state === phase ? null : fail('MOVE_IN_PROGRESS');
  }

  #admitCopy(membership, inventory, snapshotBytes) {
    const account = this.account();
    if (!paid(account, Date.now())) return fail('ENTITLEMENT_INACTIVE');
    const plan = PLANS[account.plan];
    const seats = [...verifyChain(membership).members.values()].filter((entry) => entry.active && entry.role === 'member').length;
    if (seats > plan.devices) return fail('DEVICE_LIMIT');
    if (inventory.bytes + snapshotBytes > plan.bytes) return fail('STORAGE_FULL');
    return null;
  }

  // A new hosting (startFrom) keeps no chain and no head, only the receipt it started from, which commits to both: the
  // offered chain must hold that receipt's membership tip and its member's consent, and the head may not go back before
  // the receipt's.
  #incomingExpect(booking, state, membership) {
    const knownMembership = this.currentMembership();
    if (!knownMembership.length && state?.receipt) {
      const { payload } = state.receipt;
      verifyHostingReceipt(state.receipt, membership, { source: pin(payload.source), destination: pin(payload.destination),
        previous: { index: payload.index - 1, hash: payload.prev } });
    }
    return { source: pin(booking.source), destination: pin(booking.destination), previous: baseline(state),
      knownMembership, minimumHead: Math.max(headOf(this.store), state?.receipt?.payload.head ?? 0) };
  }

  // Run before the source freezes its own writes, so that a refusal costs the computer nothing.
  preflight(device, { intent, membership, checkpoint }) {
    const { payload } = intent ?? {};
    if (payload?.member !== device) return fail('UNAUTHORIZED');
    const finished = this.outcome(payload.moveId);
    if (finished) return finished.result === 'committed' && finished.evidence &&
      same(intent, intentOf(JSON.parse(finished.evidence))) ? { ok: true, ready: true } : this.#ended(payload.moveId);
    const booking = this.registration();
    if (booking?.direction !== 'to-cloud' || booking.move_id !== payload.moveId) return fail('NOT_FOUND');
    const state = this.state();
    const account = this.account();
    if (payload.vault !== account.vault || membership?.[0]?.device !== account.founder) return fail('UNAUTHORIZED');
    verifyHostingIntent(intent, membership, this.#incomingExpect(booking, state, membership));
    verifyHostingCheckpoint(intent, membership, checkpoint);
    return this.#admitCopy(membership, payload.inventory, Buffer.byteLength(encode(checkpoint))) ?? { ok: true, ready: true };
  }

  // While a move home is registered and not yet paused, its member may seal the exact current head even when the plan
  // has lapsed. General metadata, membership, file and journal writes remain subject to entitlement.
  allowsExportCheckpoint(snapshot) {
    const booking = this.registration();
    return booking?.direction === 'to-personal' && booking.state === 'registered' && snapshot.device === booking.member &&
      snapshot.upTo === headOf(this.store) && !this.writeRefusal();
  }

  // Every transfer needs an active Recovery Kit (hosting-transfer.mjs, describeHostingCheckpoint). A lapsed vault that
  // has none can be repaired by the member taking it home, with a Recovery Kit only: no ordinary seat.
  allowsRecoveryRepair(signer) {
    const booking = this.registration();
    if (booking?.direction !== 'to-personal' || booking.state !== 'registered' || booking.member !== signer) return false;
    return ![...verifyChain(this.currentMembership()).members.values()].some((entry) => entry.active && entry.role === 'recovery');
  }

  // Move home, the pause: the member's intent for the exact current head, checkpoint, membership and files stops Cloud's
  // writes. No signature of Cloud's leaves, so nothing can open the copy before the switch and Cloud can end the pause on
  // its own (close).
  // A repeated pause past its deadline is never answered paused: the pause closes first (its refusal commits), and the
  // computer is answered MOVE_CANCELLED, so it does no installation work that has no chance to switch.
  async pause(device, intent, gone) {
    return this.objects.run(async () => {
      if (gone()) return fail('NOT_FOUND');
      const proposal = intent?.payload;
      if (proposal?.member !== device) return fail('UNAUTHORIZED');
      this.store.atomic(() => this.closeStalled(Date.now()));
      const ended = this.#ended(proposal.moveId);
      if (ended) return ended;
      const booking = this.registration();
      if (booking?.direction !== 'to-personal' || booking.move_id !== proposal.moveId) return fail('NOT_FOUND');
      if (booking.member !== device) return fail('UNAUTHORIZED');
      const state = this.state();
      if (booking.state === 'paused')
        return same(intentOf(intent), state.intent) ? { ok: true, paused: true, deadline: booking.deadline } : fail('MOVE_IN_PROGRESS');
      if (booking.state !== 'registered') return fail('MOVE_IN_PROGRESS');
      if (!this.store.hub.memberForAuthentication(device)?.active) return fail('DEVICE_REVOKED');
      const ref = this.objects.checkpoint();
      if (!ref) return fail('NOT_READY');
      const data = await this.objects.read(ref);
      if (!data) return fail('UNAVAILABLE');
      const checkpoint = parse(data);
      // The alarm closes the pause if the switch does not come in time (closeStalled); armed before the pause commits.
      await this.objects.arm(Date.now() + PAUSE_MS + 1_000);
      return this.store.atomic(() => {
        const denied = this.#checkBooking(gone, 'to-personal', proposal.moveId, 'registered');
        if (denied) return denied;
        if (this.objects.checkpoint()?.object !== ref.object || headOf(this.store) !== checkpoint.upTo) return fail('NOT_READY');
        const membership = this.currentMembership();
        verifyHostingIntent(intentOf(intent), membership, { source: pin(this.account().public_key),
          destination: pin(booking.destination), previous: baseline(state), minimumHead: checkpoint.upTo });
        verifyHostingCopy(intent, membership, checkpoint, this.inventory());
        const deadline = Date.now() + PAUSE_MS;
        this.save({ phase: 'paused', intent: intentOf(intent), receipt: state?.receipt ?? null });
        this.store.query("UPDATE hosted_transfer SET state = 'paused', deadline = ? WHERE id = 1", deadline);
        return { ok: true, paused: true, deadline };
      });
    });
  }

  // Move home, the switch: the computer's ready (its destination signature over the paused intent, made once its copy is
  // installed and verified) becomes the receipt with Cloud's signature, the last one. Call inside a transaction; the
  // caller records the retirement in it. A pause past its deadline closes instead, and that refusal is committed too
  // ({ok: true, closed}).
  switch(ready, now) {
    const booking = this.registration();
    const moveId = ready?.payload?.moveId;
    if (booking?.direction !== 'to-personal' || booking.move_id !== moveId) return fail('NOT_FOUND');
    if (booking.state === 'registered') return fail('NOT_READY');
    if (booking.state !== 'paused') return fail('MOVE_IN_PROGRESS');
    if (now > booking.deadline) return { ok: true, closed: this.close(booking, 'stalled') };
    const state = this.state();
    if (!same(intentOf(ready), state.intent)) return fail('MOVE_IN_PROGRESS');
    const receipt = switchHostingTransfer(ready, this.#authority(), this.currentMembership(),
      { destination: pin(booking.destination), previous: baseline(state) });
    this.save({ phase: 'moved', receipt });
    this.store.query("UPDATE hosted_transfer SET state = 'completed', deadline = NULL WHERE id = 1");
    return { ok: true, receipt, outcome: this.#record(this.account(), booking, 'committed', receipt) };
  }

  async prepare(device, { offer, membership, checkpoint }, gone) {
    return this.objects.run(async () => {
      if (gone()) return fail('NOT_FOUND');
      const { payload } = offer ?? {};
      if (payload?.member !== device) return fail('UNAUTHORIZED');
      const finished = this.outcome(payload.moveId);
      if (finished) {
        const receipt = finished.result === 'committed' && finished.evidence && JSON.parse(finished.evidence);
        return receipt && same(offer, offerOf(receipt)) ? { ok: true, receipt } : this.#ended(payload.moveId);
      }
      const booking = this.registration();
      if (booking?.direction !== 'to-cloud' || booking.move_id !== payload.moveId) return fail('NOT_FOUND');
      const state = this.state();
      const staged = booking.state === 'staged';
      if (staged && !same(offer, state.offer)) return fail('MOVE_IN_PROGRESS');
      const account = this.account();
      if (payload.vault !== account.vault || membership?.[0]?.device !== account.founder) return fail('UNAUTHORIZED');
      verifyHostingOffer(offer, membership, this.#incomingExpect(booking, state, membership));
      verifyHostingCheckpoint(offer, membership, checkpoint);
      const old = staged ? JSON.parse(booking.checkpoint) : undefined;
      if (old && await this.objects.verify(old, payload.checkpoint)) return gone() ? fail('NOT_FOUND') : { ok: true, staged: true };
      const authorKey = verifyChain(membership).members.get(device).publicKey;
      const data = Buffer.from(encode(checkpoint));
      const refused = this.#admitCopy(membership, payload.inventory, data.length);
      if (refused) return refused;
      const ref = await this.objects.stage(data, payload.checkpoint);
      return this.store.atomic(() => {
        const denied = this.#checkBooking(gone, 'to-cloud', payload.moveId, booking.state) ??
          this.#admitCopy(membership, payload.inventory, ref.bytes);
        if (denied) return denied;
        if (!staged) for (const record of membership)
          this.store.query('INSERT INTO hosted_transfer_member VALUES (?,?)', record.index, encode(record));
        this.store.query("UPDATE hosted_transfer SET state='staged', member=?, member_key=?, checkpoint=? WHERE id=1",
          device, b64(authorKey), JSON.stringify(ref));
        this.save({ phase: 'staged', offer, receipt: state?.receipt ?? null });
        if (old) this.store.query('INSERT OR IGNORE INTO collect_object VALUES (?)', old.object);
        this.store.query('DELETE FROM collect_object WHERE object = ?', ref.object);
        return { ok: true, staged: true };
      });
    });
  }

  #fileAdmission(gone, device, moveId, bytes) {
    const denied = this.#checkBooking(gone, 'to-cloud', moveId, 'staged');
    if (denied) return denied;
    const row = this.registration();
    if (row.member !== device) return fail('UNAUTHORIZED');
    const account = this.account();
    if (!paid(account, Date.now())) return fail('ENTITLEMENT_INACTIVE');
    if (bytes) {
      const limit = this.state().offer.payload.inventory;
      if (row.file_items + 1 > limit.items || row.file_bytes + bytes > limit.bytes ||
          row.file_bytes + bytes + JSON.parse(row.checkpoint).bytes > PLANS[account.plan].bytes)
        return fail('STORAGE_FULL');
    }
    return null;
  }

  async file(device, moveId, hash, method, body, gone) {
    return this.objects.run(async () => {
      const denied = this.#fileAdmission(gone, device, moveId, 0);
      if (denied) return denied;
      const before = this.store.one('SELECT bytes,object FROM hosted_transfer_file WHERE hash = ?', hash);
      if (method === 'DELETE') {
        if (!before) return { ok: true, deleted: false };
        await this.objects.schedule();
        return this.store.atomic(() => {
          const refusal = this.#fileAdmission(gone, device, moveId, 0);
          if (refusal) return refusal;
          this.store.query('DELETE FROM hosted_transfer_file WHERE hash = ?', hash);
          this.store.query('UPDATE hosted_transfer SET file_items=file_items-1, file_bytes=file_bytes-? WHERE id=1', before.bytes);
          this.store.query('INSERT INTO collect_object VALUES (?)', before.object);
          return { ok: true, deleted: true };
        });
      }
      if (!body.length) return fail('BAD_REQUEST');
      if (sha256(body).toString('hex') !== hash) return fail('BLOB_MISMATCH');
      if (before && await this.objects.verify(before, hash)) return gone() ? fail('NOT_FOUND') : { ok: true, stored: false };
      const additional = before ? 0 : body.length;
      const limit = this.#fileAdmission(gone, device, moveId, additional);
      if (limit) return limit;
      const staged = await this.objects.stage(body, hash, fileScope(moveId));
      return this.store.atomic(() => {
        const refusal = this.#fileAdmission(gone, device, moveId, additional);
        if (refusal) return refusal;
        if (before) {
          this.store.query('UPDATE hosted_transfer_file SET object=? WHERE hash=?', staged.object, hash);
          this.store.query('INSERT OR IGNORE INTO collect_object VALUES (?)', before.object);
        } else {
          this.store.query('INSERT INTO hosted_transfer_file VALUES (?,?,?)', hash, staged.bytes, staged.object);
          this.store.query('UPDATE hosted_transfer SET file_items=file_items+1, file_bytes=file_bytes+? WHERE id=1', staged.bytes);
        }
        this.store.query('DELETE FROM collect_object WHERE object = ?', staged.object);
        return { ok: true, stored: true };
      });
    });
  }

  async #stagedFilesPresent(moveId, count) {
    if (!count) return true;
    let found = 0;
    for await (const entry of this.objects.listObjects(fileScope(moveId))) {
      const file = this.store.one('SELECT hash,bytes FROM hosted_transfer_file WHERE object=?', entry.key);
      if (!file) continue;
      if (!this.objects.matches(entry, file) && !await this.objects.verify({ ...file, object: entry.key }, file.hash)) return false;
      found++;
    }
    return found === count;
  }

  // Upload, the switch: Cloud signs last, and only while the entitlement Sync holds is paid (#admitCopy). Refused for
  // that, the booking stays staged, for a renewal or a stop to end. A retry of a committed activation gets the stored
  // receipt (signing is randomized: a new signature would be a different receipt).
  async activate(device, { moveId }, gone) {
    return this.objects.run(async () => {
      const finished = this.outcome(moveId);
      if (finished) {
        const receipt = finished.result === 'committed' && finished.evidence && JSON.parse(finished.evidence);
        if (!receipt) return this.#ended(moveId);
        if (receipt.payload.member !== device) return fail('UNAUTHORIZED');
        return gone() ? fail('NOT_FOUND') : { ok: true, receipt };
      }
      const booking = this.registration();
      const state = this.state();
      if (gone() || booking?.direction !== 'to-cloud' || booking.move_id !== moveId) return fail('NOT_FOUND');
      if (booking.member !== device) return fail('UNAUTHORIZED');
      if (booking.state !== 'staged') return fail('NOT_READY');
      const ref = JSON.parse(booking.checkpoint);
      const data = await this.objects.read(ref);
      // A missing staged checkpoint is a repair, like a missing file: the exact prepare retry stages it again.
      if (!data) return fail('NOT_READY');
      const snapshot = parse(data);
      const membership = this.stagedMembership();
      const inventory = verifyHostingCopy(state.offer, membership, snapshot, this.inventory(true));
      if (!await this.#stagedFilesPresent(moveId, inventory.items)) return fail('NOT_READY');
      await this.objects.schedule();
      this.refs.set(snapshot, ref);
      try {
        return this.store.atomic(() => {
          const denied = this.#checkBooking(gone, 'to-cloud', moveId, 'staged') ?? this.#admitCopy(membership, inventory, ref.bytes);
          if (denied) return denied;
          const receipt = acceptHostingTransfer(state.offer, this.#authority(), membership,
            { source: pin(booking.source), previous: baseline(state) });
          const old = this.objects.checkpoint();
          const installed = this.store.hub.installHostingCheckpoint({ membership, snapshot }, Date.now());
          if (!installed.ok) return installed;
          if (old) this.store.query('INSERT OR IGNORE INTO collect_object VALUES (?)', old.object);
          this.store.query('INSERT OR IGNORE INTO collect_object SELECT object FROM file_manifest');
          // The old manifest's rows take their sweep notes with them (trigger hosted_file_note_delete), and the sweep
          // starts again: the first one after the move counts no time, and no report's `since` is a head from before it.
          this.store.query('DELETE FROM file_manifest');
          this.store.query('DELETE FROM file_sweep');
          this.store.query('INSERT INTO file_manifest SELECT hash,bytes,object FROM hosted_transfer_file');
          this.store.query('DELETE FROM hosted_transfer_file; DELETE FROM hosted_transfer_member;');
          this.store.query("UPDATE hosted_transfer SET state='activated', checkpoint=NULL, member_key=NULL WHERE id=1");
          this.save({ phase: 'active', receipt });
          this.#record(this.account(), booking, 'committed', receipt);
          return { ok: true, receipt };
        });
      } finally {
        this.refs.delete(snapshot);
      }
    });
  }

  status(device) {
    const booking = this.registration();
    if (booking?.member !== device && this.store.hub.memberForAuthentication(device)?.role !== 'member') return fail('UNAUTHORIZED');
    return { ok: true, state: this.state(), moveId: booking?.move_id ?? null, direction: booking?.direction ?? null,
      head: headOf(this.store), ...(booking?.state === 'paused' ? { deadline: booking.deadline } : {}) };
  }
}
