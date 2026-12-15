// Copyright 2026 Crescent Authors. MIT License.
// Membership records: the signed history of who may append. The Hub does not decide membership; it checks
// the chain and stores it. Vault key wraps travel inside the records (HPKE to the recipient's device key).
import { encodeBytes } from './cjson.mjs';
import { b64, hex, unb64 } from './b64.mjs';
import { hpkeOpen, hpkeSeal, randomBytes, sha256, sign, verify, validPublicKey } from './crypto.mjs';
import { ID22, deviceIdOf, vaultIdOf } from './ids.mjs';
import { ProtocolError } from './envelope.mjs';

export const ZERO_HASH = '0'.repeat(64);
export const ROLES = ['member', 'recovery'];
export const WRAP_BYTES = 65 + 32 + 16;   // enc ‖ vault key ‖ tag: exactly this, nothing longer
// A revocation wraps the new key for every remaining active member, in one record of at most MAX_ACTIVE_MEMBERS wraps.
export const MAX_ACTIVE_MEMBERS = 64;
// An ordinary member may add a device only while fewer than this many are active, so the Recovery Kit always has room to enrol replacements
// (up to MAX_ACTIVE_MEMBERS) after the devices are lost.
export const ORDINARY_ADD_LIMIT = 24;
// The Recovery Kit may enrol replacements up to MAX_ACTIVE_MEMBERS - 1 (a revocation wraps for everyone who remains, so it needs room for one fewer).
export const RECOVERY_ADD_LIMIT = MAX_ACTIVE_MEMBERS - 1;
const nul = Buffer.from([0]);

export const recordSigningBytes = (r) => { const { signature, ...rest } = r; return Buffer.concat([Buffer.from('crescent/v2/member'), nul, encodeBytes(rest)]); };
export const recordHash = (r) => hex(sha256(encodeBytes(r)));
export const wrapInfo = (vault, epoch, device) => Buffer.concat([Buffer.from('crescent/v2/wrap'), nul, encodeBytes({ vault, epoch, device })]);

export function wrapVaultKey({ vault, epoch, device, publicKey, vaultKey, ephemeral }) {
  return b64(hpkeSeal(publicKey, wrapInfo(vault, epoch, device), Buffer.alloc(0), vaultKey, ephemeral));
}
export function unwrapVaultKey({ vault, epoch, device, key, wrap }) {
  return hpkeOpen(key.privateKey, key.publicKey, wrapInfo(vault, epoch, device), Buffer.alloc(0), unb64(wrap, { exact: WRAP_BYTES }));
}

export function signRecord(record, key) {
  return { ...record, signature: b64(sign(key.privateKey, key.publicKey, recordSigningBytes({ ...record, signature: '' }))) };
}

// The vault id is derived from the founder key and `nonce` (ids.mjs), so it is not a parameter.
export function createRecord({ key, nonce = randomBytes(16) }) {
  const device = deviceIdOf(key.publicKey);
  return signRecord({ v: 2, type: 'vault.create', vault: vaultIdOf(key.publicKey, nonce), index: 1, prev: ZERO_HASH, epoch: 1, signer: device, device, publicKey: b64(key.publicKey), role: 'member', nonce: b64(nonce) }, key);
}
export function addRecord({ vault, prev, index, epoch, signerKey, publicKey, role = 'member', vaultKey, ephemeral }) {
  const signer = deviceIdOf(signerKey.publicKey), device = deviceIdOf(publicKey);
  const wrap = wrapVaultKey({ vault, epoch, device, publicKey, vaultKey, ephemeral });
  return signRecord({ v: 2, type: 'member.add', vault, index, prev: recordHash(prev), epoch, signer, device, publicKey: b64(publicKey), role, wrap }, signerKey);
}
// wraps: [{ device, publicKey, ephemeral? }] for every device that remains; newVaultKey is the key of newEpoch.
export function revokeRecord({ vault, prev, index, newEpoch, signerKey, device, remaining, newVaultKey }) {
  const wraps = remaining.map((m) => ({ device: m.device, wrap: wrapVaultKey({ vault, epoch: newEpoch, device: m.device, publicKey: m.publicKey, vaultKey: newVaultKey, ephemeral: m.ephemeral }) }))
    .sort((a, b) => (a.device < b.device ? -1 : 1));
  return signRecord({ v: 2, type: 'member.revoke', vault, index, prev: recordHash(prev), epoch: newEpoch, signer: deviceIdOf(signerKey.publicKey), device, wraps }, signerKey);
}

