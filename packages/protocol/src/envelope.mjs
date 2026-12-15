// Copyright 2026 Crescent Authors. MIT License.
// Envelope v2: one sealed command. The Hub reads only the plaintext header; the payload is AES-256-GCM
// under a key derived from the vault key of `keyEpoch`; the header (vault, device, deviceSeq, commandId,
// keyEpoch, baseSeq, minReaderVersion) is bound twice: as AEAD associated data and inside the signature.
import { encode, encodeBytes, parse, setOwn } from './cjson.mjs';
import { b64, base64Size, unb64 } from './b64.mjs';
import { aeadOpen, aeadSeal, hkdf, randomBytes, sha256, sign, verify } from './crypto.mjs';
import { ID22 } from './ids.mjs';
import { LIMITS, requiredReaderVersion, requiredStateReaderVersion, validCapture, validateCommand } from './model.mjs';

export const PROTOCOL_VERSION = 2;
export const ENVELOPE_FIELDS = ['v', 'vault', 'device', 'deviceSeq', 'commandId', 'keyEpoch', 'baseSeq', 'minReaderVersion', 'nonce', 'ciphertext', 'signature'];
export const HEADER_FIELDS = ['v', 'vault', 'device', 'deviceSeq', 'commandId', 'keyEpoch', 'baseSeq', 'minReaderVersion'];
export const MAX_ENVELOPE_BYTES = 256 * 1024;
export const MAX_COMMAND_BYTES = 128 * 1024;
export const MAX_CIPHERTEXT_BYTES = MAX_COMMAND_BYTES + 16; // a command at its limit plus the GCM tag
export const MAX_SNAPSHOT_BYTES = 24 * 1024 * 1024;         // decoded ciphertext of a snapshot (the state budget is 16 MiB, SPEC 6.8)
export const MAX_SNAPSHOT_DEVICES = 64;                     // entries of deviceSeqs: active members only (SPEC 3.5)
const COMMAND_ID = /^[A-Za-z0-9_-]{1,128}$/;
const nul = Buffer.from([0]);

export class ProtocolError extends Error {
  constructor(code, message) { super(message ?? code); this.name = 'ProtocolError'; this.code = code; }
}

export function deriveKeys(vaultKey, vaultId) {
  const salt = Buffer.from(vaultId, 'utf8');
  return { op: hkdf(vaultKey, salt, Buffer.from('crescent/v2/op'), 32), snapshot: hkdf(vaultKey, salt, Buffer.from('crescent/v2/snapshot'), 32) };
}
const pick = (obj, fields) => Object.fromEntries(fields.map((f) => [f, obj[f]]));
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
export const aadBytes = (envelope) => Buffer.concat([Buffer.from('crescent/v2/aad'), nul, encodeBytes(pick(envelope, HEADER_FIELDS))]);
export function signingBytes(envelope) {
  const { signature, ...rest } = envelope;
  return Buffer.concat([Buffer.from('crescent/v2/envelope'), nul, encodeBytes(rest)]);
}

// Structural check of an envelope as received (what the Hub does before it looks at keys).
export function checkEnvelope(e) {
  const bad = (m) => { throw new ProtocolError('BAD_ENVELOPE', m); };
  if (e === null || typeof e !== 'object' || Array.isArray(e)) bad('not an object');
  if (typeof e.ciphertext === 'string' && e.ciphertext.length > 4 * Math.ceil(MAX_CIPHERTEXT_BYTES / 3)) throw new ProtocolError('TOO_LARGE', 'ciphertext');
  const keys = Object.keys(e);
  if (keys.length !== ENVELOPE_FIELDS.length || keys.some((k) => !ENVELOPE_FIELDS.includes(k))) bad('fields');
  if (e.v !== PROTOCOL_VERSION) throw new ProtocolError('VERSION_UNSUPPORTED', 'v');
  if (typeof e.vault !== 'string' || !ID22.test(e.vault) || typeof e.device !== 'string' || !ID22.test(e.device)) bad('ids');
  if (!Number.isSafeInteger(e.deviceSeq) || e.deviceSeq < 1) bad('deviceSeq');
  if (typeof e.commandId !== 'string' || !COMMAND_ID.test(e.commandId)) bad('commandId');
  if (!Number.isSafeInteger(e.keyEpoch) || e.keyEpoch < 1) bad('keyEpoch');
  if (!Number.isSafeInteger(e.baseSeq) || e.baseSeq < 0) bad('baseSeq');
  if (!Number.isSafeInteger(e.minReaderVersion) || e.minReaderVersion < 2) bad('minReaderVersion');
  try {
    unb64(e.nonce, { exact: 12 });
    unb64(e.signature, { exact: 64 });
    unb64(e.ciphertext, { min: 17, max: MAX_CIPHERTEXT_BYTES });
  } catch (err) { bad(err.message); }
  if (Buffer.byteLength(encode(e)) > MAX_ENVELOPE_BYTES) throw new ProtocolError('TOO_LARGE', 'envelope');
  return e;
}

