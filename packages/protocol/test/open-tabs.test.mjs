// Copyright 2026 Crescent Authors. MIT License.
// Each device's open tabs (SPEC 6.10, reader version 4): the shared vectors in vectors/open-tabs.json, and the rules behind them.
import test from 'node:test';
import assert from 'node:assert/strict';
import { applyCommand, newState, serializeState, stateHash, Replica, loadState, validateSerializedState, requiredReaderVersion, requiredStateReaderVersion, LIMITS, READER_VERSION } from '../src/model.mjs';
import { openCommand, openSnapshot, sealCommand, MAX_COMMAND_BYTES } from '../src/envelope.mjs';
import { encode } from '../src/cjson.mjs';
import { check } from '../src/schemas.mjs';
import { vectors, unhex } from './helpers.mjs';

const v = vectors('open-tabs.json');
const run = (s) => {
  const state = s.initial ? loadState(s.initial.state, s.initial.upTo) : newState();
  const hashes = [];
  for (const c of s.commands) { applyCommand(state, c.command, { seq: c.seq, device: c.device, baseSeq: c.baseSeq, minReaderVersion: c.minReaderVersion }); hashes.push({ seq: c.seq, stateHash: stateHash(state) }); }
  return { state, hashes };
};
const scenario = (name) => v.scenarios.find((s) => s.name === name);
const node = (s, id) => s.expect.state.nodes.find((n) => n.id === id);
const codes = (s) => s.expect.conflicts.map((c) => c.code);

test('open-tabs vectors: state, hash, checkpoints and conflict log', () => {
  assert.equal(READER_VERSION, 4);
  assert.deepEqual(v.limits, { heldPerSpace: LIMITS.heldPerSpace, heldPerDevice: LIMITS.heldPerDevice, heldBytesPerDevice: LIMITS.heldBytesPerDevice, deviceName: LIMITS.deviceName });
  assert.ok(v.scenarios.length >= 9);
  for (const s of v.scenarios) {
    const { state, hashes } = run(s);
    assert.deepEqual(serializeState(state), s.expect.state, s.name);
    assert.equal(stateHash(state), s.expect.stateHash, s.name);
    assert.deepEqual(hashes, s.checkpoints, `${s.name}: checkpoints`);
    assert.deepEqual(state.conflicts.map(({ seq, command, op, code, ...rest }) => ({ seq, command, op, code, ...rest })), s.expect.conflicts, `${s.name}: conflicts`);
    assert.doesNotThrow(() => validateSerializedState(serializeState(state)), `${s.name}: a state the reducer made is a valid snapshot state`);
    for (const c of s.commands) {
      assert.ok(c.command.ops.length <= 256, `${s.name} ${c.command.id}: at most 256 ops`);
      assert.ok(Buffer.byteLength(encode(c.command)) <= MAX_COMMAND_BYTES, `${s.name} ${c.command.id}: within the 128 KiB command limit`);
    }
  }
  const s = scenario('open-tabs-snapshot-plus-tail');
  assert.equal(stateHash(run(s).state), s.fullReplayHash, 'snapshot plus tail equals a full replay');
  assert.ok(s.initial.state.nodes.some((n) => n.held), 'the snapshot carries open tabs');
});

test('publishing: the holder comes from the envelope, closing leaves no tombstone, a shared Today row stays shared', () => {
  const s = scenario('open-tabs-publish-and-close');
  assert.deepEqual(node(s, 'd-a').held, { device: 'desktop', at: 1_800_000_004_000 });
  assert.deepEqual(node(s, 'd-c'), { id: 'd-c', type: 'tab', parent: 'today:home', pos: 'c', content: { url: 'https://example.com/c', title: 'C' }, held: { device: 'desktop', at: 1_800_000_004_000 } }, 'moved to another Space by its device: still held');
  assert.equal(node(s, 'd-b'), undefined, 'closed');
  assert.deepEqual(s.expect.state.tombstones, [], 'tab.close leaves no tombstone');
  assert.deepEqual(node(s, 'p-a').held, { device: 'phone', at: 1_800_000_003_000 }, 'a command with no `at` keeps the time the tab had');
  assert.equal(node(s, 'shared').held, undefined, 'a tab under Today without hold is a shared row');
  assert.deepEqual(s.expect.state.collections.devices, { desktop: { value: { name: 'Desktop', platform: 'macos' } }, phone: { value: { name: 'iPhone', platform: 'ios' } } });
});

