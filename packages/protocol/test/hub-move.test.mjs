import test from 'node:test';
import assert from 'node:assert/strict';
import { b64, unb64 } from '../src/b64.mjs';
import { ERRORS } from '../src/transport.mjs';
import { RefHub } from '../src/refhub.mjs';
import { bootstrapClient, resolve, runScenario } from '../src/hubdriver.mjs';
import { hubMoveHash, hubMoveSigningBytes, makeHubMove, verifyHubMoves } from '../src/hubmove.mjs';
import { ZERO_HASH } from '../src/membership.mjs';
import { check } from '../src/schemas.mjs';
import { vectors, unhex } from './helpers.mjs';

const v = vectors('hub-move.json');
const keyOf = (name) => ({ privateKey: unhex(v.secretKeys[name].privateKey), publicKey: unhex(v.secretKeys[name].publicKey), device: v.secretKeys[name].device });
const pinnedKey = (device) => unhex(Object.values(v.secretKeys).find((k) => k.device === device).publicKey);

test('hub move vectors: every valid list is accepted, ending at the last record', () => {
  for (const x of v.valid) {
    const r = verifyHubMoves({ membership: v.chains[x.membership], pinned: pinnedKey(x.pinned), last: x.last, moves: x.moves });
    assert.equal(r.ok, true, x.name);
    assert.equal(r.index, x.expect.index, x.name);
    assert.equal(r.hash, x.expect.hash, x.name);
    assert.equal(r.to, x.expect.to, x.name);
    assert.equal(r.upTo, x.expect.upTo, x.name);
    assert.equal(r.epoch, x.expect.epoch, x.name);
    assert.equal(b64(r.hubKey), x.expect.hubKey, x.name);
  }
});
test('hub move vectors: every refusal has its code and changes nothing', () => {
  for (const x of v.invalid) {
    const r = verifyHubMoves({ membership: v.chains[x.membership], pinned: pinnedKey(x.pinned), last: x.last, moves: x.moves });
    assert.equal(r.ok, false, x.name);
    assert.equal(r.error, x.expect.error, `${x.name}: ${r.message}`);
  }
});
test('a hub.move record has exactly the fields of schema/hub-move.json and a signature over its own bytes', () => {
  for (const m of Object.values(v.moves)) {
    assert.deepEqual(check('hub-move.json', m), []);
    assert.equal(hubMoveSigningBytes(m).subarray(0, 21).toString('latin1'), 'crescent/v2/hub-move\0');
  }
  assert.notDeepEqual(check('hub-move.json', { ...v.moves.m1, extra: 1 }), []);
  assert.notDeepEqual(check('hub-move.json', { ...v.moves.m1, moveId: 'not-a-uuid' }), []);
  assert.equal(v.moves.m2.prev, hubMoveHash(v.moves.m1));
});
test('a move made now verifies, and a signature of another record does not', () => {
  const a = keyOf('desktop'), b = keyOf('phone1');
  const chain = v.chains.base;
  const rec = makeHubMove({ key: a, vault: v.vault, index: 1, prev: ZERO_HASH, toPublicKey: b.publicKey, membershipIndex: 4, membershipHead: v.moves.m1.membershipHead, upTo: 99, epoch: 1, moveId: '11111111-1111-4111-8111-111111111111' });
  assert.equal(verifyHubMoves({ membership: chain, pinned: a.publicKey, moves: [rec] }).ok, true);
  assert.equal(verifyHubMoves({ membership: chain, pinned: a.publicKey, moves: [{ ...rec, upTo: 100 }] }).error, 'BAD_HUB_MOVE');
});
test('hub move vectors: the scenarios give the reference Hub\'s answers, flows included', () => {
  for (const sc of v.scenarios) {
    const hub = new RefHub();
    assert.deepEqual(runScenario(hub, v.fixtures, sc.steps), [], sc.name);
    for (const f of sc.flows ?? []) {
      const got = bootstrapClient(hub, keyOf(f.as), { readerVersion: f.readerVersion, anchor: { index: f.anchor.index, hash: f.anchor.hash } });
      for (const [field, value] of Object.entries(f.expect)) assert.deepEqual(got[field], value, `${sc.name} ${f.as} ${field}`);
    }
  }
});
test('the two new refusals are in the error table, not retried', () => {
  assert.deepEqual(ERRORS.HUB_MOVED, { status: 410, retry: false });
  assert.deepEqual(ERRORS.MOVE_IN_PROGRESS, { status: 409, retry: false });
  assert.equal(ERRORS.UNAVAILABLE.retry, true);   // what a frozen Hub answers: every client already retries it with the same bytes
  assert.deepEqual(vectors('transport.json').errors, ERRORS);
});
