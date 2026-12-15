// Copyright 2026 Crescent Authors. MIT License.
// One vault used by the membership and hub vectors: a desktop, a recovery key, two phones, a stranger.
import { b64 } from '../../src/b64.mjs';
import { addRecord, createRecord, recordHash, revokeRecord, signRecord, unwrapVaultKey } from '../../src/membership.mjs';
import { sealCommand, sealSnapshot } from '../../src/envelope.mjs';
import { applyCommand, newState, serializeState } from '../../src/model.mjs';
import { VAULT, VAULT_NONCE, cmd, ephemeral, fixedNonce, key, pin, profile, space, vaultKey } from './fixtures.mjs';

export function world() {
  const K = { 1: vaultKey(1), 2: vaultKey(2), 3: vaultKey(3) };
  const k = { desktop: key('desktop'), recovery: key('recovery'), phone1: key('phone1'), phone2: key('phone2'), stranger: key('stranger') };
  const eph = (s) => ephemeral('wrap:' + s);
  const create = createRecord({ key: k.desktop, nonce: VAULT_NONCE });
  if (create.vault !== VAULT) throw new Error('the founding record does not give the fixture vault id');
  const addRecovery = addRecord({ vault: VAULT, prev: create, index: 2, epoch: 1, signerKey: k.desktop, publicKey: k.recovery.publicKey, role: 'recovery', vaultKey: K[1], ephemeral: eph('recovery-1') });
  const addPhone1 = addRecord({ vault: VAULT, prev: addRecovery, index: 3, epoch: 1, signerKey: k.desktop, publicKey: k.phone1.publicKey, role: 'member', vaultKey: K[1], ephemeral: eph('phone1-1') });
  const addPhone2 = addRecord({ vault: VAULT, prev: addPhone1, index: 4, epoch: 1, signerKey: k.phone1, publicKey: k.phone2.publicKey, role: 'member', vaultKey: K[1], ephemeral: eph('phone2-1') });
  // Revoking phone1 (from the chain that ends at addPhone2): epoch 2, remaining = desktop, recovery, phone2.
  const remaining = (extra = {}) => [k.desktop, k.recovery, k.phone2].map((x) => ({ device: x.device, publicKey: x.publicKey, ephemeral: eph(`rev-${x.name}`) }));
  const revokePhone1 = revokeRecord({ vault: VAULT, prev: addPhone2, index: 5, newEpoch: 2, signerKey: k.desktop, device: k.phone1.device, remaining: remaining(), newVaultKey: K[2] });
  // Hub-shaped variants used by the hub vectors (no phone2): revoke phone1 straight after it joined.
  const revokeAfterPhone1 = revokeRecord({ vault: VAULT, prev: addPhone1, index: 4, newEpoch: 2, signerKey: k.desktop, device: k.phone1.device,
    remaining: [k.desktop, k.recovery].map((x) => ({ device: x.device, publicKey: x.publicKey, ephemeral: eph(`rev2-${x.name}`) })), newVaultKey: K[2] });
  const addPhone2AfterRevoke = addRecord({ vault: VAULT, prev: revokeAfterPhone1, index: 5, epoch: 2, signerKey: k.desktop, publicKey: k.phone2.publicKey, role: 'member', vaultKey: K[2], ephemeral: eph('phone2-2') });
  // Without a Recovery Kit: a second device may not be added.
  const addPhoneNoRecovery = addRecord({ vault: VAULT, prev: create, index: 2, epoch: 1, signerKey: k.desktop, publicKey: k.phone1.publicKey, role: 'member', vaultKey: K[1], ephemeral: eph('phone1-norecovery') });
  // Restore after losing every device: the recovery key adds a new phone.
  const restorePhone = addRecord({ vault: VAULT, prev: addRecovery, index: 3, epoch: 1, signerKey: k.recovery, publicKey: k.phone2.publicKey, role: 'member', vaultKey: K[1], ephemeral: eph('phone2-restore') });
  // Restore after losing every device but starting from a checkpoint that already had phone1: the recovery key adds phone2 at index 4.
  const restorePhone2 = addRecord({ vault: VAULT, prev: addPhone1, index: 4, epoch: 1, signerKey: k.recovery, publicKey: k.phone2.publicKey, role: 'member', vaultKey: K[1], ephemeral: eph('phone2-restore-4') });
  return { K, k, create, addRecovery, addPhone1, addPhone2, revokePhone1, revokeAfterPhone1, addPhone2AfterRevoke, addPhoneNoRecovery, restorePhone, restorePhone2, eph };
}

// Commands the desktop and phones seal in the hub vectors: the content is small and the state they produce is real.
export function commands() {
  return {
    d: [
      cmd('d-1', [profile('prof'), space('home', 'prof', 'Home')]),
      ...[2, 3, 4, 5, 6, 7, 8, 9].map((n) => cmd(`d-${n}`, [pin(`pin-d${n}`, 'home', `https://example.com/d${n}`, `Desktop ${n}`, String.fromCharCode(96 + n))])),
    ],
    p: [1, 2, 3, 4].map((n) => cmd(`p-${n}`, [pin(`pin-p${n}`, 'home', `https://example.com/p${n}`, `Phone ${n}`, String.fromCharCode(110 + n))])),
  };
}
export function seal(w, who, epoch, deviceSeq, command, baseSeq = 0, tag = '') {
  return sealCommand({ vaultKey: w.K[epoch], vault: VAULT, device: w.k[who].device, key: w.k[who], deviceSeq, keyEpoch: epoch, baseSeq, command, nonce: fixedNonce(`${who}:${epoch}:${deviceSeq}:${command.id}${tag}`) });
}
export function snapshotOf(w, who, upTo, epoch, membershipIndex, deviceSeqs, applied, tag, minReaderVersion = 2) {
  const st = newState();
  applied.forEach((c, i) => applyCommand(st, c.command, { seq: c.seq, device: c.device }));
  return sealSnapshot({ vaultKey: w.K[epoch], vault: VAULT, device: w.k[who].device, key: w.k[who], upTo, keyEpoch: epoch, membershipIndex, minReaderVersion, deviceSeqs, state: serializeState(st), nonce: fixedNonce('snapshot:' + tag) });
}