test('only its own device writes an open tab or a device label; an op cannot name a holder', () => {
  const s = scenario('open-tabs-owner-only');
  assert.deepEqual(codes(s), [...Array(8).fill('NOT_OWNER'), 'INVALID_OP', 'NOT_OWNER', 'NOT_OWNER']);
  assert.deepEqual(node(s, 'd-a'), { id: 'd-a', type: 'tab', parent: 'today:home', pos: 'a', content: { url: 'https://example.com/a', title: 'A' }, held: { device: 'desktop', at: 1_800_000_002_000 } }, 'untouched');
  assert.equal(node(s, 'forged'), undefined);
  assert.deepEqual(s.expect.state.collections.devices.desktop.value, { name: 'Desktop' });
  // the same in a replica's pending view: a forged op is a no-op there too
  const rep = new Replica('phone', null, { allowOpened: true });
  rep.remote(s.commands.slice(0, 2));
  rep.local(s.commands[2].command);
  assert.equal(stateHash(rep.view()), stateHash(rep.confirmed));
});

test('limits: per Space, per device and in bytes, each device on its own', () => {
  const count = scenario('open-tabs-count-limits');
  assert.deepEqual(codes(count), Array(5).fill('OPEN_TABS_FULL'));
  assert.deepEqual(count.expect.state.nodes.filter((n) => n.held).map((n) => n.id), ['phone-1'], 'the desktop forgot its own; the phone\'s stays');
  assert.deepEqual(count.expect.state.tombstones, []);
  const at500 = run({ ...count, commands: count.commands.slice(0, -1) }).state;
  const mine = [...at500.nodes.values()].filter((n) => n.held?.device === 'desktop');
  assert.equal(mine.length, LIMITS.heldPerDevice);
  assert.equal(mine.filter((n) => n.parent === 'today:home').length, LIMITS.heldPerSpace);
  const bytes = scenario('open-tabs-byte-limit');
  assert.deepEqual(codes(bytes), ['OPEN_TABS_FULL', 'OPEN_TABS_FULL']);
  const full = run({ ...bytes, commands: bytes.commands.slice(0, -2) }).state;  // before it makes room
  const used = [...full.nodes.values()].filter((n) => n.held).reduce((a, n) => a + n._b, 0);
  assert.ok(used <= LIMITS.heldBytesPerDevice && used > LIMITS.heldBytesPerDevice - 12 * 1024, `${used} bytes held`);
});

test('pin and unpin keep the node id; a pinned open tab is no longer anyone\'s open tab', () => {
  const s = scenario('open-tabs-pin-and-unpin');
  assert.deepEqual(node(s, 'page').held?.device, 'desktop', 'unpinned again with hold');
  assert.equal(node(s, 'page').type, 'tab');
  const pinned = node(s, 'pinned');
  assert.equal(pinned.type, 'pin'); assert.equal(pinned.parent, 'fav:prof'); assert.equal(pinned.held, undefined);
  assert.deepEqual([node(s, 'other').parent, node(s, 'other').held], ['today:home', undefined], 'archived by its device, then a shared row');
  assert.deepEqual([node(s, 'third').type, node(s, 'third').parent, node(s, 'third').held], ['pin', 'sp', undefined]);
  assert.deepEqual([node(s, 'phone-tab').parent, node(s, 'phone-tab').held], ['trash', undefined]);
  assert.deepEqual([node(s, 'legacy').type, node(s, 'legacy').held], ['tab', undefined], 'unpinned without hold: a shared Today row, as before');
  // the checkpoint after the desktop pinned its open tab: one node, a pin, nothing held under that id
  const afterPin = run({ ...s, commands: s.commands.slice(0, 3) }).state.nodes.get('page');
  assert.deepEqual([afterPin.type, afterPin.parent, afterPin.held], ['pin', 'home', undefined]);
});

test('forget: a device\'s rows leave at once, with no tombstones, and may come back', () => {
  const s = scenario('open-tabs-forget');
  assert.deepEqual(s.expect.state.nodes.filter((n) => n.held).map((n) => `${n.id}:${n.held.device}`), ['d-1:desktop', 'p-1:phone']);
  assert.deepEqual(Object.keys(s.expect.state.collections.devices), ['desktop', 'phone']);
  assert.deepEqual(s.expect.state.tombstones, []);
  assert.deepEqual(codes(s), ['NODE_MISSING', 'NODE_MISSING']);
});

