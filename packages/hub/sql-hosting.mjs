// Copyright 2026 Crescent Authors. MIT License.
import { b64, unb64 } from '../protocol/src/b64.mjs';
import { encode } from '../protocol/src/cjson.mjs';
import { sha256 } from '../protocol/src/crypto.mjs';
import {
  acceptHostingTransfer, EMPTY_HOSTING_HISTORY, followHostingReceipts, hostingTransferHash, offerHostingTransfer,
  readyHostingTransfer, refuseHostingTransfer, switchHostingTransfer, verifyHostingCheckpoint, verifyHostingCopy,
  verifyHostingIntent, verifyHostingOffer, verifyHostingReceipt, verifyHostingRefusal,
} from '../protocol/src/hosting-transfer.mjs';
import { MAX_BLOB_BYTES } from '../protocol/src/refhub.mjs';
import { ProtocolError } from '../protocol/src/envelope.mjs';
import { recordHash, verifyChain } from '../protocol/src/membership.mjs';

const fail = (error) => ({ ok: false, error });
const same = (a, b) => a !== undefined && b !== undefined && encode(a) === encode(b);
const invalid = (message) => { throw new ProtocolError('BAD_HOSTING_TRANSFER', message); };
// Untrusted input that may not even encode (a fraction, a nested value too deep) compares as different.
const sameInput = (input, stored) => {
  try {
    return same(input, stored);
  } catch {
    return false;
  }
};
const pin = (value) => Buffer.isBuffer(value) ? value : unb64(value, { exact: 65 });
const previousReceipt = (state) => state?.receipt
  ? { index: state.receipt.payload.index, hash: hostingTransferHash(state.receipt) }
  : EMPTY_HOSTING_HISTORY;
const intentOf = ({ payload, memberSignature }) => ({ payload, memberSignature });
const offerOf = ({ payload, memberSignature, sourceSignature }) => ({ payload, memberSignature, sourceSignature });
const readyOf = ({ payload, memberSignature, destinationSignature }) => ({ payload, memberSignature, destinationSignature });
// The longest a source stays paused for a move home, as at Crescent Cloud's Worker (packages/cloud/worker/hosting.mjs).
// Past it the pause closes (reason stalled) and the source serves again (expire).
export const PAUSE_MS = 15 * 60 * 1000;

// The caller selects the trusted transport pin and supplies the authenticated ordinary device.
// All these calls execute within the same serialized transaction as the vault write fence.
//
// An upload (to Crescent Cloud): the destination checks the member's intent and books the move (preflight), the source
// freezes and signs the offer (freeze), the destination stages the copy (prepare, stage) and signs last (activate), and
// the source stores the receipt (complete). Until activation the destination can refuse the whole booking (refuse); the
// source resumes on that signed refusal (abort), and a source that never froze for it fences the move id instead.
//
// A move home (Cloud signs last): the destination copies while the source serves (receive, stage), the source pauses at
// the member's intent (pause), the destination installs and verifies the copy, closed to writes, and signs ready
// (ready), the source switches and signs last (switch), and the destination opens (open). Before the switch the source
// can close the attempt and serve again (resume), and does so by itself once the pause outlives its deadline (expire);
// the destination deletes an installed copy only on that signed refusal (discard). The receipt is the same
// host.transfer receipt either way: only the order of its signatures changed.
//
// Every move id ends once, here as at Crescent Cloud's Worker: refused (hosting_cancelled, with the signed refusal) or
// committed (hosting_committed, with the receipt and the role this Hub had in it). Both are consulted before a refusal
// is signed and before any retry is answered, so a late refusal of a move that committed answers its receipt, also
// after later moves replaced the receipt the authority state holds, and after a restart. A refusal (refuse, resume) is
// signed or answered only for a move id this Hub knows in that direction and role, or not at all: one it knows otherwise,
// open or ended, answers NOT_FOUND and changes nothing.
//
// Decision 6: a vault with hosted history moves only between a computer and Crescent Cloud, never directly between two
// computers. An upload's destination (preflight, prepare, activate) and a move home's source (pause, switch) are
// Crescent Cloud's side of a transfer, so a personal Hub (hostedService false) on that side hands the vault directly
// to another computer. It refuses that (NOT_READY, reason 'hosted') once the vault has hosted history: a host.transfer
// receipt this Hub ever stored (hosted_history, kept with the vault and never cleared), or one the transfer itself
// continues (index above 1). Each of those steps checks again, so a move prepared before the history appeared is refused
// when it goes on.
export class SqlHostingTransfer {
  constructor(storage, { hostedService = false } = {}) {
    this.storage = storage;
    this.hostedService = hostedService;
  }

  state() {
    const row = this.storage.get("SELECT value FROM hub_meta WHERE key = 'hosting_authority'");
    return row ? JSON.parse(row.value) : null;
  }

  stagingMember(device) {
    const state = this.state();
    if (state?.phase !== 'staged' || state.offer.payload.member !== device) return null;
    const { membership } = this.storage.get('SELECT membership FROM hosting_bundle WHERE id = 1');
    const member = verifyChain(JSON.parse(membership)).members.get(device);
    return { active: member.active, role: member.role, publicKey: Buffer.from(member.publicKey) };
  }

  save(value) {
    this.storage.run(`INSERT INTO hub_meta (key, value) VALUES ('hosting_authority', ?)
      ON CONFLICT (key) DO UPDATE SET value = excluded.value`, encode(value));
  }