const FIELDS = {
  'vault.create': ['v', 'type', 'vault', 'index', 'prev', 'epoch', 'signer', 'device', 'publicKey', 'role', 'nonce', 'signature'],
  'member.add': ['v', 'type', 'vault', 'index', 'prev', 'epoch', 'signer', 'device', 'publicKey', 'role', 'wrap', 'signature'],
  'member.revoke': ['v', 'type', 'vault', 'index', 'prev', 'epoch', 'signer', 'device', 'wraps', 'signature'],
};
export function checkRecordShape(r) {
  const bad = (m) => { throw new ProtocolError('BAD_MEMBERSHIP', m); };
  if (r === null || typeof r !== 'object' || typeof r.type !== 'string' || !Object.hasOwn(FIELDS, r.type)) bad('type');
  const keys = Object.keys(r);
  if (keys.length !== FIELDS[r.type].length || keys.some((k) => !FIELDS[r.type].includes(k))) bad('fields');
  if (r.v !== 2 || !ID22.test(r.vault ?? '') || !ID22.test(r.signer ?? '') || !ID22.test(r.device ?? '')) bad('ids');
  if (!Number.isSafeInteger(r.index) || r.index < 1 || !Number.isSafeInteger(r.epoch) || r.epoch < 1 || !/^[0-9a-f]{64}$/.test(r.prev)) bad('numbers');
  try { unb64(r.signature, { exact: 64 }); } catch { bad('signature'); }
  if (r.type !== 'member.revoke') {
    if (!ROLES.includes(r.role)) bad('role');
    try { if (!validPublicKey(unb64(r.publicKey, { exact: 65 }))) bad('publicKey'); } catch { bad('publicKey'); }
  }
  if (r.type === 'vault.create') { try { unb64(r.nonce, { exact: 16 }); } catch { bad('nonce'); } }
  if (r.type === 'member.add') { try { unb64(r.wrap, { exact: WRAP_BYTES }); } catch { bad('wrap'); } }
  if (r.type === 'member.revoke') {
    if (!Array.isArray(r.wraps) || r.wraps.length < 1 || r.wraps.length > MAX_ACTIVE_MEMBERS) bad('wraps');
    for (const w of r.wraps) {
      if (!w || Object.keys(w).length !== 2 || !ID22.test(w.device ?? '')) bad('wraps');
      try { unb64(w.wrap, { exact: WRAP_BYTES }); } catch { bad('wraps'); }
    }
  }
}

// Verifies a whole chain from scratch and returns { epoch, index, head (hash), members: Map(device -> {publicKey, role, active}) }.
export function verifyChain(records) {
  let state = null;
  for (const r of records) state = applyRecord(state, r);
  if (!state) throw new ProtocolError('BAD_MEMBERSHIP', 'empty chain');
  return state;
}
// Applies one record to a chain state (null before the first). Throws ProtocolError(BAD_MEMBERSHIP | RECOVERY_REQUIRED | BAD_SIGNATURE).
export function applyRecord(state, r) {
  checkRecordShape(r);
  const bad = (m, code = 'BAD_MEMBERSHIP') => { throw new ProtocolError(code, m); };
  const pub = (r.publicKey ? unb64(r.publicKey, { exact: 65 }) : null);
  if (r.type === 'vault.create') {
    if (state) bad('vault exists');
    if (r.index !== 1 || r.prev !== ZERO_HASH || r.epoch !== 1 || r.role !== 'member' || r.signer !== r.device || deviceIdOf(pub) !== r.device) bad('founding record');
    if (vaultIdOf(pub, unb64(r.nonce, { exact: 16 })) !== r.vault) bad('the vault id is not derived from the founder key and nonce');
    if (!verify(pub, recordSigningBytes(r), unb64(r.signature))) bad('signature', 'BAD_SIGNATURE');
    return { vault: r.vault, epoch: 1, index: 1, head: recordHash(r), members: new Map([[r.device, { publicKey: pub, role: 'member', active: true }]]) };
  }
  if (!state) bad('first record must create the vault');
  if (r.vault !== state.vault || r.index !== state.index + 1 || r.prev !== state.head) bad('chain link');
  const signer = state.members.get(r.signer);
  if (!signer) bad('signer is not a member', 'UNAUTHORIZED');
  if (!signer.active) bad('signer was revoked', 'DEVICE_REVOKED');
  if (!verify(signer.publicKey, recordSigningBytes(r), unb64(r.signature))) bad('signature', 'BAD_SIGNATURE');
  const next = { ...state, index: r.index, head: recordHash(r), members: new Map(state.members) };
  const active = [...state.members.entries()].filter(([, m]) => m.active);
  if (r.type === 'member.add') {
    if (r.epoch !== state.epoch) bad('epoch');
    if (state.members.has(r.device) || deviceIdOf(pub) !== r.device) bad('device');
    if (active.length >= (signer.role === 'recovery' ? RECOVERY_ADD_LIMIT : ORDINARY_ADD_LIMIT)) bad('too many active devices');
    if (signer.role === 'recovery' && r.role !== 'member') bad('recovery key may only restore a member');
    if (r.role === 'recovery' && active.some(([, m]) => m.role === 'recovery')) bad('one recovery key at a time');
    if (r.role === 'member' && active.filter(([, m]) => m.role === 'member').length >= 1 && signer.role !== 'recovery' &&
        !active.some(([, m]) => m.role === 'recovery')) bad('Recovery Kit required before a second device', 'RECOVERY_REQUIRED');
    next.members.set(r.device, { publicKey: pub, role: r.role, active: true });
  } else {
    if (signer.role === 'recovery') bad('recovery key may not revoke');
    const target = state.members.get(r.device);
    if (!target || !target.active) bad('target not active');
    if (r.epoch !== state.epoch + 1) bad('epoch');
    next.members.set(r.device, { ...target, active: false });
    const remaining = [...next.members.entries()].filter(([, m]) => m.active).map(([d]) => d).sort();
    if (![...next.members.values()].some((m) => m.active && m.role === 'member')) bad('a revocation must leave a member that can write');
    const wrapped = r.wraps.map((w) => w.device);
    if (wrapped.length !== remaining.length || wrapped.some((d, i) => d !== remaining[i])) bad('wraps must cover exactly the remaining devices');
    next.epoch = r.epoch;
  }
  return next;
}

// The wrap of the vault key of `epoch` addressed to `device`, found in the chain (member.add of that epoch or a revoke's wraps), or null.
export function wrapFor(records, device, epoch) {
  for (const r of records) {
    if (r.type === 'member.add' && r.device === device && r.epoch === epoch) return r.wrap;
    if (r.type === 'member.revoke' && r.epoch === epoch) { const w = r.wraps.find((x) => x.device === device); if (w) return w.wrap; }
  }
  return null;
}
