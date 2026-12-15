// Copyright 2026 Crescent Authors. MIT License.
import { mkdirSync } from 'node:fs';
import { resolve } from 'node:path';
import { unb64 } from '../protocol/src/b64.mjs';
import { encode } from '../protocol/src/cjson.mjs';
import { ProtocolError, checkSnapshot, verifySnapshot } from '../protocol/src/envelope.mjs';
import { ID22 } from '../protocol/src/ids.mjs';
import { checkRecordShape, recordHash, verifyChain } from '../protocol/src/membership.mjs';
import { PLANS, validateBillingUpdate } from './plans.mjs';
import { activeRecovery, activeSeats, withAccount } from './storage.mjs';

const fail = (error) => ({ ok: false, error });
// A refused transfer call whose account transaction commits anyway: a pause it found past its deadline closed (hostingTransfer).
const REFUSED_AFTER_EXPIRY = Symbol('refused after a committed expiry');
const UUID4 = /^[a-f0-9]{8}-[a-f0-9]{4}-4[a-f0-9]{3}-[89ab][a-f0-9]{3}-[a-f0-9]{12}$/;
const paid = (account, now) => account.state === 'active' && account.paid_through > now;
const reads = Object.freeze({
  bootstrap: (hub, device, _, now) => hub.bootstrap(device, now),
  pull: (hub, device, { after, limit }, now) => hub.pull(device, after, limit, now),
  getBlob: (hub, device, { hash }, now) => hub.getBlob(device, hash, now),
  listBlobs: (hub, device, { after, limit }, now) => hub.listBlobs(device, after, limit, now),
});
const writes = Object.freeze({
  ack: (hub, device, { seq }, now) => hub.ack(device, seq, now),
  append: (hub, device, { envelope }, now) => envelope?.device === device ? hub.append(envelope, now) : fail('UNAUTHORIZED'),
  putSnapshot: (hub, device, { snapshot }, now) => snapshot?.device === device ? hub.putSnapshot(snapshot, now) : fail('UNAUTHORIZED'),
  putBlob: (hub, device, { hash, bytes }, now) => hub.putBlob(device, hash, bytes, now),
  deleteBlob: (hub, device, { hash }, now) => hub.deleteBlob(device, hash, now),
});

function recorded(db, record) {
  const row = db.prepare('SELECT seq, body FROM records WHERE idx = ?').get(record.index);
  return row?.body === encode(record) ? { ok: true, seq: row.seq, epoch: record.epoch, duplicate: true } : null;
}

// While lapsed, the member of a booked move home may seal its export checkpoint at the current head and, if the vault has
// no active Recovery Kit (every transfer needs one), add one: no ordinary seat. As at the Worker (hosting.mjs,
// allowsExportCheckpoint and allowsRecoveryRepair).
function bookedMember(hub, device) {
  const { booking, phase, head } = hub.hostingBooking();
  return booking?.direction === 'to-personal' && booking.member === device && phase === 'active' ? { head } : null;
}

