// Copyright 2026 Crescent Authors. MIT License.
import { encode } from '../../src/cjson.mjs';
import { b64 } from '../../src/b64.mjs';
import { hkdf, hpkeDerive, hpkeSeal, keypairFromScalar, sha256 } from '../../src/crypto.mjs';
import { ENVELOPE_FIELDS, aadBytes, deriveKeys, fileAad, openCommand, openFile, sealCommand, sealFile, sealSnapshot, signingBytes, snapshotAad, snapshotSigningBytes, verifyEnvelope, openSnapshot, verifySnapshot } from '../../src/envelope.mjs';
import { serializeState, newState, applyCommand } from '../../src/model.mjs';
import { wrapInfo } from '../../src/membership.mjs';
import { VAULT, cmd, ephemeral, fixedNonce, hexOf, key, label, pin, profile, space, vaultKey } from './fixtures.mjs';

const hex = hexOf;
// The 64-byte signature ends in two padding characters, so its last data character carries four unused bits: set one.
const nonCanonical = (text) => { const i = text.length - 3; const idx = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'; const n = idx.indexOf(text[i]); return text.slice(0, i) + idx[n & 1 ? n - 1 : n + 1] + text.slice(i + 1); };
export function envelopes() {
  const desktop = key('desktop');
  const K = vaultKey(1);
  const keys = deriveKeys(K, VAULT);
  const command = cmd('cmd-0001', [profile('prof'), space('home', 'prof', 'Home'), pin('pin-1', 'home', 'https://example.com/', 'Example')]);
  const envelope = sealCommand({ vaultKey: K, vault: VAULT, device: desktop.device, key: desktop, deviceSeq: 1, keyEpoch: 1, baseSeq: 0, command, nonce: fixedNonce('env1') });
  const signed = { ...envelope };
  // Tampering: each mutation of a sealed envelope and what a receiver must answer.
  const mutate = (name, change, expect) => ({ name, envelope: { ...envelope, ...change }, expect });
  const flip = (b, i) => { const x = Buffer.from(b, 'base64'); x[i] ^= 1; return x.toString('base64'); };
  const tamper = [
    mutate('deviceSeq changed', { deviceSeq: 2 }, 'BAD_SIGNATURE'),
    mutate('keyEpoch changed', { keyEpoch: 2 }, 'BAD_SIGNATURE'),
    mutate('baseSeq changed', { baseSeq: 1 }, 'BAD_SIGNATURE'),
    mutate('commandId changed', { commandId: 'cmd-0002' }, 'BAD_SIGNATURE'),
    mutate('minReaderVersion changed', { minReaderVersion: 3 }, 'BAD_SIGNATURE'),
    mutate('vault changed', { vault: 'AAAAAAAAAAAAAAAAAAAAAA' }, 'BAD_SIGNATURE'),
    mutate('device changed', { device: 'AAAAAAAAAAAAAAAAAAAAAA' }, 'BAD_SIGNATURE'),
    mutate('ciphertext bit flipped', { ciphertext: flip(envelope.ciphertext, 3) }, 'BAD_SIGNATURE'),
    mutate('nonce bit flipped', { nonce: flip(envelope.nonce, 0) }, 'BAD_SIGNATURE'),
    mutate('signature bit flipped', { signature: flip(envelope.signature, 5) }, 'BAD_SIGNATURE'),
  ];
  // A header changed together with a re-made signature still fails to open: the header is the AEAD data.
  const reject = [
    ['unknown field', { url: 'https://example.com' }, 'BAD_ENVELOPE'], ['version 1', { v: 1 }, 'VERSION_UNSUPPORTED'], ['version 3', { v: 3 }, 'VERSION_UNSUPPORTED'],
    ['deviceSeq 0', { deviceSeq: 0 }, 'BAD_ENVELOPE'], ['deviceSeq as text', { deviceSeq: '1' }, 'BAD_ENVELOPE'], ['negative baseSeq', { baseSeq: -1 }, 'BAD_ENVELOPE'], ['keyEpoch 0', { keyEpoch: 0 }, 'BAD_ENVELOPE'],
    ['minReaderVersion 1', { minReaderVersion: 1 }, 'BAD_ENVELOPE'], ['short vault id', { vault: 'abc' }, 'BAD_ENVELOPE'], ['commandId with a slash', { commandId: '../x' }, 'BAD_ENVELOPE'],
    ['nonce 11 bytes', { nonce: b64(Buffer.alloc(11, 1)) }, 'BAD_ENVELOPE'], ['signature 63 bytes', { signature: b64(Buffer.alloc(63, 1)) }, 'BAD_ENVELOPE'],
    ['non-canonical base64', { signature: nonCanonical(envelope.signature) }, 'BAD_ENVELOPE'], ['ciphertext not base64', { ciphertext: 'not base64!' }, 'BAD_ENVELOPE'],
    ['ciphertext too short', { ciphertext: b64(Buffer.alloc(16, 1)) }, 'BAD_ENVELOPE'],
  ].map(([name, change, expect]) => ({ name, envelope: { ...envelope, ...change }, expect }));
  reject.push({ name: 'missing signature', envelope: Object.fromEntries(Object.entries(envelope).filter(([k]) => k !== 'signature')), expect: 'BAD_ENVELOPE' });

  // A command that needs a newer reader: sealed and signed correctly, so a Hub stores it; a v2 reader must neither open nor apply nor acknowledge it.
  const future = sealCommand({ vaultKey: K, vault: VAULT, device: desktop.device, key: desktop, deviceSeq: 2, keyEpoch: 1, baseSeq: 0, minReaderVersion: 3, command: cmd('cmd-0003', [pin('pin-9', 'home', 'https://example.com/9', 'Needs v3')]), nonce: fixedNonce('env-future') });
  // Size boundary on receipt: the ciphertext of a command at its limit is 128 KiB + 16 bytes. `ciphertextBytes` of 0x01 replace the ciphertext
  // (the signature then does not verify, which a structural check does not look at).
  const boundary = [['at the limit', 131088, 'ok'], ['one byte over', 131089, 'TOO_LARGE'], ['far over', 262144, 'TOO_LARGE']].map(([name, ciphertextBytes, expect]) => ({ name, ciphertextBytes, fill: '01', expect }));

  // Snapshot of a small state.
  const state = newState();
  applyCommand(state, command, { seq: 1, device: desktop.device });
  const snapshot = sealSnapshot({ vaultKey: K, vault: VAULT, device: desktop.device, key: desktop, upTo: 4, keyEpoch: 1, membershipIndex: 3, deviceSeqs: { [desktop.device]: 1 }, state: serializeState(state), nonce: fixedNonce('snap1') });

  return {
    description: 'Envelope v2 (SPEC section 3). `envelope` opens with vaultKey(epoch) to `command`; signature is ECDSA P-256 over signingBytes and is random per signing, so the vector fixes one valid value. tamper: every change must make the signature check fail. reject: structural failures. All keys here are test values.',
    keys: { desktop: { privateKey: hex(desktop.privateKey), publicKey: hex(desktop.publicKey), device: desktop.device } },
    vault: VAULT,
    vaultKey: { epoch: 1, key: hex(K), opKey: hex(keys.op), snapshotKey: hex(keys.snapshot) },
    command, commandCanonical: encode(command),
    envelope,
    aadHex: hex(aadBytes(envelope)), signingBytesHex: hex(signingBytes(envelope)),
    tamper, reject, boundary,
    futureReader: { description: 'minReaderVersion 3: the structural check and the Hub accept it; openCommand with readerVersion 2 answers UPDATE_REQUIRED without applying anything.', envelope: future, readerVersion: 2, expect: 'UPDATE_REQUIRED' },
    snapshot: { snapshot, state: serializeState(state), aadHex: hex(snapshotAad(snapshot)), signingBytesHex: hex(snapshotSigningBytes(snapshot)) },
    captureSnapshots: captureSnapshots(K, desktop),
    file: fileVector(),
    kdf: { description: 'opKey = HKDF-SHA256(ikm = vaultKey, salt = UTF-8(vault), info = "crescent/v2/op", 32); snapshotKey uses info "crescent/v2/snapshot".', cases: [{ ikm: hex(K), salt: hex(Buffer.from(VAULT)), info: 'crescent/v2/op', length: 32, okm: hex(keys.op) }] },
  };
}

// A state with a capture (SPEC 6.9): sealed as asked for reader version 2, it says 3; one that says 2 anyway is refused when opened.
function captureSnapshots(K, desktop) {
  const st = newState();
  applyCommand(st, cmd('cmd-cap-1', [profile('prof'), space('home', 'prof', 'Home'), pin('pin-1', 'home', 'https://example.com/', 'Example')]), { seq: 1, device: desktop.device });
  const fileKey = label('capture-snapshot-key');
  const capture = { hash: hexOf(label('capture-snapshot-hash')), bytes: 4096, key: Buffer.from(fileKey).toString('base64'), capturedAt: 1_800_000_000_000, mode: 'page' };
  applyCommand(st, cmd('cmd-cap-2', [{ op: 'node.setCapture', id: 'pin-1', capture }]), { seq: 2, device: desktop.device, minReaderVersion: 3 });
  const state = serializeState(st);
  if (!state.nodes.some((n) => n.capture)) throw new Error('the capture vector has no capture');
  const params = { vaultKey: K, vault: VAULT, device: desktop.device, key: desktop, upTo: 2, keyEpoch: 1, membershipIndex: 3, deviceSeqs: { [desktop.device]: 2 }, state };
  return {
    description: 'A snapshot of a state with a capture. `raised` was sealed asking for minReaderVersion 2 and says 3; `understated` was sealed saying 2 (only a test can make it) and opening it is BAD_SNAPSHOT.',
    state,
    raised: sealSnapshot({ ...params, minReaderVersion: 2, nonce: fixedNonce('cap-snap-raised') }),
    understated: { snapshot: sealSnapshot({ ...params, minReaderVersion: 2, unchecked: true, nonce: fixedNonce('cap-snap-under') }), expect: 'BAD_SNAPSHOT' },
  };
}

// A snapshot's sealed file (SPEC 6.9) and what opening it must refuse.
function fileVector() {
  const file = Buffer.from('<!doctype html><html><head><meta charset="utf-8"><title>A saved page</title></head><body><p>Saved on the desktop.</p></body></html>');
  const fileKey = label('file-key');
  const s = sealFile({ vault: VAULT, file, key: fileKey, nonce: fixedNonce('file') });
  const capture = { hash: s.hash, bytes: s.bytes, key: s.key, capturedAt: 1_800_000_000_000, mode: 'page' };
  if (!openFile({ vault: VAULT, capture, sealed: s.sealed }).equals(file)) throw new Error('the file vector does not open');
  const flipped = Buffer.from(s.sealed); flipped[20] ^= 1;
  const otherKey = sealFile({ vault: VAULT, file, key: label('file-key-2'), nonce: fixedNonce('file') });
  const otherVault = 'AAAAAAAAAAAAAAAAAAAAAA';
  const refuse = [
    { name: 'a changed byte (the hash no longer matches)', sealedHex: hexOf(flipped), capture, expect: 'BLOB_MISMATCH' },
    { name: 'a shorter file', sealedHex: hexOf(s.sealed.subarray(0, s.bytes - 1)), capture, expect: 'BLOB_MISMATCH' },
    { name: 'opened with another key', sealedHex: hexOf(s.sealed), capture: { ...capture, key: otherKey.key }, expect: 'BAD_CIPHERTEXT' },
    { name: 'opened as another vault\'s file', vault: otherVault, sealedHex: hexOf(s.sealed), capture, expect: 'BAD_CIPHERTEXT' },
    { name: 'a capture that is not well formed', sealedHex: hexOf(s.sealed), capture: { ...capture, mode: 'video' }, expect: 'BAD_REQUEST' },
  ];
  for (const r of refuse) {
    let code = null;
    try { openFile({ vault: r.vault ?? VAULT, capture: r.capture, sealed: Buffer.from(r.sealedHex, 'hex') }); } catch (e) { code = e.code; }
    if (code !== r.expect) throw new Error(`file vector ${r.name}: ${code}`);
  }
  return {
    description: 'A snapshot\'s file (SPEC 6.9): sealed = nonce (12) || AES-256-GCM(key, nonce, aad = "crescent/v2/blob" 0x00 || UTF-8(vault), file), the 16-byte tag at the end; hash = SHA-256(sealed), bytes = its length. ' +
      'The key and nonce are fixed only so this vector is reproducible; a device draws both at random for every file. Opening checks the length and hash against the capture before it decrypts.',
    vault: VAULT, fileHex: hexOf(file), keyHex: hexOf(fileKey), nonceHex: hexOf(fixedNonce('file')), aadHex: hexOf(fileAad(VAULT)),
    sealedHex: hexOf(s.sealed), capture, refuse,
  };
}

export function hpke() {
  const recipient = key('phone1');
  const eph = ephemeral('hpke-vector');
  const K = vaultKey(1);
  const info = wrapInfo(VAULT, 1, recipient.device);
  const blob = hpkeSeal(recipient.publicKey, info, Buffer.alloc(0), K, eph);
  return {
    description: 'Vault key wrap (SPEC section 4.3): HPKE RFC 9180 base mode, DHKEM(P-256, HKDF-SHA256) / HKDF-SHA256 / AES-128-GCM. wrap = enc(65 bytes) || ciphertext(plaintext + 16-byte tag). info = "crescent/v2/wrap" 0x00 canonical({vault, epoch, device}); aad is empty. The ephemeral key is fixed only so this vector is reproducible; real wraps use a fresh one.',
    recipient: { privateKey: hex(recipient.privateKey), publicKey: hex(recipient.publicKey), device: recipient.device },
    vault: VAULT, epoch: 1, infoHex: hex(info),
    ephemeral: { privateKey: hex(eph.privateKey), publicKey: hex(eph.publicKey) },
    plaintextHex: hex(K), wrap: b64(blob), wrapHex: hex(blob),
    wrongInfo: [{ name: 'other epoch', epoch: 2 }, { name: 'other device', device: 'AAAAAAAAAAAAAAAAAAAAAA' }],
    rfc9180: rfc9180(),
  };
}

// RFC 9180 Appendix A.3.1 (DHKEM(P-256, HKDF-SHA256), HKDF-SHA256, AES-128-GCM, base mode), checked against the reference on every run.
function rfc9180() {
  const h = (x) => Buffer.from(x, 'hex');
  const v = {
    source: 'RFC 9180 Appendix A.3.1',
    info: '4f6465206f6e2061204772656369616e2055726e',
    skE: '4995788ef4b9d6132b249ce59a77281493eb39af373d236a1fe415cb0c2d7beb',
    skR: 'f3ce7fdae57e1a310d87f1ebbde6f328be0a99cdbcadf4d6589cf29de4b8ffd2',
    enc: '04a92719c6195d5085104f469a8b9814d5838ff72b60501e2c4466e5e67b325ac98536d7b61a1af4b78e5b7f951c0900be863c403ce65c9bfcb9382657222d18c4',
    pkR: '04fe8c19ce0905191ebc298a9245792531f26f0cece2460639e8bc39cb7f706a826a779b4cf969b8a0e539c7f62fb3d30ad6aa8f80e30f1d128aafd68a2ce72ea0',
    sharedSecret: 'c0d26aeab536609a572b07695d933b589dcf363ff9d93c93adea537aeabb8cb8',
    key: '868c066ef58aae6dc589b6cfdd18f97e',
    baseNonce: '4e0bc5018beba4bf004cca59',
    pt: '4265617574792069732074727574682c20747275746820626561757479',
    aad: '436f756e742d30',
    ct: '5ad590bb8baa577f8619db35a36311226a896e7342a6d836d8b7bcd2f20b6c7f9076ac232e3ab2523f39513434',
  };
  const eph = keypairFromScalar(h(v.skE));
  const pkR = keypairFromScalar(h(v.skR)).publicKey;
  const d = hpkeDerive(pkR, h(v.info), eph);
  const blob = hpkeSeal(pkR, h(v.info), h(v.aad), h(v.pt), eph);
  if (hex(eph.publicKey) !== v.enc || hex(pkR) !== v.pkR || hex(d.sharedSecret) !== v.sharedSecret || hex(d.key) !== v.key || hex(d.baseNonce) !== v.baseNonce || hex(blob) !== v.enc + v.ct) {
    throw new Error('the HPKE implementation does not reproduce RFC 9180 A.3.1');
  }
  return { description: 'The RFC 9180 test vector for this suite. hpkeSeal with skE as the ephemeral key must give enc ‖ ct; shared secret, key and base nonce are the intermediate values.', ...v };
}
