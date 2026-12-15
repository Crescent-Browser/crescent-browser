// Copyright 2026 Crescent Authors. MIT License.
// Pairing: the desktop shows a QR code carrying a one-time 128-bit secret and its Hub key; the new device
// proves it saw the code with a MAC, the person approves on the desktop after comparing a 6-digit check
// number, and the desktop answers with a membership record that carries the vault key wrapped to the new
// device (HPKE). A passive observer learns nothing; an active one needs the QR secret to be heard at all.
import { encode, encodeBytes, parse } from './cjson.mjs';
import { ID22 } from './ids.mjs';
import { validPublicKey } from './crypto.mjs';
import { b64, b64url, unb64, unb64url } from './b64.mjs';
import { hkdf, hmac, sha256 } from './crypto.mjs';

export const PAIR_SCHEME = 'crescent-pair';
export const PAIR_TTL_MS = 10 * 60 * 1000;
export const PAIR_MAX_ATTEMPTS = 5;
const nul = Buffer.from([0]);

export const pairKey = (secret, vault) => hkdf(secret, Buffer.from(vault, 'utf8'), Buffer.from('crescent/v2/pair'), 32);

// payload: { v:2, vault, hub: <b64 65-byte public key>, s: <b64 16-byte secret>, exp: <ms>, routes: [...] }
// routes: { k:'bonjour' } | { k:'ip', host, port }  (the phone also browses Bonjour for _crescent-hub._tcp)
export function qrText(payload) { return `${PAIR_SCHEME}://v2?d=${b64url(encodeBytes(payload))}`; }
export function parseQr(text) {
  const m = /^crescent-pair:\/\/v2\?d=([A-Za-z0-9_-]+)$/.exec(text.trim());
  if (!m) throw new Error('not a Crescent pairing code');
  const p = parse(unb64url(m[1]));
  const bad = (why) => { throw new Error(`bad pairing payload: ${why}`); };
  if (p === null || typeof p !== 'object' || Array.isArray(p)) bad('not an object');
  const keys = Object.keys(p);
  if (keys.length !== 6 || ['v', 'vault', 'hub', 's', 'exp', 'routes'].some((k) => !keys.includes(k))) bad('fields');
  if (p.v !== 2) bad('version');
  if (typeof p.vault !== 'string' || !ID22.test(p.vault)) bad('vault');
  try { if (!validPublicKey(unb64(p.hub, { exact: 65 }))) bad('hub key'); unb64(p.s, { exact: 16 }); } catch (e) { bad(e.message); }
  if (!Number.isSafeInteger(p.exp) || p.exp < 0) bad('exp');
  if (!Array.isArray(p.routes) || p.routes.length < 1 || p.routes.length > 8) bad('routes');
  for (const r of p.routes) {
    if (r === null || typeof r !== 'object' || Array.isArray(r)) bad('route');
    if (r.k === 'bonjour' && Object.keys(r).length === 1) continue;
    if (r.k === 'ip' && Object.keys(r).length === 3 && typeof r.host === 'string' && r.host.length >= 1 && r.host.length <= 255 && /^[A-Za-z0-9._:-]+$/.test(r.host) &&
        Number.isSafeInteger(r.port) && r.port >= 1 && r.port <= 65535) continue;
    bad('route');
  }
  return p;
}

const macOver = (key, label, obj) => b64(hmac(key, Buffer.from(label), nul, encodeBytes(obj)));
// request: { v:2, vault, device, publicKey, name, platform, nonce } + mac
export const requestMac = (key, request) => macOver(key, 'crescent/v2/pair-request', request);
export const responseMac = (key, response) => macOver(key, 'crescent/v2/pair-response', response);

// The check number both screens show: six digits from the secret and both public keys.
export function checkNumber(secret, hubPublic, devicePublic) {
  const h = hmac(secret, Buffer.from('crescent/v2/sas'), nul, hubPublic, devicePublic);
  const n = h.readUInt32BE(0) % 1000000;
  const s = String(n).padStart(6, '0');
  return `${s.slice(0, 3)} ${s.slice(3)}`;
}
export const secretFingerprint = (secret) => b64(sha256(secret).subarray(0, 4));

// ---- the phone's check of an approval (SPEC 9.4) -----------------------------------------------
import { verifyChain, unwrapVaultKey } from './membership.mjs';
import { deviceIdOf } from './ids.mjs';
import { timingSafeEqual } from 'node:crypto';

const sameMac = (a, b) => { const x = Buffer.from(a), y = Buffer.from(b); return x.length === y.length && timingSafeEqual(x, y); };
// Returns { vaultKey, epoch, chain } or throws Error(reason). `own` is the phone's { privateKey, publicKey }.
export function verifyApproval({ response, secret, vault, hubPublic, own }) {
  const { mac, ...unsigned } = response;
  if (!sameMac(mac, responseMac(pairKey(secret, vault), unsigned))) throw new Error('bad MAC');
  if (response.state !== 'approved') throw new Error('not approved');
  const chain = verifyChain(response.membership);
  if (chain.vault !== vault) throw new Error('other vault');
  const record = response.record;
  // the record the checks below read must BE the verified end of the chain (the chain verification covers `membership`, not a separate `record` field)
  if (record === null || typeof record !== 'object' || encode(response.membership.at(-1)) !== encode(record)) throw new Error('record is not the end of the chain');
  if (record.type !== 'member.add' || record.device !== deviceIdOf(own.publicKey) || record.publicKey !== b64(own.publicKey)) throw new Error('record is not for this device');
  if (record.role !== 'member') throw new Error('record does not make this device an ordinary member');
  if (record.signer !== deviceIdOf(hubPublic)) throw new Error('record not signed by the Hub key from the code');
  const vaultKey = unwrapVaultKey({ vault, epoch: record.epoch, device: record.device, key: own, wrap: record.wrap });
  return { vaultKey, epoch: record.epoch, chain };
}
