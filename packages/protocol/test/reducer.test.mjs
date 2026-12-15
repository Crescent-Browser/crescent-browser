import test from 'node:test';
import assert from 'node:assert/strict';
import { applyCommand, newState, serializeState, stateHash, Replica, loadState, children, validateCommand, validateSerializedState, LIMITS, measure } from '../src/model.mjs';
import { encode } from '../src/cjson.mjs';
import { vectors } from './helpers.mjs';

const run = (s) => {
  const state = s.initial ? loadState(s.initial.state, s.initial.upTo) : newState();
  const hashes = [];
  for (const c of s.commands) { applyCommand(state, c.command, { seq: c.seq, device: c.device, baseSeq: c.baseSeq, minReaderVersion: c.minReaderVersion ?? 2 }); hashes.push({ seq: c.seq, stateHash: stateHash(state) }); }
  return { state, hashes };
};
test('reducer vectors: state, hash, checkpoints and conflict log', () => {
  for (const s of vectors('reducer.json').scenarios) {
    const { state, hashes } = run(s);
    assert.deepEqual(serializeState(state), s.expect.state, s.name);
    assert.equal(stateHash(state), s.expect.stateHash, s.name);
    assert.deepEqual(hashes, s.checkpoints, `${s.name}: checkpoints`);
    assert.deepEqual(state.conflicts.map(({ seq, command, op, code, ...rest }) => ({ seq, command, op, code, ...rest })), s.expect.conflicts, `${s.name}: conflicts`);
    assert.equal(encode(serializeState(state)).includes('"_w"'), false);
  }
});
test('snapshot plus tail equals full replay', () => {
  const s = vectors('reducer.json').scenarios.find((x) => x.name === 'snapshot-plus-tail-equals-replay');
  assert.equal(stateHash(run(s).state), s.fullReplayHash);
});
test('rebase vectors: confirmed state, pending queue, view', () => {
  const v = vectors('rebase.json');
  assert.ok(v.scenarios.length >= 2);
  for (const sc of v.scenarios) {
    const rep = new Replica(sc.device, null, { allowOpened: true });
    for (const step of sc.steps) {
      if (step.event === 'remote') rep.remote(step.entries);
      else rep.local(step.command);
      assert.equal(stateHash(rep.confirmed), step.confirmedHash, `${sc.name} ${step.event} confirmed`);
      assert.equal(stateHash(rep.view()), step.viewHash, `${sc.name} ${step.event} view`);
      assert.equal(rep.cursor, step.cursor);
      assert.deepEqual(rep.pending.map((p) => p.command.id), step.pending);
    }
    const last = sc.steps.at(-1);
    assert.equal(last.viewHash, last.confirmedHash, `${sc.name}: once everything is confirmed the view is the confirmed state`);
  }
});
test('replica: a gap in the journal numbers is an error, membership entries are consumed in order', () => {
  const rep = new Replica('phone', null, { onMember: () => {} });
  assert.throws(() => rep.remote([{ seq: 2, kind: 'member', record: {} }]), /gap/);
  rep.remote([{ seq: 1, kind: 'member', record: {} }, { seq: 2, kind: 'member', record: {} }]);
  assert.equal(rep.cursor, 2);
  rep.remote([{ seq: 2, kind: 'member', record: {} }]); // a repeat is ignored
  assert.equal(rep.cursor, 2);
});

