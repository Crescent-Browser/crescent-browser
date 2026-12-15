// Copyright 2026 Crescent Authors. MIT License.
// Transport authorities sign in their own roles. Only the consenting member
// belongs to the vault and can sign content or open an epoch key.
import { createHash } from 'node:crypto';
import { b64, unb64 } from './b64.mjs';
import { encodeBytes } from './cjson.mjs';
import { sha256, sign, validPublicKey, verify } from './crypto.mjs';
import { checkSnapshot, ProtocolError, verifySnapshot } from './envelope.mjs';
import { ID22 } from './ids.mjs';
import { recordHash, verifyChain, ZERO_HASH } from './membership.mjs';
import { MAX_BLOB_BYTES } from './refhub.mjs';

const HEX = /^[a-f0-9]{64}$/;
const UUID4 = /^[a-f0-9]{8}-[a-f0-9]{4}-4[a-f0-9]{3}-[89ab][a-f0-9]{3}-[a-f0-9]{12}$/;
const TRANSFER_FIELDS = [
  'v', 'type', 'vault', 'moveId', 'index', 'prev', 'source', 'destination', 'member',
  'head', 'membershipIndex', 'membershipHead', 'epoch', 'checkpoint', 'inventory',
];
const validInt = (value, min = 0) => Number.isSafeInteger(value) && value >= min;
const isHash = (value) => typeof value === 'string' && HEX.test(value);
const invalid = (message) => { throw new ProtocolError('BAD_HOSTING_TRANSFER', message); };
const digest = (value) => sha256(encodeBytes(value)).toString('hex');
const exactKeys = (value, keys) => value && typeof value === 'object' && !Array.isArray(value) &&
  Object.keys(value).length === keys.length && keys.every((key) => Object.hasOwn(value, key));
const roleBytes = (payload, role) => Buffer.concat([Buffer.from('crescent/v2/hosting-transfer/' + role + '\0'), encodeBytes(payload)]);
const verifyRole = (payload, role, proof, key) => {
  try {
    if (!verify(key, roleBytes(payload, role), unb64(proof, { exact: 64 }))) invalid(role + ' signature');
  } catch (error) {
    if (error instanceof ProtocolError) throw error;
    invalid(role + ' signature encoding');
  }
};
const signRole = (payload, role, key) => b64(sign(key.privateKey, key.publicKey, roleBytes(payload, role)));
const intentOf = ({ payload, memberSignature }) => ({ payload, memberSignature });
export const hostingTransferHash = digest;
export const EMPTY_HOSTING_HISTORY = Object.freeze({ index: 0, hash: ZERO_HASH });

function publicKey(text) {
  try {
    const key = unb64(text, { exact: 65 });
    if (validPublicKey(key)) return key;
  } catch {
    // Untrusted input is refused uniformly.
  }
  invalid('transport public key');
}

export function describeInventory(files) {
  const hash = createHash('sha256').update('crescent/v2/hosting-inventory\0');
  let last = '';
  let items = 0;
  let bytes = 0;
  for (const file of files) {
    if (!exactKeys(file, ['hash', 'bytes']) || !isHash(file.hash) ||
        file.hash <= last || !validInt(file.bytes, 1) || file.bytes > MAX_BLOB_BYTES) invalid('file inventory');
    hash.update(file.hash + ':' + file.bytes + '\n');
    last = file.hash;
    items++;
    bytes += file.bytes;
    if (!validInt(items) || !validInt(bytes)) invalid('inventory size');
  }
  return { hash: hash.digest('hex'), items, bytes };
}

function checkTransfer(payload) {
  if (!exactKeys(payload, TRANSFER_FIELDS) || payload.v !== 2 || payload.type !== 'host.transfer' ||
      typeof payload.vault !== 'string' || !ID22.test(payload.vault) ||
      typeof payload.member !== 'string' || !ID22.test(payload.member) ||
      typeof payload.moveId !== 'string' || !UUID4.test(payload.moveId) ||
      ![payload.index, payload.head, payload.membershipIndex, payload.epoch].every((n) => validInt(n, 1)) ||
      ![payload.prev, payload.checkpoint, payload.membershipHead].every(isHash)) invalid('receipt fields');
  if ((payload.index === 1) !== (payload.prev === ZERO_HASH)) invalid('receipt previous hash');
  if (!exactKeys(payload.inventory, ['hash', 'items', 'bytes']) || !isHash(payload.inventory.hash) ||
      !validInt(payload.inventory.items) || !validInt(payload.inventory.bytes)) invalid('inventory commitment');
  const source = publicKey(payload.source);
  const destination = publicKey(payload.destination);
  if (source.equals(destination)) invalid('the transport pins are identical');
  return { source, destination };
}

