import test from 'node:test';
import assert from 'node:assert/strict';
import { b64, unb64url } from '../src/b64.mjs';
import { checkNumber, pairKey, parseQr, qrText, requestMac, responseMac, verifyApproval } from '../src/pairing.mjs';
import { exportBackup, kitCode, kitFile, parseKitCode, restoreFromBackup } from '../src/kit.mjs';
import { verifyChain } from '../src/membership.mjs';
import { loadState, stateHash } from '../src/model.mjs';
import { ERRORS, PROTOCOL, bonjourHint, bonjourTxt, negotiate, requestSigningBytes, responseSigningBytes, verifyRequest, verifyResponse } from '../src/transport.mjs';
import { vectors, unhex } from './helpers.mjs';

test('pairing vectors: code, key, request MAC, replies', () => {
  const v = vectors('pairing.json');
  assert.equal(qrText(v.qr.payload), v.qr.url);
  assert.deepEqual(parseQr(v.qr.url), v.qr.payload);
  for (const bad of v.badQr) assert.throws(() => parseQr(bad), bad);
  const secret = unhex(v.secretHex);
  const key = pairKey(secret, v.vault);
  assert.equal(key.toString('hex'), v.pairKeyHex);
  const { mac, ...req } = v.request;
  assert.equal(requestMac(key, req), mac);
  for (const m of v.mutatedRequests) { const { mac: bad, ...rest } = m.request; assert.notEqual(requestMac(key, rest), bad, m.name); }
  for (const r of [v.pending, v.denied]) { const { mac: m, ...rest } = r; assert.equal(responseMac(key, rest), m); }
  assert.ok(v.limits.ttlMs === 600000 && v.limits.maxAttempts === 5);
});
test('pairing vectors: the phone accepts the approval and refuses every bad one', () => {
  const v = vectors('pairing.json');
  const own = { privateKey: unhex(v.keys.phone.privateKey), publicKey: unhex(v.keys.phone.publicKey) };
  const out = verifyApproval({ response: v.approved, secret: unhex(v.secretHex), vault: v.vault, hubPublic: unhex(v.keys.hub.publicKey), own });
  assert.equal(out.vaultKey.toString('hex'), v.acceptedVaultKeyHex);
  assert.equal(out.epoch, v.acceptedEpoch);
  const reordered = verifyApproval({ response: v.approvedReordered, secret: unhex(v.secretHex), vault: v.vault, hubPublic: unhex(v.keys.hub.publicKey), own });
  assert.equal(reordered.vaultKey.toString('hex'), v.acceptedVaultKeyHex, 'property order of the record does not matter');
  for (const b of v.badApprovals) {
    const secret = b.name === 'another secret' ? unhex('00112233445566778899aabbccddeeff') : unhex(v.secretHex);
    assert.throws(() => verifyApproval({ response: b.response, secret, vault: v.vault, hubPublic: unhex(v.keys.hub.publicKey), own }), (e) => e.message === b.reason || b.name === 'another secret', b.name);
  }
});
test('pairing vectors: check numbers', () => {
  for (const c of vectors('pairing.json').checkNumbers) assert.equal(checkNumber(unhex(c.secret), unhex(c.hubPublic), unhex(c.devicePublic)), c.checkNumber);
});
test('transport vectors: request and response signatures', () => {
  const v = vectors('transport.json');
  const dev = unhex(v.keys.device.publicKey), hub = unhex(v.keys.hub.publicKey);
  const fromJson = (p) => ({ ...p, body: unhex(p.bodyHex) });
  for (const r of v.requests) {
    const parts = fromJson(r.parts);
    assert.equal(requestSigningBytes(parts).toString('hex'), r.signingBytesHex);
    assert.ok(verifyRequest(dev, parts, r.signature));
    assert.equal(r.headers['Crescent-Signature'], r.signature);
    assert.equal(r.headers['Crescent-Protocol'], '2');
  }
  for (const t of v.tamperedRequests) assert.equal(verifyRequest(dev, fromJson(t.parts), v.requests[0].signature), false, t.name);
  const resp = v.response;
  const parts = { requestSignature: resp.requestSignature, status: resp.status, body: unhex(resp.bodyHex) };
  assert.equal(responseSigningBytes(parts).toString('hex'), resp.signingBytesHex);
  assert.ok(verifyResponse(hub, parts, resp.signature));
  assert.equal(verifyResponse(hub, { ...parts, status: 500 }, resp.signature), false);
  assert.equal(verifyResponse(dev, parts, resp.signature), false);
});
test('transport vectors: negotiation, Bonjour, errors', () => {
  const v = vectors('transport.json');
  for (const c of v.negotiation) assert.deepEqual(negotiate(c.client, c.hub), c.result);
  assert.deepEqual(bonjourTxt({ vault: v.bonjour.hintOf.vault, hubDevice: v.hello.hub.device }), v.bonjour.txt);
  assert.equal(bonjourHint(v.bonjour.hintOf.vault), v.bonjour.hintOf.vh);
  assert.equal(v.bonjour.service, '_crescent-hub._tcp');
  assert.deepEqual(v.errors, ERRORS);
  assert.deepEqual(v.hello.protocol, PROTOCOL);
});
test('recovery vectors: kit code and file', () => {
  const v = vectors('recovery.json');
  assert.equal(kitCode({ vaultBytes: unhex(v.vaultHex), recoveryPrivate: unhex(v.recoveryPrivateHex) }), v.code);
  for (const a of v.accepts) assert.equal(parseKitCode(a).recoveryPrivate.toString('hex'), v.recoveryPrivateHex);
  for (const r of v.rejects) assert.throws(() => parseKitCode(r), r);
  assert.deepEqual(kitFile({ vault: vectors('pairing.json').vault, recoveryPrivate: unhex(v.recoveryPrivateHex) }), v.file);
});
test('recovery vectors: a leading-zero scalar survives the Kit; Kit + bundle restore the vault with no device', () => {
  const v = vectors('recovery.json');
  assert.equal(parseKitCode(v.leadingZero.code).recoveryPrivate.toString('hex'), v.leadingZero.recoveryPrivateHex);
  assert.equal(kitCode({ vaultBytes: unhex(v.vaultHex), recoveryPrivate: unhex(v.leadingZero.recoveryPrivateHex) }), v.leadingZero.code);
  assert.throws(() => kitCode({ vaultBytes: unhex(v.vaultHex), recoveryPrivate: unhex(v.leadingZero.recoveryPrivateHex).subarray(1) }));
  const b = v.backup;
  const restored = restoreFromBackup({ kit: parseKitCode(b.code), backup: b.bundle });
  assert.equal(restored.vaultKey.toString('hex'), b.vaultKeyHex);
  assert.equal(restored.epoch, b.epoch);
  assert.equal(stateHash(loadState(restored.state, b.bundle.snapshot.upTo)), b.stateHash);
  assert.deepEqual(exportBackup({ membership: b.chainWithLaterRecords, snapshot: b.bundle.snapshot }), b.bundle, 'the bundle is cut at membershipIndex');
  assert.equal(verifyChain([...b.bundle.membership, b.restoreAdd]).index, b.bundle.snapshot.membershipIndex + 1);
  for (const c of b.badRestores) assert.throws(() => restoreFromBackup({ kit: parseKitCode(c.kit), backup: c.backup, readerVersion: 2 }), (e) => (e.code ?? e.message) === c.expect, c.name);
  for (const c of b.badExports) assert.throws(() => exportBackup({ membership: c.membership, snapshot: c.snapshot }), (e) => e.code === c.expect, c.name);
  const future = b.badRestores.find((c) => c.expect === 'UPDATE_REQUIRED');
  assert.ok(restoreFromBackup({ kit: parseKitCode(future.kit), backup: future.backup, readerVersion: 3 }).vaultKey.length === 32, 'a reader that understands the floor restores it');
});