test('an id a command removed with tab.close or tab.forget is not made again in that command', () => {
  const s = scenario('open-tabs-id-removed-in-command');
  const at = (seq) => s.expect.conflicts.filter((c) => c.seq === seq).map((c) => [c.op, c.code]);
  assert.deepEqual(at(4), [[1, 'REMOVED_IN_COMMAND'], [2, 'REMOVED_IN_COMMAND'], [3, 'REMOVED_IN_COMMAND'], [6, 'REMOVED_IN_COMMAND'], [7, 'NOT_OWNER'], [8, 'ALREADY_EXISTS'], [10, 'REMOVED_IN_COMMAND'], [11, 'REMOVED_IN_COMMAND']],
    'whatever it makes, a held tab, a pin or a plain tab; an id the command made and closed; every tab tab.forget removed; not another device\'s tab, which tab.close did not remove');
  assert.deepEqual(at(5), [], 'a later command may use the id');
  assert.equal(node(s, 'd-a').content.title, 'A, made again by a later command', 'and what it makes is a new node');
  assert.equal(node(s, 'fresh').held.device, 'desktop', 'a different id in the same command is fine');
  assert.deepEqual(at(7), [[2, 'TOMBSTONED']], 'a purge tombstones its ids: unchanged');
  assert.deepEqual(at(8), [[0, 'UNKNOWN_OP'], [1, 'ALREADY_EXISTS']], 'below version 4 tab.close is an unknown op, nothing is removed: unchanged');
  assert.equal(node(s, 'd-n'), undefined);
  assert.deepEqual(s.expect.state.tombstones, ['pp']);
});

test('older command markers apply what a version-3 reader makes of them', () => {
  const s = scenario('open-tabs-in-older-commands');
  assert.deepEqual(codes(s), ['INVALID_OP', 'INVALID_OP', 'UNKNOWN_OP', 'UNKNOWN_OP', 'INVALID_OP', 'INVALID_OP', 'INVALID_OP', 'UNKNOWN_OP', 'NOT_OWNER', 'NOT_OWNER']);
  assert.deepEqual(s.expect.state.nodes.filter((n) => n.type === 'tab').map((n) => n.id), ['d-a']);
  assert.equal(s.expect.state.collections.devices, undefined);
});

test('rebase: the phone\'s own rows come back from the Hub without changing what it shows', () => {
  const sc = v.rebase;
  const rep = new Replica(sc.device, null, { allowOpened: true });
  for (const step of sc.steps) {
    if (step.event === 'remote') rep.remote(step.entries); else rep.local(step.command);
    assert.equal(stateHash(rep.confirmed), step.confirmedHash, `${step.event} confirmed`);
    assert.equal(stateHash(rep.view()), step.viewHash, `${step.event} view`);
    assert.equal(rep.cursor, step.cursor);
    assert.deepEqual(rep.pending.map((p) => p.command.id), step.pending);
  }
  const last = sc.steps.at(-1);
  assert.equal(last.viewHash, last.confirmedHash);
  const view = rep.view();
  assert.deepEqual(view.nodes.get('p-1').held.device, 'phone');
  assert.ok(view.nodes.has('d-1'), 'the phone\'s tab.close of the desktop\'s tab did nothing');
  // the echo of its own create did not change what it showed once it was pending
  const i = sc.steps.findIndex((s) => s.event === 'remote' && s.entries.some((e) => e.command?.id === 'l1'));
  assert.equal(sc.steps[i].viewHash, sc.steps[i - 1].viewHash);
});

test('an older reader stops at the first command that needs version 4, and a snapshot with open tabs says 4', () => {
  const K = unhex(v.olderReader.vaultKey);
  assert.equal(v.olderReader.entries[1].envelope.minReaderVersion, 4, 'sealing raised minReaderVersion to what the command needs');
  for (const r of v.olderReader.readers) {
    const rep = new Replica('reader', null, { open: (envelope) => openCommand({ vaultKey: K, envelope, readerVersion: r.readerVersion }), onMember: () => {} });
    rep.remote(v.olderReader.entries);
    assert.equal(rep.cursor, r.expect.cursor, `reader ${r.readerVersion}`);
    assert.deepEqual(rep.blocked, r.expect.blocked);
    assert.equal(stateHash(rep.confirmed), r.expect.stateHash);
  }
  const SK = unhex(v.snapshots.vaultKey);
  assert.equal(v.snapshots.raised.snapshot.minReaderVersion, 4);
  assert.ok(v.snapshots.raised.snapshot.minReaderVersion > v.snapshots.raised.olderReader.readerVersion, 'a version-3 reader must not install it (UPDATE_REQUIRED)');
  const state = openSnapshot({ vaultKey: SK, snapshot: v.snapshots.raised.snapshot });
  assert.ok(state.nodes.some((n) => n.held));
  assert.throws(() => openSnapshot({ vaultKey: SK, snapshot: v.snapshots.understated.snapshot }), (e) => e.code === 'BAD_SNAPSHOT');
});