export function describeHostingCheckpoint(membership, snapshot) {
  if (!Array.isArray(membership)) invalid('membership history');
  const chain = verifyChain(membership);
  checkSnapshot(snapshot);
  const author = chain.members.get(snapshot.device);
  if (snapshot.vault !== chain.vault || snapshot.membershipIndex !== chain.index ||
      snapshot.keyEpoch !== chain.epoch || !author?.active || author.role !== 'member' ||
      !verifySnapshot(snapshot, author.publicKey)) invalid('invalid checkpoint for the membership tip');
  if (![...chain.members.values()].some((entry) => entry.active && entry.role === 'recovery'))
    invalid('an active Recovery Kit is required');
  return {
    vault: chain.vault, head: snapshot.upTo, epoch: chain.epoch,
    membershipIndex: chain.index, membershipHead: chain.head, checkpoint: digest(snapshot),
  };
}

export function authorizeHostingTransfer({ source, destination, member, memberKey, moveId, previous = EMPTY_HOSTING_HISTORY,
  membership, checkpoint, files }) {
  const payload = { v: 2, type: 'host.transfer', ...describeHostingCheckpoint(membership, checkpoint),
    moveId, index: previous.index + 1, prev: previous.hash,
    source: b64(source), destination: b64(destination), member, inventory: describeInventory(files) };
  checkTransfer(payload);
  return { payload, memberSignature: signRole(payload, 'member', memberKey) };
}

export function verifyHostingIntent(intent, membership, { source, destination, previous = EMPTY_HOSTING_HISTORY,
  knownMembership = [], minimumHead = 0 } = {}) {
  if (!exactKeys(intent, ['payload', 'memberSignature'])) invalid('intent shape');
  if (!Array.isArray(membership) || !Array.isArray(knownMembership)) invalid('membership history');
  const { payload } = intent;
  const pins = checkTransfer(payload);
  if (!source?.equals(pins.source) || !destination?.equals(pins.destination)) invalid('transport pin mismatch');
  if (payload.index !== previous.index + 1 || payload.prev !== previous.hash || payload.head < minimumHead)
    invalid('receipt rollback or fork');
  const tip = membership[payload.membershipIndex - 1];
  if (!tip || recordHash(tip) !== payload.membershipHead || knownMembership.length > payload.membershipIndex)
    invalid('membership tip does not match');
  if (knownMembership.some((entry, i) => recordHash(entry) !== recordHash(membership[i])))
    invalid('membership history does not extend the known chain');
  const chain = verifyChain(membership.slice(0, payload.membershipIndex));
  if (chain.vault !== payload.vault || chain.epoch !== payload.epoch) invalid('membership identity');
  const member = chain.members.get(payload.member);
  if (!member?.active || member.role !== 'member') invalid('consent requires an active ordinary member');
  verifyRole(payload, 'member', intent.memberSignature, member.publicKey);
  return pins;
}

export function verifyHostingOffer(offer, membership, expected) {
  if (!exactKeys(offer, ['payload', 'memberSignature', 'sourceSignature'])) invalid('offer shape');
  const { sourceSignature, ...intent } = offer;
  const pins = verifyHostingIntent(intent, membership, expected);
  verifyRole(intent.payload, 'source', sourceSignature, pins.source);
  return pins;
}

export function offerHostingTransfer(intent, sourceKey, membership, expected) {
  verifyHostingIntent(intent, membership, { ...expected, source: sourceKey.publicKey });
  return { ...intent, sourceSignature: signRole(intent.payload, 'source', sourceKey) };
}

export function acceptHostingTransfer(offer, destinationKey, membership, expected) {
  verifyHostingOffer(offer, membership, { ...expected, destination: destinationKey.publicKey });
  return { ...offer, destinationSignature: signRole(offer.payload, 'destination', destinationKey) };
}

export function verifyHostingReceipt(receipt, membership, expected) {
  if (!exactKeys(receipt, ['payload', 'memberSignature', 'sourceSignature', 'destinationSignature'])) invalid('receipt shape');
  const { destinationSignature, ...offer } = receipt;
  const pins = verifyHostingOffer(offer, membership, expected);
  verifyRole(receipt.payload, 'destination', destinationSignature, pins.destination);
  return { index: receipt.payload.index, hash: hostingTransferHash(receipt), ...pins };
}

// What a receipt proves without its membership chain: its fields, its two transport pins and both transport authorities'
// signatures. The consenting member's signature needs the chain, so verifyHostingReceipt still has to run once the chain
// is known. A new hosting of a vault (Crescent Cloud hosting it again after its copy was retired) checks this much when
// it is booked, before any member has sent the chain.
export function verifyHostingReceiptAuthorities(receipt) {
  if (!exactKeys(receipt, ['payload', 'memberSignature', 'sourceSignature', 'destinationSignature'])) invalid('receipt shape');
  const { payload } = receipt;
  const pins = checkTransfer(payload);
  if (typeof receipt.memberSignature !== 'string') invalid('member signature encoding');
  verifyRole(payload, 'source', receipt.sourceSignature, pins.source);
  verifyRole(payload, 'destination', receipt.destinationSignature, pins.destination);
  return { index: payload.index, hash: hostingTransferHash(receipt), ...pins };
}