  #restore(before) {
    if (before) this.save(before);
    else this.storage.run("DELETE FROM hub_meta WHERE key = 'hosting_authority'");
  }

  cancelled(moveId) {
    if (typeof moveId !== 'string' || !this.storage.get("SELECT 1 FROM sqlite_master WHERE name='hosting_cancelled'")) return null;
    const row = this.storage.get('SELECT direction,proof FROM hosting_cancelled WHERE move_id=?', moveId);
    return row && { ...row, proof: JSON.parse(row.proof) };
  }

  cancel(moveId, direction, proof) {
    this.storage.exec('CREATE TABLE IF NOT EXISTS hosting_cancelled (move_id TEXT PRIMARY KEY, direction TEXT NOT NULL, proof TEXT NOT NULL)');
    this.storage.run('INSERT INTO hosting_cancelled VALUES (?,?,?)', moveId, direction, encode(proof));
  }

  // The receipt of a move this Hub committed, and its role in it: 'activated' (an upload's destination), 'completed' (an
  // upload's source), 'switched' (a move home's source) or 'opened' (a move home's destination).
  committed(moveId) {
    if (typeof moveId !== 'string' || !this.storage.get("SELECT 1 FROM sqlite_master WHERE name='hosting_committed'")) return null;
    const row = this.storage.get('SELECT role, receipt FROM hosting_committed WHERE move_id = ?', moveId);
    return row && { role: row.role, receipt: JSON.parse(row.receipt) };
  }

  // The vault a move id that ended here belongs to: the one its stored refusal or receipt names (null for a move id that
  // has not ended here). A stop is resolved against it before anything this Hub holds or books now (sql-hub.mjs, #names).
  endedVault(moveId) {
    const ended = this.cancelled(moveId)?.proof ?? this.committed(moveId)?.receipt;
    return ended?.payload?.vault ?? null;
  }

  #commit(role, receipt) {
    this.storage.exec(`CREATE TABLE IF NOT EXISTS hosting_committed (
      move_id TEXT PRIMARY KEY, role TEXT NOT NULL, receipt TEXT NOT NULL)`);
    this.storage.run('INSERT INTO hosting_committed VALUES (?, ?, ?)', receipt.payload.moveId, role, encode(receipt));
    this.#markHosted();
  }

  // Whether the vault has hosted history: this Hub stored a host.transfer receipt of it at some time.
  hostedHistory() {
    return Boolean(this.storage.get("SELECT 1 FROM hub_meta WHERE key = 'hosted_history'") || this.state()?.receipt);
  }

  #markHosted() {
    this.storage.run("INSERT OR IGNORE INTO hub_meta (key, value) VALUES ('hosted_history', '1')");
  }

  // A personal Hub on Crescent Cloud's side of a transfer of a vault with hosted history (decision 6).
  #handover(index) {
    if (this.hostedService || (!this.hostedHistory() && index <= 1)) return null;
    return { ...fail('NOT_READY'), reason: 'hosted' };
  }

  // The one open booking of this Hub, kept before anything else of the move is. A move home's (direction 'to-personal'):
  // Crescent Cloud's booking by the accounts service (prepareTransfer, packages/cloud/cloud.mjs), with the ordinary member
  // that pauses it and, while the vault is lapsed, may seal its export checkpoint and add a missing Recovery Kit, and the
  // destination's transport pin; it ends with the move (switch, resume, expire). An upload's ('to-cloud'): the
  // destination's preflight books it before the source may freeze, with the vault, the member and the source's pin (the
  // Node reference has no accounts service booking of uploads); prepare turns it into the staged copy, and refuse ends it.
  // So a stop naming either kind of move in the other direction finds it and changes nothing.
  booking() {
    const row = this.storage.get("SELECT value FROM hub_meta WHERE key = 'hosting_booking'");
    return row ? JSON.parse(row.value) : null;
  }

  book({ moveId, member, destination }) {
    if (this.cancelled(moveId)) return fail('MOVE_CANCELLED');
    const done = this.committed(moveId);
    if (done) return { ...fail('MOVE_FINISHED'), receipt: done.receipt };
    const current = this.booking();
    if (current) {
      if (current.moveId !== moveId) return fail('MOVE_IN_PROGRESS');
      return current.direction === 'to-personal' && current.member === member && current.destination === destination
        ? { ok: true } : fail('VAULT_BINDING_CONFLICT');
    }
    const state = this.state();
    if (state && state.phase !== 'active') return fail('MOVE_IN_PROGRESS');
    this.storage.run("INSERT INTO hub_meta (key, value) VALUES ('hosting_booking', ?)",
      encode({ moveId, direction: 'to-personal', member, destination }));
    return { ok: true };
  }

  #endBooking(moveId) {
    if (this.booking()?.moveId === moveId) this.storage.run("DELETE FROM hub_meta WHERE key = 'hosting_booking'");
  }

  // An upload's booking at its destination, if it is this move by this member from this source pin; null otherwise.
  #reserved(moveId, device, source) {
    const booking = this.booking();
    return booking?.direction === 'to-cloud' && booking.moveId === moveId && booking.member === device &&
      booking.source === b64(pin(source)) ? booking : null;
  }

  // The part this Hub plays in the open move with this id, if any: an upload's destination ('reserved', then 'staged') or
  // source ('frozen'), a move home's source ('booked', then 'paused') or destination ('receiving', then 'ready').
  #openRole(moveId, state = this.state()) {
    const booking = this.booking();
    if (booking?.moveId === moveId) {
      if (booking.direction === 'to-cloud') return 'reserved';
      return state?.phase === 'paused' ? 'paused' : 'booked';
    }
    const open = ['staged', 'frozen'].includes(state?.phase) ? state.offer?.payload
      : ['paused', 'ready'].includes(state?.phase) ? state.intent?.payload : state?.phase === 'receiving' ? state : null;
    return open?.moveId === moveId ? state.phase : null;
  }

  createStaging() {
    this.storage.exec(`
      CREATE TABLE IF NOT EXISTS hosting_bundle (
        id INTEGER PRIMARY KEY CHECK (id = 1), membership TEXT NOT NULL, checkpoint TEXT NOT NULL,
        bytes INTEGER NOT NULL, items INTEGER NOT NULL
      );
      CREATE TABLE IF NOT EXISTS hosting_files (
        hash TEXT PRIMARY KEY, bytes INTEGER NOT NULL, body BLOB NOT NULL
      );
    `);
  }

  #dropStaging() {
    this.createStaging();
    this.storage.exec('DELETE FROM hosting_files; DELETE FROM hosting_bundle;');
  }

  *inventory(table, verifyBytes = false) {
    let after = '';
    for (;;) {
      // These names are selected by the adapter and never come from request inputs.
      const rows = table === 'live'
        ? this.storage.all('SELECT hash, size AS bytes FROM blobs WHERE hash > ? ORDER BY hash LIMIT 256', after)
        : this.storage.all('SELECT hash, bytes FROM hosting_files WHERE hash > ? ORDER BY hash LIMIT 256', after);
      if (!rows.length) return;
      for (const row of rows) {
        if (verifyBytes) {
          const file = table === 'live'
            ? this.storage.get('SELECT body FROM blobs WHERE hash = ?', row.hash)
            : this.storage.get('SELECT body FROM hosting_files WHERE hash = ?', row.hash);
          const payload = Buffer.from(file.body);
          if (payload.length !== row.bytes || sha256(payload).toString('hex') !== row.hash) {
            // A corrupt object cannot be copied or signed into a valid destination inventory.
            yield { hash: '', bytes: 0 };
            return;
          }
        }
        yield { hash: row.hash, bytes: row.bytes };
      }
      after = rows.at(-1).hash;
    }
  }

  // Upload, source: freezes local writes and signs the offer.
  freeze({ intent, device, authorityKey, destination, membership, checkpoint, head }) {
    const state = this.state();
    const proposal = intent?.payload;
    if (!proposal || proposal.member !== device) return fail('UNAUTHORIZED');
    if (this.cancelled(proposal.moveId)) return fail('MOVE_CANCELLED');
    const done = this.committed(proposal.moveId);
    if (done) return done.role === 'completed' && same(intent, intentOf(done.receipt))
      ? { ok: true, offer: offerOf(done.receipt) } : fail('MOVE_IN_PROGRESS');
    if (state?.phase === 'frozen') {
      return same(intent, intentOf(state.offer)) ? { ok: true, offer: state.offer } : fail('MOVE_IN_PROGRESS');
    }
    if (state && state.phase !== 'active') return fail('MOVE_IN_PROGRESS');
    if (!checkpoint || checkpoint.upTo !== head) return fail('NOT_READY');
    if (state?.receipt && state.receipt.payload.destination !== b64(authorityKey.publicKey)) return fail('UNAUTHORIZED');
    const expected = { destination: pin(destination), previous: previousReceipt(state), minimumHead: head };
    const offer = offerHostingTransfer(intent, authorityKey, membership, expected);
    verifyHostingCopy(offer, membership, checkpoint, this.inventory('live', true));
    this.save({ phase: 'frozen', offer, receipt: state?.receipt ?? null });
    return { ok: true, offer };
  }

  // What an upload's destination expects of the source it pinned, at its preflight and its prepare: this Hub has no
  // vault, or the vault left it to that source (its receipt's chain continues).
  #incoming(state, { authorityKey, source, previous, knownMembership, head }) {
    if ((head && state?.phase !== 'moved') || (state?.phase === 'moved' && !state.receipt) ||
        (state && !['moved', 'vacant'].includes(state.phase))) return fail('MOVE_IN_PROGRESS');
    if (state?.receipt && (state.receipt.payload.destination !== b64(pin(source)) ||
      state.receipt.payload.source !== b64(authorityKey.publicKey))) return fail('UNAUTHORIZED');
    return { ok: true, expected: { source: pin(source), destination: authorityKey.publicKey,
      previous: state ? previousReceipt(state) : previous ?? EMPTY_HOSTING_HISTORY, knownMembership, minimumHead: head } };
  }

  // Upload, destination: checks the member's intent before the source freezes, so that a refusal costs the source
  // nothing. A preflight that answers ready books the move first (booking): the source may freeze only after it, and a
  // stop before the offer arrives then finds the upload. A refused preflight stores nothing. While the booking is open,
  // a preflight of another move answers MOVE_IN_PROGRESS; one of this move checks again and answers the same.
  preflight({ intent, device, authorityKey, source, previous, membership, checkpoint, knownMembership, head, admit }) {
    const proposal = intent?.payload;
    if (!proposal || proposal.member !== device) return fail('UNAUTHORIZED');
    if (this.cancelled(proposal.moveId)) return fail('MOVE_CANCELLED');
    const done = this.committed(proposal.moveId);
    if (done) return done.role === 'activated' && same(intent, intentOf(done.receipt)) ? { ok: true, ready: true }
      : fail('MOVE_IN_PROGRESS');
    const handover = this.#handover(proposal.index);
    if (handover) return handover;
    const state = this.state();
    if (state?.phase === 'staged') return same(intent, intentOf(state.offer)) ? { ok: true, ready: true } : fail('MOVE_IN_PROGRESS');
    const booked = this.#reserved(proposal.moveId, device, source);
    if (this.booking() && (!booked || booked.vault !== proposal.vault)) return fail('MOVE_IN_PROGRESS');
    const incoming = this.#incoming(state, { authorityKey, source, previous, knownMembership, head });
    if (!incoming.ok) return incoming;
    verifyHostingIntent(intent, membership, incoming.expected);
    verifyHostingCheckpoint(intent, membership, checkpoint);
    const refusal = admit?.({ membership, checkpoint, inventory: proposal.inventory });
    if (refusal) return refusal;
    if (!booked) {
      this.storage.run("INSERT INTO hub_meta (key, value) VALUES ('hosting_booking', ?)", encode({ moveId: proposal.moveId,
        direction: 'to-cloud', vault: proposal.vault, member: device, source: b64(pin(source)) }));
    }
    return { ok: true, ready: true };
  }

  // Upload, destination: stages the offered checkpoint and chain. The move's booking (preflight), if it has one, ends here:
  // the staged copy holds the move from now on. Another move's open booking answers MOVE_IN_PROGRESS.
  prepare({ offer, device, authorityKey, source, previous, membership, checkpoint, knownMembership, head, admit }) {
    const state = this.state();
    if (offer?.payload?.member !== device) return fail('UNAUTHORIZED');
    if (this.cancelled(offer.payload.moveId)) return fail('MOVE_CANCELLED');
    const done = this.committed(offer.payload.moveId);
    if (done) return done.role === 'activated' && same(offer, offerOf(done.receipt)) ? { ok: true, receipt: done.receipt }
      : fail('MOVE_IN_PROGRESS');
    const handover = this.#handover(offer.payload.index);
    if (handover) return handover;
    if (state?.phase === 'staged') return same(offer, state.offer) ? { ok: true, staged: true } : fail('MOVE_IN_PROGRESS');
    if (this.booking() && this.#reserved(offer.payload.moveId, device, source)?.vault !== offer.payload.vault)
      return fail('MOVE_IN_PROGRESS');
    const incoming = this.#incoming(state, { authorityKey, source, previous, knownMembership, head });
    if (!incoming.ok) return incoming;
    const { expected } = incoming;
    verifyHostingOffer(offer, membership, expected);
    verifyHostingCheckpoint(offer, membership, checkpoint);
    const refusal = admit?.({ membership, checkpoint, inventory: offer.payload.inventory });
    if (refusal) return refusal;
    this.createStaging();
    this.storage.run('INSERT INTO hosting_bundle VALUES (1, ?, ?, 0, 0)', encode(membership), encode(checkpoint));
    this.#endBooking(offer.payload.moveId);
    this.save({ phase: 'staged', offer, before: state, receipt: state?.receipt ?? null, previous: expected.previous });
    return { ok: true, staged: true };
  }

  // The booking a staged file belongs to: an upload's staged offer, or a move home being received.
  #staging(moveId, device) {
    const state = this.state();
    const staged = state?.phase === 'staged' ? state.offer.payload : state?.phase === 'receiving' ? state : null;
    if (staged?.moveId !== moveId) return fail('NOT_FOUND');
    if (staged.member !== device) return fail('UNAUTHORIZED');
    return { ok: true, limit: state.phase === 'staged' ? staged.inventory : null };
  }

  // A file already staged under this hash whose stored bytes are not the file (damaged where it is kept) is replaced: it
  // is charged only what it changes (no new item, the difference in bytes), as at Crescent Cloud's Worker, so the retry
  // that repairs it fits a full inventory. `room`: the bytes the destination's plan allows the whole staged copy (its
  // checkpoint and files) now, checked for every file that adds bytes, as the Worker does (none for a personal Hub).
  stage({ moveId, device, hash, bytes, room }) {
    const staging = this.#staging(moveId, device);
    if (!staging.ok) return staging;
    const body = Buffer.from(bytes);
    if (!body.length || body.length > MAX_BLOB_BYTES) return fail('BAD_REQUEST');
    if (sha256(body).toString('hex') !== hash) return fail('BLOB_MISMATCH');
    const stored = this.storage.get('SELECT bytes, body FROM hosting_files WHERE hash = ?', hash);
    if (stored && Buffer.from(stored.body).equals(body)) return { ok: true, stored: false };
    const bundle = this.storage.get('SELECT bytes, items, octet_length(checkpoint) AS checkpoint FROM hosting_bundle WHERE id = 1');
    const addedItems = stored ? 0 : 1;
    const addedBytes = body.length - (stored?.bytes ?? 0);
    const { limit } = staging;
    if (limit && (bundle.bytes + addedBytes > limit.bytes || bundle.items + addedItems > limit.items)) return fail('STORAGE_FULL');
    if (limit && room !== undefined && addedBytes > 0 && bundle.checkpoint + bundle.bytes + addedBytes > room) return fail('STORAGE_FULL');
    if (stored) this.storage.run('DELETE FROM hosting_files WHERE hash = ?', hash);
    this.storage.run('UPDATE hosting_bundle SET bytes = bytes + ?, items = items + ? WHERE id = 1', addedBytes, addedItems);
    this.storage.run('INSERT INTO hosting_files VALUES (?, ?, ?)', hash, body.length, body);
    return { ok: true, stored: true };
  }

  // The host's room for files (setBlobQuota), which an installed copy's files must fit like any put (sql-hub.mjs,
  // putBlob): installing replaces every file the Hub kept, so the staged ones are all it then holds.
  #blobQuotaRefusal(inventory) {
    const quota = this.storage.get("SELECT value FROM hub_meta WHERE key = 'blob_quota'")?.value;
    return quota !== undefined && inventory.bytes > Number(quota) ? fail('STORAGE_FULL') : null;
  }

  unstage({ moveId, device, hash }) {
    const staging = this.#staging(moveId, device);
    if (!staging.ok) return staging;
    const file = this.storage.get('DELETE FROM hosting_files WHERE hash = ? RETURNING bytes', hash);
    if (file) this.storage.run('UPDATE hosting_bundle SET bytes = bytes - ?, items = items - 1 WHERE id = 1', file.bytes);
    return { ok: true, deleted: Boolean(file) };
  }

  // Upload, destination, the switch: signs last. A retry gets the stored receipt, also after later moves.
  activate({ moveId, device, authorityKey, source, install, admit }) {
    if (this.cancelled(moveId)) return fail('MOVE_CANCELLED');
    const done = this.committed(moveId);
    if (done) return done.role === 'activated' && done.receipt.payload.member === device ? { ok: true, receipt: done.receipt }
      : fail('MOVE_IN_PROGRESS');
    const state = this.state();
    if (state?.phase !== 'staged' || state.offer.payload.moveId !== moveId) return fail('NOT_FOUND');
    if (state.offer.payload.member !== device) return fail('UNAUTHORIZED');
    const handover = this.#handover(state.offer.payload.index);
    if (handover) return handover;
    const { membership: records, checkpoint: snapshot } = this.storage.get('SELECT * FROM hosting_bundle WHERE id = 1');
    const membership = JSON.parse(records);
    const checkpoint = JSON.parse(snapshot);
    const inventory = verifyHostingCopy(state.offer, membership, checkpoint, this.inventory('staged', true));
    const refusal = admit?.({ membership, checkpoint, inventory }) ?? this.#blobQuotaRefusal(inventory);
    if (refusal) return refusal;
    const receipt = acceptHostingTransfer(state.offer, authorityKey, membership,
      { source: pin(source), previous: state.previous });
    const result = install(membership, checkpoint);
    if (!result.ok) return result;
    this.storage.exec(`INSERT INTO blobs SELECT hash, bytes, body FROM hosting_files;
      DELETE FROM hosting_files; DELETE FROM hosting_bundle;`);
    this.#commit('activated', receipt);
    this.save({ phase: 'active', receipt });
    return { ok: true, receipt };
  }

  // Upload, destination: the terminal refusal of a booking, signed over the whole booking (any offer for the move id).
  // The first terminal step wins: after activation it answers the receipt. A move id this Hub knows otherwise than as an
  // upload it is the destination of (refused or committed in another role, or open in another role) answers NOT_FOUND
  // and changes nothing. A booked upload (preflight answered ready; the source may have frozen, its offer has not
  // arrived) ends with this refusal, which is what that source resumes on.
  refuse({ moveId, vault, authorityKey }) {
    const cancelled = this.cancelled(moveId);
    if (cancelled && cancelled.direction !== 'incoming') return fail('NOT_FOUND');
    const done = this.committed(moveId);
    if (done) return done.role === 'activated' ? { ok: true, receipt: done.receipt } : fail('NOT_FOUND');
    const state = this.state();
    const role = this.#openRole(moveId, state);
    if (role && !['reserved', 'staged'].includes(role)) return fail('NOT_FOUND');
    let refusal = cancelled?.proof;
    if (!refusal) {
      refusal = refuseHostingTransfer({ vault, moveId, direction: 'to-cloud' }, authorityKey);
      this.cancel(moveId, 'incoming', refusal);
    }
    if (role === 'reserved') this.#endBooking(moveId);
    if (role === 'staged') {
      this.#dropStaging();
      this.#restore(state.before ?? null);
    }
    return { ok: true, refusal };
  }

  // Upload, source: resumes on the destination's signed refusal of the booking. A source that never froze for this move
  // (the refusal came before its freeze: it serves) keeps the refusal as the move id's end, so a delayed freeze of it is
  // MOVE_CANCELLED; `vault` is this Hub's own vault, which the refusal must name. A source frozen for another move, or
  // in another move's phase, answers MOVE_IN_PROGRESS and keeps nothing: that is no cleanup of this move.
  abort({ refusal, device, destination, vault }) {
    const state = this.state();
    const moveId = refusal?.payload?.moveId;
    const cancelled = this.cancelled(moveId);
    if (cancelled) return cancelled.direction === 'outgoing' && same(refusal, cancelled.proof) ? { ok: true } : fail('MOVE_CANCELLED');
    if (this.committed(moveId)) return fail('MOVE_IN_PROGRESS');
    const frozen = state?.phase === 'frozen';
    if (frozen ? state.offer.payload.moveId !== moveId : state && state.phase !== 'active') return fail('MOVE_IN_PROGRESS');
    if (frozen && state.offer.payload.member !== device) return fail('UNAUTHORIZED');
    verifyHostingRefusal(refusal, { vault: frozen ? state.offer.payload.vault : vault, moveId, direction: 'to-cloud',
      authority: pin(destination) });
    this.cancel(moveId, 'outgoing', refusal);
    if (frozen) this.save({ phase: 'active', receipt: state.receipt });
    return { ok: true };
  }

  // Upload, source: stores the destination's receipt.
  complete({ receipt, device, authorityKey, destination, membership }) {
    if (!receipt || receipt.payload?.member !== device) return fail('UNAUTHORIZED');
    const done = this.committed(receipt.payload.moveId);
    if (done) return done.role === 'completed' && same(receipt, done.receipt) ? { ok: true } : fail('MOVE_IN_PROGRESS');
    const state = this.state();
    if (!state?.offer) return fail('UNAUTHORIZED');
    if (state.phase !== 'frozen' || !same(offerOf(receipt), state.offer)) return fail('MOVE_IN_PROGRESS');
    verifyHostingReceipt(receipt, membership, { source: authorityKey.publicKey, destination: pin(destination),
      previous: previousReceipt(state) });
    this.#commit('completed', receipt);
    this.save({ phase: 'moved', offer: state.offer, receipt });
    return { ok: true };
  }

  // Move home, source: stops writes at the member's intent for the exact head, checkpoint, chain and files, until a
  // deadline (PAUSE_MS from now; the destination checks it before installing). Nothing of the source's is signed yet, so
  // it can still serve again on its own (resume, expire). `booked`: Crescent Cloud pauses only the move the accounts
  // service booked (book), for its member and destination.
  pause({ intent, device, authorityKey, destination, membership, checkpoint, head, now, booked = false }) {
    const state = this.state();
    const proposal = intent?.payload;
    if (!proposal || proposal.member !== device) return fail('UNAUTHORIZED');
    if (this.cancelled(proposal.moveId)) return fail('MOVE_CANCELLED');
    const done = this.committed(proposal.moveId);
    if (done) return done.role === 'switched' && same(intentOf(intent), intentOf(done.receipt)) ? { ok: true, paused: true }
      : fail('MOVE_IN_PROGRESS');
    if (state?.phase === 'paused') {
      return same(intentOf(intent), state.intent) ? { ok: true, paused: true, deadline: state.deadline } : fail('MOVE_IN_PROGRESS');
    }
    const handover = this.#handover(proposal.index);
    if (handover) return handover;
    if (booked) {
      const booking = this.booking();
      if (booking?.moveId !== proposal.moveId || booking.direction !== 'to-personal') return fail('NOT_FOUND');
      if (booking.member !== device || booking.destination !== b64(pin(destination))) return fail('UNAUTHORIZED');
    }
    if (state && state.phase !== 'active') return fail('MOVE_IN_PROGRESS');
    if (!checkpoint || checkpoint.upTo !== head) return fail('NOT_READY');
    verifyHostingIntent(intentOf(intent), membership,
      { source: authorityKey.publicKey, destination: pin(destination), previous: previousReceipt(state), minimumHead: head });
    verifyHostingCopy(intent, membership, checkpoint, this.inventory('live', true));
    const deadline = now + PAUSE_MS;
    this.save({ phase: 'paused', intent: intentOf(intent), deadline, receipt: state?.receipt ?? null });
    return { ok: true, paused: true, deadline };
  }

  // Move home, source: a pause past its deadline closes with the signed refusal of the booking, and the source serves
  // again. It runs in a transaction of its own, before the call that noticed it (sql-hub.mjs), so a refused call cannot
  // roll it back; a caller that holds one transaction for both commits it even when the call is refused (cloud.mjs). A
  // refused closing is the answer, and closed is true only once the source has left the pause.
  expire({ now, authorityKey }) {
    const state = this.state();
    if (state?.phase !== 'paused' || !(now > state.deadline)) return { ok: true, closed: false };
    const { moveId, vault } = state.intent.payload;
    const resumed = this.resume({ moveId, vault, authorityKey });
    if (!resumed.ok) return resumed;
    return this.state()?.phase === 'paused' ? fail('MOVE_IN_PROGRESS') : { ok: true, closed: true };
  }

  // Move home, source, the switch: the destination's ready becomes the receipt, signed last. A retry gets the same one.
  switch({ ready, authorityKey, destination, membership }) {
    const moveId = ready?.payload?.moveId;
    const cancelled = this.cancelled(moveId);
    if (cancelled) return { ...fail('MOVE_CANCELLED'), ...(cancelled.direction === 'paused' ? { refusal: cancelled.proof } : {}) };
    const done = this.committed(moveId);
    if (done) return done.role === 'switched' && same(ready, readyOf(done.receipt)) ? { ok: true, receipt: done.receipt }
      : fail('MOVE_IN_PROGRESS');
    const state = this.state();
    if (state?.phase !== 'paused' || state.intent.payload.moveId !== moveId) return fail('NOT_FOUND');
    if (!ready || typeof ready !== 'object' || !same(intentOf(ready), state.intent)) return fail('MOVE_IN_PROGRESS');
    const handover = this.#handover(state.intent.payload.index);
    if (handover) return handover;
    const receipt = switchHostingTransfer(ready, authorityKey, membership,
      { destination: pin(destination), previous: previousReceipt(state) });
    this.#commit('switched', receipt);
    this.#endBooking(moveId);
    this.save({ phase: 'moved', intent: state.intent, receipt });
    return { ok: true, receipt };
  }

  // Move home, source: closes the attempt before the switch and serves again; also fences a move id before its pause.
  // The first terminal step wins: after the switch it answers the receipt. A move id this Hub knows otherwise than as a
  // move home it is the source of answers NOT_FOUND and changes nothing.
  resume({ moveId, vault, authorityKey }) {
    const cancelled = this.cancelled(moveId);
    if (cancelled && cancelled.direction !== 'paused') return fail('NOT_FOUND');
    const done = this.committed(moveId);
    if (done) return done.role === 'switched' ? { ok: true, receipt: done.receipt } : fail('NOT_FOUND');
    const state = this.state();
    const role = this.#openRole(moveId, state);
    if (role && !['booked', 'paused'].includes(role)) return fail('NOT_FOUND');
    let refusal = cancelled?.proof;
    if (!refusal) {
      refusal = refuseHostingTransfer({ vault, moveId, direction: 'to-personal' }, authorityKey);
      this.cancel(moveId, 'paused', refusal);
    }
    this.#endBooking(moveId);
    if (role === 'paused') this.save({ phase: 'active', receipt: state.receipt });
    return { ok: true, refusal };
  }

  // A Hub the vault left, which other Hubs hosted since, catches up with the receipts made after the one it holds: at
  // most MAX_FOLLOWED_RECEIPTS (64) new ones a call. The caller may send published history that overlaps what this Hub already
  // followed (from the vault's first receipt, say): the receipt this Hub holds is found in it by its index and must be
  // exactly that receipt, and only what comes after it is verified. Those are verified link by link from this Hub's own
  // position: the pin its receipt names, that receipt's hash and head, and its membership tip, which the vault's current
  // chain (`membership`) must hold. They are also checked against this Hub's own chain and head (knownMembership, head),
  // if it still has them. The last of them becomes this Hub's position, kept with the vault, and so does the vault's
  // hosted history. Nothing here compares the position with any source: the caller does that at the end (receive).
  #follow(state, { receipts, membership, knownMembership, head }) {
    if (!state?.receipt) return fail('BAD_REQUEST');
    if (!Array.isArray(receipts)) invalid('receipt history');
    const anchor = state.receipt;
    const at = receipts.findIndex((receipt) => receipt?.payload?.index === anchor.payload.index);
    if (at >= 0 && !sameInput(receipts[at], anchor)) invalid('receipt history forks from the receipt this Hub holds');
    const after = at >= 0 ? receipts.slice(at + 1) : receipts;
    if (!after.length) return { ok: true, state };
    const { membershipIndex, membershipHead } = anchor.payload;
    const tip = Array.isArray(membership) ? membership[membershipIndex - 1] : undefined;
    let held = false;
    try {
      held = tip !== undefined && recordHash(tip) === membershipHead;
    } catch {
      // A record that does not even encode is not the tip.
    }
    if (!held) invalid('membership does not hold the tip of the receipt this Hub holds');
    followHostingReceipts({ receipts: after, membership, pinned: pin(anchor.payload.destination),
      previous: previousReceipt(state), knownMembership, minimumHead: Math.max(head, anchor.payload.head),
      fromHead: anchor.payload.head });
    const next = { ...state, receipt: after.at(-1), followed: true };
    this.save(next);
    this.#markHosted();
    return { ok: true, state: next };
  }

  // A former Hub catches up with one batch of receipts (#follow) without starting a copy: for a history longer than one
  // batch, the caller follows batch after batch, then receives from the source the last receipt names. Each batch is kept
  // as it is verified, so a restart between batches goes on from the last one. Answers the position and the Hub it names.
  // A Hub that serves the vault answers MOVE_IN_PROGRESS, as receive does: one in a move's phase, and one that holds the
  // vault without any authority state (created here and never moved: head above 0), and so does one with an open
  // booking. A Hub with neither the vault nor a stored receipt has no position to follow from: BAD_REQUEST.
  follow({ receipts, membership, knownMembership, head }) {
    const state = this.state();
    if ((state ? !['moved', 'vacant'].includes(state.phase) : head) || this.booking()) return fail('MOVE_IN_PROGRESS');
    const followed = this.#follow(state, { receipts, membership, knownMembership, head });
    if (!followed.ok) return followed;
    const { receipt } = followed.state;
    return { ok: true, index: receipt.payload.index, hash: hostingTransferHash(receipt), hub: receipt.payload.destination };
  }

  // Move home, destination: starts receiving the copy while the source still serves. Only a Hub without the vault, or one
  // the vault left (its receipt's chain continues), receives it. `previous` is the receipt chain a Hub without the vault
  // continues: the last receipt the accounts service published. A Hub the vault left, which other Hubs hosted since,
  // follows the receipts made after the one it holds first (follow; the last batch may come with `receipts`, with the
  // vault's current chain, `membership`), and then receives from the source the last of them names.
  receive({ moveId, device, authorityKey, source, previous, head, receipts, membership, knownMembership }) {
    let state = this.state();
    if (this.cancelled(moveId)) return fail('MOVE_CANCELLED');
    if (this.committed(moveId)) return fail('MOVE_IN_PROGRESS');
    if (['receiving', 'ready'].includes(state?.phase)) {
      const current = state.phase === 'ready' ? state.intent.payload : state;
      return current.moveId === moveId && current.member === device ? { ok: true } : fail('MOVE_IN_PROGRESS');
    }
    if ((state ? !['moved', 'vacant'].includes(state.phase) : head) || this.booking()) return fail('MOVE_IN_PROGRESS');
    if (receipts !== undefined) {
      const followed = this.#follow(state, { receipts, membership, knownMembership, head });
      if (!followed.ok) return followed;
      state = followed.state;
    }
    if (state?.receipt && (state.receipt.payload.destination !== b64(pin(source)) ||
        (!state.followed && state.receipt.payload.source !== b64(authorityKey.publicKey)))) return fail('UNAUTHORIZED');
    this.#dropStaging();
    this.storage.run("INSERT INTO hosting_bundle VALUES (1, '[]', 'null', 0, 0)");
    this.save({ phase: 'receiving', moveId, member: device, source: b64(pin(source)), before: state,
      previous: state ? previousReceipt(state) : previous ?? EMPTY_HOSTING_HISTORY });
    return { ok: true };
  }

  // Move home, destination: installs the copy durably and verifies everything opening needs, and only then signs ready.
  // The vault stays closed to writes until the switch's receipt opens it (open). A retry gets the same ready.
  ready({ intent, device, authorityKey, membership, checkpoint, knownMembership, head, install }) {
    const state = this.state();
    const proposal = intent?.payload;
    if (!proposal || proposal.member !== device) return fail('UNAUTHORIZED');
    if (this.cancelled(proposal.moveId)) return fail('MOVE_CANCELLED');
    if (state?.phase === 'ready' || (state?.phase === 'active' && state.ready)) {
      return same(intentOf(intent), state.intent) ? { ok: true, ready: state.ready } : fail('MOVE_IN_PROGRESS');
    }
    if (state?.phase !== 'receiving' || state.moveId !== proposal.moveId) return fail('NOT_FOUND');
    if (state.member !== device) return fail('UNAUTHORIZED');
    const expected = { source: pin(state.source), destination: authorityKey.publicKey, previous: state.previous,
      knownMembership, minimumHead: Math.max(head, state.before?.receipt?.payload.head ?? 0) };
    verifyHostingCheckpoint(intent, membership, checkpoint);
    const inventory = verifyHostingCopy(intent, membership, checkpoint, this.inventory('staged', true));
    // Before ready is signed: Crescent Cloud retires its copy once the switch confirms this one.
    const full = this.#blobQuotaRefusal(inventory);
    if (full) return full;
    const ready = readyHostingTransfer(intent, authorityKey, membership, expected);
    const result = install(membership, checkpoint);
    if (!result.ok) return result;
    this.storage.exec(`INSERT INTO blobs SELECT hash, bytes, body FROM hosting_files;
      DELETE FROM hosting_files; DELETE FROM hosting_bundle;`);
    this.save({ phase: 'ready', intent: intentOf(intent), ready, source: state.source, previous: state.previous,
      before: state.before });
    return { ok: true, ready };
  }

  // Move home, destination: the switch's receipt for the exact ready opens the installed vault.
  open({ receipt, device, authorityKey, membership }) {
    const done = this.committed(receipt?.payload?.moveId);
    if (done) return done.role === 'opened' && same(receipt, done.receipt) ? { ok: true } : fail('MOVE_IN_PROGRESS');
    const state = this.state();
    if (state?.phase !== 'ready' || receipt?.payload?.moveId !== state.intent.payload.moveId) return fail('NOT_FOUND');
    if (state.intent.payload.member !== device) return fail('UNAUTHORIZED');
    if (!same(intentOf(receipt), state.intent) || receipt.destinationSignature !== state.ready.destinationSignature)
      return fail('MOVE_IN_PROGRESS');
    verifyHostingReceipt(receipt, membership, { source: pin(state.source), destination: authorityKey.publicKey,
      previous: state.previous });
    this.#commit('opened', receipt);
    this.save({ phase: 'active', intent: state.intent, ready: state.ready, receipt });
    return { ok: true };
  }

  // Move home, destination: drops what it received. An installed copy goes only on the source's signed refusal of the
  // booking; a copy still being received goes on request.
  discard({ moveId, refusal, device, vault, wipe }) {
    const state = this.state();
    const current = state?.phase === 'ready' ? state.intent.payload : state?.phase === 'receiving' ? state : null;
    if (current?.moveId !== moveId) return this.cancelled(moveId) ? { ok: true } : fail('NOT_FOUND');
    if (current.member !== device) return fail('UNAUTHORIZED');
    if (state.phase === 'ready' || refusal) {
      verifyHostingRefusal(refusal, { vault, moveId, direction: 'to-personal', authority: pin(state.source) });
      this.cancel(moveId, 'received', refusal);
    }
    if (state.phase === 'ready') wipe();
    this.#dropStaging();
    this.#restore(state.before ?? null);
    return { ok: true };
  }
}