test('an empty `devices` collection still needs reader version 4: the key alone is what a version-3 reader cannot take', () => {
  const empty = { v: 2, nodes: [], collections: { devices: {} }, tombstones: [] };
  assert.equal(requiredStateReaderVersion(empty), 4);
  assert.equal(requiredStateReaderVersion({ ...empty, collections: { settings: {} } }), 2, 'any other empty collection is not a version-4 matter');
  assert.doesNotThrow(() => validateSerializedState(empty), 'the validators still accept it: it is the version that carries the rule');
  const SK = unhex(v.snapshots.vaultKey);
  const { raised, understated } = v.snapshots.emptyDevices;
  assert.deepEqual(openSnapshot({ vaultKey: SK, snapshot: raised.snapshot }).collections, { devices: {} });
  assert.equal(raised.snapshot.minReaderVersion, 4, 'sealing raised the version to 4');
  assert.ok(raised.snapshot.minReaderVersion > raised.olderReader.readerVersion, 'a version-3 reader must not install it (UPDATE_REQUIRED)');
  assert.ok(understated.snapshot.minReaderVersion < 4);
  assert.throws(() => openSnapshot({ vaultKey: SK, snapshot: understated.snapshot }), (e) => e.code === 'BAD_SNAPSHOT');
});

test('split destinations: where the split sits decides, and a hold is judged before the split\'s room', () => {
  const s = scenario('open-tabs-split-destinations');
  assert.deepEqual(s.expect.conflicts.map((c) => `${c.op} ${c.code} ${c.id}`), [
    '1 BAD_PARENT_TYPE mine2', '2 BAD_PARENT_TYPE mine2', '3 BAD_PARENT_TYPE mine2', '4 BAD_PARENT_TYPE mine2', '5 BAD_PARENT_TYPE mine2',
    '6 BAD_PARENT_TYPE h-open', '7 BAD_PARENT_TYPE h-full', '8 BAD_PARENT_TYPE h-arch', '9 BAD_PARENT_TYPE h-fullarch', '10 SPLIT_FULL mine3']);
  // an archived split of tabs took the device's own open tab as a plain member; a split under Today took nothing
  assert.deepEqual(node(s, 'mine1'), { id: 'mine1', type: 'tab', parent: 'arch', pos: 'c', content: { url: 'https://e/mine1', title: 'Mine 1' } });
  assert.equal(node(s, 'mine2').parent, 'archive:home');
  assert.equal(node(s, 'mine2').held, undefined);
  assert.equal(node(s, 'mine3').held.device, 'desktop', 'refused by a full archived split: still its open tab');
  for (const id of ['h-open', 'h-full', 'h-arch', 'h-fullarch']) assert.equal(node(s, id), undefined, `${id} was not created`);
  assert.equal(s.expect.state.nodes.filter((n) => n.parent === 'full').length, 4, 'the full split under Today');
});

test('the schema gives a device label its own branch: the value is a device record, with no scope', () => {
  const base = { v: 2, id: 'a', actor: { type: 'user' }, cause: 'a' };
  const put = (extra) => ({ ...base, ops: [{ op: 'collection.put', collection: 'devices', key: 'd', value: { name: 'iPhone', platform: 'ios' }, ...extra }] });
  assert.deepEqual(check('command.json', put({})), []);
  for (const bad of [{ value: 17 }, { scope: 'phones' }, { scope: 'all' }, { value: {} }, { value: { name: 'x', colour: 'blue' } }, { value: { name: 'x', platform: 'macOS' } }, { value: 'Desktop' }]) {
    assert.notDeepEqual(check('command.json', put(bad)), [], `schema refuses a devices put with ${JSON.stringify(bad)}`);
  }
  // every other collection is as before: any value, an optional scope
  for (const collection of ['settings', 'extensions', 'shortcuts', 'routes', 'boosts', 'history']) {
    assert.deepEqual(check('command.json', { ...base, ops: [{ op: 'collection.put', collection, key: 'k', value: 17, scope: 'phones' }] }), [], collection);
  }
});

