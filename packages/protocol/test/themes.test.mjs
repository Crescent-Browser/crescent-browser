import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { check } from '../src/schemas.mjs';
import { readThemeRecords, themeContentProblem, themeDeleteCommand, themeHash, themeOpsAllowed, themePayload, themePutCommand, themeRecords } from '../src/themes.mjs';
import { themeRecords as vectorsNow } from '../scripts/vectors/themes.mjs';
import { applyCommand, loadState, newState, serializeState } from '../src/model.mjs';
import { encode } from '../src/cjson.mjs';
import { vectors } from './helpers.mjs';

const v = vectors('theme-records.json');

test('theme vectors: the file is what the generator writes', () => {
  const text = JSON.stringify({ protocol: v.protocol, ...vectorsNow() }, null, 1) + '\n';
  assert.equal(readFileSync(new URL('../vectors/theme-records.json', import.meta.url), 'utf8'), text);
});

test('theme vectors: payload, hash, records, command and round trip', () => {
  assert.ok(v.themes.some((t) => t.records[`theme.${t.id}`].parts > 2), 'one theme in several parts');
  for (const t of v.themes) {
    assert.equal(themeContentProblem(t.content), null, t.name);
    assert.equal(themePayload(t.content), t.payload, t.name);
    assert.equal(themeHash(t.content), t.hash, t.name);
    assert.deepEqual(themeRecords(t.id, t.content), t.records, t.name);
    assert.deepEqual(themePutCommand(t.id, t.content), t.command, t.name);
    assert.deepEqual(check('command.json', { v: 2, id: 'c', cause: 'c', ...t.command }), [], t.name);
    const read = readThemeRecords(t.records)[t.id];
    assert.equal(read.kind, 'live', t.name);
    assert.deepEqual(read.content, t.content, t.name);
  }
  assert.deepEqual(themePutCommand(v.rewrite.id, v.rewrite.content, v.rewrite.present), v.rewrite.command);
  assert.deepEqual(themeDeleteCommand(v.tombstone.id, v.tombstone.hash, v.tombstone.present), v.tombstone.command);
});

test('theme vectors: what a reader makes of records', () => {
  for (const r of v.reads) assert.deepEqual(readThemeRecords(r.records), r.expect, r.name);
  const kind = (name) => Object.values(v.reads.find((r) => r.name === name).expect)[0]?.kind;
  assert.equal(kind('a wrong hash'), 'broken');
  assert.equal(kind('a missing part'), 'broken');
  assert.equal(kind('an unknown member in the head'), 'broken');
  assert.equal(kind('an unknown member in the payload'), 'broken');
  assert.equal(kind('over the payload limit, honestly declared'), 'broken');
  assert.equal(kind('a later version is kept as it is'), 'newer');
  assert.equal(kind('a reserved id is not read'), undefined);
  assert.equal(kind('a bad id is not read'), undefined);
});

test('theme vectors: what a joined desktop may send', () => {
  for (const c of v.ops.allowed) assert.equal(themeOpsAllowed(c.ops), true, c.name);
  for (const c of v.ops.refused) assert.equal(themeOpsAllowed(c.ops), false, c.name);
});

test('theme records: a snapshot and the tail give the records a full replay gives', () => {
  const long = v.themes.find((t) => t.name === 'several parts').content;
  const short = v.themes.find((t) => t.id === 'paper').content;
  const commands = [themePutCommand('a', long), themePutCommand('b', short), themePutCommand('a', short, [0, 1, 2]), themeDeleteCommand('b', themeHash(short), [0]), themePutCommand('b', long, [])]
    .map((c, i) => ({ v: 2, id: `c${i}`, cause: `c${i}`, ...c }));
  const apply = (state, from) => commands.slice(from).forEach((c, i) => applyCommand(state, c, { seq: from + i + 1, device: 'd' }));
  const full = newState();
  apply(full, 0);
  for (let cut = 0; cut <= commands.length; cut++) {
    const head = newState();
    commands.slice(0, cut).forEach((c, i) => applyCommand(head, c, { seq: i + 1, device: 'd' }));
    const loaded = loadState(serializeState(head), cut);
    apply(loaded, cut);
    assert.equal(encode(serializeState(loaded).collections), encode(serializeState(full).collections), `cut at ${cut}`);
  }
});