// A device seals a command. `key` is { privateKey, publicKey } of the device.
// `unchecked` seals a command that is not valid: only for tests of what a receiver does with an authenticated but invalid command.
// A command that uses captures (SPEC 6.9) is sealed with minReaderVersion 3 at least, whatever the caller asked: an older reader must stop at it.
export function sealCommand({ vaultKey, vault, device, key, deviceSeq, keyEpoch, baseSeq, minReaderVersion = 2, command, nonce = randomBytes(12), unchecked = false }) {
  if (!unchecked && !validateCommand(command)) throw new ProtocolError('BAD_COMMAND', 'command shape');
  if (!unchecked) minReaderVersion = Math.max(minReaderVersion, requiredReaderVersion(command));
  const plaintext = encodeBytes(command);
  if (plaintext.length > MAX_COMMAND_BYTES) throw new ProtocolError('TOO_LARGE', 'command');
  const header = { v: PROTOCOL_VERSION, vault, device, deviceSeq, commandId: command.id, keyEpoch, baseSeq, minReaderVersion };
  const keys = deriveKeys(vaultKey, vault);
  const ciphertext = aeadSeal(keys.op, nonce, aadBytes(header), plaintext);
  const unsigned = { ...header, nonce: b64(nonce), ciphertext: b64(ciphertext) };
  const signature = sign(key.privateKey, key.publicKey, signingBytes({ ...unsigned, signature: '' }));
  return { ...unsigned, signature: b64(signature) };
}
export function verifyEnvelope(envelope, devicePublicKey) {
  return verify(devicePublicKey, signingBytes(envelope), unb64(envelope.signature, { exact: 64 }));
}
// `readerVersion` is the highest protocol version this reader implements. A command that needs a newer reader is NOT opened,
// not applied and not acknowledged (UPDATE_REQUIRED): the replica stops at it until the app is updated (SPEC 12). The Hub, which never
// opens commands, still stores such an envelope.
export function openCommand({ vaultKey, envelope, readerVersion = PROTOCOL_VERSION }) {
  checkEnvelope(envelope);
  if (envelope.minReaderVersion > readerVersion) throw new ProtocolError('UPDATE_REQUIRED', `needs reader version ${envelope.minReaderVersion}`);
  const keys = deriveKeys(vaultKey, envelope.vault);
  let plaintext;
  try { plaintext = aeadOpen(keys.op, unb64(envelope.nonce), aadBytes(envelope), unb64(envelope.ciphertext)); }
  catch { throw new ProtocolError('BAD_CIPHERTEXT', 'authentication failed'); }
  let command;
  try { command = parse(plaintext); } catch { throw new ProtocolError('INVALID_COMMAND', 'not canonical JSON'); }
  if (!validateCommand(command) || command.id !== envelope.commandId) throw new ProtocolError('INVALID_COMMAND', 'command shape or id');
  return command;
}

