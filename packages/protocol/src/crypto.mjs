// Copyright 2026 Crescent Authors. MIT License.
// Primitives of protocol v2 on node:crypto. The C++ core reaches the same algorithms through its
// crypto interface (BoringSSL in Chromium, CryptoKit on iOS); the vectors keep them in step.
//   hash        SHA-256            MAC        HMAC-SHA-256        KDF      HKDF-SHA-256 (RFC 5869)
//   payload     AES-256-GCM (12-byte nonce, 16-byte tag appended to the ciphertext)
//   signature   ECDSA P-256 / SHA-256, raw r||s (64 bytes); public key SEC1 uncompressed (65 bytes)
//   wrap        HPKE RFC 9180 base mode: DHKEM(P-256, HKDF-SHA256) / HKDF-SHA256 / AES-128-GCM
import * as nc from 'node:crypto';

export function sha256(...parts) {
  const hash = nc.createHash('sha256');
  for (const part of parts) hash.update(Buffer.isBuffer(part) ? part : Buffer.from(part));
  return hash.digest();
}
export const hmac = (key, ...parts) => {
  const h = nc.createHmac('sha256', key);
  for (const p of parts) h.update(p);
  return h.digest();
};
export const hkdf = (ikm, salt, info, length) =>
  Buffer.from(nc.hkdfSync('sha256', ikm, salt, info, length));
// HKDF-Expand alone (RFC 5869 2.3): `prk` is already a pseudorandom key. HPKE's LabeledExpand is this, never extract-then-expand.
export function hkdfExpand(prk, info, length) {
  const blocks = [];
  let previous = Buffer.alloc(0);
  for (let i = 1; Buffer.concat(blocks).length < length; i++) {
    previous = hmac(prk, previous, info, Buffer.from([i]));
    blocks.push(previous);
  }
  return Buffer.concat(blocks).subarray(0, length);
}
export const randomBytes = (n) => nc.randomBytes(n);

export function aeadSeal(key, nonce, aad, plaintext) {
  const c = nc.createCipheriv(key.length === 32 ? 'aes-256-gcm' : 'aes-128-gcm', key, nonce);
  c.setAAD(aad);
  const ct = Buffer.concat([c.update(plaintext), c.final()]);
  return Buffer.concat([ct, c.getAuthTag()]);
}
export function aeadOpen(key, nonce, aad, sealed) {
  if (sealed.length < 16) throw new Error('ciphertext too short');
  const d = nc.createDecipheriv(key.length === 32 ? 'aes-256-gcm' : 'aes-128-gcm', key, nonce);
  d.setAAD(aad);
  d.setAuthTag(sealed.subarray(sealed.length - 16));
  return Buffer.concat([d.update(sealed.subarray(0, sealed.length - 16)), d.final()]);
}

// ---- P-256 ----------------------------------------------------------------------------------
const P256_ORDER = BigInt('0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551');

export function keypairFromScalar(d32) {
  const ecdh = nc.createECDH('prime256v1');
  ecdh.setPrivateKey(d32);
  const pub = ecdh.getPublicKey(null, 'uncompressed');
  return { privateKey: Buffer.from(d32), publicKey: pub };
}
export function generateKeypair() {
  const ecdh = nc.createECDH('prime256v1');
  ecdh.generateKeys();
  // getPrivateKey() drops leading zero bytes; a scalar is always 32 bytes on the wire and in a Recovery Kit.
  const raw = ecdh.getPrivateKey();
  return { privateKey: Buffer.concat([Buffer.alloc(32 - raw.length), raw]), publicKey: ecdh.getPublicKey(null, 'uncompressed') };
}
function jwk(pub, priv) {
  const j = { kty: 'EC', crv: 'P-256', x: pub.subarray(1, 33).toString('base64url'), y: pub.subarray(33, 65).toString('base64url') };
  if (priv) j.d = priv.toString('base64url');
  return j;
}
export function sign(privateKey, publicKey, message) {
  // Use JWK directly with the one-shot signer and verifier for Node-compatible runtimes.
  return nc.sign('sha256', message, { key: jwk(publicKey, privateKey), format: 'jwk', dsaEncoding: 'ieee-p1363' });
}
export function verify(publicKey, message, signature) {
  try {
    if (publicKey.length !== 65 || publicKey[0] !== 4 || signature.length !== 64) return false;
    return nc.verify('sha256', message, { key: jwk(publicKey), format: 'jwk', dsaEncoding: 'ieee-p1363' }, signature);
  } catch { return false; }
}
export function ecdh(privateKey, peerPublic) {
  const e = nc.createECDH('prime256v1');
  e.setPrivateKey(privateKey);
  return e.computeSecret(peerPublic);
}
// A SEC1 uncompressed point on the curve: 65 bytes, first byte 0x04.
export const validPublicKey = (pub) => {
  try {
    if (pub.length !== 65 || pub[0] !== 4) return false;
    nc.createPublicKey({ key: jwk(Buffer.from(pub)), format: 'jwk' });
    return true;
  } catch { return false; }
};
export const scalarInRange = (d) => { const n = BigInt('0x' + Buffer.from(d).toString('hex')); return n > 0n && n < P256_ORDER; };