function changeMembership({ hub, db, account }, device, operation, { record, revoke, checkpoint }, now, active) {
  checkRecordShape(record);
  if (record.signer !== device) return fail('UNAUTHORIZED');
  const previous = recorded(db, record);
  const signer = hub.memberForAuthentication(device);
  if (previous && !signer?.active) return fail('DEVICE_REVOKED');
  if (operation === 'createVault') {
    if (record.type !== 'vault.create') return fail('BAD_MEMBERSHIP');
    return previous ?? (active ? hub.createVault(record, now) : fail('ENTITLEMENT_INACTIVE'));
  }
  if (operation === 'appendMember') {
    if (record.type === 'vault.create') return fail('BAD_MEMBERSHIP');
    if (previous) return previous;
    // While lapsed, only revocations: no ordinary seat is added (a lost member is replaced with the Recovery Kit). The
    // booked member taking the vault home may add a missing Recovery Kit.
    const repair = record.type === 'member.add' && record.role === 'recovery' && bookedMember(hub, device) &&
      activeRecovery(db) === 0;
    if (!active && record.type !== 'member.revoke' && !repair) return fail('ENTITLEMENT_INACTIVE');
    const answer = hub.appendMember(record, now);
    if (answer.ok && record.type === 'member.add' && record.role === 'member' && activeSeats(db) > PLANS[account.plan].devices) {
      return fail('DEVICE_LIMIT');
    }
    return answer;
  }

  // The Recovery Kit enrolls a new device. That new device signs the removal of the lost ordinary device and rotates the key.
  // The checkpoint is checked first, as at the Worker (vault.mjs, #recovery): its structure (BAD_SNAPSHOT), and that the
  // new device signed it (BAD_SIGNATURE), also on a retry, so a retry without its checkpoint is refused, not answered done.
  checkRecordShape(revoke);
  checkSnapshot(checkpoint);
  if (record.type !== 'member.add' || record.role !== 'member' || revoke.type !== 'member.revoke' ||
      revoke.vault !== record.vault || revoke.index !== record.index + 1 || revoke.prev !== recordHash(record) ||
      revoke.signer !== record.device || revoke.device === record.device) return fail('BAD_MEMBERSHIP');
  if (checkpoint.device !== record.device || !verifySnapshot(checkpoint, unb64(record.publicKey, { exact: 65 })))
    return fail('BAD_SIGNATURE');
  if (!signer?.active || signer.role !== 'recovery') return fail('UNAUTHORIZED');
  // A retry is answered as done only once the revocation and a checkpoint covering it are stored (sql-hub.mjs).
  if (previous) return hub.replacedMember(record, revoke);
  return hub.replaceMember(record, revoke, checkpoint, now);
}

const membershipOperations = new Set(['createVault', 'appendMember', 'replaceDevice']);
// Crescent Cloud's side of a transfer: an upload's destination (preflight, prepare, stage, unstage, activate) and a move
// home's source (pause, switch: Cloud signs last). Its refusals (the Hub's refuse and resume) come from the account
// service only (stop), and a pause past its deadline closes by itself (expirePause, and before every transfer call).
const hostingOperations = new Set(['status', 'preflight', 'prepare', 'stage', 'unstage', 'activate', 'pause', 'switch']);