// ---- snapshots ----------------------------------------------------------------------------------
export const SNAPSHOT_FIELDS = ['v', 'vault', 'device', 'upTo', 'keyEpoch', 'membershipIndex', 'minReaderVersion', 'deviceSeqs', 'nonce', 'ciphertext', 'signature'];
const SNAPSHOT_HEADER = ['v', 'vault', 'device', 'upTo', 'keyEpoch', 'membershipIndex', 'minReaderVersion', 'deviceSeqs'];
export const snapshotAad = (s) => Buffer.concat([Buffer.from('crescent/v2/snapshot-aad'), nul, encodeBytes(pick(s, SNAPSHOT_HEADER))]);
// Structural check of a snapshot as received, before any key or signature is looked at (Hub put and seed, restore).
export function checkSnapshot(s) {
  const bad = (m) => { throw new ProtocolError('BAD_SNAPSHOT', m); };
  if (!isObject(s)) bad('not an object');
  const keys = Object.keys(s);
  if (keys.length !== SNAPSHOT_FIELDS.length || keys.some((k) => !SNAPSHOT_FIELDS.includes(k))) bad('fields');
  if (s.v !== PROTOCOL_VERSION) throw new ProtocolError('VERSION_UNSUPPORTED', 'v');
  if (typeof s.vault !== 'string' || !ID22.test(s.vault) || typeof s.device !== 'string' || !ID22.test(s.device)) bad('ids');
  if (!Number.isSafeInteger(s.upTo) || s.upTo < 1) bad('upTo');
  if (!Number.isSafeInteger(s.keyEpoch) || s.keyEpoch < 1) bad('keyEpoch');
  if (!Number.isSafeInteger(s.membershipIndex) || s.membershipIndex < 1) bad('membershipIndex');
  if (!Number.isSafeInteger(s.minReaderVersion) || s.minReaderVersion < 2) bad('minReaderVersion');
  if (!isObject(s.deviceSeqs)) bad('deviceSeqs');
  const counters = Object.entries(s.deviceSeqs);
  if (counters.length > MAX_SNAPSHOT_DEVICES) bad('deviceSeqs too long');
  for (const [d, n] of counters) if (!ID22.test(d) || !Number.isSafeInteger(n) || n < 0) bad('deviceSeqs entry');
  try {
    unb64(s.nonce, { exact: 12 });
    unb64(s.signature, { exact: 64 });
    base64Size(s.ciphertext, { min: 17, max: MAX_SNAPSHOT_BYTES });
  } catch (err) { bad(err.message); }
  return s;
}
export function snapshotSigningBytes(s) {
  const { signature, ...rest } = s;
  return Buffer.concat([Buffer.from('crescent/v2/snapshot'), nul, encodeBytes(rest)]);
}
// `minReaderVersion`: the highest minReaderVersion of any command folded into `state` (a replica's readerFloor). A reader below it must not install the snapshot.
// A state with captures is sealed with minReaderVersion 3 at least (SPEC 6.9). `unchecked` seals it as asked: only for tests of what a reader refuses.
export function sealSnapshot({ vaultKey, vault, device, key, upTo, keyEpoch, membershipIndex, minReaderVersion = 2, deviceSeqs, state, nonce = randomBytes(12), unchecked = false }) {
  if (!unchecked) minReaderVersion = Math.max(minReaderVersion, requiredStateReaderVersion(state));
  const header = { v: PROTOCOL_VERSION, vault, device, upTo, keyEpoch, membershipIndex, minReaderVersion, deviceSeqs };
  const ciphertext = aeadSeal(deriveKeys(vaultKey, vault).snapshot, nonce, snapshotAad(header), encodeBytes(state));
  const unsigned = { ...header, nonce: b64(nonce), ciphertext: b64(ciphertext) };
  return { ...unsigned, signature: b64(sign(key.privateKey, key.publicKey, snapshotSigningBytes({ ...unsigned, signature: '' }))) };
}
// Throws BAD_CIPHERTEXT (authentication failed) or BAD_SNAPSHOT (a state that needs a newer reader than the snapshot says).
export function openSnapshot({ vaultKey, snapshot }) {
  const keys = deriveKeys(vaultKey, snapshot.vault);
  let state;
  try { state = parse(aeadOpen(keys.snapshot, unb64(snapshot.nonce), snapshotAad(snapshot), unb64(snapshot.ciphertext))); }
  catch { throw new ProtocolError('BAD_CIPHERTEXT', 'snapshot authentication failed'); }
  if (snapshot.minReaderVersion < requiredStateReaderVersion(state)) throw new ProtocolError('BAD_SNAPSHOT', 'the state needs a newer reader than the snapshot says');
  return state;
}
// ---- a snapshot's file (SPEC 6.9) ----
// Sealed on the device with its own random 256-bit key: nonce (12) ‖ AES-256-GCM(key, nonce, aad, file) with the tag at the end. The Hub keeps it by the
// SHA-256 of those bytes; the key travels only inside the capture, which is itself sealed in the journal.
export const fileAad = (vault) => Buffer.concat([Buffer.from('crescent/v2/blob'), nul, Buffer.from(vault, 'utf8')]);
// -> { sealed, hash, bytes, key }: the sealed bytes for PUT /v2/blob/<hash>, and the capture's hash, bytes and key (base64).
export function sealFile({ vault, file, key = randomBytes(32), nonce = randomBytes(12) }) {
  if (!ID22.test(vault) || key.length !== 32 || nonce.length !== 12) throw new ProtocolError('BAD_REQUEST', 'vault, key or nonce');
  const sealed = Buffer.concat([nonce, aeadSeal(key, nonce, fileAad(vault), file)]);
  if (sealed.length > LIMITS.blobBytes) throw new ProtocolError('TOO_LARGE', 'file');
  return { sealed, hash: sha256(sealed).toString('hex'), bytes: sealed.length, key: b64(key) };
}
// The file a capture names: its length and hash are checked before anything is decrypted (BLOB_MISMATCH: not that file; BAD_CIPHERTEXT: it does not open).
export function openFile({ vault, capture, sealed }) {
  if (!ID22.test(vault) || !validCapture(capture)) throw new ProtocolError('BAD_REQUEST', 'vault or capture');
  if (sealed.length !== capture.bytes || sha256(sealed).toString('hex') !== capture.hash) throw new ProtocolError('BLOB_MISMATCH', 'not the file this capture names');
  if (sealed.length < 12 + 16) throw new ProtocolError('BAD_CIPHERTEXT', 'file too short');
  try { return aeadOpen(unb64(capture.key, { exact: 32 }), sealed.subarray(0, 12), fileAad(vault), sealed.subarray(12)); }
  catch { throw new ProtocolError('BAD_CIPHERTEXT', 'file authentication failed'); }
}

export const verifySnapshot = (snapshot, devicePublicKey) => verify(devicePublicKey, snapshotSigningBytes(snapshot), unb64(snapshot.signature, { exact: 64 }));
