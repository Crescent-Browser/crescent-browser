import test from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync, readdirSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import { check } from '../src/schemas.mjs';
import { RefHub } from '../src/refhub.mjs';
import { resolve } from '../src/hubdriver.mjs';
import { negotiate } from '../src/transport.mjs';
import { vectors } from './helpers.mjs';

const ok2 = (ref, value, name = '') => assert.deepEqual(check(ref, value), [], `${ref} ${name}`);
const ok = (ref, value, name = '') => assert.deepEqual(check(ref, value), [], `${ref} ${name}`);
const bad = (ref, value, name = '') => assert.notDeepEqual(check(ref, value), [], `${ref} should reject ${name}`);

const INVALID_ON_PURPOSE_COMMANDS = ['invalid-commands-and-ops', 'collections-last-writer', 'missing-parent-and-wrong-type', 'reserved-ids-and-literal-keys', 'pin-snooze', 'capture-refusals'];
const INVALID_ON_PURPOSE_ENVELOPES = ['d1Extra', 'd1V3', 'd1ShortNonce'];
test('schemas accept what the vectors hold', () => {
  const env = vectors('envelope.json');
  ok('envelope.json', env.envelope);
  ok('command.json', env.command);
  ok('snapshot.json', env.snapshot.snapshot);
  // Scenarios that test refusals contain commands the reducer must reject; every other command is schema-valid.
  for (const sc of vectors('reducer.json').scenarios) {
    if (INVALID_ON_PURPOSE_COMMANDS.includes(sc.name)) continue;
    for (const c of sc.commands) ok('command.json', c.command, `${sc.name} ${c.command.id}`);
  }
  const m = vectors('membership.json');
  for (const r of m.valid.records) ok('membership.json', r);
  ok('membership.json', m.restore.record);
  const h = vectors('hub.json');
  for (const [name, e] of Object.entries(h.fixtures.e)) if (!INVALID_ON_PURPOSE_ENVELOPES.includes(name)) ok('envelope.json', e, name);
  for (const [name, r] of Object.entries(h.fixtures.r)) ok('membership.json', r, name);
  for (const [name, s2] of Object.entries(h.fixtures.s)) (name === 'snapNoCounters' ? bad : ok)('snapshot.json', s2, name);
  const p = vectors('pairing.json');
  ok('pairing.json#/$defs/qr', p.qr.payload);
  ok('pairing.json#/$defs/request', p.request);
  ok('pairing.json#/$defs/pending', p.pending);
  ok('pairing.json#/$defs/denied', p.denied);
  ok('pairing.json#/$defs/approved', p.approved);
  const t = vectors('transport.json');
  ok('transport.json#/$defs/hello', t.hello);
  for (const code of Object.keys(t.errors)) ok('transport.json#/$defs/error', { error: code });
  ok('transport.json#/$defs/sweepStatus', t.sweep.status);
  ok('transport.json#/$defs/sweepStatus', t.sweep.moving);
  ok('transport.json#/$defs/sweepReport', t.sweep.report);
  ok('transport.json#/$defs/sweepResult', t.sweep.result);
  for (const code of ['MOVING', 'CHANGED', 'NOT_DUE', 'NOT_SYNCED']) assert.ok(code in t.errors, code);
  const [hash] = t.sweep.report.unnamed;
  bad('transport.json#/$defs/sweepStatus', { ...t.sweep.status, moving: false }, 'moving is only ever true');
  bad('transport.json#/$defs/sweepReport', { ...t.sweep.report, unnamed: [hash.toUpperCase()] }, 'an upper-case hash');
  bad('transport.json#/$defs/sweepReport', { ...t.sweep.report, unnamed: [hash, hash] }, 'a hash listed twice');
  bad('transport.json#/$defs/sweepReport', { since: t.sweep.report.since, head: t.sweep.report.head }, 'no unnamed list');
  bad('transport.json#/$defs/sweepReport', { head: t.sweep.report.head, unnamed: [] }, 'no since');
  bad('transport.json#/$defs/sweepReport', { ...t.sweep.report, named: [] }, 'the old named list');
  bad('transport.json#/$defs/sweepReport', { ...t.sweep.report, touchedAll: 1 }, 'touchedAll as a number');
});
test('schemas refuse what the contract forbids', () => {
  // Structural rejects that a schema can express (the base64 canonical-form and length checks need the decoder).
  const bySchema = ['unknown field', 'version 1', 'version 3', 'deviceSeq 0', 'deviceSeq as text', 'negative baseSeq', 'keyEpoch 0', 'minReaderVersion 1', 'short vault id', 'commandId with a slash', 'nonce 11 bytes', 'signature 63 bytes', 'missing signature'];
  const rejects = vectors('envelope.json').reject;
  for (const name of bySchema) bad('envelope.json', rejects.find((r) => r.name === name).envelope, name);
  const base = { v: 2, id: 'a', actor: { type: 'user' }, cause: 'c' };
  bad('command.json', { ...base, actor: { type: 'robot' }, ops: [{ op: 'node.trash', id: 'x' }] }, 'actor');
  bad('command.json', { ...base, ops: [] }, 'no ops');
  bad('command.json', { ...base, ops: [{ op: 'node.explode', id: 'x' }] }, 'unknown op');
  bad('command.json', { ...base, ops: [{ op: 'node.create', id: 'x', type: 'folder', parent: 'root', pos: 'ZZ', meta: { name: 'n' } }] }, 'bad pos');
  bad('membership.json', { type: 'member.promote' }, 'unknown record');
  bad('snapshot.json', { v: 2 }, 'empty snapshot');
  const create = (id, extra) => ({ op: 'node.create', id, type: 'folder', parent: 'root', pos: 'i', meta: { name: 'n' }, ...extra });
  bad('command.json', { ...base, ops: [create('root')] }, 'node named root');
  bad('command.json', { ...base, ops: [create('trash')] }, 'node named trash');
  ok('command.json', { ...base, ops: [create('rooted')] }, 'ordinary id');
  ok('command.json', { ...base, ops: [{ op: 'node.create', id: 'p', type: 'pin', parent: 'fav:prof', pos: 'i', content: { url: 'u', title: 'é'.repeat(1024) } }] }, 'title of 2048 bytes');
  bad('command.json', { ...base, ops: [{ op: 'node.create', id: 'p', type: 'pin', parent: 'fav:prof', pos: 'i', content: { url: 'u', title: 'é'.repeat(1025) } }] }, 'title of 2050 bytes');
  ok('command.json', { ...base, ops: [{ op: 'node.create', id: 'p', type: 'pin', parent: 'fav:prof', pos: 'i', content: { url: 'u', title: '😀'.repeat(512) } }] }, 'non-BMP title at the byte limit');
  bad('command.json', { ...base, ops: [{ op: 'node.create', id: 'p', type: 'pin', parent: 'fav:prof', pos: 'i', content: { url: 'u', title: '😀'.repeat(513) } }] }, 'non-BMP title over the byte limit');
  // A pin's snooze (SPEC 6.1): milliseconds since the Unix epoch, after 1970 and before 2100.
  const snoozed = (snooze) => ({ ...base, ops: [{ op: 'node.setContent', id: 'p', content: { url: 'u', title: 't', snooze } }] });
  ok('command.json', snoozed(1795600000000), 'a snoozed pin');
  ok('command.json', snoozed(4102444799999), 'a snooze just before 2100');
  bad('command.json', snoozed(4102444800000), 'a snooze in 2100');
  bad('command.json', snoozed(0), 'a snooze of zero (absent is how a pin wakes)');
  bad('command.json', snoozed(1.5), 'a snooze that is not a whole number');
  bad('command.json', snoozed('1795600000000'), 'a snooze as a string');
  const m = vectors('membership.json');
  const add = m.valid.records[1];
  bad('membership.json', { ...add, wrap: add.wrap.slice(0, -4) + 'AAAA' + 'AAAA' }, 'wrap of another length');
  bad('membership.json', { ...add, wrap: Buffer.alloc(150, 1).toString('base64') }, 'wrap of 150 bytes');
  const q = vectors('pairing.json');
  // A schema cannot tell whether a point is on the curve or which prefix byte it has; parseQr does (pairing test).
  for (const b of (q.badQrPayloads ?? []).filter((x) => !/^hub key/.test(x.name))) bad('pairing.json#/$defs/qr', JSON.parse(Buffer.from(b.url.split('d=')[1], 'base64url').toString()), b.name);
});
test('transport bodies from the reference Hub match their schemas', () => {
  const v = vectors('hub.json');
  const hub = new RefHub();
  const sc = v.scenarios.find((s) => s.name === 'snapshots-and-compaction');
  for (const st of sc.steps) {
    const args = resolve(v.fixtures, st.args);
    const r = hub[st.call](...args, st.now);
    if (st.call === 'append' && r.ok) ok('transport.json#/$defs/receipt', { seq: r.seq, duplicate: r.duplicate }); // seq 0 = already inside a snapshot
    if (st.call === 'pull' && r.ok) ok('transport.json#/$defs/pull', { head: r.head, compactedThrough: r.compactedThrough, entries: r.entries });
    if (st.call === 'bootstrap' && r.ok) ok('transport.json#/$defs/bootstrap', { epoch: r.epoch, head: r.head, compactedThrough: r.compactedThrough, after: r.after, membership: r.membership, wraps: r.wraps, snapshot: r.snapshot });
    if (!r.ok) ok('transport.json#/$defs/error', Object.fromEntries(Object.entries(r).filter(([k]) => k !== 'ok')));
  }
});
test('the 426 body of a failed version negotiation matches the error schema', () => {
  for (const [client, hub] of [[{ min: 3, max: 4 }, { min: 2, max: 2 }], [{ min: 1, max: 1 }, { min: 2, max: 2 }]]) {
    const { ok, ...body } = negotiate(client, hub);
    assert.equal(ok, false);
    ok2('transport.json#/$defs/error', body);
  }
});
test('nested layouts and multibyte actor names follow the contract', () => {
  const base = { v: 2, id: 'a', actor: { type: 'user' }, cause: 'c' };
  const split = (layout) => ({ ...base, ops: [{ op: 'node.create', id: 's', type: 'split', parent: 'home', pos: 'i', layout }] });
  ok2('command.json', split({ orientation: 'horizontal', ratios: [3, 1], children: [{ orientation: 'vertical', ratios: [1, 1], children: ['a', 'b'] }, 'c'], focus: 'a' }));
  bad('command.json', split({ orientation: 'horizontal', ratios: [1], children: [{ orientation: 'diagonal', ratios: [1], children: ['a'] }], focus: null }), 'branch orientation');
  bad('command.json', split({ orientation: 'horizontal', ratios: [1], children: [{ orientation: 'vertical', ratios: [1], children: ['a'], focus: 'a' }], focus: null }), 'focus only at the root');
  bad('command.json', split({ orientation: 'horizontal', ratios: [1], children: ['root'], focus: null }), 'a node named root');
  ok2('command.json', { ...base, actor: { type: 'user', name: 'é'.repeat(32) }, ops: [{ op: 'node.trash', id: 'x' }] }, 'actor name of 64 bytes');
  bad('command.json', { ...base, actor: { type: 'user', name: 'é'.repeat(33) }, ops: [{ op: 'node.trash', id: 'x' }] }, 'actor name of 66 bytes');
});
test('schema validation looks at own properties only', () => {
  const env = vectors('envelope.json').envelope;
  bad('envelope.json', JSON.parse(JSON.stringify({ ...env, constructor: 1 })), 'an inherited name is not a declared field');
  bad('envelope.json', JSON.parse(`${JSON.stringify(env).slice(0, -1)},"__proto__":{"x":1}}`), '__proto__ is a member, not a prototype');
  const { vault, ...withoutVault } = env;
  bad('envelope.json', withoutVault, 'missing required field');
});
test('the manifest matches the vector files on disk', () => {
  const dir = join(dirname(fileURLToPath(import.meta.url)), '..', 'vectors');
  const manifest = JSON.parse(readFileSync(join(dir, 'manifest.json'), 'utf8'));
  const on = readdirSync(dir).filter((f) => f.endsWith('.json') && f !== 'manifest.json').sort();
  assert.deepEqual(Object.keys(manifest.files).sort(), on);
  for (const f of on) assert.equal(createHash('sha256').update(readFileSync(join(dir, f))).digest('hex'), manifest.files[f], f);
});
