// Copyright 2026 Crescent Authors. MIT License.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { b64 } from '../src/b64.mjs';
import {
  acceptHostingTransfer, authorizeHostingTransfer, describeHostingCheckpoint, describeInventory, followHostingReceipts, offerHostingTransfer,
  readyHostingTransfer, switchHostingTransfer, verifyHostingCopy, verifyHostingIntent, verifyHostingOffer, verifyHostingReady,
  verifyHostingReceipt, verifyHostingReceiptAuthorities, verifyHostingRefusal,
} from '../src/hosting-transfer.mjs';
import { vectors, unhex } from './helpers.mjs';

const v = vectors('hosting-transfer.json');
const keyOf = (name) => ({ privateKey: unhex(v.secretKeys[name].privateKey), publicKey: unhex(v.secretKeys[name].publicKey), device: v.secretKeys[name].device });
const pin = (text) => (text === undefined ? undefined : Buffer.from(text, 'base64'));
const pins = ({ source, destination }) => ({ source: b64(source), destination: b64(destination) });
const expectation = (x) => ({ source: pin(x.expected.source), destination: pin(x.expected.destination), previous: x.expected.previous,
  knownMembership: x.expected.known ? v.chains[x.expected.known] : [], minimumHead: x.expected.minimumHead });

const checks = {
  intent: (x, chain) => pins(verifyHostingIntent(x.record, chain, expectation(x))),
  offer: (x, chain) => pins(verifyHostingOffer(x.record, chain, expectation(x))),
  ready: (x, chain) => pins(verifyHostingReady(x.record, chain, expectation(x))),
  receipt: (x, chain) => { const r = verifyHostingReceipt(x.record, chain, expectation(x)); return { index: r.index, hash: r.hash, ...pins(r) }; },
  authorities: (x) => { const r = verifyHostingReceiptAuthorities(x.record); return { index: r.index, hash: r.hash, ...pins(r) }; },
  refusal: (x) => ({ payload: verifyHostingRefusal(x.record, { ...x.expected, authority: pin(x.expected.authority) }) }),
  follow: (x, chain) => {
    const r = followHostingReceipts({ receipts: x.receipts, membership: chain, pinned: pin(x.pinned), previous: x.previous,
      knownMembership: x.known ? v.chains[x.known] : [], minimumHead: x.minimumHead, fromHead: x.fromHead });
    return { index: r.index, hash: r.hash, head: r.head, hubKey: b64(r.hubKey) };
  },
  inventory: (x) => describeInventory(x.files),
  checkpoint: (x, chain) => describeHostingCheckpoint(chain, x.checkpoint),
  copy: (x, chain) => verifyHostingCopy(x.record, chain, x.checkpoint, x.files),
};

test('hosting transfer vectors: every case gets its verdict from the reference', () => {
  const seen = new Set();
  for (const x of v.cases) {
    seen.add(x.kind);
    let got;
    try {
      got = { ok: true, ...checks[x.kind](x, v.chains[x.chain]) };
    } catch (error) {
      got = { ok: false, error: error.code };
    }
    assert.deepEqual(got, x.expect, x.name);
  }
  assert.deepEqual([...seen].sort(), Object.keys(checks).sort());
});

test('hosting transfer vectors: each leg\'s intent is made from its inputs, and the leg completes into a receipt', () => {
  for (const leg of v.make) {
    const chain = v.chains[leg.chain];
    const source = keyOf(leg.source), destination = keyOf(leg.destination), member = keyOf(leg.member);
    const intent = authorizeHostingTransfer({ source: source.publicKey, destination: destination.publicKey, member: member.device,
      memberKey: member, moveId: leg.moveId, previous: leg.previous, membership: chain, checkpoint: v.checkpoints[leg.checkpoint],
      files: v.files[leg.files] });
    assert.deepEqual(intent.payload, leg.payload, leg.name);
    const expected = { source: source.publicKey, destination: destination.publicKey, previous: leg.previous };
    const receipt = leg.direction === 'to-cloud'
      ? acceptHostingTransfer(offerHostingTransfer(intent, source, chain, expected), destination, chain, expected)
      : switchHostingTransfer(readyHostingTransfer(intent, destination, chain, expected), source, chain, expected);
    assert.equal(verifyHostingReceipt(receipt, chain, expected).index, leg.payload.index, leg.name);
  }
});

test('the manifest names the hosting transfer vectors as they are', () => {
  const manifest = vectors('manifest.json');
  const bytes = readFileSync(new URL('../vectors/hosting-transfer.json', import.meta.url));
  assert.equal(manifest.files['hosting-transfer.json'], createHash('sha256').update(bytes).digest('hex'));
});
