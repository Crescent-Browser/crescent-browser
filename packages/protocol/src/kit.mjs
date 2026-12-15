// Copyright 2026 Crescent Authors. MIT License.
// Recovery Kit: the private key of the vault's one `recovery` member plus the vault id. Every key epoch is
// wrapped to that member too, so the Kit plus any copy of the ciphertext (the desktop Hub, a phone's
// snapshot, later Crescent Cloud) restores the vault. It is shown as a code and can be saved as a file.
import { b64, unb64, unb64url, b64url } from './b64.mjs';
import { keypairFromScalar, sha256 } from './crypto.mjs';
import { ProtocolError, checkSnapshot, openSnapshot, verifySnapshot } from './envelope.mjs';
import { deviceIdOf } from './ids.mjs';
import { unwrapVaultKey, verifyChain, wrapFor } from './membership.mjs';
import { validateSerializedState } from './model.mjs';

const CROCKFORD = '0123456789ABCDEFGHJKMNPQRSTVWXYZ';
export function base32(bytes) {
  let bits = 0, acc = 0, out = '';
  for (const byte of bytes) {
    acc = (acc << 8) | byte; bits += 8;
    while (bits >= 5) { out += CROCKFORD[(acc >> (bits - 5)) & 31]; bits -= 5; }
    acc &= (1 << bits) - 1;
  }
  if (bits) out += CROCKFORD[(acc << (5 - bits)) & 31];
  return out;
}
export function unbase32(text) {
  const clean = text.toUpperCase().replace(/[\s-]/g, '').replace(/O/g, '0').replace(/[IL]/g, '1');
  let bits = 0, acc = 0;
  const out = [];
  for (const ch of clean) {
    const v = CROCKFORD.indexOf(ch);
    if (v < 0) throw new Error('bad kit character');
    acc = (acc << 5) | v; bits += 5;
    if (bits >= 8) { out.push((acc >> (bits - 8)) & 255); bits -= 8; acc &= (1 << bits) - 1; }
  }
  return Buffer.from(out);
}

// code: "CRKIT2-" + base32(vault(16) || recoveryPrivateScalar(32) || checksum(2)) in groups of four.
export function kitCode({ vaultBytes, recoveryPrivate }) {
  if (vaultBytes.length !== 16 || recoveryPrivate.length !== 32) throw new Error('a Kit holds a 16-byte vault id and a 32-byte private scalar');
  const body = Buffer.concat([vaultBytes, recoveryPrivate]);
  const text = base32(Buffer.concat([body, sha256(body).subarray(0, 2)]));
  return 'CRKIT2-' + text.match(/.{1,4}/g).join('-');
}
export function parseKitCode(code) {
  const m = /^CRKIT2[\s-]*(.+)$/i.exec(code.trim());
  if (!m) throw new Error('not a Recovery Kit code');
  const bytes = unbase32(m[1]);
  if (bytes.length < 50) throw new Error('code too short');
  const body = bytes.subarray(0, 48), check = bytes.subarray(48, 50);
  if (!sha256(body).subarray(0, 2).equals(check)) throw new Error('checksum mismatch');
  return { vaultBytes: body.subarray(0, 16), recoveryPrivate: body.subarray(16, 48) };
}
export const kitFile = ({ vault, recoveryPrivate }) => ({ v: 2, type: 'recovery-kit', vault, recoveryKey: b64(recoveryPrivate) });

// ---- the backup bundle (SPEC 11) ----------------------------------------------------------------
// What a device keeps next to every snapshot it writes: the snapshot and the membership chain up to the snapshot's membershipIndex. The chain
// carries the vault key of the snapshot's epoch wrapped to the recovery member, so Kit + bundle restores the vault with no device at all.
export const BACKUP_TYPE = 'vault-backup';
// A backup is useful only if its checkpoint already contains the Recovery Kit: the active recovery member and the vault key of the snapshot's epoch
// wrapped to it. A snapshot taken before the Kit was made is not a backup yet (take a fresh one).
export function exportBackup({ membership, snapshot }) {
  checkSnapshot(snapshot);
  if (membership.length < snapshot.membershipIndex) throw new ProtocolError('BAD_REQUEST', 'the chain is shorter than the snapshot expects');
  const chain = verifyChain(membership.slice(0, snapshot.membershipIndex));
  const recovery = [...chain.members].find(([, m]) => m.active && m.role === 'recovery');
  if (!recovery || !wrapFor(membership.slice(0, snapshot.membershipIndex), recovery[0], snapshot.keyEpoch)) throw new ProtocolError('BAD_REQUEST', 'the checkpoint does not include the Recovery Kit: take a new snapshot');
  return { v: 2, type: BACKUP_TYPE, vault: snapshot.vault, membership: membership.slice(0, snapshot.membershipIndex), snapshot };
}
// kit = parseKitCode(...). Returns { vaultKey, epoch, chain, state, snapshot, recoveryKey } or throws ProtocolError.
export function restoreFromBackup({ kit, backup, readerVersion = 2 }) {
  const bad = (code, m) => { throw new ProtocolError(code, m); };
  if (!backup || backup.v !== 2 || backup.type !== BACKUP_TYPE || !Array.isArray(backup.membership)) bad('BAD_REQUEST', 'not a backup bundle');
  const snapshot = checkSnapshot(backup.snapshot);
  if (snapshot.minReaderVersion > readerVersion) bad('UPDATE_REQUIRED', 'the backup needs a newer reader');
  const vault = b64url(kit.vaultBytes);
  const chain = verifyChain(backup.membership);
  if (chain.vault !== vault || snapshot.vault !== vault || backup.vault !== vault) bad('BAD_REQUEST', 'the Kit is for another vault');
  if (snapshot.membershipIndex !== chain.index || snapshot.keyEpoch !== chain.epoch) bad('BAD_REQUEST', 'the chain must end where the snapshot was taken');
  const recoveryKey = keypairFromScalar(kit.recoveryPrivate);
  const device = deviceIdOf(recoveryKey.publicKey);
  const me = chain.members.get(device);
  if (!me || !me.active || me.role !== 'recovery') bad('UNAUTHORIZED', 'the Kit is not the recovery member of this chain');
  const author = chain.members.get(snapshot.device);
  if (!author || !author.active || author.role !== 'member' || !verifySnapshot(snapshot, author.publicKey)) bad('BAD_SIGNATURE', 'snapshot');
  const wrap = wrapFor(backup.membership, device, snapshot.keyEpoch);
  if (!wrap) bad('BAD_MEMBERSHIP', 'no wrap of the snapshot epoch for the recovery member');
  const vaultKey = unwrapVaultKey({ vault, epoch: snapshot.keyEpoch, device, key: recoveryKey, wrap });
  const state = openSnapshot({ vaultKey, snapshot });
  try { validateSerializedState(state); } catch (e) { bad('BAD_SNAPSHOT', e.message); }
  return { vaultKey, epoch: snapshot.keyEpoch, chain, state, snapshot, recoveryKey };
}
