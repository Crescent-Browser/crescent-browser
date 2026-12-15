import test from 'node:test';
import assert from 'node:assert/strict';
import { applyRecord, unwrapVaultKey, verifyChain } from '../src/membership.mjs';
import { ProtocolError } from '../src/envelope.mjs';
import { RefHub } from '../src/refhub.mjs';
import { bootstrapClient, faultyHub, runScenario } from '../src/hubdriver.mjs';
import { vectors, unhex } from './helpers.mjs';
import { sealCommand } from '../src/envelope.mjs';
import { recordHash } from '../src/membership.mjs';
import { commands, world } from '../scripts/vectors/world.mjs';
import { VAULT, cmd } from '../scripts/vectors/fixtures.mjs';

const step = (state, r) => { try { return { ok: true, state: applyRecord(state, r) }; } catch (e) { if (e instanceof ProtocolError) return { ok: false, error: e.code }; throw e; } };
test('membership vectors: the valid chain, record by record', () => {
  const v = vectors('membership.json');
  let state = null;
  v.valid.records.forEach((r, i) => {
    const res = step(state, r);
    assert.ok(res.ok, `record ${i}`);
    state = res.state;
    const want = v.valid.results[i];
    assert.equal(state.epoch, want.epoch); assert.equal(state.index, want.index);
    assert.deepEqual([...state.members].filter(([, m]) => m.active).map(([d]) => d).sort(), want.active);
  });
  assert.equal(verifyChain(v.valid.records).index, v.valid.records.length);
});
test('membership vectors: every invalid record is refused with its code', () => {
  for (const c of vectors('membership.json').invalid) {
    let state = null;
    for (const r of c.prefix) state = applyRecord(state, r);
    const res = step(state, c.record);
    assert.deepEqual({ ok: res.ok, error: res.error }, { ok: false, error: c.expect }, c.name);
  }
});
test('membership vectors: wraps open to the vault key of their epoch; the recovery key restores a phone', () => {
  const v = vectors('membership.json');
  const keyOf = (device) => Object.values(v.keys).find((k) => k.device === device);
  const records = { addRecovery: v.valid.records[1], addPhone1: v.valid.records[2], addPhone2: v.valid.records[3], revokePhone1: v.valid.records[4], restorePhone: v.restore.record };
  for (const u of v.unwraps) {
    const rec = records[u.record];
    const wrap = rec.type === 'member.revoke' ? rec.wraps.find((w) => w.device === u.device).wrap : rec.wrap;
    const k = keyOf(u.device);
    const out = unwrapVaultKey({ vault: v.vault, epoch: u.epoch, device: u.device, key: { privateKey: unhex(k.privateKey), publicKey: unhex(k.publicKey) }, wrap });
    assert.equal(out.toString('hex'), u.vaultKeyHex);
    assert.equal(u.vaultKeyHex, v.vaultKeys[u.epoch]);
  }
  let state = null;
  for (const r of [...v.restore.prefix, v.restore.record]) state = applyRecord(state, r);
  assert.equal(state.index, 3);
  // The revoked phone cannot read epoch 2.
  const p1 = v.keys.phone1;
  const wrap = records.revokePhone1.wraps[0].wrap;
  assert.throws(() => unwrapVaultKey({ vault: v.vault, epoch: 2, device: p1.device, key: { privateKey: unhex(p1.privateKey), publicKey: unhex(p1.publicKey) }, wrap }));
});

test('membership vectors: the member limits leave the Recovery Kit room to restore a full vault', () => {
  const c = vectors('membership.json').crowd;
  assert.equal(verifyChain(c.records).members.size, c.ordinaryLimit);
  assert.throws(() => verifyChain([...c.records, c.extra]), (e) => e.code === c.expect);
  assert.equal(verifyChain([...c.records, ...c.recoveryAdds]).members.size, c.hardLimit);
  assert.throws(() => verifyChain([...c.records, ...c.recoveryAdds, c.over]), (e) => e.code === c.expect);
});
test('hub vectors: the reference Hub gives every expected answer, and every joining device reaches the expected state', () => {
  const v = vectors('hub.json');
  let flows = 0;
  for (const sc of v.scenarios) {
    const hub = new RefHub();
    assert.deepEqual(runScenario(hub, v.fixtures, sc.steps), [], sc.name);
    for (const f of sc.flows ?? []) {
      const key = v.secretKeys[f.as];
      const knownKeys = new Map(Object.entries(f.knownKeys ?? {}).map(([e, hx]) => [Number(e), unhex(hx)]));
      const got = bootstrapClient(f.fault ? faultyHub(hub, f.fault) : hub, { device: key.device, privateKey: unhex(key.privateKey), publicKey: unhex(key.publicKey) }, { readerVersion: f.readerVersion, anchor: { index: f.anchor.index, hash: f.anchor.hash }, knownKeys });
      for (const [field, value] of Object.entries(f.expect)) assert.deepEqual(got[field], value, `${sc.name} ${f.as} ${field}`);
      flows++;
    }
  }
  assert.ok(flows >= 13);
});
// The production Hubs run the same file: packages/hub (SQLite, TypeScript) and native/core/sync (C++).
// They are checked in their own packages' tests, against the same vectors/hub.json.

test('pulls are bounded by response bytes as well as count, and a joining device continues to the journal head', () => {
  const w = world();
  const hub = new RefHub();
  hub.createVault(w.create, 0); hub.appendMember(w.addRecovery, 0); hub.appendMember(w.addPhone1, 0);
  // about 120 KiB per command: nine of them are more than one page of 1 MiB
  const big = (n) => cmd(`big-${n}`, Array.from({ length: 170 }, (_, i) => ({ op: 'collection.put', collection: 'history', key: `k${n}-${i}`, value: 'x'.repeat(640) })));
  const total = 12;
  for (let n = 1; n <= total; n++) {
    const e = sealCommand({ vaultKey: w.K[1], vault: VAULT, device: w.k.desktop.device, key: w.k.desktop, deviceSeq: n, keyEpoch: 1, baseSeq: 0, command: big(n) });
    assert.equal(hub.append(e, 0).ok, true);
  }
  const first = hub.pull(w.k.phone1.device, 0, 1000, 0);
  assert.ok(first.ok && first.entries.length < 3 + total && first.entries.length >= 4, `a page of ${first.entries.length} entries is cut by bytes`);
  const k = w.k.phone1;
  const got = bootstrapClient(hub, { device: k.device, privateKey: k.privateKey, publicKey: k.publicKey }, { anchor: { index: 3, hash: recordHash(w.addPhone1) } });
  assert.equal(got.ok, true);
  assert.equal(got.cursor, 3 + total, 'the client reached the head');
  assert.equal(got.blocked, null);
});
