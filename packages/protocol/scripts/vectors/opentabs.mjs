// Copyright 2026 Crescent Authors. MIT License.
// Vectors for each device's open tabs (SPEC 6.10, reader version 4): vectors/open-tabs.json.
import { applyCommand, newState, serializeState, stateHash, Replica, loadState, nodeBytes, LIMITS } from '../../src/model.mjs';
import { openCommand, sealCommand, sealSnapshot } from '../../src/envelope.mjs';
import { cmd, create, move, profile, space, folder, pin, tab, splitOf, key, VAULT, vaultKey, fixedNonce, hexOf } from './fixtures.mjs';

// Device ids in the reducer scenarios are plain labels, as in reducer.json; the reducer takes them from the envelope.
const DESKTOP = 'desktop', PHONE = 'phone', PHONE2 = 'phone2';
const T0 = 1_800_000_000_000;
const at = (n) => T0 + n * 1000;
const c = (seq, device, baseSeq, command, minReaderVersion = 4) => ({ seq, device, baseSeq, minReaderVersion, command });
const timed = (id, ops, n) => ({ ...cmd(id, ops), at: at(n) });
const open = (id, parent, url, title, pos = 'i') => ({ ...tab(id, parent, url, title, pos), hold: true });
const label = (device, name, platform) => ({ op: 'collection.put', collection: 'devices', key: device, value: platform ? { name, platform } : { name } });
const setContent = (id, url, title) => ({ op: 'node.setContent', id, content: { url, title } });
const base = () => [c(1, DESKTOP, 0, cmd('c1', [profile('prof'), space('home', 'prof', 'Home'), space('work', 'prof', 'Work', 'j'), space('play', 'prof', 'Play', 'k')]), 2)];
// A position that ends in 1 (never 0), distinct for each n, in n's order for n below 36^2.
const posOf = (n) => n.toString(36).padStart(2, '0') + '1';

function run(name, description, commands, { initial = null } = {}) {
  const state = initial ? loadState(initial.state, initial.upTo) : newState();
  const checkpoints = [];
  for (const e of commands) { applyCommand(state, e.command, { seq: e.seq, device: e.device, baseSeq: e.baseSeq, minReaderVersion: e.minReaderVersion }); checkpoints.push({ seq: e.seq, stateHash: stateHash(state) }); }
  return {
    name, description, initial, commands, checkpoints,
    expect: { stateHash: stateHash(state), state: serializeState(state), conflicts: state.conflicts.map(({ seq, command, op, code, ...rest }) => ({ seq, command, op, code, ...rest })) },
  };
}

