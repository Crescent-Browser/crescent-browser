// Copyright 2026 Crescent Authors. MIT License.
// SPEC 10.7: GET /v2/locate. A device that found an address by Bonjour accepts it only when the pinned Hub key signed an answer, to its own nonce, that lists that very address and is fresh.
import test from 'node:test';
import assert from 'node:assert/strict';
import { check } from '../src/schemas.mjs';
import { LOCATE_CONTEXT, LOCATE_NONCE, checkLocateAnswer } from '../src/transport.mjs';
import { unb64 } from '../src/b64.mjs';
import { vectors } from './helpers.mjs';

const v = vectors('locate.json');

test('locate vectors: every case concludes what the vector says', () => {
  assert.equal(v.context, LOCATE_CONTEXT);
  assert.ok(LOCATE_NONCE.test(v.nonce));
  assert.ok(v.cases.some((c) => c.expect === '') && v.cases.some((c) => c.expect === 'NOT_THIS_ADDRESS') && v.cases.some((c) => c.expect === 'NOT_THIS_HUB'));
  for (const c of v.cases) {
    const parts = {
      hubPublicKey: unb64(v.hubPublicKey), nonce: c.nonce ?? v.nonce, status: c.status ?? 200, signature: c.signature ?? v.signature,
      body: Buffer.from(c.bodyHex ?? v.bodyHex, 'hex'), now: c.now ?? v.now, endpoint: c.endpoint ?? v.endpoint,
    };
    assert.equal(checkLocateAnswer(parts), c.expect, c.name);
  }
});

test('locate vectors: the answer matches its schema, and says nothing of any asker', () => {
  const body = JSON.parse(Buffer.from(v.bodyHex, 'hex').toString('utf8'));
  assert.deepEqual(check('transport.json#/$defs/locate', body), []);
  assert.deepEqual(Object.keys(body).sort(), ['endpoints', 'hub', 'nonce', 'time', 'v']);
  assert.deepEqual(body.endpoints, [...body.endpoints].sort());
  assert.notDeepEqual(check('transport.json#/$defs/locate', { ...body, endpoints: ['example.com:80'] }), []);
  assert.notDeepEqual(check('transport.json#/$defs/locate', { ...body, extra: 1 }), []);
});
