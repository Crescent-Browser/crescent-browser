import test from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { check } from '../src/schemas.mjs';
import { ENTRY_LIMITS, SYNCED_SETTINGS, entryDeletionRow, entryFits, entryOpsAllowed, entryPut, entryPutAllowed, entryRow, entryRowBytes, entryTakenBack, entryTakenBackKey, entryVersion,
  isEntryRowKey, isEntryTakenBack, parseEntryKey, readEntryRow } from '../src/entries.mjs';
import { entryVectors as vectorsNow } from '../scripts/vectors/entries.mjs';
import { VAULT, cmd, fixedNonce, key, pin, profile, space, vaultKey } from '../scripts/vectors/fixtures.mjs';
import { seal, snapshotOf, world } from '../scripts/vectors/world.mjs';
import { openCommand, openSnapshot, sealCommand } from '../src/envelope.mjs';
import { LIMITS, Replica, applyCommand, loadState, newState, recordBytes, requiredReaderVersion, serializeState, stateHash } from '../src/model.mjs';
import { RefHub } from '../src/refhub.mjs';
import { THEME_LIMITS, parseThemeKey, readThemeRecords, themeOpsAllowed } from '../src/themes.mjs';
import { encode } from '../src/cjson.mjs';
import { vectors } from './helpers.mjs';

const v = vectors('entry-records.json');
const named = (list, name) => {
  const found = list.find((c) => c.name === name);
  assert.ok(found, `there is no case "${name}"`);
  return found;
};

test('entry vectors: the file is what the generator writes, and the manifest has its hash', () => {
  const text = readFileSync(new URL('../vectors/entry-records.json', import.meta.url), 'utf8');
  assert.equal(text, JSON.stringify({ protocol: v.protocol, ...vectorsNow() }, null, 1) + '\n');
  assert.equal(vectors('manifest.json').files['entry-records.json'], createHash('sha256').update(text).digest('hex'));
});

test('entry vectors: limits and keys', () => {
  assert.deepEqual(v.limits, { rowBytes: 4096, vaultBytes: 1048576, valueDepth: 60, stateBudget: 16777216 });
  assert.deepEqual({ rowBytes: ENTRY_LIMITS.rowBytes, vaultBytes: ENTRY_LIMITS.vaultBytes, valueDepth: LIMITS.valueDepth, stateBudget: LIMITS.stateBudget }, v.limits);
  assert.deepEqual(SYNCED_SETTINGS, v.settings);
  assert.equal(v.settings.length, 9);
  for (const k of v.keys) {
    assert.deepEqual(parseEntryKey(k.key), { kind: k.kind, id: k.id }, k.key);
    assert.equal(k.key, `cfg.${k.kind}.${k.id}`);
    assert.match(k.key, /^[A-Za-z0-9_.:-]{1,64}$/, 'a key of the settings collection (6.4)');
  }
  assert.deepEqual([...new Set(v.keys.map((k) => k.kind))].sort(), ['cmd', 'menu', 'mode', 'panel', 'rule', 'set', 'widget']);
  for (const bad of [...v.badKeys, 7, null, undefined]) assert.equal(parseEntryKey(bad), null, String(bad));
});

test('entry vectors: rows, versions, sizes and commands', () => {
  for (const r of v.rows) {
    const row = r.deletes === undefined ? entryRow(r.value) : entryDeletionRow(r.deletes);
    assert.deepEqual(row, r.row, r.name);
    assert.equal(Buffer.byteLength(encode(row)), r.rowBytes, r.name);
    assert.ok(r.rowBytes <= 4096, r.name);
    assert.equal(entryRowBytes(r.key, row), r.bytes, r.name);
    assert.deepEqual(entryPut('entry-id', r.key, row), r.command, r.name);
    assert.deepEqual(check('command.json', r.command), [], r.name);
    assert.equal(entryPutAllowed(r.command), true, r.name);
    assert.equal(themeOpsAllowed(r.command.ops), false, `${r.name}: a joined desktop of 6.11 holds it`);
    assert.equal(requiredReaderVersion(r.command), 2, r.name);
    if (r.deletes === undefined) assert.equal(entryVersion(r.value), r.version, r.name);
    assert.deepEqual(readEntryRow(r.key, r.row, 'all'), r.deletes === undefined ? { kind: 'live', value: r.value, version: r.version } : { kind: 'deleted' }, r.name);
    // what it counts for is what the reducer counts
    const state = newState();
    applyCommand(state, r.command, { seq: 1, device: 'd' });
    assert.deepEqual(state.conflicts, [], r.name);
    assert.equal(state.bytes, r.bytes, r.name);
  }
  assert.equal(named(v.rows, 'a row of exactly 4096 bytes').rowBytes, 4096);
  assert.equal(named(v.rows, 'a rule').version, named(v.rows, 'the same rule with its fields in another order: the same version').version);
  assert.equal(named(v.rows, 'a rule').version, createHash('sha256').update('{"site":"figma.com","space":"Design"}').digest('hex'), 'the version is of the value, without the wrapper');
  assert.equal(named(v.rows, 'a deletion').deletes, named(v.rows, 'a rule').version);
});