// ---- HPKE (RFC 9180), base mode -------------------------------------------------------------
const i2osp = (n, len) => { const b = Buffer.alloc(len); b.writeUIntBE(n, 0, len); return b; };
const KEM_ID = 0x0010, KDF_ID = 0x0001, AEAD_ID = 0x0001;
const kemSuite = Buffer.concat([Buffer.from('KEM'), i2osp(KEM_ID, 2)]);
const hpkeSuite = Buffer.concat([Buffer.from('HPKE'), i2osp(KEM_ID, 2), i2osp(KDF_ID, 2), i2osp(AEAD_ID, 2)]);
const labeledExtract = (suite, salt, label, ikm) =>
  hmac(salt.length ? salt : Buffer.alloc(32), Buffer.concat([Buffer.from('HPKE-v1'), suite, Buffer.from(label), ikm]));
const labeledExpand = (suite, prk, label, info, length) =>
  hkdfExpand(prk, Buffer.concat([i2osp(length, 2), Buffer.from('HPKE-v1'), suite, Buffer.from(label), info]), length);

function keySchedule(sharedSecret, info) {
  const pskIdHash = labeledExtract(hpkeSuite, Buffer.alloc(0), 'psk_id_hash', Buffer.alloc(0));
  const infoHash = labeledExtract(hpkeSuite, Buffer.alloc(0), 'info_hash', info);
  const context = Buffer.concat([Buffer.from([0]), pskIdHash, infoHash]);
  const secret = labeledExtract(hpkeSuite, sharedSecret, 'secret', Buffer.alloc(0));
  return {
    key: labeledExpand(hpkeSuite, secret, 'key', context, 16),
    baseNonce: labeledExpand(hpkeSuite, secret, 'base_nonce', context, 12),
  };
}
const extractAndExpand = (dh, kemContext) => {
  const eaePrk = labeledExtract(kemSuite, Buffer.alloc(0), 'eae_prk', dh);
  return labeledExpand(kemSuite, eaePrk, 'shared_secret', kemContext, 32);
};
// The values RFC 9180 Appendix A prints, for the conformance test: shared secret, AEAD key and base nonce of one sealing.
export function hpkeDerive(recipientPublic, info, ephemeral) {
  const shared = extractAndExpand(ecdh(ephemeral.privateKey, recipientPublic), Buffer.concat([ephemeral.publicKey, recipientPublic]));
  return { sharedSecret: shared, ...keySchedule(shared, info) };
}
// ephemeral: optional { privateKey, publicKey } so vectors are reproducible.
export function hpkeSeal(recipientPublic, info, aad, plaintext, ephemeral = generateKeypair()) {
  const dh = ecdh(ephemeral.privateKey, recipientPublic);
  const shared = extractAndExpand(dh, Buffer.concat([ephemeral.publicKey, recipientPublic]));
  const { key, baseNonce } = keySchedule(shared, info);
  return Buffer.concat([ephemeral.publicKey, aeadSeal(key, baseNonce, aad, plaintext)]);
}
export function hpkeOpen(recipientPrivate, recipientPublic, info, aad, blob) {
  if (blob.length < 65 + 16) throw new Error('wrap too short');
  const enc = blob.subarray(0, 65);
  const dh = ecdh(recipientPrivate, enc);
  const shared = extractAndExpand(dh, Buffer.concat([enc, recipientPublic]));
  const { key, baseNonce } = keySchedule(shared, info);
  return aeadOpen(key, baseNonce, aad, blob.subarray(65));
}
