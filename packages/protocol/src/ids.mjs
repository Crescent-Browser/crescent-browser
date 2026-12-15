// Copyright 2026 Crescent Authors. MIT License.
import { randomBytes, sha256 } from './crypto.mjs';
import { b64url } from './b64.mjs';

// deviceId = base64url(first 16 bytes of SHA-256(public key, 65-byte SEC1)) - 22 characters.
export const deviceIdOf = (publicKey) => b64url(sha256(publicKey).subarray(0, 16));
// vaultId = base64url(first 16 bytes of SHA-256("crescent/v2/vault" 0x00 || founder public key || nonce)) - 22 characters. The founding record carries the
// nonce, so a vault id (which a Recovery Kit holds) authenticates the founder key: nobody can build another chain with the same id.
export const vaultIdOf = (founderPublicKey, nonce) => b64url(sha256(Buffer.concat([Buffer.from('crescent/v2/vault\0'), founderPublicKey, nonce])).subarray(0, 16));
export const ID22 = /^[A-Za-z0-9_-]{22}$/;
export function uuid4(bytes = randomBytes(16)) {
  const b = Buffer.from(bytes);
  b[6] = (b[6] & 0x0f) | 0x40;
  b[8] = (b[8] & 0x3f) | 0x80;
  const h = b.toString('hex');
  return `${h.slice(0, 8)}-${h.slice(8, 12)}-${h.slice(12, 16)}-${h.slice(16, 20)}-${h.slice(20)}`;
}
export const UUID = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/;
