// Copyright 2026 Crescent Authors. MIT License.
// Vectors for SPEC 6.13 (computer records). Nothing here is signed, so the file is the same every time it is generated: the reader's sealed entries are made by the tests themselves
// from the commands below.
import { applyCommand, newState, serializeState, stateHash } from '../../src/model.mjs';
import { DEV_LIMITS, activeDevRecords, devOpsAllowed, devPutCommand, devRecordValue, readDevRecords, wantedDevRecord } from '../../src/devrecords.mjs';
import { encode } from '../../src/cjson.mjs';
import { cmd, key, profile, space } from './fixtures.mjs';

const SELF = key('desktop').device;
const OTHER = key('phone1').device;
const THIRD = key('phone2').device;
const STRANGER = key('stranger').device;

const record = (on = ['themes'], extra = {}) => ({ os: 'macos', name: 'Mac mini', cfg: 1, on, ...extra });
const put = (k, value, extra = {}) => ({ op: 'collection.put', collection: 'settings', key: k, value, scope: 'all', ...extra });
const del = (k) => ({ op: 'collection.delete', collection: 'settings', key: k });
const withMember = (value, k, v) => ({ ...value, [k]: v });
const without = (value, k) => Object.fromEntries(Object.entries(value).filter(([n]) => n !== k));
const letters = (n, size = 1) => Array.from({ length: n }, (_, i) => String.fromCharCode(97 + i).repeat(size));

