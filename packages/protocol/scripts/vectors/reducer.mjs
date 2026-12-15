// Copyright 2026 Crescent Authors. MIT License.
import { applyCommand, newState, serializeState, stateHash, Replica, loadState } from '../../src/model.mjs';
import { cmd, create, move, profile, space, folder, pin, tab, splitOf } from './fixtures.mjs';
import { world } from './world.mjs';
import { createHash } from 'node:crypto';

const D1 = 'dev1', D2 = 'dev2';
const nest = (n) => { let v = 1; for (let i = 0; i < n; i++) v = [v]; return v; };
const base = () => [
  { seq: 1, device: D1, baseSeq: 0, command: cmd('c1', [profile('prof'), space('home', 'prof', 'Home'), space('work', 'prof', 'Work', 'j')]) },
];
// Runs a scenario with the reference reducer and records what it produced.
function run(name, description, commands, { initial = null } = {}) {
  const state = initial ? loadState(initial.state, initial.upTo) : newState();
  const checkpoints = [];
  for (const c of commands) { applyCommand(state, c.command, { seq: c.seq, device: c.device, baseSeq: c.baseSeq, minReaderVersion: c.minReaderVersion ?? 2 }); checkpoints.push({ seq: c.seq, stateHash: stateHash(state) }); }
  return {
    name, description, initial,
    commands,
    checkpoints,
    expect: { stateHash: stateHash(state), state: serializeState(state), conflicts: state.conflicts.map(({ seq, command, op, code, ...rest }) => ({ seq, command, op, code, ...rest })) },
  };
}
const c = (seq, device, baseSeq, command) => ({ seq, device, baseSeq, command });
// A command entry that says which reader version it needs (the envelope's minReaderVersion): captures count only at 3 (SPEC 6.9).
const c3 = (seq, device, baseSeq, command) => ({ seq, device, baseSeq, minReaderVersion: 3, command });
// A snapshot's reference (SPEC 6.9): a made-up sealed file's hash and length, and a key of 32 bytes.
const capture = (label, mode = 'page') => ({
  hash: createHash('sha256').update('file:' + label).digest('hex'),
  bytes: 1000 + label.length,
  key: createHash('sha256').update('key:' + label).digest('base64'),
  capturedAt: 1764151200000,
  mode,
});

