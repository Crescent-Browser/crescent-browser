import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { check } from '../src/schemas.mjs';
import { DEV_LIMITS, activeDevRecords, devKey, devOpsAllowed, devPutCommand, devRecordProblem, devRecordValue, parseDevKey, readDevRecord, readDevRecords, wantedDevRecord } from '../src/devrecords.mjs';
import { devRecords as vectorsNow } from '../scripts/vectors/devrecords.mjs';
import { key, VAULT, vaultKey, fixedNonce } from '../scripts/vectors/fixtures.mjs';
import { openCommand, sealCommand } from '../src/envelope.mjs';
import { Replica, applyCommand, loadState, newState, requiredReaderVersion, serializeState, stateHash } from '../src/model.mjs';
import { encode } from '../src/cjson.mjs';
import { vectors } from './helpers.mjs';

const v = vectors('dev-records.json');

test('dev vectors: the file is what the generator writes', () => {
  const text = JSON.stringify({ protocol: v.protocol, ...vectorsNow() }, null, 1) + '\n';
  assert.equal(readFileSync(new URL('../vectors/dev-records.json', import.meta.url), 'utf8'), text);
});

test('dev vectors: limits, keys, rows and commands', () => {
  assert.deepEqual(v.limits, DEV_LIMITS);
  assert.equal(`dev.${v.devices.self}`.length, 26);
  assert.match(`dev.${v.devices.self}`, /^[A-Za-z0-9_.:-]{1,64}$/, 'a key of the settings collection (6.4)');
  assert.equal(parseDevKey(`dev.${v.devices.self}`), v.devices.self);
  for (const bad of [`dev.${v.devices.self}:0`, `dev.${v.devices.self.slice(1)}`, `dev.${v.devices.self}A`, `Dev.${v.devices.self}`, 'dev.', v.devices.self, 7, null]) assert.equal(parseDevKey(bad), null, String(bad));
  assert.equal(devKey('short'), null);
  assert.ok(v.rows.length >= 8);
  for (const r of v.rows) {
    assert.equal(devRecordProblem(r.record), null, r.name);
    assert.deepEqual(devRecordValue(r.record), r.value, r.name);
    assert.deepEqual(devPutCommand(r.device, r.record), r.command, r.name);
    assert.deepEqual(check('dev-records.json#/$defs/record', r.value), [], r.name);
    assert.deepEqual(check('dev-records.json#/$defs/key', `dev.${r.device}`), [], r.name);
    assert.deepEqual(check('command.json', { v: 2, id: 'c', cause: 'c', ...r.command }), [], r.name);
    assert.equal(Buffer.byteLength(encode(r.value)), r.valueBytes, r.name);
    assert.ok(r.valueBytes <= 4096, `${r.name}: a settings value is at most 4096 bytes (6.4)`);
    assert.equal(r.command.ops.length, 1);
    assert.equal(r.command.ops[0].scope, 'all');
    assert.deepEqual(r.command.actor, { type: 'user', name: 'config-sync' });
    assert.equal(requiredReaderVersion(r.command), 2, `${r.name}: a computer record never raises minReaderVersion`);
    assert.equal(readDevRecord(r.value).kind, 'live', r.name);
  }
  assert.ok(v.rows.some((r) => r.valueBytes < 200), 'a usual row is under 200 bytes');
  assert.ok(v.rows.some((r) => /[^\x00-\x7f]/.test(r.record.name)), 'a name with UTF-8 in it');
  assert.ok(new Set(v.rows.map((r) => r.record.os)).size === 3, 'each operating system');
  assert.throws(() => devPutCommand('short', v.rows[0].record));
  assert.throws(() => devPutCommand(v.devices.self, { ...v.rows[0].record, on: ['b', 'a'] }));
});

test('dev vectors: what a reader makes of rows', () => {
  for (const r of v.reads) assert.deepEqual(readDevRecords(r.records), r.expect, r.name);
  const kind = (name) => Object.values(v.reads.find((r) => r.name === name).expect)[0]?.kind;
  assert.equal(kind('a row'), 'live');
  assert.equal(kind('a later format is kept as it is'), 'newer');
  assert.equal(kind('v 0 is not this format either'), 'newer');
  assert.equal(kind('v a string'), 'broken');
  assert.equal(kind('an extra member'), 'broken');
  assert.equal(kind('a name of 66 bytes made of 22 characters'), 'broken', 'the limit counts bytes');
  assert.equal(kind('a name with a NUL'), 'broken');
  assert.equal(kind('switches that are not sorted'), 'broken');
  assert.equal(kind('a part row of a key'), undefined);
  assert.equal(kind('a key of another kind'), undefined);
  assert.equal(kind('scope all is used'), 'live');
  assert.equal(kind('the phones scope is not the record'), 'broken');
  assert.equal(kind('a missing scope is not the record'), 'broken');
  assert.equal(kind('a later format keeps its kind with the phones scope'), 'newer', 'a later format is never overwritten, whichever scope it has');
  assert.equal(kind('a later format keeps its kind with no scope'), 'newer');
  assert.equal(Object.keys(v.reads.find((r) => r.name === 'rows of three devices, and of other things').expect).length, 3);
  assert.deepEqual(activeDevRecords(v.active.read, v.active.members), v.active.expect);
  assert.deepEqual(Object.keys(v.active.expect), [v.devices.self], 'only a live row of an active member');
});