// A move home, where Crescent Cloud is the source, signs in the other order: Cloud signs last. The computer (the
// destination) signs the member's intent once its copy is installed and verified: that is "ready", which opens nothing.
// The source then completes it into the receipt: the same three signatures over the same payload as an offer accepted
// by its destination. The signatures are independent of each other, so the receipt's format and hash chain do not change.
export function readyHostingTransfer(intent, destinationKey, membership, expected) {
  verifyHostingIntent(intentOf(intent), membership, { ...expected, destination: destinationKey.publicKey });
  return { ...intentOf(intent), destinationSignature: signRole(intent.payload, 'destination', destinationKey) };
}

export function verifyHostingReady(ready, membership, expected) {
  if (!exactKeys(ready, ['payload', 'memberSignature', 'destinationSignature'])) invalid('ready shape');
  const pins = verifyHostingIntent(intentOf(ready), membership, expected);
  verifyRole(ready.payload, 'destination', ready.destinationSignature, pins.destination);
  return pins;
}

export function switchHostingTransfer(ready, sourceKey, membership, expected) {
  const pins = verifyHostingReady(ready, membership, { ...expected, source: sourceKey.publicKey });
  const receipt = { ...intentOf(ready), sourceSignature: signRole(ready.payload, 'source', sourceKey),
    destinationSignature: ready.destinationSignature };
  verifyHostingReceipt(receipt, membership, { ...expected, ...pins });
  return receipt;
}

// Crescent Cloud's final refusal of one booking: whatever was offered, intended or made ready under this move ID, the
// signing authority (the hosting generation's transport key) never commits it. It covers the whole booking, so a source
// that froze before its offer reached Cloud resumes on it too.
const REFUSAL_FIELDS = ['v', 'type', 'vault', 'moveId', 'direction', 'authority'];
function checkRefusal(payload) {
  if (!exactKeys(payload, REFUSAL_FIELDS) || payload.v !== 2 || payload.type !== 'host.refusal' ||
      typeof payload.vault !== 'string' || !ID22.test(payload.vault) ||
      typeof payload.moveId !== 'string' || !UUID4.test(payload.moveId) ||
      !['to-cloud', 'to-personal'].includes(payload.direction)) invalid('refusal fields');
  return publicKey(payload.authority);
}

export function refuseHostingTransfer({ vault, moveId, direction }, authorityKey) {
  const payload = { v: 2, type: 'host.refusal', vault, moveId, direction, authority: b64(authorityKey.publicKey) };
  checkRefusal(payload);
  return { payload, signature: signRole(payload, 'refusal', authorityKey) };
}

export function verifyHostingRefusal(refusal, { vault, moveId, direction, authority }) {
  if (!exactKeys(refusal, ['payload', 'signature'])) invalid('refusal shape');
  const key = checkRefusal(refusal.payload);
  if (refusal.payload.vault !== vault || refusal.payload.moveId !== moveId || refusal.payload.direction !== direction ||
      !authority?.equals(key)) invalid('refusal names another move or authority');
  verifyRole(refusal.payload, 'refusal', refusal.signature, key);
  return refusal.payload;
}

// The most receipts one call follows. A longer history is followed in batches, each from the position the last one
// ended at (sql-hosting.mjs, follow).
export const MAX_FOLLOWED_RECEIPTS = 64;

// A replica follows receipts from its pinned authority and last accepted receipt.
// The final receipt may return to an earlier public key, but never to an earlier generation.
// fromHead: the head of the receipt `previous` names, when the caller holds it (a batch that goes on from an earlier
// one): the first receipt followed may not go back before it.
export function followHostingReceipts({ receipts, membership, pinned, previous = EMPTY_HOSTING_HISTORY,
  knownMembership = [], minimumHead = 0, fromHead = 0 }) {
  if (!Array.isArray(receipts) || receipts.length < 1 || receipts.length > MAX_FOLLOWED_RECEIPTS ||
      !Array.isArray(membership) || !Array.isArray(knownMembership) || !validInt(fromHead)) invalid('receipt history');
  let source = pinned;
  let head = fromHead;
  let accepted = previous;
  for (const receipt of receipts) {
    const { destination } = checkTransfer(receipt?.payload);
    accepted = verifyHostingReceipt(receipt, membership, { source, destination, previous: accepted, minimumHead: head });
    source = destination;
    head = receipt.payload.head;
  }
  const final = receipts.at(-1).payload;
  if (head < minimumHead || knownMembership.length > final.membershipIndex ||
      knownMembership.some((entry, i) => recordHash(entry) !== recordHash(membership[i]))) invalid('receipt rolls back the known vault');
  return { index: accepted.index, hash: accepted.hash, hubKey: source, head };
}

export function verifyHostingCheckpoint(offer, membership, checkpoint) {
  const { payload } = offer;
  checkTransfer(payload);
  const descriptor = describeHostingCheckpoint(membership, checkpoint);
  if (Object.entries(descriptor).some(([key, value]) => payload[key] !== value)) invalid('checkpoint diverges from the frozen head');
  return descriptor;
}

export function verifyHostingCopy(offer, membership, checkpoint, files) {
  verifyHostingCheckpoint(offer, membership, checkpoint);
  const { payload } = offer;
  const inventory = describeInventory(files);
  if (Object.entries(inventory).some(([key, value]) => payload.inventory[key] !== value)) invalid('inventory is incomplete or divergent');
  return inventory;
}