// Property test: whatever sequence of (possibly invalid) commands the Hub orders, the tree stays a tree.
function invariants(state) {
  for (const n of state.nodes.values()) {
    if (n.parent !== 'root' && n.parent !== 'trash') {
      const m = /^(today|fav|archive):(.+)$/.exec(n.parent);
      assert.ok(state.nodes.has(m ? m[2] : n.parent), `${n.id} has a parent`);
    }
    let at = n, hops = 0;
    while (at && hops++ < 100) {
      const m = /^(today|fav|archive):(.+)$/.exec(at.parent);
      const up = state.nodes.get(m ? m[2] : at.parent);
      assert.notEqual(up?.id, n.id, `${n.id} is not its own ancestor`);
      at = up;
    }
    assert.ok(hops < 100, 'no cycle');
    assert.ok(!['root', 'trash'].includes(n.id), 'no node is named like a container');
    if (n.type === 'split' && n.parent !== 'trash') {
      const mem = children(state, n.id);
      const kind = /^today:/.test(n.parent) ? 'tab' : /^(archive):/.test(n.parent) ? null : 'pin';
      if (kind) for (const m of mem) assert.equal(m.type, kind, `split ${n.id} under ${n.parent} holds ${kind}s`);
      assert.equal(new Set(n.layout.children).size, n.layout.children.length, 'each member once');
      assert.ok(mem.length >= 2 && mem.length <= 4, `split ${n.id} has 2..4 members`);
      const leaves = (b) => b.children.flatMap((c) => (typeof c === 'string' ? [c] : leaves(c)));
      assert.deepEqual(leaves(n.layout).sort(), mem.map((x) => x.id).sort(), 'the tree holds each member exactly once');
      const branches = (b, root) => { assert.equal(b.ratios.length, b.children.length); assert.equal(b.ratios.reduce((x, y) => x + y, 0), 10000); if (!root) assert.ok(b.children.length >= 2, 'a nested branch has two or more children'); for (const c of b.children) if (typeof c !== 'string') branches(c, false); };
      branches(n.layout, true);
      assert.ok(leaves(n.layout).includes(n.layout.focus));
    }
  }
  for (const id of state.tombstones) assert.ok(!state.nodes.has(id), `${id} is not both tombstoned and present`);
}
test('property: random command sequences keep the tree valid and replicas identical', () => {
  let seed = 7;
  const rnd = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; };
  const ids = ['prof', 'sp1', 'sp2', 'f1', 'f2', 'f3', 'p1', 'p2', 'p3', 'p4', 'p5', 't1', 't2', 't3', 's1', 's2', ...Array.from({ length: 40 }, (_, i) => 'x' + i)];
  const doomable = ids.filter((id) => !['prof', 'sp1', 'sp2'].includes(id));
  const parents = ['root', 'trash', 'prof', 'sp1', 'sp2', 'f1', 'f2', 'f3', 's1', 's2', 'today:sp1', 'today:sp2', 'fav:prof', 'archive:sp1', 'p1', 'nope'];
  const types = ['profile', 'space', 'folder', 'pin', 'tab', 'split'];
  const poses = ['a', 'b', 'c', 'i', 'j', 'k', 'z'];
  const pick = (a) => a[rnd(a.length)];
  const randomOp = () => {
    const t = rnd(9);
    if (t === 0 || t === 1) { const type = pick(types); const o = { op: 'node.create', id: pick(ids), type, parent: pick(parents), pos: pick(poses) };
      if (['profile', 'space', 'folder'].includes(type)) o.meta = { name: 'n' + rnd(5) };
      if (type === 'pin' || type === 'tab') o.content = { url: 'https://e/' + rnd(5), title: 't' };
      if (type === 'split') o.layout = { orientation: 'horizontal', children: [pick(ids), pick(ids)], ratios: [rnd(3), rnd(3)], focus: null };
      return o; }
    if (t === 2 || t === 3 || t === 4) return { op: 'node.move', id: pick(ids), parent: pick(parents), pos: pick(poses) };
    if (t === 5) return { op: 'node.trash', id: pick(doomable) };
    if (t === 6 && rnd(4) === 0) return { op: 'node.purge', id: pick(doomable) };
    if (t === 7) return { op: 'node.setMeta', id: pick(ids), meta: { name: 'm' + rnd(9) } };
    const nested = rnd(3) === 0 ? { orientation: pick(['horizontal', 'vertical']), children: [pick(ids), pick(ids)], ratios: [rnd(5), rnd(5)] } : pick(ids);
    return { op: 'split.setLayout', id: pick(ids), layout: { orientation: pick(['horizontal', 'vertical']), children: [pick(ids), nested, pick(ids)], ratios: [rnd(5), rnd(5), rnd(5)], focus: pick(ids) } };
  };
  const a = newState(), b = newState();
  const log = [];
  const seed0 = { v: 2, id: 'seed', actor: { type: 'import' }, cause: 'seed', ops: [
    { op: 'node.create', id: 'prof', type: 'profile', parent: 'root', pos: 'i', meta: { name: 'P' } },
    { op: 'node.create', id: 'sp1', type: 'space', parent: 'prof', pos: 'a', meta: { name: 'One' } },
    { op: 'node.create', id: 'sp2', type: 'space', parent: 'prof', pos: 'b', meta: { name: 'Two' } },
    ...['f1', 'f2', 'f3'].map((id, i) => ({ op: 'node.create', id, type: 'folder', parent: 'sp1', pos: 'abc'[i], meta: { name: id } })),
    ...['p1', 'p2', 'p3', 'p4', 'p5'].map((id, i) => ({ op: 'node.create', id, type: 'pin', parent: 'sp1', pos: 'abcde'[i], content: { url: 'https://e/' + id, title: id } })),
    ...['t1', 't2', 't3'].map((id, i) => ({ op: 'node.create', id, type: 'tab', parent: 'today:sp1', pos: 'abc'[i], content: { url: 'https://e/' + id, title: id } })),
  ] };
  log.push(seed0);
  let peak = 0, liveSplits = 0;
  applyCommand(a, seed0, { seq: 1, device: 'd0', baseSeq: 0 });
  for (let seq = 2; seq <= 6000; seq++) {
    const buildSplit = () => {
      const id = pick(['s1', 's2', 'x1', 'x2', 'x3']);
      const pool = rnd(2) ? ['p1', 'p2', 'p3', 'p4', 'p5'] : ['t1', 't2', 't3', 'x4', 'x5'];
      const members = [pick(pool), pick(pool), pick(pool)].slice(0, 2 + rnd(2));
      return [{ op: 'node.create', id, type: 'split', parent: pick(['sp1', 'f1', 'today:sp1']), pos: pick(poses), layout: { orientation: 'horizontal', children: members, ratios: [1, 2, 3], focus: null } },
        ...members.map((m, i) => ({ op: 'node.move', id: m, parent: id, pos: 'abc'[i] }))];
    };
    const command = { v: 2, id: 'c' + seq, actor: { type: 'user' }, cause: 'x' + seq, ops: rnd(5) === 0 ? buildSplit() : Array.from({ length: 1 + rnd(4) }, randomOp) };
    assert.ok(validateCommand(command));
    log.push(command);
    applyCommand(a, command, { seq, device: 'd' + rnd(3), baseSeq: rnd(seq) });
    peak = Math.max(peak, a.nodes.size);
    if ([...a.nodes.values()].some((n) => n.type === 'split' && n.parent !== 'trash')) liveSplits++;
    if (seq % 250 === 0) invariants(a);
  }
  invariants(a);
  // A second replica applying the same log (as another device would) reaches the same state.
  log.forEach((command, i) => applyCommand(b, command, { seq: i + 1, device: 'x', baseSeq: 0, track: false }));
  assert.equal(stateHash(a), stateHash(b));
  // The run must have exercised the rules, not merely been refused: count what the conflict log saw.
  const codes = {};
  for (const c of a.conflicts) codes[c.code] = (codes[c.code] ?? 0) + 1;
  assert.ok(peak >= 14, `tree had substance (peak ${peak} nodes)`);
  assert.ok(liveSplits >= 20, `splits were exercised (${liveSplits} commands ended with one)`);
  assert.ok(a.tombstones.size >= 1, 'some purges applied');
  assert.ok(Object.keys(codes).length >= 5, `varied outcomes ${JSON.stringify(codes)}`);
});