export function reducer() {
  const scenarios = [];
  scenarios.push(run('basic-tree', 'Every node type, placement in each kind of container, content and meta updates, and keyed collections.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [folder('docs', 'home', 'Docs', 'i'), pin('pin-a', 'docs', 'https://example.com/a', 'A', 'i'), pin('pin-b', 'home', 'https://example.com/b', 'B', 'j')])),
    c(3, D2, 2, cmd('c3', [tab('tab-1', 'today:home', 'https://news.example/', 'News', 'i'), pin('fav-1', 'fav:prof', 'https://mail.example/', 'Mail', 'i')])),
    c(4, D1, 3, cmd('c4', [{ op: 'node.setMeta', id: 'docs', meta: { name: 'Documents', icon: 'folder' } }, { op: 'node.setContent', id: 'pin-a', content: { url: 'https://example.com/a2', title: 'A2' } }])),
    c(5, D1, 4, cmd('c5', [{ op: 'collection.put', collection: 'settings', key: 'search.engine', value: 'duckduckgo', scope: 'all' }, { op: 'collection.put', collection: 'settings', key: 'ui.swipe', value: true, scope: 'phones' },
      { op: 'collection.put', collection: 'extensions', key: 'ublock', value: { enabled: true, id: 'cjpalhdlnbpafiamejdnhcphjbkeiagm' } }])),
    c(6, D2, 5, cmd('c6', [{ op: 'collection.delete', collection: 'settings', key: 'ui.swipe' }, move('tab-1', 'archive:home', 'i')])),
  ]));

  scenarios.push(run('concurrent-moves-cannot-make-a-cycle', 'Two devices, both based on seq 2, move folder X under Y and Y under X. The Hub orders them; the second would close a loop and is a no-op, never a corrupt tree (SYNC-1).', [
    ...base(),
    c(2, D1, 1, cmd('c2', [folder('x', 'home', 'X', 'i'), folder('y', 'home', 'Y', 'j')])),
    c(3, D1, 2, cmd('c3', [move('x', 'y', 'i')])),
    c(4, D2, 2, cmd('c4', [move('y', 'x', 'i')])),
    c(5, D2, 2, cmd('c5', [move('x', 'x', 'i')])),
    c(6, D2, 5, cmd('c6', [folder('z', 'y', 'Z', 'i'), move('y', 'z', 'i')])),
  ]));

  scenarios.push(run('trash-rescue-purge-and-tombstones', 'Delete is a move to the Trash and a later move rescues it. Purging removes a subtree for good; ids stay tombstoned so a late replay cannot bring them back (SYNC-3).', [
    ...base(),
    c(2, D1, 1, cmd('c2', [folder('f', 'home', 'F'), pin('p1', 'f', 'https://e/1', 'One', 'i'), pin('p2', 'f', 'https://e/2', 'Two', 'j'), pin('keep', 'home', 'https://e/k', 'Keep', 'k')])),
    c(3, D1, 2, cmd('c3', [{ op: 'node.trash', id: 'p1' }, { op: 'node.trash', id: 'f' }])),
    c(4, D2, 2, cmd('c4', [move('p1', 'home', 'a')])),
    c(5, D2, 4, cmd('c5', [{ op: 'node.purge', id: 'keep' }, { op: 'node.purge', id: 'f' }])),
    c(6, D1, 5, cmd('c6', [pin('p2', 'home', 'https://e/2', 'Two again', 'i'), move('p2', 'home', 'i'), { op: 'node.setMeta', id: 'f', meta: { name: 'gone' } }, { op: 'node.setContent', id: 'p1', content: { url: 'https://e/1b', title: 'One b' } }])),
  ]));

  scenarios.push(run('missing-parent-and-wrong-type', 'Ops that name a parent that is gone or of the wrong kind do nothing and are noted.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [{ op: 'node.trash', id: 'work' }, { op: 'node.purge', id: 'work' }])),
    c(3, D2, 1, cmd('c3', [folder('f', 'work', 'Late folder'), pin('p', 'nope', 'https://e/p', 'P'), tab('t', 'home', 'https://e/t', 'Tab in a Space'), space('s', 'home', 'Space in a Space'), folder('ok', 'home', 'Fine', 'a')])),
    c(4, D2, 3, cmd('c4', [move('ok', 'today:home', 'i'), move('ghost', 'home', 'i'), pin('fv', 'fav:home', 'https://e/f', 'Fav in a Space-id container'), pin('fv2', 'fav:prof', 'https://e/f', 'Fav', 'i')])),
  ]));

  scenarios.push(run('scalar-last-writer-and-atomic-groups', 'Fields are written as groups: a rename and a move by different devices both stand; two renames from the same base keep the later seq and log a CONCURRENT_OVERWRITE. A group is replaced whole, never merged field by field.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [folder('f', 'home', 'Original', 'i'), pin('p', 'home', 'https://e/p', 'P', 'j')])),
    c(3, D1, 2, cmd('c3', [{ op: 'node.setMeta', id: 'f', meta: { name: 'From dev1', icon: 'star' } }])),
    c(4, D2, 2, cmd('c4', [{ op: 'node.setMeta', id: 'f', meta: { name: 'From dev2' } }, move('p', 'f', 'i')])),
    c(5, D2, 4, cmd('c5', [{ op: 'node.setContent', id: 'p', content: { url: 'https://e/p', title: 'Title only' } }])),
    c(6, D1, 3, cmd('c6', [{ op: 'node.setContent', id: 'p', content: { url: 'https://e/p2', title: 'New page', icon: 'globe' } }])),
  ]));

  scenarios.push(run('collections-last-writer', 'Settings and other keyed records: the later seq wins, deletes are idempotent, scope travels with the value.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [{ op: 'collection.put', collection: 'settings', key: 'search.engine', value: 'google', scope: 'all' }, { op: 'collection.put', collection: 'history', key: 'h1', value: { url: 'https://e/h', at: 1 } }])),
    c(3, D2, 1, cmd('c3', [{ op: 'collection.put', collection: 'settings', key: 'search.engine', value: 'kagi', scope: 'all' }])),
    c(4, D1, 3, cmd('c4', [{ op: 'collection.delete', collection: 'settings', key: 'missing' }, { op: 'collection.put', collection: 'settings', key: 'bar.collapse', value: { on: true } }, { op: 'collection.put', collection: 'nope', key: 'k', value: 1 }, { op: 'collection.put', collection: 'settings', key: 'bad key', value: 1 }])),
  ]));

  scenarios.push(run('split-normalization', 'A split is normalized once per command: members and layout are reconciled, weights become integers that sum to 10000 (largest remainder, ties to the earlier index), an out-of-range focus falls back to the first child (SYNC-8).', [
    ...base(),
    c(2, D1, 1, cmd('c2', [pin('a', 'home', 'https://e/a', 'A', 'a'), pin('b', 'home', 'https://e/b', 'B', 'b'), pin('c', 'home', 'https://e/c', 'C', 'c'), pin('d', 'home', 'https://e/d', 'D', 'd'), pin('e', 'home', 'https://e/e', 'E', 'e'),
      pin('f', 'home', 'https://e/f', 'F', 'f'), pin('g', 'home', 'https://e/g', 'G', 'g'), pin('h', 'home', 'https://e/h', 'H', 'h')])),
    c(3, D1, 2, cmd('c3', [splitOf('s1', 'home', ['a', 'b', 'c'], [1, 2, 1], 'p'), move('a', 's1', 'a'), move('b', 's1', 'b'), move('c', 's1', 'c')])),
    c(4, D2, 3, cmd('c4', [splitOf('s2', 'home', ['d', 'e'], [1, 1], 'q'), move('d', 's2', 'a'), move('e', 's2', 'b')])),
    c(5, D2, 4, cmd('c5', [{ op: 'split.setLayout', id: 's2', layout: { orientation: 'vertical', children: ['e', 'd'], ratios: [1, 1, 1], focus: 'zzz' } }])),
    c(6, D2, 5, cmd('c6', [splitOf('s3', 'home', ['h', 'g'], [1, 1], 'r'), move('f', 's3', 'a'), move('g', 's3', 'b'), move('h', 's3', 'c'),
      { op: 'split.setLayout', id: 's3', layout: { orientation: 'horizontal', children: ['h', 'g', 'f'], ratios: [1, 1, 1], focus: 'g' } }])),
  ]));

  scenarios.push(run('split-membership-changes', 'Members that leave or join a split reset the weights to even; a split left with one member dissolves and the survivor takes its place; the fifth member is refused.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [tab('t1', 'today:home', 'https://e/1', '1', 'a'), tab('t2', 'today:home', 'https://e/2', '2', 'b'), tab('t3', 'today:home', 'https://e/3', '3', 'c'), tab('t4', 'today:home', 'https://e/4', '4', 'd'), tab('t5', 'today:home', 'https://e/5', '5', 'e'),
      splitOf('sp', 'today:home', ['t1', 't2', 't3', 't4'], [4, 3, 2, 1], 'f'), move('t1', 'sp', 'a'), move('t2', 'sp', 'b'), move('t3', 'sp', 'c'), move('t4', 'sp', 'd'), move('t5', 'sp', 'e')])),
    c(3, D2, 2, cmd('c3', [{ op: 'node.trash', id: 't3' }])),
    c(4, D2, 3, cmd('c4', [move('t5', 'sp', 'a')])),
    c(5, D1, 4, cmd('c5', [{ op: 'node.trash', id: 't4' }, { op: 'node.trash', id: 't1' }, { op: 'node.trash', id: 't5' }])),
  ]));

  scenarios.push(run('reserved-ids-and-literal-keys', '"root" and "trash" are container names, not node ids; collection keys are strings; "__proto__" is an ordinary key and survives serialization.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [folder('root', 'home', 'Named like a container'), folder('trash', 'home', 'Also a container'), { op: 'node.trash', id: 'trash' }, pin('ok', 'home', 'https://e/ok', 'Fine', 'a'),
      { op: 'collection.put', collection: 'settings', key: 5, value: 1 }, { op: 'collection.delete', collection: 'settings', key: 5 }, { op: 'collection.put', collection: 'settings', key: '__proto__', value: { a: 1 } },
      { op: 'collection.put', collection: 'settings', key: 'constructor', value: 'x' }])),
  ]));

  scenarios.push(run('split-legality', 'A split holds pins under a Space or folder and tabs under Today, so when it dissolves the survivor lands somewhere legal. Creating a member of the other kind is refused; MOVING a page into a split makes it what the split holds (pin or tab, same id), and moving a split makes its members what the new place holds.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [folder('f', 'home', 'F', 'a'), pin('pa', 'f', 'https://e/a', 'A', 'a'), pin('pb', 'f', 'https://e/b', 'B', 'b'), pin('pc', 'f', 'https://e/c', 'C', 'c'),
      tab('ta', 'today:home', 'https://e/ta', 'TA', 'a'), tab('tb', 'today:home', 'https://e/tb', 'TB', 'b'), tab('tc', 'today:home', 'https://e/tc', 'TC', 'c'),
      splitOf('pinned', 'f', ['pa', 'pb'], [1, 1], 'p'), move('pa', 'pinned', 'a'), move('pb', 'pinned', 'b'),
      splitOf('open', 'today:home', ['ta', 'tb'], [1, 1], 'p'), move('ta', 'open', 'a'), move('tb', 'open', 'b')])),
    c(3, D1, 2, cmd('c3', [pin('np', 'open', 'https://e/np', 'NP', 'd'), tab('nt', 'pinned', 'https://e/nt', 'NT', 'd'), move('tc', 'pinned', 'c'), move('pc', 'open', 'c')])),
    c(4, D1, 3, cmd('c4', [move('open', 'f', 'q'), move('pinned', 'today:home', 'q')])),
    c(5, D1, 4, cmd('c5', [{ op: 'node.trash', id: 'pb' }, { op: 'node.trash', id: 'tb' }])),
    c(6, D1, 5, cmd('c6', [tab('ua', 'archive:home', 'https://e/ua', 'UA', 'a'), tab('ub', 'archive:home', 'https://e/ub', 'UB', 'b'),
      splitOf('sleep', 'archive:home', ['ua', 'ub'], [1, 1], 'b'), move('ua', 'sleep', 'a'), move('ub', 'sleep', 'b')])),
    c(7, D1, 6, cmd('c7', [move('sleep', 'f', 'z')])),
  ]));

  scenarios.push(run('pin-and-unpin-keep-the-page-identity', 'Cmd+D is a move: a tab moved under a Space becomes a pin with the same id, and a pin moved back under Today becomes a tab. Favorites hold pins. Nothing is recreated, so references from other devices stay valid; the page keeps its content.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [tab('page', 'today:home', 'https://e/page', 'A page', 'a'), tab('other', 'today:home', 'https://e/other', 'Other', 'b')])),
    c(3, D1, 2, cmd('c3', [move('page', 'home', 'a')])),
    c(4, D2, 3, cmd('c4', [{ op: 'node.setContent', id: 'page', content: { url: 'https://e/page2', title: 'Renamed on the phone' } }, move('other', 'fav:prof', 'a')])),
    c(5, D1, 4, cmd('c5', [move('page', 'today:home', 'c'), move('other', 'today:home', 'd')])),
    c(6, D1, 5, cmd('c6', [move('page', 'root', 'a'), move('page', 'archive:home', 'a'), move('page', 'home', 'b')])),
  ]));

  scenarios.push(run('nested-split-layouts', 'A layout is a tree: branches with their own orientation and ratios, at most four members in all. Members that vanish collapse their branches; a branch that changed restarts its weights; members missing from the tree are appended at the root; a root that holds one branch is that branch (SYNC-8).', [
    ...base(),
    c(2, D1, 1, cmd('c2', [pin('a', 'home', 'https://e/a', 'A', 'a'), pin('b', 'home', 'https://e/b', 'B', 'b'), pin('c', 'home', 'https://e/c', 'C', 'c'), pin('d', 'home', 'https://e/d', 'D', 'd'), pin('e', 'home', 'https://e/e', 'E', 'e')])),
    c(3, D1, 2, cmd('c3', [{ op: 'node.create', id: 'grid', type: 'split', parent: 'home', pos: 'p', layout: { orientation: 'horizontal', ratios: [3, 1],
        children: [{ orientation: 'vertical', ratios: [1, 1], children: ['a', 'b'] }, { orientation: 'vertical', ratios: [2, 1], children: ['c', 'd'] }], focus: 'c' } },
      move('a', 'grid', 'a'), move('b', 'grid', 'b'), move('c', 'grid', 'c'), move('d', 'grid', 'd')])),
    c(4, D2, 3, cmd('c4', [{ op: 'node.trash', id: 'b' }])),
    c(5, D2, 4, cmd('c5', [move('e', 'grid', 'e')])),
    c(6, D1, 5, cmd('c6', [{ op: 'split.setLayout', id: 'grid', layout: { orientation: 'vertical', ratios: [1, 1, 1], children: ['a', 'a', { orientation: 'horizontal', ratios: [1, 1], children: ['ghost', 'c'] }], focus: 'ghost' } }])),
    c(7, D1, 6, cmd('c7', [{ op: 'split.setLayout', id: 'grid', layout: { orientation: 'horizontal', ratios: [1], children: [{ orientation: 'vertical', ratios: [1, 3], children: ['e', 'a', 'c'] }], focus: 'a' } },
      { op: 'split.setLayout', id: 'grid', layout: { orientation: 'horizontal', ratios: [1, 1], children: [{ orientation: 'vertical', ratios: [1, 1], children: [{ orientation: 'horizontal', ratios: [1, 1], children: [{ orientation: 'vertical', ratios: [1, 1], children: ['a', 'c'] }, 'e'] }, 'a'] }, 'c'], focus: null } }])),
  ]));

  scenarios.push(run('surviving-branch-keeps-its-weights', 'When a root loses panes until it holds one branch, that branch becomes the root with its own divider ratios untouched (a 70/30 pair stays 70/30); the weights restart only where the children changed.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [pin('a', 'home', 'https://e/a', 'A', 'a'), pin('b', 'home', 'https://e/b', 'B', 'b'), pin('c', 'home', 'https://e/c', 'C', 'c'),
      { op: 'node.create', id: 'sp', type: 'split', parent: 'home', pos: 'p', layout: { orientation: 'horizontal', ratios: [1, 1], children: ['a', { orientation: 'vertical', ratios: [7, 3], children: ['b', 'c'] }], focus: 'b' } },
      move('a', 'sp', 'a'), move('b', 'sp', 'b'), move('c', 'sp', 'c')])),
    c(3, D1, 2, cmd('c3', [{ op: 'node.trash', id: 'a' }])),
  ]));

  scenarios.push(run('collection-value-depth', 'A collection value sits four levels below the root of the serialized state, so its own nesting is limited to 60 (a command alone would allow more); a value at the limit seals, applies and hashes.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [{ op: 'collection.put', collection: 'settings', key: 'deep', value: nest(60) }, { op: 'collection.put', collection: 'settings', key: 'too-deep', value: nest(61) }])),
  ]));

  scenarios.push(run('split-trash-rescue-and-duplicate-children', 'A split left in the Trash is normalized again when rescued: with one member it dissolves at once. A layout that lists a member twice is normalized to each member once.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [pin('a', 'home', 'https://e/a', 'A', 'a'), pin('b', 'home', 'https://e/b', 'B', 'b'), pin('c', 'home', 'https://e/c', 'C', 'c'),
      splitOf('s1', 'home', ['a', 'b'], [1, 1], 'p'), move('a', 's1', 'a'), move('b', 's1', 'b'),
      splitOf('s2', 'home', ['c'], [1], 'q')])),
    c(3, D1, 2, cmd('c3', [{ op: 'split.setLayout', id: 's1', layout: { orientation: 'horizontal', children: ['a', 'a', 'b'], ratios: [1, 1, 1], focus: 'a' } }])),
    c(4, D1, 3, cmd('c4', [{ op: 'node.trash', id: 's1' }])),
    c(5, D1, 4, cmd('c5', [{ op: 'node.trash', id: 'b' }])),
    c(6, D2, 5, cmd('c6', [move('s1', 'home', 'r')])),
  ]));

  scenarios.push(run('invalid-commands-and-ops', 'A command that breaks the shape rules is ignored whole; an unknown or malformed op is skipped and the rest of the command stands. A command still uses its seq.', [
    ...base(),
    c(2, D1, 1, { v: 2, id: 'bad-actor', actor: { type: 'robot' }, cause: 'x', ops: [folder('f1', 'home', 'Never')] }),
    c(3, D1, 1, cmd('c3', [{ op: 'node.explode', id: 'x' }, folder('f2', 'home', 'Survives'), { op: 'node.create', id: 'f3', type: 'folder', parent: 'home', pos: 'i' }, create('f4', 'folder', 'home', 'ZZZ', { meta: { name: 'bad pos' } }), folder('f5', 'home', 'x'.repeat(257))])),
    c(4, D1, 3, cmd('c4', [folder('f2', 'home', 'Again'), create('f6', 'pin', 'home', 'k', { content: { url: 'u', title: 't' }, meta: { name: 'extra group' } })], 'agent')),
  ]));

  scenarios.push(run('share-extension-pin', 'What the iOS Share extension queues (ios/CrescentMobile/Model/Outbox.swift: id, kind pinURL, url, title, spaceID, profileID, origin) becomes one command: id = the outbox id, cause = the same id, actor user named "share-extension", one node.create of a pin whose NODE id is that same id exactly as the phone writes it (the phone already uses it: AppEnvironment.importOutbox), under the Space the phone resolved before queueing, at the end of the Space\'s pinned list. A retry of the same command is harmless (ALREADY_EXISTS) because the pin id is the command id.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [pin('pin-existing', 'home', 'https://example.com/first', 'First', 'i')])),
    c(3, 'phone', 1, { v: 2, id: '6F1C2A54-0000-4000-8000-000000000001', actor: { type: 'user', name: 'share-extension' }, cause: '6F1C2A54-0000-4000-8000-000000000001', at: 1_800_000_000_000,
      ops: [pin('6F1C2A54-0000-4000-8000-000000000001', 'home', 'https://example.com/shared', 'Shared from Safari', 'r')] }),
    c(4, 'phone', 1, { v: 2, id: '6F1C2A54-0000-4000-8000-000000000001', actor: { type: 'user', name: 'share-extension' }, cause: '6F1C2A54-0000-4000-8000-000000000001', at: 1_800_000_000_000,
      ops: [pin('6F1C2A54-0000-4000-8000-000000000001', 'home', 'https://example.com/shared', 'Shared from Safari', 'r')] }),
  ]));

  scenarios.push(run('pin-snooze', 'A pin\'s snooze (SPEC 6.1) is part of its content: set, changed, woken by a rewrite without it, and set again; a value of 0, from 2100 on, or not an integer makes the whole op invalid and the content stays as it was.', [
    ...base(),
    c(2, D1, 1, cmd('c2', [pin('p', 'home', 'https://e/p', 'P', 'i'), pin('q', 'home', 'https://e/q', 'Q', 'j')])),
    c(3, 'phone', 2, cmd('c3', [{ op: 'node.setContent', id: 'p', content: { url: 'https://e/p', title: 'P', snooze: 1_800_000_000_000 } }])),
    c(4, D1, 3, cmd('c4', [{ op: 'node.setContent', id: 'p', content: { url: 'https://e/p', title: 'P', snooze: 1_800_000_360_000 } }])),
    c(5, D1, 4, cmd('c5', [{ op: 'node.setContent', id: 'q', content: { url: 'https://e/q', title: 'Q', snooze: 0 } }, { op: 'node.setContent', id: 'q', content: { url: 'https://e/q', title: 'Q', snooze: 4_102_444_800_000 } }, { op: 'node.setContent', id: 'q', content: { url: 'https://e/q', title: 'Q', snooze: '1800000000000' } }])),
    c(6, 'phone', 5, cmd('c6', [{ op: 'node.setContent', id: 'p', content: { url: 'https://e/p', title: 'P' } }])),
    c(7, 'phone', 6, cmd('c7', [{ op: 'node.setContent', id: 'q', content: { url: 'https://e/q', title: 'Q', snooze: 4_102_444_799_999 } }])),
  ]));

  // Snapshot equivalence: replaying everything gives the state that snapshot + tail gives.
  const history = [
    ...base(),
    c(2, D1, 1, cmd('c2', [folder('f', 'home', 'F'), pin('p', 'f', 'https://e/p', 'P')])),
    c(3, D2, 2, cmd('c3', [{ op: 'node.trash', id: 'f' }])),
    c(4, D2, 3, cmd('c4', [{ op: 'node.purge', id: 'f' }, { op: 'collection.put', collection: 'settings', key: 'k', value: 1 }])),
    c(5, D1, 3, cmd('c5', [pin('p', 'home', 'https://e/p', 'late replay of a purged id'), pin('q', 'home', 'https://e/q', 'Q')])),
    c(6, D1, 5, cmd('c6', [move('q', 'home', 'a')])),
  ];
  const upTo = 4;
  const snapState = newState();
  for (const e of history.filter((h) => h.seq <= upTo)) applyCommand(snapState, e.command, { seq: e.seq, device: e.device, baseSeq: e.baseSeq });
  scenarios.push(run('snapshot-plus-tail-equals-replay', `Bootstrapping from the snapshot at seq ${upTo} and replaying the tail gives the same state as replaying from the start; tombstones in the snapshot keep a purged id from coming back.`,
    history.filter((h) => h.seq > upTo), { initial: { upTo, state: serializeState(snapState) } }));
  scenarios[scenarios.length - 1].fullReplayHash = (() => { const s = newState(); for (const e of history) applyCommand(s, e.command, { seq: e.seq, device: e.device, baseSeq: e.baseSeq }); return stateHash(s); })();

  scenarios.push(run('captures', 'A snapshot is a pin or tab with a capture group (reader version 3, SPEC 6.9): created with one, set and removed by node.setCapture, kept through moves, the Trash and becoming a tab or a pin; a capture set concurrently from two devices is the later seq, noted.', [
    ...base(),
    c3(2, D1, 1, cmd('c2', [{ ...pin('snap-1', 'home', 'https://example.com/a', 'A snapshot', 'i'), capture: capture('a') }, pin('live', 'home', 'https://example.com/b', 'Live', 'j'),
      { ...tab('snap-tab', 'today:home', 'https://example.com/t', 'A tab snapshot', 'i'), capture: capture('t', 'reader') }])),
    c3(3, D1, 2, cmd('c3', [{ op: 'node.setCapture', id: 'live', capture: capture('b') }, move('snap-1', 'today:home', 'j'), { op: 'node.trash', id: 'snap-tab' }])),
    c3(4, D2, 3, cmd('c4', [move('snap-tab', 'home', 'k'), { op: 'node.setCapture', id: 'live', capture: null }])),
    c3(5, D1, 3, cmd('c5', [{ op: 'node.setCapture', id: 'snap-1', capture: capture('d1 again') }])),
    c3(6, D2, 3, cmd('c6', [{ op: 'node.setCapture', id: 'snap-1', capture: capture('d2 concurrent') }])),
  ]));

  scenarios.push(run('capture-refusals', 'What a capture may not be: on a folder (WRONG_TYPE, or INVALID_OP in a create), malformed (zero or too many bytes, a key that is not 32 bytes, an unknown mode, an upper-case hash, another field), missing, or on a node that is gone. Inside a command marked minReaderVersion 2 captures are what a version-2 reader makes of them: setCapture is UNKNOWN_OP and a create that carries one is INVALID_OP, so every replica applies the same.', [
    ...base(),
    c3(2, D1, 1, cmd('c2', [{ ...pin('snap-1', 'home', 'https://example.com/a', 'A snapshot', 'i'), capture: capture('a') }, pin('live', 'home', 'https://example.com/b', 'Live', 'j')])),
    c3(3, D2, 2, cmd('c3', [{ op: 'node.setCapture', id: 'home', capture: capture('x') },
      { op: 'node.setCapture', id: 'snap-1', capture: { ...capture('y'), bytes: 0 } }, { op: 'node.setCapture', id: 'snap-1', capture: { ...capture('y'), key: 'AAAA' } },
      { op: 'node.setCapture', id: 'snap-1', capture: { ...capture('y'), mode: 'print' } }, { op: 'node.setCapture', id: 'snap-1', capture: { ...capture('y'), hash: 'ABC' } },
      { op: 'node.setCapture', id: 'snap-1', capture: { ...capture('y'), extra: 1 } }, { op: 'node.setCapture', id: 'snap-1', capture: { ...capture('y'), bytes: 12 * 1024 * 1024 + 1 } },
      { op: 'node.setCapture', id: 'snap-1' }, { op: 'node.setCapture', id: 'ghost', capture: capture('g') }, { ...folder('f', 'home', 'F', 'l'), capture: capture('f') }])),
    c(4, D2, 3, cmd('c4', [{ op: 'node.setCapture', id: 'live', capture: capture('old reader') }, { ...pin('v2-pin', 'home', 'https://example.com/v2', 'V2', 'm'), capture: capture('v2') },
      pin('v2-plain', 'home', 'https://example.com/v2p', 'V2 plain', 'n')])),
  ]));

  return { description: 'Reducer vectors (SPEC section 6). Apply commands in seq order to `initial` (empty when null); `expect.state` is the serialized state (canonical JSON of it hashes to stateHash); `expect.conflicts` is the conflict log of the replay (informational: it is not part of a snapshot and not hashed).', scenarios };
}