export function devRecords() {
  const good = devRecordValue(record());
  const row = (name, device, rec) => ({ name, device, record: rec, value: devRecordValue(rec), valueBytes: Buffer.byteLength(encode(devRecordValue(rec))), command: devPutCommand(device, rec) });
  const rows = [
    row('one switch on', SELF, record()),
    row('every switch off', SELF, record([])),
    row('two switches, sorted', SELF, record(['mods', 'themes'])),
    row('another operating system, a name with UTF-8 in it', OTHER, record(['themes'], { os: 'linux', name: 'Sam’s ThinkPad 🌙' })),
    row('Windows', THIRD, record([], { os: 'windows', name: 'Desk' })),
    row('a name of exactly 64 bytes', SELF, record(['themes'], { name: 'n'.repeat(64) })),
    row('eight switches of sixteen letters', SELF, record(letters(8, 16))),
    row('a later config level', SELF, record(['themes'], { cfg: 999 })),
  ];

  const sets = (records) => ({ records, expect: readDevRecords(records) });
  const k = (device) => `dev.${device}`;
  const reads = [
    { name: 'a row', ...sets({ [k(SELF)]: good }) },
    { name: 'rows of three devices, and of other things', ...sets({ [k(SELF)]: good, [k(OTHER)]: devRecordValue(record([], { os: 'linux' })), [k(THIRD)]: devRecordValue(record(['mods', 'themes'])), 'theme.harbor': { v: 1 }, 'hub.mac': { v: 1 } }) },
    { name: 'a later format is kept as it is', ...sets({ [k(SELF)]: { v: 2, images: ['abc'] } }) },
    { name: 'v 0 is not this format either', ...sets({ [k(SELF)]: withMember(good, 'v', 0) }) },
    { name: 'v a string', ...sets({ [k(SELF)]: withMember(good, 'v', '1') }) },
    { name: 'no version', ...sets({ [k(SELF)]: without(good, 'v') }) },
    { name: 'an extra member', ...sets({ [k(SELF)]: withMember(good, 'by', 'someone') }) },
    { name: 'the old example\'s `code`', ...sets({ [k(SELF)]: withMember(good, 'code', 1) }) },
    ...['os', 'name', 'cfg', 'on'].map((m) => ({ name: `no ${m}`, ...sets({ [k(SELF)]: without(good, m) }) })),
    { name: 'an operating system that is not known', ...sets({ [k(SELF)]: withMember(good, 'os', 'freebsd') }) },
    { name: 'an operating system in another case', ...sets({ [k(SELF)]: withMember(good, 'os', 'macOS') }) },
    { name: 'an empty name', ...sets({ [k(SELF)]: withMember(good, 'name', '') }) },
    { name: 'a name of 65 bytes', ...sets({ [k(SELF)]: withMember(good, 'name', 'n'.repeat(65)) }) },
    { name: 'a name of 66 bytes made of 22 characters', ...sets({ [k(SELF)]: withMember(good, 'name', '€'.repeat(22)) }) },
    { name: 'a name with a newline', ...sets({ [k(SELF)]: withMember(good, 'name', 'a\nb') }) },
    { name: 'a name with a NUL', ...sets({ [k(SELF)]: withMember(good, 'name', 'a\u0000b') }) },
    { name: 'a name with DEL', ...sets({ [k(SELF)]: withMember(good, 'name', 'a\u007fb') }) },
    { name: 'a name that is a number', ...sets({ [k(SELF)]: withMember(good, 'name', 7) }) },
    { name: 'cfg 0', ...sets({ [k(SELF)]: withMember(good, 'cfg', 0) }) },
    { name: 'cfg 1000', ...sets({ [k(SELF)]: withMember(good, 'cfg', 1000) }) },
    { name: 'cfg a string', ...sets({ [k(SELF)]: withMember(good, 'cfg', '1') }) },
    { name: 'on a string', ...sets({ [k(SELF)]: withMember(good, 'on', 'themes') }) },
    { name: 'switches that are not sorted', ...sets({ [k(SELF)]: withMember(good, 'on', ['themes', 'mods']) }) },
    { name: 'a switch twice', ...sets({ [k(SELF)]: withMember(good, 'on', ['themes', 'themes']) }) },
    { name: 'a switch in upper case', ...sets({ [k(SELF)]: withMember(good, 'on', ['Themes']) }) },
    { name: 'a switch with a digit', ...sets({ [k(SELF)]: withMember(good, 'on', ['theme1']) }) },
    { name: 'a switch name of 17 letters', ...sets({ [k(SELF)]: withMember(good, 'on', ['a'.repeat(17)]) }) },
    { name: 'an empty switch name', ...sets({ [k(SELF)]: withMember(good, 'on', ['']) }) },
    { name: 'nine switches', ...sets({ [k(SELF)]: withMember(good, 'on', letters(9)) }) },
    { name: 'a switch that is a number', ...sets({ [k(SELF)]: withMember(good, 'on', [1]) }) },
    { name: 'a value that is not an object', ...sets({ [k(SELF)]: 'v1' }) },
    { name: 'a value that is null', ...sets({ [k(SELF)]: null }) },
    { name: 'a part row of a key', ...sets({ [`${k(SELF)}:0`]: good }) },
    { name: 'a key that is one character short', ...sets({ [k(SELF).slice(0, -1)]: good }) },
    { name: 'a key that is one character long', ...sets({ [`${k(SELF)}A`]: good }) },
    { name: 'a key in another case', ...sets({ [`Dev.${SELF}`]: good }) },
    { name: 'a key of another kind', ...sets({ [`devices.${SELF}`]: good, [`theme.${SELF}`]: good, [SELF]: good }) },
    { name: 'scope all is used', ...sets({ [k(SELF)]: { value: good, scope: 'all' } }) },
    { name: 'the phones scope is not the record', ...sets({ [k(SELF)]: { value: good, scope: 'phones' } }) },
    { name: 'a missing scope is not the record', ...sets({ [k(SELF)]: { value: good } }) },
    { name: 'a later format keeps its kind with the phones scope', ...sets({ [k(SELF)]: { value: { v: 2 }, scope: 'phones' } }) },
    { name: 'a later format keeps its kind with no scope', ...sets({ [k(SELF)]: { value: { v: 2 } } }) },
  ];

  const members = [SELF, THIRD];
  const everyone = readDevRecords({ [k(SELF)]: good, [k(OTHER)]: good, [k(THIRD)]: { v: 2 }, [k(STRANGER)]: withMember(good, 'os', 'beos') });
  const active = { description: 'Only a live row of an active member is used: not a device that is not a member, not a row of a later format, not a broken one.', members, read: everyone, expect: activeDevRecords(everyone, members) };

  const allowed = [
    { name: 'its own row', self: SELF, ops: [put(k(SELF), good)] },
    { name: 'its own row, every switch off', self: SELF, ops: [put(k(SELF), devRecordValue(record([])))] },
    { name: 'another device\'s own row, for that device', self: OTHER, ops: [put(k(OTHER), good)] },
    { name: 'a later config level', self: SELF, ops: [put(k(SELF), devRecordValue(record(['themes'], { cfg: 7 })))] },
  ];
  const refused = [
    { name: 'no ops', self: SELF, ops: [] },
    { name: 'another device\'s row', self: SELF, ops: [put(k(OTHER), good)] },
    { name: 'its own row, when another device is sending', self: OTHER, ops: [put(k(SELF), good)] },
    { name: 'no self', self: '', ops: [put(k(SELF), good)] },
    { name: 'a delete of its own row', self: SELF, ops: [del(k(SELF))] },
    { name: 'its own row twice', self: SELF, ops: [put(k(SELF), good), put(k(SELF), good)] },
    { name: 'its own row and another\'s', self: SELF, ops: [put(k(SELF), good), put(k(OTHER), good)] },
    { name: 'its own row and a theme op', self: SELF, ops: [put(k(SELF), good), put('theme.harbor', { v: 1, deleted: true, hash: '0'.repeat(64) })] },
    { name: 'a theme op and its own row', self: SELF, ops: [put('theme.harbor', { v: 1, deleted: true, hash: '0'.repeat(64) }), put(k(SELF), good)] },
    { name: 'its own row and a node op', self: SELF, ops: [put(k(SELF), good), { op: 'node.trash', id: 'x' }] },
    { name: 'a node op and its own row', self: SELF, ops: [{ op: 'node.trash', id: 'x' }, put(k(SELF), good)] },
    { name: 'the phones scope', self: SELF, ops: [put(k(SELF), good, { scope: 'phones' })] },
    { name: 'another scope', self: SELF, ops: [put(k(SELF), good, { scope: 'everyone' })] },
    { name: 'no scope', self: SELF, ops: [{ op: 'collection.put', collection: 'settings', key: k(SELF), value: good }] },
    { name: 'an extra member on the op', self: SELF, ops: [put(k(SELF), good, { at: 1 })] },
    { name: 'another collection', self: SELF, ops: [put(k(SELF), good, { collection: 'extensions' })] },
    { name: 'the collection of device labels', self: SELF, ops: [put(k(SELF), good, { collection: 'devices' })] },
    { name: 'a part row of its key', self: SELF, ops: [put(`${k(SELF)}:0`, good)] },
    { name: 'a value of a later format is never sent', self: SELF, ops: [put(k(SELF), { v: 2 })] },
    { name: 'a value with an extra member', self: SELF, ops: [put(k(SELF), withMember(good, 'by', 'me'))] },
    { name: 'a value that is not live', self: SELF, ops: [put(k(SELF), withMember(good, 'os', 'beos'))] },
    { name: 'a value that is a string', self: SELF, ops: [put(k(SELF), 'AAAA')] },
  ];
  for (const c of allowed) if (!devOpsAllowed(c.ops, c.self)) throw new Error(`dev vector "${c.name}" should be allowed`);
  for (const c of refused) if (devOpsAllowed(c.ops, c.self)) throw new Error(`dev vector "${c.name}" should be refused`);

  // `switches`: the switches on at this computer. `inVault`: what the vault holds for it: null (no row) or `{kind, record?}` as readDevRecord says.
  const me = { os: 'macos', name: 'Mac mini' };
  const live = (on, extra = {}) => ({ kind: 'live', record: record(on, extra) });
  const wantedCases = [
    ['never on, no row', me, [], null],
    ['never on, a broken row', me, [], { kind: 'broken' }],
    ['never on, a row of a later format', me, [], { kind: 'newer' }],
    ['a switch on, no row', me, ['themes'], null],
    ['a switch on, a broken row', me, ['themes'], { kind: 'broken' }],
    ['a switch on, a row of a later format: never overwritten', me, ['themes'], { kind: 'newer' }],
    ['a switch on, the vault has exactly this: not written twice', me, ['themes'], live(['themes'])],
    ['a switch on, the row says none', me, ['themes'], live([])],
    ['on, then off: corrected to "on":[]', me, [], live(['themes'])],
    ['off, and the row already says so: not written twice', me, [], live([])],
    ['a second switch on', me, ['mods', 'themes'], live(['themes'])],
    ['one of two switched off', me, ['themes'], live(['mods', 'themes'])],
    ['a switch named twice is one', me, ['themes', 'themes'], null],
    ['the name changed', me, ['themes'], live(['themes'], { name: 'Old name' })],
    ['the operating system changed', me, ['themes'], live(['themes'], { os: 'linux' })],
    ['the vault has a later config level: this build says its own', me, ['themes'], live(['themes'], { cfg: 2 })],
    ['no name: nothing can be sent', { os: 'macos', name: '' }, ['themes'], null],
    ['an operating system that is not known: nothing can be sent', { os: 'beos', name: 'Mac mini' }, ['themes'], null],
    ['a switch that cannot travel: nothing is sent', me, ['Themes'], null],
    ['nine switches: nothing is sent', me, letters(9), null],
  ].map(([name, self, switches, inVault]) => ({ name, self, switches, inVault, expect: wantedDevRecord(self, switches, inVault) }));

  // A reader of version 2 reads the same journal as one of version 4: the commands never raise minReaderVersion and add no op, collection or scope. The tests seal each command
  // (by `device`) at minReaderVersion 2, open the entries as a reader of each version, and compare the state's hash with `stateHash`.
  const commands = [
    { device: 'desktop', command: cmd('dev-c1', [profile('prof'), space('home', 'prof', 'Home')]) },
    { device: 'desktop', command: { v: 2, id: 'dev-c2', actor: { type: 'user', name: 'config-sync' }, cause: 'cause-dev-c2', ops: [put(k(SELF), good)] } },
    { device: 'phone1', command: { v: 2, id: 'dev-c3', actor: { type: 'user', name: 'config-sync' }, cause: 'cause-dev-c3', ops: [put(k(OTHER), devRecordValue(record(['themes'], { os: 'linux', name: 'ThinkPad' })))] } },
    { device: 'desktop', command: { v: 2, id: 'dev-c4', actor: { type: 'user', name: 'config-sync' }, cause: 'cause-dev-c4', ops: [put(k(SELF), devRecordValue(record([])))] } },
  ];
  const state = newState();
  commands.forEach((c, i) => applyCommand(state, c.command, { seq: i + 1, device: c.device, baseSeq: i, minReaderVersion: 2 }));
  const reader = {
    description: 'Commands that set computer records, each sealed at minReaderVersion 2 by `device` (a fixture key: desktop or phone1). A reader of version 2 and one of version 4 each open every entry, apply it, and reach `stateHash`.',
    commands,
    expect: { cursor: commands.length, stateHash: stateHash(state), settings: Object.fromEntries(Object.entries(serializeState(state).collections.settings ?? {}).map(([n, r]) => [n, r.value])) },
  };

  return {
    description: 'Computer record vectors (SPEC 6.13). `devices`: the ids used. `rows`: a record, its value and the command that writes it. `reads`: the rows of the `settings` collection and what a reader makes of them, by device (`kind` live, newer or broken). `active`: which of them a reader uses. `ops`: what a joined desktop may send (`self` is its device id). `wanted`: what a computer writes, from its switches and what the vault holds for it (`expect` null: nothing). `reader`: readers of version 2 and 4 reach the same state.',
    limits: DEV_LIMITS,
    devices: { self: SELF, other: OTHER, third: THIRD, stranger: STRANGER },
    rows,
    reads,
    active,
    ops: { allowed, refused },
    wanted: wantedCases,
    reader,
  };
}