function scenarios() {
  const out = [];
  out.push(run('open-tabs-publish-and-close', 'Each device publishes the tabs it has open in each Space as tabs under today:<space> with `hold: true`: the reducer marks them `held {device, at}` from the envelope\'s device and the command\'s `at`. Its own device renames (navigates), reorders and moves them to another Space (they stay held) and closes them with tab.close: the row leaves the state with no tombstone. A tab under Today without `hold` (a shared Today row, as before) stays beside them. A command with no `at` keeps the time the tab had. Device labels are `devices` records.', [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [label(DESKTOP, 'Desktop', 'macos'), open('d-a', 'today:home', 'https://example.com/a', 'A', 'a'), open('d-b', 'today:home', 'https://example.com/b', 'B', 'b'), open('d-c', 'today:work', 'https://example.com/c', 'C', 'a')], 2)),
    c(3, PHONE, 1, timed('c3', [label(PHONE, 'iPhone', 'ios'), open('p-a', 'today:home', 'https://example.org/p', 'On the phone', 'a')], 3)),
    c(4, DESKTOP, 2, timed('c4', [setContent('d-a', 'https://example.com/a/next', 'A, next page'), move('d-b', 'today:home', '5'), move('d-c', 'today:home', 'c')], 4)),
    c(5, DESKTOP, 4, timed('c5', [{ op: 'tab.close', id: 'd-b' }], 5)),
    c(6, PHONE, 3, cmd('c6', [tab('shared', 'today:home', 'https://example.net/', 'A shared Today row', 'z')]), 2),
    c(7, PHONE, 6, cmd('c7', [setContent('p-a', 'https://example.org/p2', 'Still on the phone')])),
  ]));

  out.push(run('open-tabs-owner-only', 'Only the device that has a tab open writes it. Another device\'s setContent, move (to another Space, to a pin place, with `hold`), trash, setCapture and tab.close of it are NOT_OWNER, and so is a `devices` record written for another device, whatever minReaderVersion the command says. The holder comes only from the envelope: an op that carries a `held` group of its own is INVALID_OP.', [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [label(DESKTOP, 'Desktop'), open('d-a', 'today:home', 'https://example.com/a', 'A', 'a')], 2)),
    c(3, PHONE, 2, timed('c3', [setContent('d-a', 'https://evil.example/', 'Rewritten'), move('d-a', 'today:work', 'a'), move('d-a', 'home', 'a'), { ...move('d-a', 'today:home', 'b'), hold: true },
      { op: 'node.trash', id: 'd-a' }, { op: 'node.setCapture', id: 'd-a', capture: null }, { op: 'tab.close', id: 'd-a' }, label(DESKTOP, 'Renamed by the phone'),
      { ...tab('forged', 'today:home', 'https://example.org/f', 'Forged holder', 'c'), held: { device: DESKTOP } }], 3)),
    c(4, PHONE, 3, cmd('c4', [{ op: 'node.trash', id: 'd-a' }, setContent('d-a', 'https://evil.example/2', 'Again')]), 2),
  ]));

  out.push(run('open-tabs-refusals', 'What `hold`, tab.close, tab.forget and `devices` may not be: `hold` that is not true or on anything but a tab (INVALID_OP), an open tab created or moved anywhere but directly under today:<space> (BAD_PARENT_TYPE, also into a split under Today), `hold` on a move of a folder (WRONG_TYPE); tab.close of a shared Today row (WRONG_TYPE), of a node that is not there (NODE_MISSING) or with another field (INVALID_OP); tab.forget of a malformed device id; a `devices` value without a name, with a name over 64 bytes, another field, a platform that is not lower-case letters and digits, a scope, or that is not an object (INVALID_OP). An open tab may carry a capture (reader version 4 includes 3).', [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [folder('f', 'home', 'F', 'a'), pin('p1', 'home', 'https://e/1', 'One', 'b'), pin('p2', 'home', 'https://e/2', 'Two', 'c'), tab('t1', 'today:home', 'https://e/t1', 'T1', 'a'), tab('t2', 'today:home', 'https://e/t2', 'T2', 'b'),
      splitOf('sp', 'today:home', ['t1', 't2'], [1, 1], 'c'), move('t1', 'sp', 'a'), move('t2', 'sp', 'b'), tab('shared', 'today:home', 'https://e/s', 'Shared row', 'd'),
      open('mine', 'today:home', 'https://e/mine', 'Mine', 'e')], 2)),
    c(3, DESKTOP, 2, timed('c3', [{ ...tab('h1', 'today:home', 'https://e/h1', 'H1', 'f'), hold: 'yes' }, { ...pin('h2', 'home', 'https://e/h2', 'H2', 'f'), hold: true }, open('h3', 'archive:home', 'https://e/h3', 'H3', 'a'),
      open('h4', 'sp', 'https://e/h4', 'H4', 'c'), open('h5', 'home', 'https://e/h5', 'H5', 'g'), { ...move('f', 'today:home', 'g'), hold: true }, { ...move('p1', 'archive:home', 'a'), hold: true },
      move('mine', 'sp', 'c'), { op: 'tab.close', id: 'shared' }, { op: 'tab.close', id: 'ghost' }, { op: 'tab.close', id: 'mine', pos: 'a' }, { op: 'tab.forget', device: 'not a device' },
      { op: 'collection.put', collection: 'devices', key: DESKTOP, value: { platform: 'macos' } }, label(DESKTOP, 'x'.repeat(65)), { ...label(DESKTOP, 'Desktop'), value: { name: 'Desktop', colour: 'blue' } },
      label(DESKTOP, 'Desktop', 'macOS'), { ...label(DESKTOP, 'Desktop'), scope: 'all' }, { op: 'collection.put', collection: 'devices', key: DESKTOP, value: 'Desktop' },
      { ...open('snap', 'today:home', 'https://e/snap', 'An open tab with a capture', 'h'), capture: { hash: 'ab'.repeat(32), bytes: 2048, key: Buffer.alloc(32, 7).toString('base64'), capturedAt: at(3), mode: 'page' } }], 3)),
  ]));

  // Where a held tab may go among splits: a split's own place decides, not what its members are. A split under Today is no place for an open tab (BAD_PARENT_TYPE, full or not,
  // and the destination is judged before the split's room); an archived split whose members are tabs is an ordinary place for a page, and the held tab leaves `held` there.
  const members = (prefix, n, pos0 = 0) => Array.from({ length: n }, (_, i) => tab(`${prefix}${i + 1}`, 'today:home', `https://e/${prefix}${i + 1}`, `${prefix}${i + 1}`, posOf(pos0 + i)));
  const join = (split, prefix, n) => Array.from({ length: n }, (_, i) => move(`${prefix}${i + 1}`, split, posOf(i)));
  const ids = (prefix, n) => Array.from({ length: n }, (_, i) => `${prefix}${i + 1}`);
  out.push(run('open-tabs-split-destinations', 'The destination of a held tab is judged by where its split sits, not by what the split holds. A move of an open tab into a split under Today is BAD_PARENT_TYPE (a split\'s tabs are shared), full or not; an open tab created or moved with `hold` into any split is BAD_PARENT_TYPE too, **before** the split\'s room is looked at (a full split under Today, or a full archived split, is BAD_PARENT_TYPE, never SPLIT_FULL). An archived split whose members are tabs accepts the device\'s own open tab: it becomes a plain member there and loses `held`.', [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [
      ...members('a', 2, 0), splitOf('arch', 'today:home', ids('a', 2), [1, 1], 'c'), ...join('arch', 'a', 2), move('arch', 'archive:home', 'a'),
      ...members('f', 4, 4), splitOf('full', 'today:home', ids('f', 4), [1, 1, 1, 1], 'd'), ...join('full', 'f', 4),
      ...members('g', 4, 8), splitOf('fullarch', 'today:home', ids('g', 4), [1, 1, 1, 1], 'e'), ...join('fullarch', 'g', 4), move('fullarch', 'archive:home', 'b'),
      ...members('s', 2, 12), splitOf('open-split', 'today:home', ids('s', 2), [1, 1], 'f'), ...join('open-split', 's', 2),
      open('mine1', 'today:home', 'https://e/mine1', 'Mine 1', 'm'), open('mine2', 'today:home', 'https://e/mine2', 'Mine 2', 'n'), open('mine3', 'today:home', 'https://e/mine3', 'Mine 3', 'o')], 2)),
    c(3, DESKTOP, 2, timed('c3', [
      move('mine1', 'arch', 'c'),                                                             // an archived split of tabs: allowed, mine1 is a plain tab there
      move('mine2', 'open-split', 'c'), move('mine2', 'full', 'e'),                           // a split under Today, with room and without: BAD_PARENT_TYPE
      { ...move('mine2', 'open-split', 'c'), hold: true }, { ...move('mine2', 'full', 'e'), hold: true }, { ...move('mine2', 'arch', 'd'), hold: true },
      open('h-open', 'open-split', 'https://e/h1', 'H1', 'd'), open('h-full', 'full', 'https://e/h2', 'H2', 'e'), open('h-arch', 'arch', 'https://e/h3', 'H3', 'f'),
      open('h-fullarch', 'fullarch', 'https://e/h4', 'H4', 'g'),                              // BAD_PARENT_TYPE, never SPLIT_FULL
      move('mine3', 'fullarch', 'h'),                                                         // a full archived split: SPLIT_FULL (not a hold, the split has no room)
      move('mine2', 'archive:home', 'z')], 3)),
  ]));

  // Limits: 200 open tabs per device in one Space, 500 per device in all; another device is counted on its own.
  const many = (prefix, parent, from, count) => Array.from({ length: count }, (_, i) => open(`${prefix}${from + i}`, parent, `https://e/${prefix}${from + i}`, '', posOf(from + i)));
  out.push(run('open-tabs-count-limits', `A device has at most ${LIMITS.heldPerSpace} open tabs in one Space and ${LIMITS.heldPerDevice} in all: the one past either is OPEN_TABS_FULL (a create, a move into a full Space, a pin unpinned with \`hold\`), whatever room the other Spaces or the other devices have. Its own tab.forget clears them, with no tombstones.`, [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [...many('h', 'today:home', 0, LIMITS.heldPerSpace + 1)], 2)),
    c(3, PHONE, 1, timed('c3', [open('phone-1', 'today:home', 'https://e/phone-1', 'The phone counts on its own', 'a')], 3)),
    c(4, DESKTOP, 2, timed('c4', [...many('w', 'today:work', 0, LIMITS.heldPerSpace)], 4)),
    c(5, DESKTOP, 4, timed('c5', [...many('k', 'today:play', 0, LIMITS.heldPerDevice - 2 * LIMITS.heldPerSpace), open('k-over', 'today:play', 'https://e/k-over', '', 'zz1'),
      pin('pinned', 'play', 'https://e/pinned', 'A pin', 'a'), pin('pinned2', 'play', 'https://e/pinned2', 'Another pin', 'b')], 5)),
    c(6, DESKTOP, 5, timed('c6', [{ op: 'tab.close', id: 'w0' }, { ...move('pinned', 'today:play', 'zz2'), hold: true }, move('w1', 'today:home', 'zz1'), open('k-room', 'today:play', 'https://e/k-room', '', 'zz3'),
      { ...move('pinned2', 'today:play', 'zz4'), hold: true }, move('pinned2', 'today:play', 'zz5')], 6)),
    c(7, DESKTOP, 6, timed('c7', [{ op: 'tab.forget', device: DESKTOP }], 7)),
  ]));

  // Bytes: 256 KiB of node bytes per device. Pages with the longest address and title fill it.
  const long = (n) => ({ url: 'https://e/' + String(n).padStart(4, '0') + '/' + 'x'.repeat(LIMITS.url - 15), title: 't'.repeat(LIMITS.title) });
  const big = (id, n, pos) => ({ ...open(id, 'today:home', long(n).url, long(n).title, pos) });
  const bigBytes = nodeBytes({ id: 'b00', type: 'tab', parent: 'today:home', pos: posOf(0), content: long(0), held: { device: DESKTOP, at: at(2) } });
  const fit = Math.floor(LIMITS.heldBytesPerDevice / bigBytes);
  const bytesCommands = [];
  let seq = 2;
  for (let i = 0; i <= fit; i += 5) {
    const ops = [];
    for (let j = i; j < Math.min(i + 5, fit + 1); j++) ops.push(big('b' + String(j).padStart(2, '0'), j, posOf(j)));
    bytesCommands.push(c(seq, DESKTOP, seq - 1, timed('c' + seq, ops, seq))); seq++;
  }
  bytesCommands.push(c(seq, DESKTOP, seq - 1, timed('c' + seq, [open('small', 'today:home', 'https://e/small', 'Small', 'zz1'), setContent('small', long(99).url, long(99).title), setContent('b01', 'https://e/shorter', 'Shorter'), { op: 'tab.close', id: 'b00' }], seq))); seq++;
  bytesCommands.push(c(seq, DESKTOP, seq - 1, timed('c' + seq, [{ op: 'tab.forget', device: DESKTOP }], seq)));
  out.push(run('open-tabs-byte-limit', `A device's open tabs take at most ${LIMITS.heldBytesPerDevice} bytes of node size (SPEC 6.8) in all: with pages of the longest address and title, about ${fit} fit; the next create is OPEN_TABS_FULL, and so is a setContent that would grow one past the limit, while one that shrinks it always applies. Each command stays under the 128 KiB command limit.`, [...base(), ...bytesCommands]));

  out.push(run('open-tabs-pin-and-unpin', 'Pinning a device\'s open tab is a move by that device that keeps the node id (Cmd+D): it becomes a pin and is no longer held, so on the other devices the grey row turns into the pin rather than appearing twice. Unpinning with `hold` makes the pin that device\'s open tab again; without `hold` it becomes a shared Today row, as before. An open tab its own device moves to the Archive, the Trash or into a split under a Space stops being held, and a shared row any device may move again.', [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [open('page', 'today:home', 'https://e/page', 'A page', 'a'), open('other', 'today:home', 'https://e/other', 'Other', 'b'), open('third', 'today:home', 'https://e/third', 'Third', 'c'),
      pin('pinned', 'home', 'https://e/pinned', 'Pinned', 'a'), pin('sa', 'home', 'https://e/sa', 'SA', 'b'), pin('sb', 'home', 'https://e/sb', 'SB', 'c'), splitOf('sp', 'home', ['sa', 'sb'], [1, 1], 'd'), move('sa', 'sp', 'a'), move('sb', 'sp', 'b'),
      pin('legacy', 'home', 'https://e/legacy', 'Unpinned the old way', 'e')], 2)),
    c(3, DESKTOP, 2, timed('c3', [move('page', 'home', 'f')], 3)),
    c(4, PHONE, 3, timed('c4', [{ ...move('pinned', 'today:home', 'a'), hold: true }, open('phone-tab', 'today:work', 'https://e/phone', 'Phone tab', 'a')], 4)),
    c(5, DESKTOP, 4, timed('c5', [{ ...move('page', 'today:home', 'd'), hold: true }, move('other', 'archive:home', 'a'), move('third', 'sp', 'c')], 5)),
    c(6, PHONE, 5, timed('c6', [move('other', 'today:home', 'z'), move('pinned', 'fav:prof', 'a'), { op: 'node.trash', id: 'phone-tab' }, move('page', 'home', 'g')], 6)),
    c(7, DESKTOP, 6, cmd('c7', [move('legacy', 'today:home', 'y')]), 2),
  ]));

  out.push(run('open-tabs-forget', 'tab.forget removes every open tab of one device, with no tombstones: what the device that revoked a phone sends for it (with the collection.delete of its label), and what a device sends for itself when it stops sharing its tabs. A late op of that device on a forgotten tab is NODE_MISSING; the device that publishes again may use the same ids. A label anyone may delete; only its device writes it.', [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [label(DESKTOP, 'Desktop'), open('d-1', 'today:home', 'https://e/d1', 'D1', 'a')], 2)),
    c(3, PHONE, 1, timed('c3', [label(PHONE, 'iPhone'), open('p-1', 'today:home', 'https://e/p1', 'P1', 'a'), open('p-2', 'today:work', 'https://e/p2', 'P2', 'a')], 3)),
    c(4, PHONE2, 1, timed('c4', [label(PHONE2, 'Old phone'), open('q-1', 'today:home', 'https://e/q1', 'Q1', 'b')], 4)),
    c(5, DESKTOP, 4, timed('c5', [{ op: 'tab.forget', device: PHONE2 }, { op: 'collection.delete', collection: 'devices', key: PHONE2 }, { op: 'tab.forget', device: 'never-seen' }], 5)),
    c(6, PHONE, 3, timed('c6', [{ op: 'tab.forget', device: PHONE }], 6)),
    c(7, PHONE, 3, timed('c7', [setContent('p-1', 'https://e/p1b', 'Late'), { op: 'tab.close', id: 'p-2' }], 7)),
    c(8, PHONE, 7, timed('c8', [open('p-1', 'today:home', 'https://e/p1', 'P1 again', 'a')], 8)),
  ]));

  out.push(run('open-tabs-id-removed-in-command', 'A command that removes an open tab with tab.close or tab.forget may not make a node under that id later in the same command: that create is REMOVED_IN_COMMAND, whatever it makes (a held tab again, a pin, a plain tab), and also for an id the command made itself and closed. Only a removal that happened counts: tab.close of another device\'s tab is NOT_OWNER and the id stays taken (ALREADY_EXISTS). A later command may use the id, as before, and starts from nothing. A node.purge tombstones its ids (TOMBSTONED, as ever), and in a command below version 4, where tab.close is an unknown op, nothing is removed (ALREADY_EXISTS): the older readers\' rules are unchanged.', [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [open('d-a', 'today:home', 'https://e/a', 'A', 'a'), open('d-b', 'today:home', 'https://e/b', 'B', 'b'), open('d-c', 'today:work', 'https://e/c', 'C', 'a')], 2)),
    c(3, PHONE, 1, timed('c3', [open('p-a', 'today:home', 'https://e/p', 'On the phone', 'a')], 3)),
    c(4, DESKTOP, 3, timed('c4', [{ op: 'tab.close', id: 'd-a' }, open('d-a', 'today:home', 'https://e/a2', 'A again', 'a'), pin('d-a', 'home', 'https://e/a3', 'A as a pin', 'a'), tab('d-a', 'today:work', 'https://e/a4', 'A, not held', 'a'),
      open('d-n', 'today:home', 'https://e/n', 'New', 'c'), { op: 'tab.close', id: 'd-n' }, open('d-n', 'today:home', 'https://e/n2', 'New again', 'c'),
      { op: 'tab.close', id: 'p-a' }, open('p-a', 'today:home', 'https://e/p2', 'The phone\'s id, taken', 'd'),
      { op: 'tab.forget', device: DESKTOP }, open('d-b', 'today:home', 'https://e/b2', 'B again', 'b'), open('d-c', 'today:work', 'https://e/c2', 'C again', 'a'), open('fresh', 'today:home', 'https://e/f', 'A different id', 'e')], 4)),
    c(5, DESKTOP, 4, timed('c5', [open('d-a', 'today:home', 'https://e/a5', 'A, made again by a later command', 'a'), open('d-b', 'today:home', 'https://e/b3', 'B, made again by a later command', 'b')], 5)),
    c(6, DESKTOP, 5, timed('c6', [pin('pp', 'home', 'https://e/pp', 'A pin', 'f')], 6)),
    c(7, DESKTOP, 6, timed('c7', [{ op: 'node.trash', id: 'pp' }, { op: 'node.purge', id: 'pp' }, pin('pp', 'home', 'https://e/pp2', 'A pin, again', 'f')], 7)),
    c(8, DESKTOP, 7, timed('c8', [{ op: 'tab.close', id: 'd-a' }, tab('d-a', 'today:home', 'https://e/a6', 'In a version-3 command', 'a')], 8), 3),
  ]));

  out.push(run('open-tabs-in-older-commands', 'Inside a command whose minReaderVersion is below 4 the new ops are what a version-3 reader makes of them, so every replica applies the same: `hold` makes a create or move INVALID_OP, tab.close and tab.forget are UNKNOWN_OP, a `devices` put or delete is INVALID_OP. A version-4 reader still refuses another device\'s write to an open tab in such a command (only a version-4 replica ever holds one).', [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [open('d-a', 'today:home', 'https://e/a', 'A', 'a')], 2)),
    c(3, DESKTOP, 2, timed('c3', [open('v3-open', 'today:home', 'https://e/v3', 'V3', 'b'), { ...move('d-a', 'today:work', 'a'), hold: true }, { op: 'tab.close', id: 'd-a' }, { op: 'tab.forget', device: DESKTOP },
      label(DESKTOP, 'Desktop'), { op: 'collection.delete', collection: 'devices', key: DESKTOP }], 3), 3),
    c(4, DESKTOP, 3, timed('c4', [open('v2-open', 'today:home', 'https://e/v2', 'V2', 'c'), { op: 'tab.close', id: 'd-a' }], 4), 2),
    c(5, PHONE, 4, timed('c5', [setContent('d-a', 'https://e/x', 'X'), move('d-a', 'archive:home', 'a')], 5), 3),
  ]));

  // Snapshot equivalence with open tabs: a snapshot carries them (and the labels); the tail closes, forgets and pins them.
  const history = [
    ...base(),
    c(2, DESKTOP, 1, timed('c2', [label(DESKTOP, 'Desktop'), open('d-1', 'today:home', 'https://e/d1', 'D1', 'a'), open('d-2', 'today:home', 'https://e/d2', 'D2', 'b')], 2)),
    c(3, PHONE, 1, timed('c3', [label(PHONE, 'iPhone'), open('p-1', 'today:home', 'https://e/p1', 'P1', 'a')], 3)),
    c(4, DESKTOP, 3, timed('c4', [{ op: 'tab.close', id: 'd-1' }, move('d-2', 'home', 'a')], 4)),
    c(5, PHONE, 4, timed('c5', [{ op: 'tab.forget', device: PHONE }, { op: 'collection.delete', collection: 'devices', key: PHONE }], 5)),
    c(6, DESKTOP, 5, timed('c6', [{ ...move('d-2', 'today:work', 'a'), hold: true }, open('d-1', 'today:home', 'https://e/d1', 'D1 again', 'a')], 6)),
  ];
  const upTo = 3;
  const snap = newState();
  for (const e of history.filter((h) => h.seq <= upTo)) applyCommand(snap, e.command, { seq: e.seq, device: e.device, baseSeq: e.baseSeq, minReaderVersion: e.minReaderVersion });
  const sc = run('open-tabs-snapshot-plus-tail', `A snapshot at seq ${upTo} holds open tabs (with their held group) and device labels; bootstrapping from it and replaying the tail gives the state a full replay gives.`, history.filter((h) => h.seq > upTo), { initial: { upTo, state: serializeState(snap) } });
  sc.fullReplayHash = (() => { const s = newState(); for (const e of history) applyCommand(s, e.command, { seq: e.seq, device: e.device, baseSeq: e.baseSeq, minReaderVersion: e.minReaderVersion }); return stateHash(s); })();
  out.push(sc);
  return out;
}