test('entry vectors: what a reader makes of rows', () => {
  for (const r of v.reads) {
    assert.deepEqual(readEntryRow(r.key, r.value, r.scope), r.expect, r.name);
    assert.equal(r.bytes, r.key.length + Buffer.byteLength(encode(r.value)) + (r.scope ?? '').length + 32, r.name);
  }
  const kinds = { live: 0, deleted: 0, unsupported: 0, unknown: 0 };
  for (const r of v.reads) kinds[r.expect.kind]++;
  assert.deepEqual(kinds, { live: 18, deleted: 5, unsupported: 67, unknown: 5 });
  for (const name of ['a later version', 'a member more', 'a null inside a value', 'the phones scope', 'no scope']) assert.equal(named(v.reads, name).expect.kind, 'unsupported', name);
  // Whether the settings' own reader takes a value is the core's to test: this package has none. On the wire each of them is live and may be sent.
  for (const c of v.settingsReader) {
    assert.equal(readEntryRow(c.key, c.row, 'all').kind, 'live', c.key);
    assert.equal(entryOpsAllowed(entryPut('x', c.key, c.row).ops), true, c.key);
  }
  assert.deepEqual(v.settingsReader.filter((c) => c.key === 'cfg.set.peek.dim' && typeof c.row.value === 'boolean').map((c) => c.takes), [false, false]);
});

test('entry vectors: what may be sent', () => {
  for (const c of v.ops.allowed) assert.equal(entryOpsAllowed(c.ops), true, c.name);
  for (const c of v.ops.refused) assert.equal(entryOpsAllowed(c.ops), false, c.name);
  for (const c of v.commands.allowed) assert.equal(entryPutAllowed(c.command), true, c.name);
  for (const c of v.commands.refused) assert.equal(entryPutAllowed(c.command), false, c.name);
  for (const c of v.fits) assert.equal(entryFits(c, c.bytesNow, c.key, c.row), c.expect, c.name);
  assert.equal(named(v.fits, 'one byte past it').expect, false);
  assert.equal(named(v.fits, 'a deletion of nothing past the limit').expect, true);
  assert.equal(named(v.fits, 'a deletion one byte past the budget').expect, false);
});

