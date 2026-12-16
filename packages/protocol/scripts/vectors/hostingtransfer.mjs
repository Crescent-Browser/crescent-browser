// Copyright 2026 Crescent Authors. MIT License.
// Vectors for SPEC 10 (moving a Hub to Crescent Cloud and back): the records of src/hosting-transfer.mjs, valid ones in both directions, a chain of
// receipts, and changed copies with the verdict each one gets. A changed copy is signed again where that leaves only the change for a verifier to refuse.
import { b64 } from '../../src/b64.mjs';
import { encodeBytes } from '../../src/cjson.mjs';
import { sign } from '../../src/crypto.mjs';
import { addRecord, recordHash, ZERO_HASH } from '../../src/membership.mjs';
import {
  acceptHostingTransfer, authorizeHostingTransfer, describeHostingCheckpoint, describeInventory, followHostingReceipts, hostingTransferHash,
  offerHostingTransfer, readyHostingTransfer, refuseHostingTransfer, switchHostingTransfer, verifyHostingCopy, verifyHostingIntent,
  verifyHostingOffer, verifyHostingReady, verifyHostingReceipt, verifyHostingReceiptAuthorities, verifyHostingRefusal,
} from '../../src/hosting-transfer.mjs';
import { MAX_BLOB_BYTES } from '../../src/refhub.mjs';
import { VAULT, hexOf, key, label } from './fixtures.mjs';
import { commands, snapshotOf, world } from './world.mjs';

const moveId = (n) => `00000000-0000-4000-8000-000000000${String(n).padStart(3, '0')}`;
const roleBytes = (payload, role) => Buffer.concat([Buffer.from('crescent/v2/hosting-transfer/' + role + '\0'), encodeBytes(payload)]);
const signAs = (payload, role, k) => b64(sign(k.privateKey, k.publicKey, roleBytes(payload, role)));
const without = (object, name) => Object.fromEntries(Object.entries(object).filter(([k]) => k !== name));

