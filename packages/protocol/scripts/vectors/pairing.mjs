// Copyright 2026 Crescent Authors. MIT License.
import { b64, hex } from '../../src/b64.mjs';
import { encode } from '../../src/cjson.mjs';
import { hkdf, sha256 } from '../../src/crypto.mjs';
import { addRecord, wrapVaultKey, verifyChain } from '../../src/membership.mjs';
import { exportBackup, restoreFromBackup } from '../../src/kit.mjs';
import { applyCommand, loadState, newState, stateHash } from '../../src/model.mjs';
import { snapshotOf } from './world.mjs';
import { commands } from './world.mjs';
import { PROTOCOL, SERVICE_TYPE, bonjourHint, bonjourTxt, ERRORS, negotiate, requestHeaders, requestSigningBytes, responseSigningBytes, signRequest, signResponse, verifyRequest, verifyResponse } from '../../src/transport.mjs';
import { checkNumber, pairKey, parseQr, qrText, requestMac, responseMac, verifyApproval } from '../../src/pairing.mjs';
import { base32, kitCode, kitFile, parseKitCode } from '../../src/kit.mjs';
import { unb64url } from '../../src/b64.mjs';
import { VAULT, hexOf, label } from './fixtures.mjs';
import { world } from './world.mjs';

export function pairing() {
  const w = world();
  const { k } = w;
  const secret = label('pair-secret').subarray(0, 16);
  const exp = 1_800_000_000_000;
  const payload = { v: 2, vault: VAULT, hub: b64(k.desktop.publicKey), s: b64(secret), exp, routes: [{ k: 'bonjour' }, { k: 'ip', host: '192.168.1.20', port: 43873 }] };
  const url = qrText(payload);
  const key = pairKey(secret, VAULT);
  const phone = k.phone2;
  const req = { v: 2, vault: VAULT, device: phone.device, publicKey: b64(phone.publicKey), name: 'Test iPhone', platform: 'ios', nonce: b64(label('pair-nonce').subarray(0, 16)) };
  const request = { ...req, mac: requestMac(key, req) };
  const pairingId = Buffer.from(label('pairing-id').subarray(0, 16)).toString('base64url');
  const pend = { v: 2, state: 'pending', pairingId }; const pending = { ...pend, mac: responseMac(key, pend) };
  const den = { v: 2, state: 'denied', pairingId }; const denied = { ...den, mac: responseMac(key, den) };
  const record = addRecord({ vault: VAULT, prev: w.addRecovery, index: 3, epoch: 1, signerKey: k.desktop, publicKey: phone.publicKey, role: 'member', vaultKey: w.K[1], ephemeral: w.eph('pairing-phone2') });
  const appr = { v: 2, state: 'approved', pairingId, record, membership: [w.create, w.addRecovery, record] };
  const approved = { ...appr, mac: responseMac(key, appr) };
  // The same record with its members in another order (a Hub that loaded the chain from storage and built the response separately) is the same record.
  const reorder = (o) => (Array.isArray(o) ? o.map(reorder) : o && typeof o === 'object' ? Object.fromEntries(Object.entries(o).reverse().map(([a, b]) => [a, reorder(b)])) : o);
  const approvedReordered = { ...approved, record, membership: [w.create, w.addRecovery, reorder(record)] };
  verifyApproval({ response: approvedReordered, secret, vault: VAULT, hubPublic: k.desktop.publicKey, own: phone });
  const accepted = verifyApproval({ response: approved, secret, vault: VAULT, hubPublic: k.desktop.publicKey, own: phone });
  if (!accepted.vaultKey.equals(w.K[1])) throw new Error('approval does not yield the vault key');
  const refuse = (name, response, why, opts = {}) => {
    let reason = null;
    try { verifyApproval({ response, secret: opts.secret ?? secret, vault: VAULT, hubPublic: opts.hubPublic ?? k.desktop.publicKey, own: opts.own ?? phone }); } catch (e) { reason = e.message; }
    if (!reason) throw new Error(`approval case "${name}" was accepted`);
    return { name, response, why, reason };
  };
  const reMac = (obj) => { const { mac, ...rest } = obj; return { ...rest, mac: responseMac(key, rest) }; };
  const otherRecord = addRecord({ vault: VAULT, prev: w.addRecovery, index: 3, epoch: 1, signerKey: k.desktop, publicKey: k.phone1.publicKey, role: 'member', vaultKey: w.K[1], ephemeral: w.eph('pairing-other') });
  const signedByOther = addRecord({ vault: VAULT, prev: w.addRecovery, index: 3, epoch: 1, signerKey: k.recovery, publicKey: phone.publicKey, role: 'member', vaultKey: w.K[1], ephemeral: w.eph('pairing-byrecovery') });
  const asRecovery = addRecord({ vault: VAULT, prev: w.create, index: 2, epoch: 1, signerKey: k.desktop, publicKey: phone.publicKey, role: 'recovery', vaultKey: w.K[1], ephemeral: w.eph('pairing-as-recovery') });
  const badApprovals = [
    refuse('record makes the phone the recovery member', reMac({ ...appr, record: asRecovery, membership: [w.create, asRecovery] }), 'an approval must make the phone an ordinary member'),
    refuse('MAC does not verify', { ...approved, mac: requestMac(key, { x: 1 }) }, 'the response was not made by someone who knows the code'),
    refuse('another secret', approved, 'the phone holds a different code', { secret: label('other-secret').subarray(0, 16) }),
    refuse('record for another device', reMac({ ...appr, record: otherRecord, membership: [w.create, w.addRecovery, otherRecord] }), 'the record adds a different device'),
    refuse('record signed by a key that is not the Hub key in the code', reMac({ ...appr, record: signedByOther, membership: [w.create, w.addRecovery, signedByOther] }), 'only the Hub key in the code may approve'),
    refuse('record is not the end of the chain', reMac({ ...appr, membership: [w.create, w.addRecovery, record, w.addPhone2] }), 'the approval must end with the new device'),
    refuse('state is denied', denied, 'a denial carries no record'),
  ];

  // Malformed endpoint data must be refused when the code is parsed, not when the phone tries to connect.
  const variant = (name, change) => { const bad = { ...payload, ...change }; for (const k of Object.keys(bad)) if (bad[k] === undefined) delete bad[k]; const u = qrText(bad); let refused = false; try { parseQr(u); } catch { refused = true; } if (!refused) throw new Error(`QR case "${name}" was accepted`); return { name, url: u }; };
  const badQr = [
    variant('no routes', { routes: [] }), variant('a null route', { routes: [null] }), variant('ip route without host', { routes: [{ k: 'ip', port: 43873 }] }), variant('ip route without port', { routes: [{ k: 'ip', host: '192.168.1.20' }] }),
    variant('port 0', { routes: [{ k: 'ip', host: '192.168.1.20', port: 0 }] }), variant('port above 65535', { routes: [{ k: 'ip', host: '192.168.1.20', port: 70000 }] }), variant('unknown route kind', { routes: [{ k: 'tailnet' }] }),
    variant('bonjour route with extra fields', { routes: [{ k: 'bonjour', host: 'x' }] }), variant('host with a space', { routes: [{ k: 'ip', host: 'a b', port: 1 }] }), variant('short vault id', { vault: 'abc' }),
    variant('hub key not on the curve', { hub: b64(Buffer.concat([Buffer.from([4]), Buffer.alloc(64, 1)])) }), variant('hub key with a compressed prefix', { hub: b64(Buffer.concat([Buffer.from([2]), k.desktop.publicKey.subarray(1)])) }),
    variant('secret of 15 bytes', { s: b64(Buffer.alloc(15, 7)) }), variant('negative expiry', { exp: -1 }), variant('extra field', { extra: 1 }), variant('missing expiry', { exp: undefined }),
  ];
  const checks = [[secret, k.desktop.publicKey, k.phone1.publicKey], [secret, k.desktop.publicKey, k.phone2.publicKey], [label('s2').subarray(0, 16), k.desktop.publicKey, k.phone2.publicKey]]
    .map(([s, h, d]) => ({ secret: hex(s), hubPublic: hex(h), devicePublic: hex(d), checkNumber: checkNumber(s, h, d) }));

  // Transport
  const body = Buffer.from(encode({ example: true }));
  const parts = { method: 'POST', path: '/v2/ops', body, timestamp: 1_800_000_000_123, nonce: b64(label('req-nonce').subarray(0, 16)), device: phone.device };
  const signature = signRequest(phone, parts);
  const getParts = { method: 'GET', path: '/v2/ops?after=12&limit=100&wait=25', body: Buffer.alloc(0), timestamp: 1_800_000_000_456, nonce: b64(label('req-nonce2').subarray(0, 16)), device: phone.device };
  const getSignature = signRequest(phone, getParts);
  const respBody = Buffer.from(encode({ seq: 13, duplicate: false }));
  const responseParts = { requestSignature: signature, status: 200, body: respBody };
  const responseSignature = signResponse(k.desktop, responseParts);
  if (!verifyRequest(phone.publicKey, parts, signature) || !verifyResponse(k.desktop.publicKey, responseParts, responseSignature)) throw new Error('transport vectors do not verify');
  const tamperedRequests = [
    ['path', { ...parts, path: '/v2/ack' }], ['body', { ...parts, body: Buffer.from('{}') }], ['timestamp', { ...parts, timestamp: parts.timestamp + 1 }],
    ['nonce', { ...parts, nonce: getParts.nonce }], ['device', { ...parts, device: k.phone1.device }], ['method', { ...parts, method: 'PUT' }],
  ].map(([name, p]) => { if (verifyRequest(phone.publicKey, p, signature)) throw new Error('tampered request verified'); return { name, parts: { ...p, bodyHex: hex(p.body), body: undefined } }; });

  const hello = { v: 2, protocol: { ...PROTOCOL }, hub: { device: k.desktop.device, publicKey: b64(k.desktop.publicKey), software: 'Crescent Browser 0.1' }, time: 1_800_000_000_000 };
  const cases = [[{ min: 2, max: 2 }, { min: 2, max: 2 }], [{ min: 2, max: 5 }, { min: 2, max: 3 }], [{ min: 3, max: 4 }, { min: 2, max: 2 }], [{ min: 2, max: 2 }, { min: 3, max: 4 }], [{ min: 1, max: 2 }, { min: 2, max: 2 }]]
    .map(([client, hubRange]) => ({ client, hub: hubRange, result: negotiate(client, hubRange) }));

  const kitPrivate = k.recovery.privateKey;
  const code = kitCode({ vaultBytes: unb64url(VAULT), recoveryPrivate: kitPrivate });
  const kitCases = {
    code, groups: code.split('-').length, vaultHex: hex(unb64url(VAULT)), recoveryPrivateHex: hex(kitPrivate), recoveryDevice: k.recovery.device,
    file: kitFile({ vault: VAULT, recoveryPrivate: kitPrivate }),
    accepts: [code, code.toLowerCase(), code.replace(/-/g, ' '), code.replace(/0/g, 'O').replace(/1/g, 'l')],
    rejects: [code.slice(0, -4), code.replace(/^CRKIT2/, 'CRKIT1'), code.slice(0, 12) + (code[12] === 'A' ? 'B' : 'A') + code.slice(13), '', 'CRKIT2-'],
  };
  for (const a of kitCases.accepts) { const p = parseKitCode(a); if (!p.recoveryPrivate.equals(kitPrivate)) throw new Error('kit accept case failed'); }
  for (const r of kitCases.rejects) { let bad = false; try { parseKitCode(r); } catch { bad = true; } if (!bad) throw new Error('kit reject case accepted: ' + r); }
  // A private scalar whose first byte is zero is still 32 bytes in a Kit.
  const zeroScalar = Buffer.concat([Buffer.alloc(1), label('zero-scalar').subarray(0, 31)]);
  const zeroKit = kitCode({ vaultBytes: unb64url(VAULT), recoveryPrivate: zeroScalar });
  if (!parseKitCode(zeroKit).recoveryPrivate.equals(zeroScalar)) throw new Error('leading-zero scalar does not round trip');
  // Backup bundle: the chain up to the snapshot and the snapshot. Kit + bundle restore with no device (SPEC 11).
  const cmds = commands();
  const applied = cmds.d.slice(0, 5).map((cm, i) => ({ command: cm, seq: 4 + i, device: k.desktop.device }));
  const snapshot = snapshotOf(w, 'desktop', 8, 1, 3, { [k.desktop.device]: 5 }, applied, 'backup');
  const chain = [w.create, w.addRecovery, w.addPhone1, w.revokeAfterPhone1];       // longer than the snapshot knows: the bundle keeps the first three
  const bundle = exportBackup({ membership: chain, snapshot });
  if (bundle.membership.length !== 3) throw new Error('bundle was not cut at membershipIndex');
  const restored = restoreFromBackup({ kit: parseKitCode(code), backup: bundle });
  if (!restored.vaultKey.equals(w.K[1])) throw new Error('restore does not give the vault key');
  const st = newState(); for (const a of applied) applyCommand(st, a.command, { seq: a.seq, device: a.device });
  if (stateHash(loadState(restored.state, 8)) !== stateHash(st)) throw new Error('restored state differs from a replay');
  const expectedHash = stateHash(st);
  const futureSnapshot = snapshotOf(w, 'desktop', 8, 1, 3, { [k.desktop.device]: 5 }, applied, 'backup-future', 3);
  const refuseRestore = (name, kitText, backup, expect) => { let code = null; try { restoreFromBackup({ kit: parseKitCode(kitText), backup }); } catch (e) { code = e.code ?? e.message; } if (code !== expect) throw new Error(`restore case "${name}": ${code}, expected ${expect}`); return { name, kit: kitText, backup, expect }; };
  const otherKit = kitCode({ vaultBytes: unb64url(VAULT), recoveryPrivate: label('not-the-recovery-key') });
  const otherVaultKit = kitCode({ vaultBytes: label('other-vault').subarray(0, 16), recoveryPrivate: kitPrivate });
  const badRestores = [
    refuseRestore('a Kit of another vault', otherVaultKit, bundle, 'BAD_REQUEST'),
    refuseRestore('a recovery key that is not in the chain', otherKit, bundle, 'UNAUTHORIZED'),
    refuseRestore('snapshot changed after it was signed', code, { ...bundle, snapshot: { ...bundle.snapshot, upTo: 9 } }, 'BAD_SIGNATURE'),
    refuseRestore('chain shorter than the snapshot expects', code, { ...bundle, membership: bundle.membership.slice(0, 2) }, 'BAD_REQUEST'),
    refuseRestore('chain longer than the snapshot', code, { ...bundle, membership: chain }, 'BAD_REQUEST'),
    refuseRestore('not a bundle', code, { v: 2, type: 'something-else' }, 'BAD_REQUEST'),
    refuseRestore('a backup that needs a newer reader than this one', code, exportBackup({ membership: chain, snapshot: futureSnapshot }), 'UPDATE_REQUIRED'),
  ];
  const preKit = snapshotOf(w, 'desktop', 4, 1, 1, { [k.desktop.device]: 1 }, applied.slice(0, 1), 'prekit');   // taken before the Recovery Kit existed
  const badExports = [['a checkpoint taken before the Recovery Kit was made', chain, preKit]].map(([name, membership, snapshot]) => { let code = null; try { exportBackup({ membership, snapshot }); } catch (e) { code = e.code; } if (code !== 'BAD_REQUEST') throw new Error('export case accepted: ' + name); return { name, membership, snapshot, expect: code }; });
  const restoreAdd = addRecord({ vault: VAULT, prev: w.addPhone1, index: 4, epoch: 1, signerKey: { privateKey: kitPrivate, publicKey: k.recovery.publicKey }, publicKey: k.phone2.publicKey, role: 'member', vaultKey: restored.vaultKey, ephemeral: w.eph('backup-restore-add') });
  verifyChain([...bundle.membership, restoreAdd]);
  const unwrapped = { description: 'wrapVaultKey/unwrapVaultKey round trip for the Recovery Kit device', device: k.recovery.device, epoch: 1, vaultKeyHex: hexOf(w.K[1]) };

  return {
    pairing: {
      description: 'Pairing (SPEC section 9). The desktop shows `url` as a QR code; `request` is what the new device sends; `pending`/`denied`/`approved` are the Hub\'s answers, all MACed under pairKey = HKDF-SHA256(secret, salt = UTF-8(vault), info = "crescent/v2/pair", 32). verifyApproval: the phone\'s checks; `approved` must pass and yield the vault key, every `badApprovals` case must fail. checkNumber: the six digits both screens show.',
      vault: VAULT, secretHex: hex(secret), pairKeyHex: hex(key), qr: { payload, url, parsed: parseQr(url) },
      badQr: [...['crescent-pair://v2', 'crescent-pair://v2?d=', 'crescent-pair://v3?d=abc', 'https://example.com/?d=abc', `crescent-pair://v2?d=${Buffer.from('{"v":2}').toString('base64url')}`, url + '!'], ...badQr.map((b) => b.url)],
      badQrPayloads: badQr.map(({ name, url: u }) => ({ name, url: u })),
      keys: { hub: { publicKey: hex(k.desktop.publicKey), device: k.desktop.device }, phone: { privateKey: hex(phone.privateKey), publicKey: hex(phone.publicKey), device: phone.device } },
      request, pending, denied, approved, approvedReordered, acceptedVaultKeyHex: hex(accepted.vaultKey), acceptedEpoch: accepted.epoch, badApprovals,
      checkNumbers: checks, limits: { ttlMs: 600000, maxAttempts: 5 },
      mutatedRequests: [{ name: 'wrong secret', request: { ...req, mac: requestMac(pairKey(label('other-secret').subarray(0, 16), VAULT), req) } }, { name: 'a field changed after MAC', request: { ...request, name: 'Changed' } }],
    },
    transport: {
      description: 'Transport v2 (SPEC section 10): request and response signatures, version negotiation, Bonjour, the error table, the hosted sweep bodies (8.8).',
      keys: { device: { privateKey: hex(phone.privateKey), publicKey: hex(phone.publicKey), device: phone.device }, hub: { privateKey: hex(k.desktop.privateKey), publicKey: hex(k.desktop.publicKey), device: k.desktop.device } },
      requests: [
        { parts: { ...parts, bodyHex: hex(body), body: undefined }, signingBytesHex: hex(requestSigningBytes(parts)), signature, headers: requestHeaders(parts, signature) },
        { parts: { ...getParts, bodyHex: '', body: undefined }, signingBytesHex: hex(requestSigningBytes(getParts)), signature: getSignature, headers: requestHeaders(getParts, getSignature) },
      ],
      tamperedRequests,
      response: { requestSignature: signature, status: 200, bodyHex: hex(respBody), signingBytesHex: hex(responseSigningBytes(responseParts)), signature: responseSignature },
      negotiation: cases,
      bonjour: { service: SERVICE_TYPE, txt: bonjourTxt({ vault: VAULT, hubDevice: k.desktop.device }), hintOf: { vault: VAULT, vh: bonjourHint(VAULT) } },
      hello, errors: ERRORS, clockSkewMs: 300000,
      bodyLimits: { default: 1048576, snapshotPut: 50331648, snapshotGet: 50331648, bootstrap: 50331648, blobPut: 12582912, blobGet: 12582912, sweepPost: 4194304, note: 'bytes; a base64 snapshot of 24 MiB is 32 MiB, the chain comes on top; a file (8.8) is raw bytes, up to 12 MiB; a hosted sweep report (8.8) lists up to about 62,000 hashes' },
      sweep: {
        description: 'The hosted vault\'s sweep of unused files (SPEC 8.8): GET /v2/sweep answers `status` (`moving` while a move is under way: never due); a member level with `head` POSTs `report` (`since` = the status\'s `lastSweepHead`; `unnamed` = the stored files no node names at `head` and no entry after `since` named; a stored file not listed counts as named) and gets `result`.',
        status: { head: 42, compactedThrough: 40, lastSweepHead: 36, due: true, nextDueInMs: 0 },
        moving: { head: 42, compactedThrough: 40, lastSweepHead: 36, due: false, nextDueInMs: 0, moving: true },
        report: { since: 36, head: 42, unnamed: [hex(sha256(Buffer.from('sweep example file 3')))], touchedAll: false },
        result: { stored: 3, named: 2, unnamed: 1, deleted: 0, head: 42, allNamed: false },
      },
    },
    recovery: {
      description: 'Recovery Kit (SPEC section 11): the code and file encodings. parseKitCode must accept every `accepts` string (case, spaces, O and l read as 0 and 1) and refuse every `rejects` string. Restoring a replacement phone is the `restore` case of membership.json.',
      ...kitCases, unwrapped,
      leadingZero: { recoveryPrivateHex: hex(zeroScalar), code: zeroKit },
      backup: { description: 'Backup bundle (SPEC 11). restoreFromBackup(kit, bundle) gives the vault key of the snapshot epoch and the state (hash below); the recovery key then signs `restoreAdd`, the record that adds the replacement device at index membershipIndex + 1. Each badRestores case must fail with its code.', code, bundle, chainWithLaterRecords: chain, vaultKeyHex: hex(restored.vaultKey), epoch: restored.epoch, stateHash: expectedHash, restoreAdd, badRestores, badExports },
    },
  };
}