test('entry vectors: the command that takes the place of one that is taken back has no effect', () => {
  for (const c of v.takenBack.cases) {
    assert.deepEqual(entryTakenBack(c.id), c.command, c.name);
    assert.equal(isEntryTakenBack(c.command), true, c.name);
    assert.deepEqual(check('command.json', c.command), [], c.name);
    assert.equal(c.key, entryTakenBackKey(c.id), c.name);
    assert.equal(c.key, `theme.${createHash('sha256').update(`crescent/entry-taken-back/${c.id}`).digest('hex').slice(0, 32)}:9`, c.name);
    assert.equal(parseThemeKey(c.key).part, THEME_LIMITS.parts, `${c.name}: a key of 6.11, one past the last part a theme can have`);
    assert.equal(themeOpsAllowed(c.command.ops), true, `${c.name}: a joined desktop of 6.11 may send it`);
    assert.equal(requiredReaderVersion(c.command), 2, c.name);
    assert.deepEqual(c.before, c.after, c.name);
    for (const minReaderVersion of [2, 3, 4]) {
      const state = newState();
      const commands = v.takenBack.vaults[c.vault];
      commands.forEach((command, i) => applyCommand(state, command, { seq: i + 1, device: 'd', minReaderVersion }));
      assert.deepEqual({ stateHash: stateHash(state), bytes: state.bytes }, c.before, c.name);
      applyCommand(state, c.command, { seq: commands.length + 1, device: 'd', baseSeq: 0, minReaderVersion });
      assert.deepEqual({ stateHash: stateHash(state), bytes: state.bytes }, c.after, c.name);
      assert.deepEqual(state.conflicts, [], `${c.name}: nothing is noted`);
    }
  }
  for (const c of v.takenBack.others) assert.equal(isEntryTakenBack(c.command), false, c.name);
  // A theme with that very id, its head and nine parts, is as it was. A tenth part that somebody wrote by hand goes, and nothing else.
  const id = parseThemeKey(entryTakenBackKey('e-6')).id, nine = [0, 1, 2, 3, 4, 5, 6, 7, 8];
  for (const minReaderVersion of [2, 3, 4]) {
    const rowsOf = (state) => Object.fromEntries(Object.entries(serializeState(state).collections.settings).map(([k, r]) => [k, r.value]));
    const after = (vault) => {
      const state = newState();
      v.takenBack.vaults[vault].forEach((command, i) => applyCommand(state, command, { seq: i + 1, device: 'd', minReaderVersion }));
      const before = rowsOf(state);
      applyCommand(state, entryTakenBack('e-6'), { seq: 9, device: 'd', baseSeq: 0, minReaderVersion });
      assert.deepEqual(state.conflicts, []);
      return { before, now: rowsOf(state), hash: stateHash(state) };
    };
    const same = after('sameId'), loose = after('loosePart');
    assert.equal(Object.keys(same.before).length, 10);
    assert.deepEqual(same.now, same.before);
    assert.deepEqual([readThemeRecords(same.now)[id].kind, readThemeRecords(same.now)[id].parts], ['live', nine]);
    assert.deepEqual(Object.keys(loose.before).filter((k) => !(k in loose.now)), [entryTakenBackKey('e-6')]);
    assert.deepEqual(loose.now, same.before);
    assert.deepEqual([loose.hash, v.takenBack.loosePart.after.stateHash], [same.hash, same.hash]);
  }
  const themes = newState();
  v.takenBack.vaults.themes.forEach((command, i) => applyCommand(themes, command, { seq: i + 1, device: 'd' }));
  const rows = () => Object.fromEntries(Object.entries(serializeState(themes).collections.settings).map(([k, r]) => [k, r.value]));
  assert.equal(readThemeRecords(rows()).harbor.kind, 'live');
  applyCommand(themes, entryTakenBack('e-6'), { seq: 9, device: 'd' });
  assert.equal(readThemeRecords(rows()).harbor.kind, 'live');
});

test('entry vectors: readers of version 2, 3 and 4 reach the same state after every command', () => {
  const K = vaultKey(1), keys = { desktop: key('desktop'), phone1: key('phone1') }, deviceSeq = {};
  const entries = v.reader.commands.map((c, i) => {
    deviceSeq[c.device] = (deviceSeq[c.device] ?? 0) + 1;
    const envelope = sealCommand({ vaultKey: K, vault: VAULT, device: keys[c.device].device, key: keys[c.device], deviceSeq: deviceSeq[c.device], keyEpoch: 1, baseSeq: c.baseSeq, command: c.command, nonce: fixedNonce(`entry:${c.command.id}`) });
    assert.equal(envelope.minReaderVersion, 2, c.command.id);
    return { seq: i + 1, kind: 'op', envelope };
  });
  for (const readerVersion of [2, 3, 4]) {
    const replica = new Replica('reader', null, { open: (envelope) => openCommand({ vaultKey: K, envelope, readerVersion }), onMember: () => {} });
    entries.forEach((entry, i) => {
      replica.remote([entry]);
      assert.equal(stateHash(replica.confirmed), v.reader.commands[i].stateHash, `reader ${readerVersion}, entry ${i + 1}`);
    });
    assert.equal(replica.cursor, v.reader.expect.cursor);
    assert.equal(replica.blocked, null);
    assert.equal(replica.readerFloor, 2);
    assert.equal(stateHash(replica.confirmed), v.reader.expect.stateHash);
    const { settings } = serializeState(replica.confirmed).collections;
    assert.deepEqual(settings, v.reader.expect.settings);
    assert.deepEqual(Object.fromEntries(Object.entries(settings).map(([k, r]) => [k, readEntryRow(k, r.value, r.scope).kind])), v.reader.expect.kinds);
    assert.deepEqual(Object.fromEntries(Object.entries(settings).map(([k, r]) => [k, recordBytes(k, r.value, r.scope)])), v.reader.expect.bytes);
    assert.equal(Object.keys(settings).filter(isEntryRowKey).reduce((sum, k) => sum + v.reader.expect.bytes[k], 0), v.reader.expect.entryBytes);
    // and the size of the state is made of the same numbers
    const all = replica.confirmed.bytes, rest = loadState({ ...serializeState(replica.confirmed), collections: {} }, 0).bytes;
    assert.equal(all - rest, Object.values(v.reader.expect.bytes).reduce((sum, n) => sum + n, 0));
  }
  const { bytes } = v.reader.expect;
  assert.deepEqual([bytes['cfg.panel.s2'] - bytes['cfg.panel.s1'], bytes['cfg.panel.s3'] - bytes['cfg.panel.s1']], [3, -3], 'phones has three letters more than all, and no scope three less');
  const back = v.reader.commands.findIndex((c) => c.takenBack);
  assert.equal(v.reader.commands[back].stateHash, v.reader.commands[back - 1].stateHash, 'the command of one that was taken back changes nothing');
  assert.deepEqual(new Set(Object.values(v.reader.expect.kinds)), new Set(['live', 'deleted', 'unsupported', 'unknown']));
  const other = v.reader.commands.findIndex((c) => c.otherHash), [{ key: docs, value: deletion }] = v.reader.commands[other].command.ops, [before] = v.reader.commands[other - 1].command.ops;
  assert.equal(before.key, docs);
  assert.notEqual(deletion.hash, entryVersion(before.value.value), 'a deletion that names another version than the one that is there');
  assert.equal(v.reader.expect.kinds[docs], 'deleted', 'deletes it all the same');
  // a snapshot taken after any of them, and the tail
  const commands = v.reader.commands;
  for (let cut = 0; cut <= commands.length; cut++) {
    let state = newState();
    commands.forEach((c, i) => {
      if (i === cut) state = loadState(serializeState(state), cut);
      applyCommand(state, c.command, { seq: i + 1, device: c.device, baseSeq: c.baseSeq });
    });
    assert.equal(stateHash(state), v.reader.expect.stateHash, `cut at ${cut}`);
  }
});