// The caller supplies account authentication and request proof verification. Billing is a separate trusted server entry point.
export function createCloudService({ directory, authenticate, clock = Date.now, hostingAuthority }) {
  if (typeof authenticate !== 'function' || typeof clock !== 'function') throw new TypeError('expected hosted service adapters');
  const root = resolve(directory);
  mkdirSync(root, { recursive: true, mode: 0o700 });

  const lookupDevice = (accountId, device) => {
    if (typeof device !== 'string' || !ID22.test(device)) return null;
    return withAccount(root, accountId, { readOnly: true }, ({ hub }) => hub.memberForAuthentication(device));
  };
  const lookupHostingDevice = (accountId, device) => {
    if (typeof device !== 'string' || !ID22.test(device)) return null;
    return withAccount(root, accountId, { readOnly: true }, ({ hub }) =>
      hub.hostingMemberForAuthentication(device) ?? hub.memberForAuthentication(device));
  };

  const currentTime = () => {
    const now = clock();
    if (!Number.isSafeInteger(now) || now < 0) throw new TypeError('invalid hosted service time');
    return now;
  };

  return {
    // Called by the account service only after provider verification, reconciliation, and mapping to the account's revision.
    applyVerifiedBillingUpdate(accountId, update) {
      const next = validateBillingUpdate(update);
      return withAccount(root, accountId, { create: true }, ({ account, db }) => {
        if (account.revision > next.revision) return { ok: true, applied: false };
        if (account.revision === next.revision) {
          return account.plan === next.plan && account.interval === next.interval && account.state === next.state &&
            account.paid_through === next.paidThrough ? { ok: true, applied: false } : fail('BILLING_REVISION_CONFLICT');
        }
        db.prepare('UPDATE hosted_account SET revision = ?, plan = ?, interval = ?, state = ?, paid_through = ? WHERE id = 1')
          .run(next.revision, next.plan, next.interval, next.state, next.paidThrough);
        return { ok: true, applied: true };
      });
    },

    // The account service books a move home before its member pauses Crescent Cloud: the ordinary member that pauses
    // it, and the destination's transport pin (base64). Uploads are not booked by the account service in this reference:
    // their pins come from hostingAuthority (packages/cloud/README.md), and Cloud books an upload itself at its preflight,
    // before the source may freeze (packages/hub/sql-hosting.mjs, preflight), so that a stop finds it.
    prepareTransfer(accountId, { vault, moveId, direction, member, destination } = {}) {
      if (direction !== 'to-personal' || typeof moveId !== 'string' || !UUID4.test(moveId) || typeof member !== 'string' ||
          !ID22.test(member) || typeof destination !== 'string') return fail('BAD_REQUEST');
      return withAccount(root, accountId, {}, ({ hub }) => hub.hostingBook({ vault, moveId, member, destination })) ??
        fail('NOT_FOUND');
    },

    // The account service closes a booking (the member kept the vault here, a checkout ended, a timeout): a move home's
    // source resumes, an upload's destination refuses. The first terminal step wins: after the switch or the activation
    // it answers the receipt. A move ID the Hub knows in the other direction, open or ended, answers NOT_FOUND and
    // changes nothing, so the outcome's direction is always the move's own. An upload is known from its preflight on,
    // so this holds also between the preflight and the offer, while the source may be frozen. Members never reach this.
    async stop(accountId, { vault, moveId, direction } = {}) {
      if (!['to-cloud', 'to-personal'].includes(direction) || typeof moveId !== 'string' || !UUID4.test(moveId) ||
          typeof vault !== 'string' || typeof hostingAuthority !== 'function') return fail('BAD_REQUEST');
      const authority = await hostingAuthority(null, { accountId, device: null, operation: 'stop' });
      if (!authority?.hubKey) return fail('UNAUTHORIZED');
      const answer = withAccount(root, accountId, {}, ({ hub }) => hub.hostingTransfer(
        direction === 'to-cloud' ? 'refuse' : 'resume', { moveId }, { hubKey: authority.hubKey, vault }, currentTime()));
      if (!answer) return fail('NOT_FOUND');
      if (!answer.ok) return answer;
      return { ok: true, outcome: answer.receipt ? { moveId, direction, result: 'committed', receipt: answer.receipt }
        : { moveId, direction, result: 'refused', refusal: answer.refusal } };
    },

    // Server housekeeping: a pause past its deadline closes with the signed refusal of its booking, and Cloud serves again.
    async expirePause(accountId) {
      if (typeof hostingAuthority !== 'function') return fail('BAD_REQUEST');
      const authority = await hostingAuthority(null, { accountId, device: null, operation: 'expire' });
      if (!authority?.hubKey) return fail('UNAUTHORIZED');
      return withAccount(root, accountId, {}, ({ hub }) => hub.hostingExpire(authority.hubKey, currentTime())) ??
        fail('NOT_FOUND');
    },

    // Server housekeeping, using the same clock, serialization, and usage accounting as request writes.
    compactAccount(accountId) {
      return withAccount(root, accountId, {}, ({ account, hub }) => {
        const now = currentTime();
        return paid(account, now) ? hub.compact(now) : fail('ENTITLEMENT_INACTIVE');
      }) ?? fail('ENTITLEMENT_INACTIVE');
    },

    // The account integration resolves both transport pins independently of operation input.
    // For first contact, it authenticates the sender's key using the proposed verified membership.
    async hostingTransfer(context, operation, input = {}) {
      if (!hostingOperations.has(operation) || !input || typeof input !== 'object' || Array.isArray(input))
        return fail('BAD_REQUEST');
      const identity = await authenticate(context, { operation: 'hosting:' + operation, input, lookupDevice: lookupHostingDevice });
      if (!identity || typeof identity.device !== 'string' || !ID22.test(identity.device) || typeof hostingAuthority !== 'function')
        return fail('UNAUTHORIZED');
      const { accountId, device } = identity;
      const authority = await hostingAuthority(context, { accountId, device, operation });
      if (!authority?.hubKey) return fail('UNAUTHORIZED');
      // One decision time, read once under the account lock. A pause past it closes first, and that closing commits even
      // when the call itself is refused (a refused answer rolls back the account transaction it runs in): the refusal the
      // call may answer with is then the stored one. The Hub's own refused call has rolled back its writes already.
      const result = withAccount(root, accountId, {}, ({ hub, account }) => {
        const now = currentTime();
        const expired = hub.hostingExpire(authority.hubKey, now);
        if (!expired.ok) return expired;
        const answer = (() => {
          // Only new work needs the plan: the exact retry of a move that ended replays its answer first (the Hub checks
          // admission after those replays). New staged bytes always need it.
          if (operation === 'stage' && !paid(account, now)) return fail('ENTITLEMENT_INACTIVE');
          const admit = ({ membership, checkpoint, inventory }) => {
            if (!paid(account, now)) return fail('ENTITLEMENT_INACTIVE');
            const seats = [...verifyChain(membership).members.values()].filter((m) => m.active && m.role === 'member').length;
            const plan = PLANS[account.plan];
            if (seats > plan.devices) return fail('DEVICE_LIMIT');
            if (Buffer.byteLength(encode(checkpoint)) + inventory.bytes > plan.bytes) return fail('STORAGE_FULL');
            return null;
          };
          // room: what the current plan allows the staged copy, checked for each new file (a downgrade while copying
          // applies to the next file, as at the Worker); what was staged before stays.
          return hub.hostingTransfer(operation, input, { ...authority, device, admit, booked: operation === 'pause',
            room: PLANS[account.plan].bytes }, now);
        })();
        return expired.closed && answer?.ok === false ? { ok: true, [REFUSED_AFTER_EXPIRY]: answer } : answer;
      });
      if (!result) return fail('ENTITLEMENT_INACTIVE');
      return result[REFUSED_AFTER_EXPIRY] ?? result;
    },

    async request(context, operation, input = {}) {
      if (typeof operation !== 'string') return fail('BAD_REQUEST');
      const isRead = Object.hasOwn(reads, operation);
      const isWrite = Object.hasOwn(writes, operation);
      const isMembership = membershipOperations.has(operation);
      if (operation !== 'status' && !isRead && !isWrite && !isMembership) return fail('BAD_REQUEST');
      if (!input || typeof input !== 'object' || Array.isArray(input)) return fail('BAD_REQUEST');
      const identity = await authenticate(context, { operation, input, lookupDevice });
      if (!identity) return fail('UNAUTHORIZED');
      const { accountId, device } = identity;
      if (operation !== 'status' && (typeof device !== 'string' || !ID22.test(device))) return fail('UNAUTHORIZED');
      try {
        return withAccount(root, accountId, {}, (storage) => {
          const { hub, db, account, rollback } = storage;
          const now = currentTime();
          const active = paid(account, now);
          if (operation === 'status') {
            const plan = PLANS[account.plan];
            return { ok: true, plan: account.plan, interval: account.interval, state: active ? 'active' : 'lapsed',
              paidThrough: account.paid_through, seats: activeSeats(db), seatLimit: plan.devices,
              bytes: account.used_bytes, byteLimit: plan.bytes };
          }
          if (isRead) {
            // During lapse export remains possible, but even normal pull/bootstrap liveness updates are discarded.
            if (!active) rollback();
            return reads[operation](hub, device, input, now);
          }
          if (isMembership) return changeMembership(storage, device, operation, input, now, active);
          const booked = operation === 'putSnapshot' && !active ? bookedMember(hub, device) : null;
          const exporting = Boolean(booked) && Number.isSafeInteger(input.snapshot?.upTo) && input.snapshot.upTo === booked.head;
          if (!active && operation !== 'deleteBlob' && !exporting) return fail('ENTITLEMENT_INACTIVE');
          const answer = writes[operation](hub, device, input, now);
          if (!answer.ok) return answer;
          // The export checkpoint of a lapsed vault is stored as it is, as at the Worker: acknowledgements are closed
          // while lapsed, so compaction may not make room for it, and it is what the vault needs to leave. Its bytes
          // are counted in the usage all the same.
          if (exporting) return answer;
          const usage = () => db.prepare('SELECT used_bytes FROM hosted_account WHERE id = 1').get().used_bytes;
          const ceiling = Math.max(account.used_bytes, PLANS[account.plan].bytes);
          if (usage() > ceiling) {
            // A fresh checkpoint may bring the account under quota only when the safely covered tail is dropped with it.
            if (operation !== 'putSnapshot') return fail('STORAGE_FULL');
            const compacted = hub.compact(now);
            if (!compacted.ok) return compacted;
            if (usage() > ceiling) return fail('STORAGE_FULL');
          }
          return answer;
        }) ?? (operation === 'status' ? { ok: true, plan: null, state: 'unsubscribed' } : fail('ENTITLEMENT_INACTIVE'));
      } catch (error) {
        if (error instanceof ProtocolError) return fail(error.code);
        throw error;
      }
    },
  };
}