test('snapshot states: open tabs only directly under Today, well formed and within the limits', () => {
  for (const s of v.states.valid) assert.doesNotThrow(() => validateSerializedState(s.state), s.name);
  for (const s of v.states.invalid) assert.throws(() => validateSerializedState(s.state), (e) => e.code === 'BAD_SNAPSHOT', s.name);
  assert.equal(requiredStateReaderVersion(v.states.valid[0].state), 4);
  assert.equal(requiredStateReaderVersion({ v: 2, nodes: [], collections: { devices: { d: { value: { name: 'x' } } } }, tombstones: [] }), 4);
  assert.equal(requiredStateReaderVersion(serializeState(newState())), 2);
});

test('the reader version a command needs, and sealing raises it', () => {
  const base = { v: 2, id: 'a', actor: { type: 'user' }, cause: 'a' };
  const tabOp = { op: 'node.create', id: 't', type: 'tab', parent: 'today:home', pos: 'i', content: { url: 'https://e/', title: 't' } };
  for (const ops of [[{ ...tabOp, hold: true }], [{ op: 'node.move', id: 't', parent: 'today:home', pos: 'i', hold: true }], [{ op: 'tab.close', id: 't' }], [{ op: 'tab.forget', device: 'd' }],
    [{ op: 'collection.put', collection: 'devices', key: 'd', value: { name: 'x' } }], [{ op: 'collection.delete', collection: 'devices', key: 'd' }]]) {
    assert.equal(requiredReaderVersion({ ...base, ops }), 4, JSON.stringify(ops));
    assert.deepEqual(check('command.json', { ...base, ops }), [], `schema: ${JSON.stringify(ops)}`);
  }
  assert.equal(requiredReaderVersion({ ...base, ops: [{ op: 'node.setCapture', id: 't', capture: null }] }), 3);
  assert.equal(requiredReaderVersion({ ...base, ops: [tabOp] }), 2);
  for (const bad of [[{ ...tabOp, hold: 'yes' }], [{ ...tabOp, held: { device: 'd' } }], [{ op: 'tab.close', id: 't', pos: 'i' }], [{ op: 'tab.forget', device: 'a b' }], [{ op: 'collection.put', collection: 'devicez', key: 'd', value: 1 }]]) {
    assert.notDeepEqual(check('command.json', { ...base, ops: bad }), [], `schema refuses ${JSON.stringify(bad)}`);
  }
  assert.deepEqual(check('common.json#/$defs/device_record', { name: 'iPhone', platform: 'ios' }), []);
  assert.notDeepEqual(check('common.json#/$defs/device_record', { name: 'é'.repeat(33) }), [], 'a name over 64 bytes');
  assert.deepEqual(check('common.json#/$defs/held', { device: 'd', at: 1 }), []);
  // every command of the scenarios that are not about refusals is schema-valid
  for (const s of v.scenarios) {
    if (['open-tabs-owner-only', 'open-tabs-refusals'].includes(s.name)) continue;
    for (const c of s.commands) assert.deepEqual(check('command.json', c.command), [], `${s.name} ${c.command.id}`);
  }
});

test('sealing a command with an open tab raises its minReaderVersion to 4', async () => {
  const { key, VAULT, vaultKey } = await import('../scripts/vectors/fixtures.mjs');
  const d = key('desktop');
  const command = { v: 2, id: 'x1', actor: { type: 'user' }, cause: 'x1', ops: [{ op: 'tab.close', id: 't' }] };
  const env = sealCommand({ vaultKey: vaultKey(1), vault: VAULT, device: d.device, key: d, deviceSeq: 1, keyEpoch: 1, baseSeq: 0, minReaderVersion: 2, command });
  assert.equal(env.minReaderVersion, 4);
  assert.throws(() => openCommand({ vaultKey: vaultKey(1), envelope: env, readerVersion: 3 }), (e) => e.code === 'UPDATE_REQUIRED');
});