// SPEC 3.3, 6.15 and 8.2: the number of a command that is taken back is used once, whichever of the two envelopes reaches the Hub first, and what is behind it goes on. The journal is read by
// another computer in the end: the pin is there, and the setting has the value of the one that won.
test('entry records: a command that is taken back is sealed again under its own number and id', () => {
  const SIDE = 'cfg.set.sidebar.side';
  const start = () => {
    const w = world(), hub = new RefHub();
    for (const r of [hub.createVault(w.create, 0), hub.appendMember(w.addRecovery, 0), hub.appendMember(w.addPhone1, 0)]) assert.equal(r.ok, true);
    // The Profile and the Space of the pin, and the row as it was when the command was made.
    assert.equal(hub.append(seal(w, 'desktop', 1, 1, cmd('e-1', [profile('prof'), space('home', 'prof', 'Home')]), 3), 0).seq, 4);
    assert.equal(hub.append(seal(w, 'desktop', 1, 2, entryPut('e-2', SIDE, entryRow('left')), 4), 0).seq, 5);
    const first = seal(w, 'desktop', 1, 3, entryPut('e-3', SIDE, entryRow('from the desktop')), 5);
    // The other computer writes the row while that one is under way, so the desktop takes it back.
    assert.equal(hub.append(seal(w, 'phone1', 1, 1, entryPut('p-1', SIDE, entryRow('from the other')), 5), 0).seq, 6);
    const instead = seal(w, 'desktop', 1, 3, entryTakenBack('e-3'), 5, 'again');
    const behind = seal(w, 'desktop', 1, 4, cmd('e-4', [pin('p', 'home', 'https://example.com/', 'Behind it')]), 5);
    assert.deepEqual([instead.deviceSeq, instead.commandId, instead.baseSeq], [first.deviceSeq, first.commandId, first.baseSeq]);
    assert.notEqual(encode(instead), encode(first));
    return { w, hub, first, instead, behind };
  };
  const read = ({ w, hub }) => {
    const commands = [];
    const open = (envelope) => {
      commands.push(openCommand({ vaultKey: w.K[1], envelope, readerVersion: 2 }));
      return commands.at(-1);
    };
    const replica = new Replica('reader', null, { open, onMember: () => {} });
    const pulled = hub.pull(w.k.phone1.device, 0, 100, 0);
    replica.remote(pulled.entries);
    assert.deepEqual([replica.cursor, replica.blocked], [pulled.head, null]);
    const { nodes, collections } = serializeState(replica.confirmed);
    const node = nodes.find((n) => n.id === 'p');
    assert.ok(node, 'the pin behind it is there');
    assert.equal(node.parent, 'home');
    assert.equal(replica.cursor, 8, 'each number is used once');
    return { commands, value: collections.settings[SIDE].value.value, rows: Object.keys(collections.settings), notes: replica.confirmed.conflicts.map((c) => [c.command, c.code]) };
  };
  // The Hub takes a snapshot of the state at its head, and forgets the receipts of what is in it. The answer: the setting, as a computer reads it that bootstraps then.
  const compact = ({ w, hub }) => {
    const [desktop, phone] = [w.k.desktop.device, w.k.phone1.device];
    const applied = hub.pull(phone, 0, 100, 0).entries.filter((e) => e.kind === 'op').map(({ seq, envelope }) => ({ seq, device: envelope.device, command: openCommand({ vaultKey: w.K[1], envelope, readerVersion: 2 }) }));
    assert.equal(hub.putSnapshot(snapshotOf(w, 'desktop', 8, 1, 3, { [desktop]: 4, [phone]: 1 }, applied, 'taken back'), 0).stored, true);
    for (const device of [desktop, phone]) hub.ack(device, 8, 0);
    assert.equal(hub.compact(0).compactedThrough, 8);
    const { snapshot } = hub.bootstrap(desktop, 0);
    const state = loadState(openSnapshot({ vaultKey: w.K[1], snapshot }), snapshot.upTo);
    assert.ok(serializeState(state).nodes.some((n) => n.id === 'p'), 'the pin is in it');
    return serializeState(state).collections.settings[SIDE].value.value;
  };
  const inside = { ok: true, seq: 0, duplicate: true };
  {
    const at = start();
    assert.equal(at.hub.append(at.instead, 0).ok, true);
    assert.deepEqual(at.hub.append(at.instead, 0), { ok: true, seq: 7, duplicate: true }, 'its answer was lost, and it is sent again');
    assert.equal(at.hub.append(at.first, 0).error, 'COMMAND_REUSED', 'the first request arrives after it');
    assert.equal(at.hub.append(at.behind, 0).ok, true);
    const { commands, value, rows, notes } = read(at);
    assert.equal(isEntryTakenBack(commands.at(-2)), true);
    assert.equal(commands.at(-1).id, 'e-4');
    assert.deepEqual([value, rows], ['from the other', [SIDE]], 'the write that came in between stays');
    assert.deepEqual(notes, [], 'and nothing is noted');
    assert.equal(compact(at), 'from the other', 'after a bootstrap too');
    assert.deepEqual([at.hub.append(at.instead, 0), at.hub.append(at.first, 0), at.hub.head], [inside, inside, 8], 'without the receipt both are inside a snapshot');
  }
  {
    const at = start();
    assert.equal(at.hub.append(at.first, 0).ok, true);
    assert.equal(at.hub.append(at.instead, 0).error, 'COMMAND_REUSED', 'the first request had arrived');
    assert.equal(at.hub.append(at.behind, 0).ok, true);
    const { commands, value, rows, notes } = read(at);
    assert.equal(entryPutAllowed(commands.at(-2)), true, 'the next pull brings the first command');
    assert.equal(commands.at(-1).id, 'e-4');
    assert.deepEqual([value, rows], ['from the desktop', [SIDE]], 'the first command had its effect');
    assert.deepEqual(notes, [['e-3', 'CONCURRENT_OVERWRITE']], 'over a write its author had not seen, which is noted');
    assert.equal(compact(at), 'from the desktop', 'after a bootstrap too');
    assert.deepEqual([at.hub.append(at.instead, 0), at.hub.pull(at.w.k.desktop.device, 5, 100, 0).error], [inside, 'STALE_CURSOR'], 'the first one is inside a snapshot, and the pull after is too old');
  }
  // The Hub looks at the writer before any receipt.
  {
    const { w, hub } = start();
    const mine = seal(w, 'phone1', 1, 2, entryPut('p-2', SIDE, entryRow('right')), 6), instead = seal(w, 'phone1', 1, 2, entryTakenBack('p-2'), 6, 'again');
    assert.equal(hub.append(mine, 0).seq, 7);
    assert.equal(hub.appendMember(w.revokeAfterPhone1, 0).ok, true);
    assert.deepEqual([mine, instead].map((e) => hub.append(e, 0).error), ['DEVICE_REVOKED', 'DEVICE_REVOKED'], 'a computer that was revoked');
  }
});