export function hostingTransfer() {
  const w = world();
  const c = commands();
  const { k } = w;
  const cloud = key('cloud-transport'), cloud2 = key('cloud-transport-2');
  const transports = { desktop: k.desktop, phone1: k.phone1, cloud, cloud2, stranger: k.stranger };
  const pin = (name) => b64(transports[name].publicKey);

  const base = [w.create, w.addRecovery, w.addPhone1];
  const fork = [w.create, w.addRecovery, addRecord({ vault: VAULT, prev: w.addRecovery, index: 3, epoch: 1, signerKey: k.desktop,
    publicKey: k.stranger.publicKey, role: 'member', vaultKey: w.K[1], ephemeral: w.eph('hosting-fork') })];
  const chains = {
    base, fork,
    longer: [...base, w.addPhone2],
    revoked: [...base, w.revokeAfterPhone1],
    noKit: [w.create],
    empty: [],
  };

  const first = snapshotOf(w, 'desktop', 4, 1, 3, { [k.desktop.device]: 1 }, [{ command: c.d[0], seq: 4, device: k.desktop.device }], 'hosting-first');
  const second = snapshotOf(w, 'desktop', 5, 1, 3, { [k.desktop.device]: 1, [k.phone1.device]: 1 },
    [{ command: c.d[0], seq: 4, device: k.desktop.device }, { command: c.p[0], seq: 5, device: k.phone1.device }], 'hosting-second');
  const checkpoints = { first, second };
  const file = (name, bytes) => ({ hash: hexOf(label('hosting-file:' + name)), bytes });
  const byHash = (a, b) => (a.hash < b.hash ? -1 : 1);
  const files = { first: [file('one', 21)], second: [file('one', 21), file('two', MAX_BLOB_BYTES)].sort(byHash), none: [] };

  // ---- the chain: up (1), home (2), up again to a second hosting generation (3) ----
  const legs = [
    { name: 'up', direction: 'to-cloud', moveId: moveId(1), member: 'desktop', source: 'desktop', destination: 'cloud', checkpoint: 'first', files: 'first' },
    { name: 'home', direction: 'to-personal', moveId: moveId(2), member: 'desktop', source: 'cloud', destination: 'desktop', checkpoint: 'second', files: 'second' },
    { name: 'again', direction: 'to-cloud', moveId: moveId(3), member: 'phone1', source: 'desktop', destination: 'cloud2', checkpoint: 'second', files: 'second' },
  ];
  const records = {};
  const make = [];
  let previous = { index: 0, hash: ZERO_HASH };
  for (const leg of legs) {
    const intent = authorizeHostingTransfer({ source: transports[leg.source].publicKey, destination: transports[leg.destination].publicKey,
      member: k[leg.member].device, memberKey: k[leg.member], moveId: leg.moveId, previous, membership: base,
      checkpoint: checkpoints[leg.checkpoint], files: files[leg.files] });
    const expected = { source: transports[leg.source].publicKey, destination: transports[leg.destination].publicKey, previous };
    let middle, receipt;
    if (leg.direction === 'to-cloud') {
      middle = offerHostingTransfer(intent, transports[leg.source], base, expected);
      receipt = acceptHostingTransfer(middle, transports[leg.destination], base, expected);
    } else {
      middle = readyHostingTransfer(intent, transports[leg.destination], base, expected);
      receipt = switchHostingTransfer(middle, transports[leg.source], base, expected);
    }
    records[leg.name + '.intent'] = intent;
    records[leg.name + (leg.direction === 'to-cloud' ? '.offer' : '.ready')] = middle;
    records[leg.name] = receipt;
    make.push({ ...leg, previous, chain: 'base', payload: intent.payload });
    previous = { index: intent.payload.index, hash: hostingTransferHash(receipt) };
  }
  const up = records.up, home = records.home, again = records.again;
  const afterUp = { index: 1, hash: hostingTransferHash(up) };
  const afterHome = { index: 2, hash: hostingTransferHash(home) };

  // ---- changed copies ----
  // Every record of one leg's payload, signed again by the right keys: only the changed field is wrong.
  const resigned = (record, payload, who) => {
    const out = { payload };
    for (const role of Object.keys(record).filter((name) => name.endsWith('Signature')))
      out[role] = signAs(payload, role.slice(0, -'Signature'.length), who[role.slice(0, -'Signature'.length)]);
    return out;
  };
  const signers = {
    up: { member: k.desktop, source: k.desktop, destination: cloud },
    home: { member: k.desktop, source: cloud, destination: k.desktop },
  };
  const expectUp = { source: pin('desktop'), destination: pin('cloud'), previous: { index: 0, hash: ZERO_HASH }, known: null, minimumHead: 0 };
  const expectHome = { source: pin('cloud'), destination: pin('desktop'), previous: afterUp, known: null, minimumHead: 4 };
  const verify = (name, kind, record, expected, expect = 'ok', chain = 'base') =>
    ({ name, kind, record, chain, expected, expect: expect === 'ok' ? { ok: true } : { ok: false, error: expect } });
  const cases = [];
  const BAD = 'BAD_HOSTING_TRANSFER';

  // the valid records, and what stays valid
  cases.push(
    verify('an upload intent', 'intent', records['up.intent'], expectUp),
    verify('an upload offer', 'offer', records['up.offer'], expectUp),
    verify('an upload receipt', 'receipt', up, expectUp),
    verify('a move-home intent', 'intent', records['home.intent'], expectHome),
    verify('a move-home ready', 'ready', records['home.ready'], expectHome),
    verify('a move-home receipt', 'receipt', home, expectHome),
    verify('a third receipt, to a second hosting generation, consented by another member', 'receipt', again,
      { source: pin('desktop'), destination: pin('cloud2'), previous: afterHome, known: 'base', minimumHead: 5 }),
    verify('a chain that has grown since the receipt was signed', 'receipt', up, { ...expectUp, known: 'base' }, 'ok', 'longer'),
    verify('a member revoked after the receipt', 'receipt', up, expectUp, 'ok', 'revoked'),
    verify('a receipt, by its transport signatures alone', 'authorities', up, {}),
    verify('a member signature that only the chain can check', 'authorities', { ...up, memberSignature: up.sourceSignature }, {}),
  );

  // shape, per record kind
  const shapes = [['intent', records['up.intent'], expectUp], ['offer', records['up.offer'], expectUp], ['ready', records['home.ready'], expectHome],
    ['receipt', up, expectUp]];
  for (const [kind, record, expected] of shapes) {
    cases.push(
      verify(`${kind}: an unknown field`, kind, { ...record, extra: 1 }, expected, BAD),
      verify(`${kind}: no member signature`, kind, without(record, 'memberSignature'), expected, BAD),
      verify(`${kind}: the payload is not an object`, kind, { ...record, payload: 'payload' }, expected, BAD),
    );
  }
  cases.push(
    verify('an offer is not an intent', 'intent', records['up.offer'], expectUp, BAD),
    verify('a ready is not an offer', 'offer', records['home.ready'], expectHome, BAD),
    verify('an offer is not a ready', 'ready', records['up.offer'], expectUp, BAD),
    verify('an offer is not a receipt', 'receipt', records['up.offer'], expectUp, BAD),
  );

  // payload fields, each signed again
  const fields = [
    ['an unknown payload field', { extra: 1 }], ['another version', { v: 3 }], ['another type', { type: 'host.refusal' }],
    ['another vault', { vault: 'AAAAAAAAAAAAAAAAAAAAAA' }], ['a vault id that is not one', { vault: 'vault' }],
    ['a member that is not in the chain', { member: k.stranger.device }], ['the Recovery Kit as the member', { member: k.recovery.device }, { member: k.recovery }],
    ['a move id that is not version 4', { moveId: '00000000-0000-1000-8000-000000000001' }],
    ['an upper-case move id', { moveId: '00000000-0000-4000-8000-00000000000A' }],
    ['index 0', { index: 0 }], ['the first receipt with a previous hash', { prev: afterUp.hash }],
    ['head 0', { head: 0 }], ['membershipIndex past the chain', { membershipIndex: 4 }], ['membershipIndex 0', { membershipIndex: 0 }],
    ['a membership head of another record', { membershipHead: recordHash(base[1]) }], ['another key epoch', { epoch: 2 }],
    ['an upper-case checkpoint hash', { checkpoint: up.payload.checkpoint.toUpperCase() }],
    ['an inventory with an unknown field', { inventory: { ...up.payload.inventory, extra: 1 } }],
    ['a negative inventory count', { inventory: { ...up.payload.inventory, items: -1 } }],
    ['an inventory hash that is not one', { inventory: { ...up.payload.inventory, hash: 'none' } }],
    ['both transport keys the same', { destination: up.payload.source }, { destination: k.desktop }],
    ['a transport key of 64 bytes', { destination: b64(cloud.publicKey.subarray(0, 64)) }],
    ['a transport key off the curve', { destination: b64(Buffer.concat([Buffer.from([4]), Buffer.alloc(64, 1)])) }],
    ['a transport key that is not base64', { source: up.payload.source.slice(0, -1) + '!' }],
  ];
  for (const [name, patch, who] of fields) {
    cases.push(verify(name, 'receipt', resigned(up, { ...up.payload, ...patch }, { ...signers.up, ...who }), expectUp, BAD));
  }
  for (const name of Object.keys(up.payload)) {
    cases.push(verify(`no payload field ${name}`, 'receipt', resigned(up, without(up.payload, name), signers.up), expectUp, BAD));
  }

  // signatures
  cases.push(
    verify('the member signature of another key', 'receipt', { ...up, memberSignature: signAs(up.payload, 'member', k.phone1) }, expectUp, BAD),
    verify('the source signature of another key', 'receipt', { ...up, sourceSignature: signAs(up.payload, 'source', cloud) }, expectUp, BAD),
    verify('the destination signature of another key', 'receipt', { ...up, destinationSignature: signAs(up.payload, 'destination', cloud2) }, expectUp, BAD),
    verify('the member role signed where the source role is needed', 'receipt', { ...up, sourceSignature: up.memberSignature }, expectUp, BAD),
    verify('the source role signed where the destination role is needed', 'receipt', { ...up, destinationSignature: signAs(up.payload, 'source', cloud) }, expectUp, BAD),
    verify('a signature of another payload', 'receipt', { ...up, destinationSignature: home.destinationSignature }, expectUp, BAD),
    verify('a signature of 63 bytes', 'receipt', { ...up, sourceSignature: b64(Buffer.alloc(63)) }, expectUp, BAD),
    verify('a signature that is not a string', 'receipt', { ...up, memberSignature: 7 }, expectUp, BAD),
    verify('transport signatures alone: the source signature of another key', 'authorities', { ...up, sourceSignature: up.memberSignature }, {}, BAD),
    verify('transport signatures alone: the destination signature of another key', 'authorities', { ...up, destinationSignature: up.memberSignature }, {}, BAD),
    verify('transport signatures alone: no member signature string', 'authorities', { ...up, memberSignature: null }, {}, BAD),
  );

  // what the verifier holds: pins, position, chain
  cases.push(
    verify('the wrong direction (pins swapped)', 'receipt', up, { ...expectUp, source: pin('cloud'), destination: pin('desktop') }, BAD),
    verify('a move home read as an upload', 'receipt', home, { ...expectHome, source: pin('desktop'), destination: pin('cloud') }, BAD),
    verify('another authority than the source pinned', 'receipt', up, { ...expectUp, source: pin('stranger') }, BAD),
    verify('another authority than the destination pinned', 'receipt', up, { ...expectUp, destination: pin('cloud2') }, BAD),
    verify('the same receipt again (replay)', 'receipt', up, { ...expectUp, previous: afterUp }, BAD),
    verify('an intent for a position already passed', 'intent', records['up.intent'], { ...expectUp, previous: afterHome }, BAD),
    verify('a receipt that skips one', 'receipt', again, { source: pin('desktop'), destination: pin('cloud2'), previous: afterUp, known: null, minimumHead: 0 }, BAD),
    verify('a previous hash of another receipt', 'receipt', home, { ...expectHome, previous: { index: 1, hash: hostingTransferHash(again) } }, BAD),
    verify('a head behind the one already held', 'receipt', up, { ...expectUp, minimumHead: 5 }, BAD),
    verify('a known chain longer than the receipt\'s', 'receipt', up, { ...expectUp, known: 'longer' }, BAD, 'longer'),
    verify('a known chain that forks', 'receipt', up, { ...expectUp, known: 'fork' }, BAD),
    verify('the history offered is another branch', 'receipt', up, expectUp, BAD, 'fork'),
    verify('a chain that is too short', 'receipt', up, expectUp, BAD, 'noKit'),
  );

  // ---- refusals ----
  const refusal = refuseHostingTransfer({ vault: VAULT, moveId: moveId(1), direction: 'to-cloud' }, cloud);
  const refusalHome = refuseHostingTransfer({ vault: VAULT, moveId: moveId(2), direction: 'to-personal' }, cloud);
  records['up.refusal'] = refusal;
  records['home.refusal'] = refusalHome;
  const names = { vault: VAULT, moveId: moveId(1), direction: 'to-cloud', authority: pin('cloud') };
  const refused = (name, record, expected, expect = BAD) => ({ name, kind: 'refusal', record, expected, expect: expect === 'ok' ? { ok: true } : { ok: false, error: expect } });
  const refusalSigned = (payload, k2 = cloud, role = 'refusal') => ({ payload, signature: signAs(payload, role, k2) });
  cases.push(
    refused('a refusal of an upload', refusal, names, 'ok'),
    refused('a refusal of a move home', refusalHome, { ...names, moveId: moveId(2), direction: 'to-personal' }, 'ok'),
    refused('refusal of another vault', refusal, { ...names, vault: 'AAAAAAAAAAAAAAAAAAAAAA' }),
    refused('refusal of another move', refusal, { ...names, moveId: moveId(9) }),
    refused('refusal of the other direction', refusal, { ...names, direction: 'to-personal' }),
    refused('refusal by another authority than the one pinned', refusal, { ...names, authority: pin('cloud2') }),
    refused('a refusal signed by another key than it names', refusalSigned(refusal.payload, cloud2), names),
    refused('a refusal signed in the source role', refusalSigned(refusal.payload, cloud, 'source'), names),
    refused('a refusal with an unknown field', { ...refusal, extra: 1 }, names),
    refused('a refusal payload with an unknown field', refusalSigned({ ...refusal.payload, extra: 1 }), names),
    refused('a refusal of another version', refusalSigned({ ...refusal.payload, v: 3 }), names),
    refused('a refusal of another type', refusalSigned({ ...refusal.payload, type: 'host.transfer' }), names),
    refused('a refusal with a direction that is none', refusalSigned({ ...refusal.payload, direction: 'sideways' }), { ...names, direction: 'sideways' }),
    refused('a refusal whose authority is not a key', refusalSigned({ ...refusal.payload, authority: 'key' }), names),
    refused('a receipt is not a refusal', up, names),
  );

  // ---- following receipts ----
  const homeToPhone = (() => {  // a second receipt at index 2: the fork
    const payload = { ...home.payload, moveId: moveId(12), destination: pin('phone1') };
    return resigned(home, payload, { ...signers.home, destination: k.phone1 });
  })();
  const behind = resigned(home, { ...home.payload, head: 3 }, signers.home);
  const follow = (name, receipts, over, expect = BAD, chain = 'base') => ({ name, kind: 'follow', receipts, chain, pinned: pin('desktop'),
    previous: { index: 0, hash: ZERO_HASH }, known: null, minimumHead: 0, fromHead: 0, ...over, expect: expect === 'ok' ? { ok: true } : { ok: false, error: expect } });
  cases.push(
    follow('follow one receipt', [up], {}, 'ok'),
    follow('follow all three', [up, home, again], { known: 'base', minimumHead: 5 }, 'ok'),
    follow('follow from the first receipt on', [home, again], { pinned: pin('cloud'), previous: afterUp, fromHead: 4 }, 'ok'),
    follow('follow the other second receipt', [up, homeToPhone], {}, 'ok'),
    follow('follow nothing', [], {}),
    follow('follow 65 receipts', Array(65).fill(up), {}),
    follow('a gap', [up, again], {}),
    follow('the same receipt twice', [up, up], {}),
    follow('a fork: a second receipt at an index already passed', [up, home, homeToPhone], {}),
    follow('a fork after the position held', [homeToPhone], { pinned: pin('cloud'), previous: afterHome }),
    follow('out of order', [home, up], { pinned: pin('cloud'), previous: afterUp }),
    follow('another pinned authority', [up], { pinned: pin('cloud') }),
    follow('a receipt whose head goes back', [up, behind], {}),
    follow('the first head followed is before the position held', [home], { pinned: pin('cloud'), previous: afterUp, fromHead: 6 }),
    follow('a chain that ends before the head held', [up], { minimumHead: 5 }),
    follow('a chain that ends before the membership held', [up], { known: 'longer' }, BAD, 'longer'),
    follow('a known membership that forks', [up], { known: 'fork' }),
  );

  // ---- descriptors and copies ----
  const inventory = (name, list, expect) => ({ name, kind: 'inventory', files: list, expect });
  const one = file('one', 21), two = file('two', 1);
  const sorted = [one, two].sort(byHash);
  cases.push(
    inventory('no files', [], { ok: true }), inventory('one file', [one], { ok: true }), inventory('two files in order', sorted, { ok: true }),
    inventory('a file of the largest size', [file('one', MAX_BLOB_BYTES)], { ok: true }),
    inventory('files out of order', [sorted[1], sorted[0]], { ok: false, error: BAD }),
    inventory('a file listed twice', [one, one], { ok: false, error: BAD }),
    inventory('an empty file', [file('one', 0)], { ok: false, error: BAD }),
    inventory('a file over the largest size', [file('one', MAX_BLOB_BYTES + 1)], { ok: false, error: BAD }),
    inventory('an unknown field in a file', [{ ...one, extra: 1 }], { ok: false, error: BAD }),
    inventory('a file hash that is not one', [{ hash: one.hash.toUpperCase(), bytes: 1 }], { ok: false, error: BAD }),
  );
  const described = (name, chain, checkpoint, expect = { ok: true }) => ({ name, kind: 'checkpoint', chain, checkpoint, expect });
  const resnap = (tag, args) => snapshotOf(w, args.who ?? 'desktop', args.upTo ?? 4, args.epoch ?? 1, args.index ?? 3, {},
    [{ command: c.d[0], seq: 4, device: k.desktop.device }], tag);
  const no = (error) => ({ ok: false, error });
  cases.push(
    described('the first checkpoint', 'base', first), described('the second checkpoint', 'base', second),
    described('a checkpoint written by another member', 'base', resnap('by-phone', { who: 'phone1' })),
    described('a checkpoint written by the Recovery Kit', 'base', resnap('by-kit', { who: 'recovery' }), no(BAD)),
    described('a checkpoint written by a stranger', 'base', resnap('by-stranger', { who: 'stranger' }), no(BAD)),
    described('a checkpoint behind the membership tip', 'longer', first, no(BAD)),
    described('a checkpoint of another key epoch', 'base', resnap('epoch', { epoch: 2 }), no(BAD)),
    described('a checkpoint whose signature is another\'s', 'base', { ...first, signature: second.signature }, no(BAD)),
    described('a checkpoint of another vault', 'base', { ...first, vault: 'AAAAAAAAAAAAAAAAAAAAAA' }, no(BAD)),
    described('a checkpoint with an unknown field', 'base', { ...first, extra: 1 }, no('BAD_SNAPSHOT')),
    described('a vault without a Recovery Kit', 'noKit', resnap('no-kit', { index: 1 }), no(BAD)),
    described('no membership at all', 'empty', first, no('BAD_MEMBERSHIP')),
  );
  const copy = (name, offer, checkpoint, list, expect = { ok: true }) => ({ name, kind: 'copy', record: offer, chain: 'base', checkpoint, files: list, expect });
  cases.push(
    copy('the copy the upload offer commits to', records['up.offer'], first, files.first),
    copy('the copy the move-home intent commits to', records['home.intent'], second, files.second),
    copy('an older checkpoint', records['home.intent'], first, files.second, no(BAD)),
    copy('a missing file', records['home.intent'], second, [files.second[0]], no(BAD)),
    copy('a file of another length', records['up.offer'], first, [{ ...files.first[0], bytes: 22 }], no(BAD)),
    copy('one file more', records['up.offer'], first, files.second, no(BAD)),
  );

  const vectors = {
    description: 'Hosting transfer vectors (SPEC 10): host.transfer and host.refusal records. `records` is one chain of three receipts (up, home, again) with the records '
      + 'each came from. `make` gives what each leg\'s intent is made from and the payload it must have; signatures are random, so a maker checks its own by verifying '
      + 'them. `cases` run one check each: `kind` intent, offer, ready, receipt and authorities verify `record` with the chain `chain` and the pins, position, known chain '
      + '(a name in `chains`) and head of `expected`; refusal checks the names in `expected`; follow follows `receipts`; inventory and checkpoint describe; copy checks '
      + 'a record against a checkpoint and files. `expect` says ok, with the values that come back, or the error. All keys are TEST keys.',
    vault: VAULT,
    secretKeys: Object.fromEntries(Object.entries({ ...transports, recovery: k.recovery }).map(([name, x]) =>
      [name, { privateKey: hexOf(x.privateKey), publicKey: hexOf(x.publicKey), device: x.device }])),
    chains, checkpoints, files, records, make, cases,
  };
  for (const x of cases) x.expect = settle(vectors, x);
  return vectors;
}

