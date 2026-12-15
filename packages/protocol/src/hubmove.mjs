// Copyright 2026 Crescent Authors. MIT License.
// Hub move records (SPEC 8.9): the signed hand-over of a vault's Hub from one member device to another. They are NOT membership records:
// they take no journal number and sit in a side list, bound to the chain by `membershipIndex` / `membershipHead`.
import { encodeBytes } from './cjson.mjs';
import { b64, hex, unb64 } from './b64.mjs';
import { sha256, sign, verify, validPublicKey } from './crypto.mjs';
import { ID22, deviceIdOf } from './ids.mjs';
import { ProtocolError } from './envelope.mjs';
import { ZERO_HASH, recordHash, verifyChain } from './membership.mjs';

export const MAX_HUB_MOVES = 64; // how many records a Hub keeps (SPEC 8.9)
const nul = Buffer.from([0]);
const FIELDS = ['v', 'type', 'vault', 'index', 'prev', 'from', 'to', 'toPublicKey', 'membershipIndex', 'membershipHead', 'upTo', 'epoch', 'moveId', 'signer', 'signature'];
const UUID4 = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;

export const hubMoveSigningBytes = (r) => { const { signature, ...rest } = r; return Buffer.concat([Buffer.from('crescent/v2/hub-move'), nul, encodeBytes(rest)]); };
export const hubMoveHash = (r) => hex(sha256(encodeBytes(r)));

// `key` is the signer's key: the Hub being left (a planned move). `chain` is the verified chain as of now (`membershipIndex`/`membershipHead` are its end).
export function makeHubMove({ key, vault, index, prev, toPublicKey, membershipIndex, membershipHead, upTo, epoch, moveId }) {
  const from = deviceIdOf(key.publicKey);
  const record = { v: 2, type: 'hub.move', vault, index, prev, from, to: deviceIdOf(toPublicKey), toPublicKey: b64(toPublicKey), membershipIndex, membershipHead, upTo, epoch, moveId, signer: from, signature: '' };
  return { ...record, signature: b64(sign(key.privateKey, key.publicKey, hubMoveSigningBytes(record))) };
}

export function checkHubMoveShape(r) {
  const bad = (m) => { throw new ProtocolError('BAD_HUB_MOVE', m); };
  if (r === null || typeof r !== 'object' || Array.isArray(r) || r.type !== 'hub.move') bad('type');
  const keys = Object.keys(r);
  if (keys.length !== FIELDS.length || keys.some((k) => !FIELDS.includes(k))) bad('fields');
  if (r.v !== 2 || ![r.vault, r.from, r.to, r.signer].every((x) => typeof x === 'string' && ID22.test(x))) bad('ids');
  if (typeof r.prev !== 'string' || !/^[0-9a-f]{64}$/.test(r.prev) || typeof r.membershipHead !== 'string' || !/^[0-9a-f]{64}$/.test(r.membershipHead)) bad('hashes');
  if (![r.index, r.membershipIndex, r.epoch].every((n) => Number.isSafeInteger(n) && n >= 1) || !Number.isSafeInteger(r.upTo) || r.upTo < 0) bad('numbers');
  if (typeof r.moveId !== 'string' || !UUID4.test(r.moveId)) bad('moveId');
  try { unb64(r.signature, { exact: 64 }); if (!validPublicKey(unb64(r.toPublicKey, { exact: 65 }))) bad('toPublicKey'); } catch (e) { if (e instanceof ProtocolError) throw e; bad('encoding'); }
  if (deviceIdOf(unb64(r.toPublicKey, { exact: 65 })) !== r.to) bad('to is not the device id of toPublicKey');
}

// SPEC 8.9, "what a client checks" steps 2 to 4. `membership` is the whole chain the Hub holds (the caller has already made it extend the
// chain it knows). `pinned` is the public key of the Hub this device has pinned. `last` = { index, hash } of the last record it accepted ({0, ZERO_HASH} for none).
// Returns { ok:true, index, hash, hubKey (Buffer), to, upTo, epoch } for the LAST record, or { ok:false, error }.
export function verifyHubMoves({ membership, pinned, last = { index: 0, hash: ZERO_HASH }, moves }) {
  const fail = (error, message) => ({ ok: false, error, ...(message ? { message } : {}) });
  let chain;
  try { chain = verifyChain(membership); } catch (e) { if (e instanceof ProtocolError) return fail(e.code, e.message); throw e; }
  if (!Array.isArray(moves)) return fail('BAD_HUB_MOVE', 'moves');
  const pinnedId = deviceIdOf(pinned);
  const start = moves.findIndex((m) => m && m.from === pinnedId && Number.isSafeInteger(m.index) && m.index > last.index);
  if (start < 0) return fail('NOT_THIS_HUB', 'no record starts at the pinned key');
  let before = null; // the record accepted just before
  for (let i = start; i < moves.length; i++) {
    const r = moves[i];
    try { checkHubMoveShape(r); } catch (e) { return fail(e.code, e.message); }
    if (r.vault !== chain.vault) return fail('BAD_HUB_MOVE', 'another vault');
    if (before) {
      if (r.index !== before.index + 1) return fail('BAD_HUB_MOVE', 'a gap in index');
      if (r.prev !== hubMoveHash(before)) return fail('BAD_HUB_MOVE', 'prev is not the hash of the record before');
      if (r.from !== before.to) return fail('BAD_HUB_MOVE', 'from is not the Hub the record before handed over to');
    } else {
      if (r.from !== pinnedId) return fail('NOT_THIS_HUB', 'the first record does not start at the pinned key');
      if (r.index === last.index + 1 && r.prev !== last.hash) return fail('BAD_HUB_MOVE', 'prev is not the hash of the last accepted record');
      if (r.index === 1 && r.prev !== ZERO_HASH) return fail('BAD_HUB_MOVE', 'the first record of a vault has no previous record');
    }
    // Only the Hub being left signs a planned move.
    if (r.signer !== r.from) return fail('BAD_HUB_MOVE', 'signer is not the Hub being left');
    if (r.membershipIndex > membership.length || recordHash(membership[r.membershipIndex - 1]) !== r.membershipHead) return fail('BAD_HUB_MOVE', 'membershipHead is not the chain record at membershipIndex');
    let at;
    try { at = verifyChain(membership.slice(0, r.membershipIndex)); } catch (e) { if (e instanceof ProtocolError) return fail(e.code, e.message); throw e; }
    const signer = at.members.get(r.signer);
    if (!signer || !signer.active || signer.role !== 'member') return fail('BAD_HUB_MOVE', 'the signer was not an active ordinary member at membershipIndex');
    if (!verify(signer.publicKey, hubMoveSigningBytes(r), unb64(r.signature, { exact: 64 }))) return fail('BAD_HUB_MOVE', 'signature');
    const target = chain.members.get(r.to);
    if (!target || target.role !== 'member' || !target.publicKey.equals(unb64(r.toPublicKey, { exact: 65 }))) return fail('BAD_HUB_MOVE', 'to is not an ordinary member of the chain with that key');
    before = r;
  }
  const target = chain.members.get(before.to);
  if (!target.active) return fail('HUB_REVOKED', 'the new Hub was revoked');
  return { ok: true, index: before.index, hash: hubMoveHash(before), hubKey: target.publicKey, to: before.to, upTo: before.upTo, epoch: before.epoch };
}