// A phone's replica: it publishes its own open tabs, sees the desktop's, and its own come back from the Hub (the echo) without changing what it shows.
function rebaseScenario() {
  const steps = [];
  const rep = new Replica(PHONE, null, { allowOpened: true });
  const record = (event, detail) => steps.push({ event, ...detail, viewHash: stateHash(rep.view()), confirmedHash: stateHash(rep.confirmed), cursor: rep.cursor, pending: rep.pending.map((p) => p.command.id) });
  const remote = (entries) => { rep.remote(entries); record('remote', { entries }); };
  const local = (command) => { rep.local(command); record('local', { command }); };
  remote([...base(), c(2, DESKTOP, 1, timed('d2', [label(DESKTOP, 'Desktop'), open('d-1', 'today:home', 'https://e/d1', 'D1', 'a'), open('d-2', 'today:home', 'https://e/d2', 'D2', 'b')], 2))]);
  const l1 = timed('l1', [label(PHONE, 'iPhone'), open('p-1', 'today:home', 'https://e/p1', 'Opened on the phone', 'a')], 3);
  const l2 = timed('l2', [setContent('p-1', 'https://e/p1/next', 'Navigated on the phone')], 4);
  const l3 = timed('l3', [{ op: 'tab.close', id: 'd-1' }], 5); // a phone never closes the desktop's tab: a no-op now and when ordered
  local(l1); local(l2); local(l3);
  remote([c(3, DESKTOP, 2, timed('d3', [{ op: 'tab.close', id: 'd-2' }, open('d-3', 'today:home', 'https://e/d3', 'D3', 'c')], 6))]);
  remote([c(4, PHONE, 2, l1), c(5, PHONE, 2, l2)]);
  remote([c(6, PHONE, 2, l3)]);
  return steps;
}

