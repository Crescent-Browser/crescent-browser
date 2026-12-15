import test from 'node:test';
import assert from 'node:assert/strict';
import { b64, unb64 } from '../src/b64.mjs';
import { encode, parse } from '../src/cjson.mjs';
import { generateKeypair, hkdf, hkdfExpand, hpkeDerive, hpkeOpen, hpkeSeal, keypairFromScalar, validPublicKey, verify } from '../src/crypto.mjs';
import { ProtocolError, aadBytes, checkEnvelope, deriveKeys, fileAad, openCommand, openFile, openSnapshot, sealFile, signingBytes, snapshotAad, snapshotSigningBytes, verifyEnvelope, verifySnapshot } from '../src/envelope.mjs';
import { wrapInfo, unwrapVaultKey } from '../src/membership.mjs';
import { vectors, unhex } from './helpers.mjs';

test('envelope vectors: derivation, AAD, signature, open', () => {
  const v = vectors('envelope.json');
  const K = unhex(v.vaultKey.key);
  const keys = deriveKeys(K, v.vault);
  assert.equal(keys.op.toString('hex'), v.vaultKey.opKey);
  assert.equal(keys.snapshot.toString('hex'), v.vaultKey.snapshotKey);
  for (const c of v.kdf.cases) assert.equal(hkdf(unhex(c.ikm), unhex(c.salt), Buffer.from(c.info), c.length).toString('hex'), c.okm);
  assert.equal(encode(v.command), v.commandCanonical);
  assert.equal(aadBytes(v.envelope).toString('hex'), v.aadHex);
  assert.equal(signingBytes(v.envelope).toString('hex'), v.signingBytesHex);
  const pub = unhex(v.keys.desktop.publicKey);
  assert.equal(keypairFromScalar(unhex(v.keys.desktop.privateKey)).publicKey.toString('hex'), v.keys.desktop.publicKey);
  assert.ok(verifyEnvelope(v.envelope, pub));
  assert.deepEqual(openCommand({ vaultKey: K, envelope: v.envelope }), v.command);
});
test('envelope vectors: every tampering breaks the signature', () => {
  const v = vectors('envelope.json');
  const pub = unhex(v.keys.desktop.publicKey);
  for (const t of v.tamper) assert.equal(verifyEnvelope(t.envelope, pub), false, t.name);
});
test('envelope vectors: header fields are also the AEAD data', () => {
  const v = vectors('envelope.json');
  const K = unhex(v.vaultKey.key);
  // Even with a signature remade over a changed header, the ciphertext does not open.
  for (const change of [{ deviceSeq: 2 }, { keyEpoch: 2 }, { baseSeq: 5 }, { minReaderVersion: 3 }]) {
    assert.throws(() => openCommand({ vaultKey: K, envelope: { ...v.envelope, ...change }, readerVersion: 3 }), (e) => e.code === 'BAD_CIPHERTEXT', JSON.stringify(change));
  }
  assert.throws(() => openCommand({ vaultKey: Buffer.alloc(32, 9), envelope: v.envelope }), (e) => e.code === 'BAD_CIPHERTEXT');
});
test('envelope vectors: structural rejects', () => {
  for (const r of vectors('envelope.json').reject) {
    assert.throws(() => checkEnvelope(r.envelope), (e) => e instanceof ProtocolError && e.code === r.expect, r.name);
  }
});
test('snapshot vector', () => {
  const v = vectors('envelope.json');
  const s = v.snapshot;
  assert.equal(snapshotAad(s.snapshot).toString('hex'), s.aadHex);
  assert.equal(snapshotSigningBytes(s.snapshot).toString('hex'), s.signingBytesHex);
  assert.ok(verifySnapshot(s.snapshot, unhex(v.keys.desktop.publicKey)));
  assert.deepEqual(openSnapshot({ vaultKey: unhex(v.vaultKey.key), snapshot: s.snapshot }), s.state);
  assert.equal(verifySnapshot({ ...s.snapshot, upTo: 5 }, unhex(v.keys.desktop.publicKey)), false);
});
test('HPKE vector: opens, and refuses another context', () => {
  const v = vectors('hpke.json');
  const key = unhex(v.recipient.privateKey), pub = unhex(v.recipient.publicKey);
  const out = hpkeOpen(key, pub, unhex(v.infoHex), Buffer.alloc(0), unb64(v.wrap));
  assert.equal(out.toString('hex'), v.plaintextHex);
  for (const w of v.wrongInfo) {
    const info = wrapInfo(v.vault, w.epoch ?? v.epoch, w.device ?? v.recipient.device);
    assert.throws(() => hpkeOpen(key, pub, info, Buffer.alloc(0), unb64(v.wrap)), w.name);
  }
  assert.equal(unwrapVaultKey({ vault: v.vault, epoch: v.epoch, device: v.recipient.device, key: { privateKey: key, publicKey: pub }, wrap: v.wrap }).toString('hex'), v.plaintextHex);
});
test('HPKE matches RFC 9180 Appendix A.3.1 (an independent implementation\'s numbers)', () => {
  const r = vectors('hpke.json').rfc9180;
  const eph = keypairFromScalar(unhex(r.skE));
  const pkR = keypairFromScalar(unhex(r.skR)).publicKey;
  assert.equal(eph.publicKey.toString('hex'), r.enc);
  assert.equal(pkR.toString('hex'), r.pkR);
  const d = hpkeDerive(pkR, unhex(r.info), eph);
  assert.equal(d.sharedSecret.toString('hex'), r.sharedSecret);
  assert.equal(d.key.toString('hex'), r.key);
  assert.equal(d.baseNonce.toString('hex'), r.baseNonce);
  assert.equal(hpkeSeal(pkR, unhex(r.info), unhex(r.aad), unhex(r.pt), eph).toString('hex'), r.enc + r.ct);
  assert.equal(hpkeOpen(unhex(r.skR), pkR, unhex(r.info), unhex(r.aad), unhex(r.enc + r.ct)).toString('hex'), r.pt);
});
test('HKDF-Expand alone matches RFC 5869 test case 1', () => {
  const prk = unhex('077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5');
  assert.equal(hkdfExpand(prk, unhex('f0f1f2f3f4f5f6f7f8f9'), 42).toString('hex'), '3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865');
});
test('generated P-256 scalars are always 32 bytes, and only uncompressed points are public keys', () => {
  let leadingZero = 0;
  for (let i = 0; i < 4000; i++) { const k = generateKeypair(); assert.equal(k.privateKey.length, 32); if (k.privateKey[0] === 0) leadingZero++; assert.equal(keypairFromScalar(k.privateKey).publicKey.equals(k.publicKey), true); }
  assert.ok(leadingZero > 0, 'a leading-zero scalar was generated (probability 1/256 per key)');
  const good = generateKeypair().publicKey;
  assert.equal(validPublicKey(good), true);
  assert.equal(validPublicKey(Buffer.concat([Buffer.from([2]), good.subarray(1)])), false);
  assert.equal(validPublicKey(Buffer.concat([Buffer.from([4]), Buffer.alloc(64, 1)])), false);
  assert.equal(validPublicKey(good.subarray(0, 64)), false);
});
test('envelope vectors: a ciphertext is bounded by the command limit plus the tag, on receipt', () => {
  const v = vectors('envelope.json');
  for (const b of v.boundary) {
    const e = { ...v.envelope, ciphertext: b64(Buffer.alloc(b.ciphertextBytes, 1)) };
    if (b.expect === 'ok') assert.doesNotThrow(() => checkEnvelope(e), b.name);
    else assert.throws(() => checkEnvelope(e), (err) => err.code === b.expect, b.name);
  }
});
test('envelope vectors: a snapshot of a state with a capture says reader version 3, and one that understates it is refused', () => {
  const v = vectors('envelope.json');
  const c = v.captureSnapshots;
  assert.equal(c.raised.minReaderVersion, 3);
  assert.deepEqual(openSnapshot({ vaultKey: unhex(v.vaultKey.key), snapshot: c.raised }), c.state);
  assert.equal(c.understated.snapshot.minReaderVersion, 2);
  assert.throws(() => openSnapshot({ vaultKey: unhex(v.vaultKey.key), snapshot: c.understated.snapshot }), (e) => e.code === c.understated.expect);
});
test('envelope vectors: a snapshot\'s file seals to the same bytes and hash, opens again, and refuses what is not its file', () => {
  const f = vectors('envelope.json').file;
  const s = sealFile({ vault: f.vault, file: unhex(f.fileHex), key: unhex(f.keyHex), nonce: unhex(f.nonceHex) });
  assert.equal(fileAad(f.vault).toString('hex'), f.aadHex);
  assert.equal(s.sealed.toString('hex'), f.sealedHex);
  assert.deepEqual({ hash: s.hash, bytes: s.bytes, key: s.key }, { hash: f.capture.hash, bytes: f.capture.bytes, key: f.capture.key });
  assert.equal(openFile({ vault: f.vault, capture: f.capture, sealed: unhex(f.sealedHex) }).toString('hex'), f.fileHex);
  for (const r of f.refuse) assert.throws(() => openFile({ vault: r.vault ?? f.vault, capture: r.capture, sealed: unhex(r.sealedHex) }), (e) => e.code === r.expect, r.name);
  // a fresh seal draws its own key and nonce: two seals of one file differ
  const a = sealFile({ vault: f.vault, file: unhex(f.fileHex) }), b = sealFile({ vault: f.vault, file: unhex(f.fileHex) });
  assert.notEqual(a.hash, b.hash);
  assert.throws(() => sealFile({ vault: f.vault, file: Buffer.alloc(12 * 1024 * 1024) }), (e) => e.code === 'TOO_LARGE');
});
test('envelope vectors: a command that needs a newer reader is stored by a Hub but never opened by a v2 reader', () => {
  const v = vectors('envelope.json');
  const f = v.futureReader;
  assert.doesNotThrow(() => checkEnvelope(f.envelope));
  assert.ok(verifyEnvelope(f.envelope, unhex(v.keys.desktop.publicKey)));
  assert.throws(() => openCommand({ vaultKey: unhex(v.vaultKey.key), envelope: f.envelope, readerVersion: f.readerVersion }), (e) => e.code === f.expect);
  assert.equal(openCommand({ vaultKey: unhex(v.vaultKey.key), envelope: f.envelope, readerVersion: 3 }).id, 'cmd-0003');
});