// Property test: whatever the Hub orders, from whichever device, open tabs stay directly under Today, only their device changes them, and no device goes past a limit.
test('open tabs stay where they may be and within their limits under random commands', () => {
  // xorshift32 on 32-bit integers: the earlier `seed * 1103515245` left the safe-integer range, collapsed onto a short cycle and never drew a held create or move
  let seed = 0x2545f491;
  const rnd = (n) => { seed ^= seed << 13; seed ^= seed >>> 17; seed ^= seed << 5; seed >>>= 0; return seed % n; };
  const seen = { heldCreates: 0, heldMoves: 0, foreignWrites: 0, ownerWrites: 0, closes: 0, forgets: 0 };
  const devices = ['d1', 'd2', 'd3'];
  const spaces = ['home', 'work'];
  const state = newState();
  applyCommand(state, { v: 2, id: 'c0', actor: { type: 'user' }, cause: 'c0', ops: [{ op: 'node.create', id: 'prof', type: 'profile', parent: 'root', pos: 'i', meta: { name: 'P' } },
    ...spaces.map((s, i) => ({ op: 'node.create', id: s, type: 'space', parent: 'prof', pos: 'abc'[i], meta: { name: s } }))] }, { seq: 1, device: 'd1', minReaderVersion: 4 });
  const ids = Array.from({ length: 80 }, (_, i) => 'n' + i);
  // Today twice as often as the others: a held tab can only be made or moved there
  const parents = () => [...spaces.map((s) => `today:${s}`), ...spaces.map((s) => `today:${s}`), ...spaces, `archive:home`, 'trash', 'fav:prof'];
  for (let seq = 2; seq < 4000; seq++) {
    const device = devices[rnd(3)];
    const id = ids[rnd(ids.length)];
    const parent = parents()[rnd(parents().length)];
    const pos = 'abcdefgh'[rnd(8)];
    const candidates = [
      { op: 'node.create', id, type: rnd(2) ? 'tab' : 'pin', parent, pos, content: { url: 'https://e/' + id, title: 't' }, ...(rnd(2) ? { hold: true } : {}) },
      { op: 'node.move', id, parent, pos, ...(rnd(2) ? { hold: true } : {}) },
      { op: 'node.setContent', id, content: { url: 'https://e/' + id + '/' + seq, title: 't' } },
      { op: 'node.trash', id }, { op: 'tab.close', id }, { op: 'tab.forget', device: devices[rnd(3)] },
    ];
    // creates and moves most often; a forget (which empties a device) only now and then, so the rest has something to act on
    const pick = rnd(100);
    const ops = candidates[pick < 25 ? 0 : pick < 55 ? 1 : pick < 75 ? 2 : pick < 80 ? 3 : pick < 98 ? 4 : 5];
    const before = state.nodes.get(id) && structuredClone(state.nodes.get(id));
    const heldBefore = [...state.nodes.values()].filter((n) => n.held).length;
    applyCommand(state, { v: 2, id: 'c' + seq, actor: { type: 'user' }, cause: 'c' + seq, at: seq, ops: [ops] }, { seq, device, baseSeq: seq - 1, minReaderVersion: 4 });
    const after = state.nodes.get(id);
    if (ops.op === 'node.create' && ops.hold && !before && after?.held?.device === device) seen.heldCreates++;
    if (ops.op === 'node.move' && ops.hold && before && after?.held?.device === device && after.parent === ops.parent) seen.heldMoves++;
    if (before?.held && before.held.device !== device && ['node.move', 'node.setContent', 'node.trash', 'tab.close'].includes(ops.op)) seen.foreignWrites++;
    if (before?.held?.device === device && ['node.move', 'node.setContent', 'node.trash', 'tab.close'].includes(ops.op)) seen.ownerWrites++;
    if (ops.op === 'tab.close' && before?.held?.device === device && !after) seen.closes++;
    if (ops.op === 'tab.forget' && heldBefore > [...state.nodes.values()].filter((n) => n.held).length) seen.forgets++;
    if (before?.held && before.held.device !== device && ops.op !== 'tab.forget') assert.deepEqual(after && { ...after, _w: undefined, _b: undefined }, { ...before, _w: undefined, _b: undefined }, `seq ${seq}: another device changed ${id}`);
    for (const n of state.nodes.values()) if (n.held) assert.ok(n.type === 'tab' && n.parent.startsWith('today:'), `seq ${seq}: ${n.id} held at ${n.parent}`);
  }
  assert.doesNotThrow(() => validateSerializedState(serializeState(state)));
  // the run really exercised what it claims to test
  for (const [what, n] of Object.entries(seen)) assert.ok(n >= 15, `the random run drew ${what} only ${n} times`);
});