// Rebase: a replica with pending local commands; the Hub's order interleaves other devices' commands.
function rebaseScenario(device, build) {
  const steps = [];
  const rep = new Replica(device, null, { allowOpened: true });
  const record = (event, detail) => steps.push({ event, ...detail, viewHash: stateHash(rep.view()), confirmedHash: stateHash(rep.confirmed), cursor: rep.cursor, pending: rep.pending.map((p) => p.command.id) });
  build({ remote: (entries) => { rep.remote(entries); record('remote', { entries }); }, local: (command) => { rep.local(command); record('local', { command }); } });
  return steps;
}
export function rebase() {
  const lifecycle = rebaseScenario('phone', ({ remote, local }) => {
    remote([c(1, D1, 0, cmd('c1', [profile('prof'), space('home', 'prof', 'Home'), folder('x', 'home', 'X', 'i'), folder('y', 'home', 'Y', 'j')]))]);
    const l1 = cmd('l1', [pin('p1', 'x', 'https://e/1', 'Offline pin 1', 'i')]);
    const l2 = cmd('l2', [move('x', 'y', 'i'), pin('p2', 'x', 'https://e/2', 'Pin into a folder that is about to move', 'j')]);
    const l3 = cmd('l3', [{ op: 'node.setMeta', id: 'y', meta: { name: 'Renamed offline' } }]);
    local(l1); local(l2); local(l3);
    // Meanwhile the desktop moved y under x (so l2's move of x under y would make a cycle), and added a pin.
    remote([c(2, D1, 1, cmd('d1', [move('y', 'x', 'i')])), c(3, D1, 2, cmd('d2', [pin('p9', 'home', 'https://e/9', 'Desktop pin', 'a')]))]);
    // The Hub accepts l1 and l2 (the phone's own commands come back in order); l3 is still pending.
    remote([c(4, 'phone', 3, l1), c(5, 'phone', 3, l2)]);
    remote([c(6, D1, 5, cmd('d3', [{ op: 'node.trash', id: 'p9' }])), c(7, 'phone', 3, l3)]);
  });
  // Membership records use journal numbers and carry no command; a pending command is confirmed only by an entry of the SAME device.
  const w = world();
  const withMembers = rebaseScenario('phone', ({ remote, local }) => {
    remote([c(1, D1, 0, cmd('c1', [profile('prof'), space('home', 'prof', 'Home')])), { seq: 2, kind: 'member', record: w.addRecovery }, { seq: 3, kind: 'member', record: w.addPhone1 }]);
    const q1 = cmd('shared-id', [pin('mine', 'home', 'https://e/mine', 'Queued on the phone', 'a')]);
    const q2 = cmd('q2', [pin('mine2', 'home', 'https://e/mine2', 'Queued after', 'b')]);
    local(q1); local(q2);
    // A rotation lands between the phone's queued commands and the journal; and another device reuses the phone's command id.
    remote([{ seq: 4, kind: 'member', record: w.revokeAfterPhone1 }, c(5, D1, 3, cmd('shared-id', [pin('theirs', 'home', 'https://e/theirs', 'From the desktop', 'c')]))]);
    remote([c(6, 'phone', 3, q1), { seq: 7, kind: 'member', record: w.addPhone2AfterRevoke }, c(8, 'phone', 3, q2)]);
  });
  return {
    description: 'Rebase (SPEC section 7). A replica applies Hub entries in seq order to its confirmed state and shows confirmed state + its pending commands replayed on top. After each event, viewHash/confirmedHash/cursor/pending must match. When every pending command has come back, view equals confirmed. An entry is {seq, device, baseSeq, command} or, for a membership record, {seq, kind:"member", record}: it uses a seq and changes no state. A pending command leaves the queue only when an entry of the replica\'s own device carries its id.',
    scenarios: [
      { name: 'offline-commands-and-concurrent-moves', device: 'phone', steps: lifecycle },
      { name: 'membership-entries-and-reused-command-id', device: 'phone', steps: withMembers },
    ],
  };
}