test('the state budget: an op that would pass it is refused with STATE_FULL, the same on every replica, and the accounting is incremental', () => {
  const state = newState();
  const c0 = { v: 2, id: 'c0', actor: { type: 'user' }, cause: 'c0', ops: [{ op: 'node.create', id: 'prof', type: 'profile', parent: 'root', pos: 'i', meta: { name: 'P' } }, { op: 'node.create', id: 'home', type: 'space', parent: 'prof', pos: 'i', meta: { name: 'H' } }] };
  applyCommand(state, c0, { seq: 1, device: 'd' });
  const url = 'https://example.com/' + 'x'.repeat(8000);
  let seq = 1, full = 0;
  for (let i = 0; i < 2200 && !full; i++) {
    const c = { v: 2, id: 'p' + i, actor: { type: 'import' }, cause: 'p' + i, ops: [{ op: 'node.create', id: 'pin' + i, type: 'pin', parent: 'home', pos: 'i', content: { url, title: 't' } }] };
    applyCommand(state, c, { seq: ++seq, device: 'd' });
    if (state.conflicts.at(-1)?.code === 'STATE_FULL') full = i;
  }
  assert.ok(full > 1500 && full < 2100, `refused after ${full} pages of 8 KB`);
  assert.ok(state.bytes <= LIMITS.stateBudget);
  const exact = state.bytes;
  assert.equal(measure(loadState(serializeState(state), seq)).bytes, exact, 'incremental accounting equals a fresh measure');
  assert.ok(Buffer.byteLength(JSON.stringify(serializeState(state))) < state.bytes, 'the estimate is an upper bound of the serialized state');
  // shrinking is never refused: trash, purge, and small edits still work
  applyCommand(state, { v: 2, id: 'x1', actor: { type: 'user' }, cause: 'x1', ops: [{ op: 'node.trash', id: 'pin0' }, { op: 'node.purge', id: 'pin0' }] }, { seq: ++seq, device: 'd' });
  assert.ok(state.bytes < exact);
});
test('a folder tree may be as deep as it likes but never loops; the check is linear', () => {
  const nested = (depth, loop) => {
    const ids = Array.from({ length: depth }, (_, i) => 'f' + String(i).padStart(5, '0'));
    const nodes = [{ id: 'prof', type: 'profile', parent: 'root', pos: 'i', meta: { name: 'P' } }, { id: 'home', type: 'space', parent: 'prof', pos: 'i', meta: { name: 'S' } }];
    ids.forEach((id, i) => nodes.push({ id, type: 'folder', parent: i === 0 ? (loop ? ids[depth - 1] : 'home') : ids[i - 1], pos: 'i', meta: { name: 'F' } }));
    nodes.sort((a, b) => (a.id < b.id ? -1 : 1));
    return { v: 2, nodes, collections: {}, tombstones: [] };
  };
  assert.equal(loadState(nested(2500, false), 1).nodes.size, 2502);
  assert.throws(() => loadState(nested(40, true), 1), /cycle/);
  // and the reducer still refuses to move the top of a deep chain under its own bottom
  const state = loadState(nested(2500, false), 1);
  applyCommand(state, { v: 2, id: 'm1', actor: { type: 'user' }, cause: 'm1', ops: [{ op: 'node.move', id: 'f00000', parent: 'f02499', pos: 'i' }] }, { seq: 2, device: 'd', baseSeq: 1 });
  assert.equal(state.conflicts.at(-1)?.code, 'CYCLE');
});
test('state budget: a state may exceed the budget by the normalization slack and no more; ops that touch a split are refused at the budget', () => {
  const pin = (i, n) => ({ id: 'p' + String(i).padStart(6, '0'), type: 'pin', parent: 'home', pos: 'i', content: { url: 'https://example.com/' + 'a'.repeat(n), title: 'T' } });
  const build = (target) => {
    const nodes = [{ id: 'prof', type: 'profile', parent: 'root', pos: 'i', meta: { name: 'P' } }, { id: 'home', type: 'space', parent: 'prof', pos: 'i', meta: { name: 'S' } }];
    let total = 0, i = 0;
    while (total < target) { const n = pin(i++, 8000); nodes.push(n); total += nodeBytesOf(n); }
    return { v: 2, nodes, collections: {}, tombstones: [] };
  };
  const nodeBytesOf = (n) => n.id.length + n.type.length + n.parent.length + n.pos.length + 64 + encode(n.content).length;
  assert.ok(loadState(build(LIMITS.stateBudget + LIMITS.stateSlack / 2), 1).nodes.size > 2000, 'a little over the budget loads');
  assert.throws(() => loadState(build(LIMITS.stateBudget + LIMITS.stateSlack + 100000), 1), /budget/);
  // at the budget, a move into a split is refused even though it adds no bytes
  const state = loadState(build(LIMITS.stateBudget - 100000), 1);
  const mk = (id, ops) => ({ v: 2, id, actor: { type: 'user' }, cause: id, ops });
  applyCommand(state, mk('s1', [{ op: 'node.create', id: 'split1', type: 'split', parent: 'home', pos: 'm', layout: { orientation: 'horizontal', children: [], ratios: [], focus: null } },
    { op: 'node.create', id: 'sa', type: 'pin', parent: 'split1', pos: 'a', content: { url: 'https://example.com/a', title: 'A' } },
    { op: 'node.create', id: 'sb', type: 'pin', parent: 'split1', pos: 'b', content: { url: 'https://example.com/b', title: 'B' } }]), { seq: 2, device: 'd', baseSeq: 1 });
  assert.equal(state.nodes.get('split1')?.parent, 'home', 'the split holds two pages');
  state.bytes = LIMITS.stateBudget + 10;  // as if an earlier command's normalization had taken it just over
  applyCommand(state, mk('m1', [{ op: 'node.move', id: 'p000000', parent: 'split1', pos: 'i' }]), { seq: 3, device: 'd', baseSeq: 2 });
  assert.equal(state.conflicts.at(-1)?.code, 'STATE_FULL', 'a split-touching move is refused once the state is over the budget');
});
test('replica: a retried local command is not made twice; a failed membership callback leaves the entry to be retried; the reader floor follows what was applied', () => {
  const rep = new Replica('phone', null, { allowOpened: true });
  const q = { v: 2, id: 'share-1', actor: { type: 'user' }, cause: 'share-1', ops: [{ op: 'node.create', id: 'prof', type: 'profile', parent: 'root', pos: 'i', meta: { name: 'P' } }] };
  rep.local(q); rep.local(q);
  assert.equal(rep.pending.length, 1);
  rep.remote([{ seq: 1, device: 'phone', baseSeq: 0, command: q }]);
  assert.equal(rep.pending.length, 0);
  rep.local(q); // retried after it was confirmed: still not made again
  assert.equal(rep.pending.length, 0);
  let calls = 0;
  const rep2 = new Replica('phone', null, { onMember: () => { if (++calls === 1) { const e = new Error('no'); e.code = 'BAD_MEMBERSHIP'; throw e; } } });
  rep2.remote([{ seq: 1, kind: 'member', record: {} }]);
  assert.equal(rep2.cursor, 0, 'the cursor did not pass a record that was not installed');
  assert.deepEqual(rep2.blocked, { seq: 1, code: 'BAD_MEMBERSHIP' });
  // a replica blocked at an entry validates it again when it is resubmitted
  let fail = true;
  const rep4 = new Replica('phone', null, { onMember: () => { if (fail) { const e = new Error('no'); e.code = 'BAD_MEMBERSHIP'; throw e; } } });
  rep4.remote([{ seq: 1, kind: 'member', record: {} }]);
  assert.ok(rep4.blocked);
  fail = false;
  rep4.remote([{ seq: 1, kind: 'member', record: {} }]);
  assert.equal(rep4.blocked, null);
  assert.equal(rep4.cursor, 1);
  // an opened command in a journal entry skips every check: refused unless the replica was told it is replaying test input
  { const r = new Replica('phone'); r.remote([{ seq: 1, device: 'x', baseSeq: 0, command: q }]); assert.deepEqual(r.blocked, { seq: 1, code: 'BAD_ENTRY' }, 'an opened entry on a real journal stream is refused'); }
  // local ids restored after a restart keep a retry from being made twice
  const rep5 = new Replica('phone', null, { localIds: ['share-1'] });
  rep5.local(q);
  assert.equal(rep5.pending.length, 0);
  const rep3 = new Replica('phone', null, { allowOpened: true });
  rep3.remote([{ seq: 1, device: 'x', baseSeq: 0, minReaderVersion: 3, command: q }]);
  assert.equal(rep3.readerFloor, 3);
});