test('dev vectors: what a joined desktop may send', () => {
  for (const c of v.ops.allowed) assert.equal(devOpsAllowed(c.ops, c.self), true, c.name);
  for (const c of v.ops.refused) assert.equal(devOpsAllowed(c.ops, c.self), false, c.name);
});

test('dev vectors: when a computer writes', () => {
  for (const c of v.wanted) assert.deepEqual(wantedDevRecord(c.self, c.switches, c.inVault), c.expect, c.name);
  const wanted = (name) => v.wanted.find((c) => c.name === name).expect;
  assert.equal(wanted('never on, no row'), null);
  assert.equal(wanted('a switch on, a row of a later format: never overwritten'), null);
  assert.deepEqual(wanted('on, then off: corrected to "on":[]').on, []);
  assert.equal(wanted('a switch on, the vault has exactly this: not written twice'), null);
  // what is wanted is what a joined desktop may send
  for (const c of v.wanted.filter((x) => x.expect)) assert.equal(devOpsAllowed(devPutCommand(v.devices.self, c.expect).ops, v.devices.self), true, c.name);
});

test('dev vectors: readers of version 2 and 4 reach the same state', () => {
  const K = vaultKey(1);
  const keys = { desktop: key('desktop'), phone1: key('phone1') };
  const deviceSeq = {};
  const sealed = v.reader.commands.map((c, i) => {
    // Each sender counts for itself. The journal number (baseSeq, and the entry's seq) is the shared order.
    deviceSeq[c.device] = (deviceSeq[c.device] ?? 0) + 1;
    return sealCommand({ vaultKey: K, vault: VAULT, device: keys[c.device].device, key: keys[c.device], deviceSeq: deviceSeq[c.device], keyEpoch: 1, baseSeq: i, minReaderVersion: 2, command: c.command, nonce: fixedNonce(`dev:${c.command.id}`) });
  });
  assert.equal(sealed[0].deviceSeq, 1);
  assert.equal(sealed[2].device, keys.phone1.device);
  assert.equal(sealed[2].deviceSeq, 1, 'the second sender starts at its own counter, not the journal number');
  assert.equal(sealed[3].deviceSeq, 3);
  for (const env of sealed) assert.equal(env.minReaderVersion, 2, 'sealing a computer record does not raise minReaderVersion');
  const entries = sealed.map((envelope, i) => ({ seq: i + 1, kind: 'op', envelope }));
  for (const readerVersion of [2, 3, 4]) {
    const rep = new Replica('reader', null, { open: (envelope) => openCommand({ vaultKey: K, envelope, readerVersion }), onMember: () => {} });
    rep.remote(entries);
    assert.equal(rep.cursor, v.reader.expect.cursor, `reader ${readerVersion}`);
    assert.equal(rep.blocked, null, `reader ${readerVersion}`);
    assert.equal(rep.readerFloor, 2, `reader ${readerVersion}`);
    assert.equal(stateHash(rep.confirmed), v.reader.expect.stateHash, `reader ${readerVersion}`);
    const settings = Object.fromEntries(Object.entries(serializeState(rep.confirmed).collections.settings).map(([n, r]) => [n, r.value]));
    assert.deepEqual(settings, v.reader.expect.settings, `reader ${readerVersion}`);
  }
  assert.deepEqual(Object.keys(v.reader.expect.settings).sort(), [`dev.${v.devices.self}`, `dev.${v.devices.other}`].sort());
  assert.equal(v.reader.expect.settings[`dev.${v.devices.self}`].on.length, 0, 'the later command of the same device wins');
});

test('dev records: a snapshot and the tail give the state a full replay gives', () => {
  const commands = v.reader.commands.map((c) => c.command);
  const apply = (state, from) => commands.slice(from).forEach((c, i) => applyCommand(state, c, { seq: from + i + 1, device: 'd' }));
  const full = newState();
  apply(full, 0);
  for (let cut = 0; cut <= commands.length; cut++) {
    const head = newState();
    commands.slice(0, cut).forEach((c, i) => applyCommand(head, c, { seq: i + 1, device: 'd' }));
    const loaded = loadState(serializeState(head), cut);
    apply(loaded, cut);
    assert.equal(encode(serializeState(loaded).collections), encode(serializeState(full).collections), `cut at ${cut}`);
  }
});
