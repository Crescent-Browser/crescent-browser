// Copyright 2026 Crescent Authors. MIT License.
import { b64 } from '../../src/b64.mjs';
import { MAX_ACTIVE_MEMBERS, ORDINARY_ADD_LIMIT, RECOVERY_ADD_LIMIT, WRAP_BYTES, addRecord, applyRecord, revokeRecord, recordHash, signRecord, unwrapVaultKey, wrapVaultKey } from '../../src/membership.mjs';
import { ProtocolError } from '../../src/envelope.mjs';
import { deviceIdOf } from '../../src/ids.mjs';
import { VAULT, hexOf, key as testKey, vaultKey } from './fixtures.mjs';
import { world } from './world.mjs';

function chainResult(records) {
  let state = null; const results = [];
  for (const r of records) {
    try { state = applyRecord(state, r); results.push({ ok: true, epoch: state.epoch, index: state.index, active: [...state.members].filter(([, m]) => m.active).map(([d]) => d).sort() }); }
    catch (e) { if (!(e instanceof ProtocolError)) throw e; results.push({ ok: false, error: e.code }); break; }
  }
  return results;
}

export function membership() {
  const w = world();
  const { k } = w;
  const valid = [w.create, w.addRecovery, w.addPhone1, w.addPhone2, w.revokePhone1];
  // Negative cases: a valid prefix, then one record that must be refused.
  const mutate = (record, change, resign = null) => { const r = { ...record, ...change }; return resign ? signRecord({ ...r, signature: '' }, resign) : r; };
  const invalid = [
    ['wrong prev hash', [w.create], mutate(w.addRecovery, { prev: '1'.repeat(64) }, k.desktop), 'BAD_MEMBERSHIP'],
    ['wrong index', [w.create], mutate(w.addRecovery, { index: 3 }, k.desktop), 'BAD_MEMBERSHIP'],
    ['signature tampered', [w.create], mutate(w.addRecovery, { role: 'member' }), 'BAD_SIGNATURE'],
    ['signed by a stranger', [w.create], mutate(w.addRecovery, { signer: k.stranger.device }, k.stranger), 'UNAUTHORIZED'],
    ['device id does not match its key', [w.create], mutate(w.addRecovery, { device: k.phone1.device }, k.desktop), 'BAD_MEMBERSHIP'],
    ['second device without a Recovery Kit', [w.create], w.addPhoneNoRecovery, 'RECOVERY_REQUIRED'],
    ['founder added twice', [w.create, w.addRecovery], mutate(w.addPhone1, { device: k.desktop.device, publicKey: b64(k.desktop.publicKey) }, k.desktop), 'BAD_MEMBERSHIP'],
    ['second recovery key', [w.create, w.addRecovery], mutate(w.addPhone1, { role: 'recovery' }, k.desktop), 'BAD_MEMBERSHIP'],
    ['recovery key may only restore a member', [w.create, w.addRecovery], mutate(w.addPhone1, { role: 'recovery', signer: k.recovery.device }, k.recovery), 'BAD_MEMBERSHIP'],
    ['recovery key may not revoke', [w.create, w.addRecovery, w.addPhone1], mutate(w.revokeAfterPhone1, { signer: k.recovery.device }, k.recovery), 'BAD_MEMBERSHIP'],
    ['revoke without wraps for everyone who remains', [w.create, w.addRecovery, w.addPhone1], mutate(w.revokeAfterPhone1, { wraps: w.revokeAfterPhone1.wraps.slice(1) }, k.desktop), 'BAD_MEMBERSHIP'],
    ['revoke that does not advance the epoch', [w.create, w.addRecovery, w.addPhone1], mutate(w.revokeAfterPhone1, { epoch: 1 }, k.desktop), 'BAD_MEMBERSHIP'],
    ['add under the wrong epoch', [w.create, w.addRecovery], mutate(w.addPhone1, { epoch: 2 }, k.desktop), 'BAD_MEMBERSHIP'],
    ['revoke of a device that is not a member', [w.create, w.addRecovery], mutate(w.revokeAfterPhone1, { index: 3, device: k.phone1.device, wraps: w.revokeAfterPhone1.wraps }, k.desktop), 'BAD_MEMBERSHIP'],
    ['a revoked device cannot sign', [w.create, w.addRecovery, w.addPhone1, w.revokeAfterPhone1], mutate(w.addPhone2AfterRevoke, { signer: k.phone1.device }, k.phone1), 'DEVICE_REVOKED'],
    ['unknown record type', [w.create], { ...w.addRecovery, type: 'member.promote' }, 'BAD_MEMBERSHIP'],
    ['extra field', [w.create], { ...w.addRecovery, note: 'x' }, 'BAD_MEMBERSHIP'],
    ['wrap of the wrong size (one byte too long)', [w.create], mutate(w.addRecovery, { wrap: b64(Buffer.concat([Buffer.from(w.addRecovery.wrap, 'base64'), Buffer.from([0])])) }, k.desktop), 'BAD_MEMBERSHIP'],
    ['wrap of the wrong size (one byte too short)', [w.create], mutate(w.addRecovery, { wrap: b64(Buffer.from(w.addRecovery.wrap, 'base64').subarray(1)) }, k.desktop), 'BAD_MEMBERSHIP'],
    ['revoke carrying a wrap of the wrong size', [w.create, w.addRecovery, w.addPhone1], mutate(w.revokeAfterPhone1, { wraps: [{ device: w.revokeAfterPhone1.wraps[0].device, wrap: b64(Buffer.alloc(WRAP_BYTES + 3, 1)) }, w.revokeAfterPhone1.wraps[1]] }, k.desktop), 'BAD_MEMBERSHIP'],
    ['a revocation that leaves nobody who can write', [w.create, w.addRecovery], revokeRecord({ vault: VAULT, prev: w.addRecovery, index: 3, newEpoch: 2, signerKey: k.desktop, device: k.desktop.device, remaining: [{ device: k.recovery.device, publicKey: k.recovery.publicKey }], newVaultKey: vaultKey(2) }), 'BAD_MEMBERSHIP'],
    ['public key with a compressed prefix', [w.create], mutate(w.addRecovery, { publicKey: b64(Buffer.concat([Buffer.from([2]), k.recovery.publicKey.subarray(1)])) }, k.desktop), 'BAD_MEMBERSHIP'],
    ['public key that is not on the curve', [w.create], mutate(w.addRecovery, { publicKey: b64(Buffer.concat([Buffer.from([4]), Buffer.alloc(64, 1)])) }, k.desktop), 'BAD_MEMBERSHIP'],
    ['a founding record whose vault id is not derived from its key and nonce', [], mutate(w.create, { vault: 'AAAAAAAAAAAAAAAAAAAAAA' }, k.desktop), 'BAD_MEMBERSHIP'],
    ['a second vault.create', [w.create], mutate(w.create, { index: 2, prev: recordHash(w.create) }, k.desktop), 'BAD_MEMBERSHIP'],
  ].map(([name, prefix, record, expect]) => ({ name, prefix, record, expect, prefixResult: chainResult(prefix), result: chainResult([...prefix, record]).at(-1) }));
  for (const c of invalid) if (c.result.ok || c.result.error !== c.expect) throw new Error(`membership vector "${c.name}" gave ${JSON.stringify(c.result)}, expected ${c.expect}`);

  // The member limits: an ordinary member stops adding at ORDINARY_ADD_LIMIT active devices, leaving room up to MAX_ACTIVE_MEMBERS for the Recovery Kit
  // to enrol replacements after the devices are lost, so a revocation (one wrap per remaining device) always fits and a full vault can still be restored.
  const crowd = (() => {
    const records = [w.create, w.addRecovery];
    const adder = (signerKey, n, tag) => addRecord({ vault: VAULT, prev: records.at(-1), index: records.length + 1, epoch: 1, signerKey, publicKey: testKey(`${tag}-${n}`).publicKey, role: 'member', vaultKey: vaultKey(1), ephemeral: w.eph(`${tag}-${n}`) });
    while (records.length < ORDINARY_ADD_LIMIT) records.push(adder(k.desktop, records.length, 'crowd'));
    const last = chainResult(records).at(-1);
    if (!last.ok || last.active.length !== ORDINARY_ADD_LIMIT) throw new Error('the crowd chain is not a valid chain at the ordinary limit');
    const extra = adder(k.desktop, 'x', 'crowd-extra');
    const refused = chainResult([...records, extra]).at(-1);
    if (refused.ok || refused.error !== 'BAD_MEMBERSHIP') throw new Error('the ordinary member limit was not enforced');
    // the Recovery Kit key continues to the hard limit
    const recoveryAdds = [];
    const all = [...records];
    while (all.length < RECOVERY_ADD_LIMIT) { const r = addRecord({ vault: VAULT, prev: all.at(-1), index: all.length + 1, epoch: 1, signerKey: k.recovery, publicKey: testKey(`restore-${all.length}`).publicKey, role: 'member', vaultKey: vaultKey(1), ephemeral: w.eph(`restore-${all.length}`) }); recoveryAdds.push(r); all.push(r); }
    if (chainResult(all).at(-1).active.length !== RECOVERY_ADD_LIMIT) throw new Error('the recovery adds did not reach their limit');
    const over = addRecord({ vault: VAULT, prev: all.at(-1), index: all.length + 1, epoch: 1, signerKey: k.recovery, publicKey: testKey('restore-over').publicKey, role: 'member', vaultKey: vaultKey(1), ephemeral: w.eph('restore-over') });
    if (chainResult([...all, over]).at(-1).ok) throw new Error('the hard member limit was not enforced');
    return { description: `${ORDINARY_ADD_LIMIT} active members is the limit for an ordinary member; one more member.add by a device is refused. The Recovery Kit may continue to ${RECOVERY_ADD_LIMIT} (a restore from a full vault still works, and a revocation, which wraps for everyone who remains, still fits in ${MAX_ACTIVE_MEMBERS}); one more is refused.`,
      ordinaryLimit: ORDINARY_ADD_LIMIT, hardLimit: RECOVERY_ADD_LIMIT, maxActive: MAX_ACTIVE_MEMBERS, records, extra, expect: 'BAD_MEMBERSHIP', recoveryAdds, over };
  })();

  // Who can read which epoch's key from the records.
  const unwraps = [];
  const unwrap = (label, record, who, epoch, entry) => {
    const wrap = entry ?? record.wrap;
    const key = unwrapVaultKey({ vault: VAULT, epoch, device: k[who].device, key: k[who], wrap });
    unwraps.push({ record: label, device: k[who].device, epoch, vaultKeyHex: hexOf(key) });
  };
  unwrap('addRecovery', w.addRecovery, 'recovery', 1);
  unwrap('addPhone1', w.addPhone1, 'phone1', 1);
  unwrap('addPhone2', w.addPhone2, 'phone2', 1);
  for (const who of ['desktop', 'recovery', 'phone2']) unwrap('revokePhone1', w.revokePhone1, who, 2, w.revokePhone1.wraps.find((x) => x.device === k[who].device).wrap);
  unwrap('restorePhone', w.restorePhone, 'phone2', 1);
  for (const u of unwraps) { if (u.vaultKeyHex !== hexOf(w.K[u.epoch])) throw new Error('unwrap mismatch'); }

  return {
    description: 'Membership chain (SPEC section 4). `valid` is a chain every implementation must accept record by record (result[i] is the state after record i). Each `invalid` case applies `record` after `prefix` and must fail with `expect`. `unwraps`: the vault key a device recovers from a record. `restore`: the Recovery Kit key adds a replacement phone.',
    vault: VAULT,
    keys: Object.fromEntries(Object.entries(k).map(([n, x]) => [n, { privateKey: hexOf(x.privateKey), publicKey: hexOf(x.publicKey), device: x.device }])),
    vaultKeys: { 1: hexOf(w.K[1]), 2: hexOf(w.K[2]) },
    valid: { records: valid, results: chainResult(valid) },
    invalid,
    unwraps,
    crowd,
    restore: { prefix: [w.create, w.addRecovery], record: w.restorePhone, result: chainResult([w.create, w.addRecovery, w.restorePhone]).at(-1) },
  };
}