test('a journal entry must have the shape of one before any field is read; a membership entry needs a handler; a snapshot state must be valid state', () => {
  const rep = new Replica('phone', null, { open: () => { throw new Error('unreachable'); }, onMember: () => {} });
  rep.remote([{ seq: 1, kind: 'op' }]);
  assert.deepEqual(rep.blocked, { seq: 1, code: 'BAD_ENTRY' });
  assert.equal(rep.cursor, 0);
  const rep2 = new Replica('phone', null, { open: () => {} });
  assert.throws(() => rep2.remote([{ seq: 1, kind: 'member', record: {} }]), /onMember/);
  assert.throws(() => loadState({ v: 2 }), (e) => e.code === 'BAD_SNAPSHOT');
  assert.throws(() => validateSerializedState({ v: 2, nodes: [{ id: 'a', type: 'pin', parent: 'nowhere', pos: 'i', content: { url: 'u', title: 't' } }, { id: 'a', type: 'pin', parent: 'root', pos: 'i' }], collections: {}, tombstones: [] }), (e) => e.code === 'BAD_SNAPSHOT');
  assert.doesNotThrow(() => validateSerializedState(serializeState(newState())));
});

test('snapshot state must satisfy the reducer\'s relationships and limits, and entries need a sequence number', () => {
  const pin = (id, parent) => ({ id, type: 'pin', parent, pos: 'i', content: { url: 'u', title: 't' } });
  const folder = (id, parent) => ({ id, type: 'folder', parent, pos: 'i', meta: { name: id } });
  const space = { id: 'home', type: 'space', parent: 'prof', pos: 'i', meta: { name: 'H' } };
  const prof = { id: 'prof', type: 'profile', parent: 'root', pos: 'i', meta: { name: 'P' } };
  const state = (nodes) => ({ v: 2, nodes, collections: {}, tombstones: [] });
  assert.doesNotThrow(() => validateSerializedState(state([prof, space, folder('f', 'home'), pin('p', 'f')])));
  for (const [name, nodes] of [['a parent that does not exist', [prof, space, pin('p', 'ghost')]], ['a pin directly under a profile', [prof, pin('p', 'prof')]], ['a cycle', [prof, space, folder('a', 'b'), folder('b', 'a')]],
    ['a tab under a Space', [prof, space, { id: 't', type: 'tab', parent: 'home', pos: 'i', content: { url: 'u', title: 't' } }]]]) {
    assert.throws(() => validateSerializedState(state(nodes)), (e) => e.code === 'BAD_SNAPSHOT', name);
  }
  assert.throws(() => validateSerializedState({ ...state([prof]), collections: { settings: { k: { value: 'x'.repeat(5000) } } } }), (e) => e.code === 'BAD_SNAPSHOT', 'a collection value over its limit');
  const rep = new Replica('phone', null, { open: () => {}, onMember: () => {} });
  rep.remote([{ kind: 'op' }]);
  assert.deepEqual(rep.blocked, { seq: 1, code: 'BAD_ENTRY' });
  assert.equal(rep.cursor, 0);
});