// The reference's own verdict on a case, which must be the one the case names; a case that passes also records what comes back.
function settle(v, x) {
  let got;
  try {
    got = { ok: true, ...run(v, x) };
  } catch (error) {
    if (!error.code) throw error;
    got = { ok: false, error: error.code };
  }
  if (got.ok !== x.expect.ok || (!got.ok && got.error !== x.expect.error))
    throw new Error(`hosting-transfer vector "${x.name}" disagrees with the reference: ${JSON.stringify(got)}`);
  return got;
}

function run(v, x) {
  const pin = (text) => (text === undefined ? undefined : Buffer.from(text, 'base64'));
  const chain = v.chains[x.chain];
  const pins = ({ source, destination }) => ({ source: b64(source), destination: b64(destination) });
  const expected = () => ({ source: pin(x.expected.source), destination: pin(x.expected.destination), previous: x.expected.previous,
    knownMembership: x.expected.known ? v.chains[x.expected.known] : [], minimumHead: x.expected.minimumHead });
  switch (x.kind) {
    case 'intent': return pins(verifyHostingIntent(x.record, chain, expected()));
    case 'offer': return pins(verifyHostingOffer(x.record, chain, expected()));
    case 'ready': return pins(verifyHostingReady(x.record, chain, expected()));
    case 'receipt': { const r = verifyHostingReceipt(x.record, chain, expected()); return { index: r.index, hash: r.hash, ...pins(r) }; }
    case 'authorities': { const r = verifyHostingReceiptAuthorities(x.record); return { index: r.index, hash: r.hash, ...pins(r) }; }
    case 'refusal': return { payload: verifyHostingRefusal(x.record, { ...x.expected, authority: pin(x.expected.authority) }) };
    case 'follow': {
      const r = followHostingReceipts({ receipts: x.receipts, membership: chain, pinned: pin(x.pinned), previous: x.previous,
        knownMembership: x.known ? v.chains[x.known] : [], minimumHead: x.minimumHead, fromHead: x.fromHead });
      return { index: r.index, hash: r.hash, head: r.head, hubKey: b64(r.hubKey) };
    }
    case 'inventory': return describeInventory(x.files);
    case 'checkpoint': return describeHostingCheckpoint(chain, x.checkpoint);
    case 'copy': return verifyHostingCopy(x.record, chain, x.checkpoint, x.files);
    default: throw new Error('unknown kind ' + x.kind);
  }
}