export function openTabs() {
  const desktop = key('desktop');
  const K = vaultKey(1);
  const st = newState();
  const setup = [
    { seq: 1, command: cmd('cmd-ot-1', [profile('prof'), space('home', 'prof', 'Home')]) },
    { seq: 2, command: timed('cmd-ot-2', [label(desktop.device, 'Desktop', 'macos'), open('ot-1', 'today:home', 'https://example.com/open', 'Open on the desktop', 'a')], 2) },
  ];
  const sealed = setup.map((e, i) => sealCommand({ vaultKey: K, vault: VAULT, device: desktop.device, key: desktop, deviceSeq: i + 1, keyEpoch: 1, baseSeq: i, minReaderVersion: 2, command: e.command, nonce: fixedNonce('open-tabs:' + e.command.id) }));
  for (const [i, e] of setup.entries()) applyCommand(st, e.command, { seq: e.seq, device: desktop.device, baseSeq: i, minReaderVersion: sealed[i].minReaderVersion });
  const firstOnly = newState();
  applyCommand(firstOnly, setup[0].command, { seq: 1, device: desktop.device, baseSeq: 0, minReaderVersion: sealed[0].minReaderVersion });
  const params = { vaultKey: K, vault: VAULT, device: desktop.device, key: desktop, upTo: 2, keyEpoch: 1, membershipIndex: 1, deviceSeqs: { [desktop.device]: 2 }, state: serializeState(st) };
  const raised = sealSnapshot({ ...params, minReaderVersion: 2, nonce: fixedNonce('open-tabs:snap-raised') });
  const understated = sealSnapshot({ ...params, minReaderVersion: 3, unchecked: true, nonce: fixedNonce('open-tabs:snap-under') });
  // an empty `devices` collection: the key alone is what a version-3 reader cannot take, so a state that has it says 4 (and a snapshot that says less is refused)
  const emptyDevices = { ...serializeState(firstOnly), collections: { devices: {} } };
  const emptyParams = { ...params, upTo: 1, deviceSeqs: { [desktop.device]: 1 }, state: emptyDevices };
  const emptyRaised = sealSnapshot({ ...emptyParams, minReaderVersion: 2, nonce: fixedNonce('open-tabs:snap-empty-raised') });
  const emptyUnder = sealSnapshot({ ...emptyParams, minReaderVersion: 3, unchecked: true, nonce: fixedNonce('open-tabs:snap-empty-under') });
  // the older reader's view of the same journal: it stops at the first command that needs version 4
  for (const env of sealed) openCommand({ vaultKey: K, envelope: env, readerVersion: 4 });
  const pinNode = (id, parent) => ({ id, type: 'pin', parent, pos: 'i', content: { url: 'https://e/', title: 't' } });
  const tabNode = (id, parent, held) => ({ id, type: 'tab', parent, pos: 'i', content: { url: 'https://e/', title: 't' }, ...(held ? { held } : {}) });
  const stateWith = (nodes, collections = {}) => ({ v: 2, nodes: [{ id: 'prof', type: 'profile', parent: 'root', pos: 'i', meta: { name: 'P' } }, { id: 'home', type: 'space', parent: 'prof', pos: 'i', meta: { name: 'H' } }, ...nodes].sort((a, b) => (a.id < b.id ? -1 : 1)), collections, tombstones: [] });
  const crowd = (n, parent) => Array.from({ length: n }, (_, i) => tabNode('t' + String(i).padStart(3, '0'), parent, { device: 'd' }));
  return {
    description: 'Each device\'s open tabs (SPEC 6.10, reader version 4). `scenarios` have the format of reducer.json: apply each command to `initial` (empty when null) with its seq, device, baseSeq and minReaderVersion; compare checkpoints, expect.state, expect.stateHash and expect.conflicts. `rebase` has the format of rebase.json (entries carry minReaderVersion). `olderReader`: the same two sealed commands opened by a version-3 and a version-4 reader. `snapshots`: a snapshot of a state with open tabs says minReaderVersion 4 however it was asked to be sealed; one that says less is BAD_SNAPSHOT when opened; `emptyDevices` is the same for a state whose `devices` collection is present but empty (the key alone needs 4). `states`: serialized states that validateSerializedState accepts or refuses (BAD_SNAPSHOT).',
    limits: { heldPerSpace: LIMITS.heldPerSpace, heldPerDevice: LIMITS.heldPerDevice, heldBytesPerDevice: LIMITS.heldBytesPerDevice, deviceName: LIMITS.deviceName },
    scenarios: scenarios(),
    rebase: { name: 'phone-publishes-and-sees-the-echo', device: PHONE, steps: rebaseScenario() },
    olderReader: {
      vaultKey: hexOf(K), entries: sealed.map((envelope, i) => ({ seq: i + 1, kind: 'op', envelope })),
      readers: [
        { readerVersion: 3, expect: { cursor: 1, blocked: { seq: 2, code: 'UPDATE_REQUIRED' }, stateHash: stateHash(firstOnly) } },
        { readerVersion: 4, expect: { cursor: 2, blocked: null, stateHash: stateHash(st) } },
      ],
    },
    snapshots: { vaultKey: hexOf(K), raised: { snapshot: raised, minReaderVersion: 4, olderReader: { readerVersion: 3, expect: 'UPDATE_REQUIRED' } }, understated: { snapshot: understated, expect: 'BAD_SNAPSHOT' },
      emptyDevices: { raised: { snapshot: emptyRaised, minReaderVersion: 4, olderReader: { readerVersion: 3, expect: 'UPDATE_REQUIRED' } }, understated: { snapshot: emptyUnder, expect: 'BAD_SNAPSHOT' } } },
    states: {
      valid: [
        { name: 'open tabs of two devices and their labels', state: stateWith([tabNode('a', 'today:home', { device: 'd1', at: 5 }), tabNode('b', 'today:home', { device: 'd2' })], { devices: { d1: { value: { name: 'Desktop', platform: 'macos' } } } }) },
        { name: 'exactly the per-Space limit', state: stateWith(crowd(LIMITS.heldPerSpace, 'today:home')) },
      ],
      invalid: [
        { name: 'held on a pin', state: stateWith([{ ...pinNode('a', 'home'), held: { device: 'd' } }]) },
        { name: 'held on a tab in the Archive', state: stateWith([tabNode('a', 'archive:home', { device: 'd' })]) },
        { name: 'held with no device', state: stateWith([tabNode('a', 'today:home', { at: 1 })]) },
        { name: 'held with another field', state: stateWith([tabNode('a', 'today:home', { device: 'd', name: 'x' })]) },
        { name: 'held with a negative time', state: stateWith([tabNode('a', 'today:home', { device: 'd', at: -1 })]) },
        { name: 'one past the per-Space limit', state: stateWith(crowd(LIMITS.heldPerSpace + 1, 'today:home')) },
        { name: 'a device label without a name', state: stateWith([], { devices: { d1: { value: { platform: 'ios' } } } }) },
        { name: 'a device label with a scope', state: stateWith([], { devices: { d1: { value: { name: 'iPhone' }, scope: 'all' } } }) },
      ],
    },
  };
}
