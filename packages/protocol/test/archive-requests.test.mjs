// Copyright 2026 Crescent Authors. MIT License.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { check } from '../src/schemas.mjs';
import { archiveAskCommand, archiveHolderStep, archiveInDate, archiveIsDead, archiveMayAsk, archiveNeverCommand, archiveOpsAllowed, archiveRequestKey, archiveUrlHash, parseArchiveKey, readArchiveRecords, readArchiveRequest } from '../src/archive-requests.mjs';
import { archiveRequests } from '../scripts/vectors/archiverequests.mjs';
import { vectors } from './helpers.mjs';

const v = vectors('archive-requests.json');

test('archive request vectors: the file is what the generator writes', () => {
  const text = JSON.stringify({ protocol: v.protocol, ...archiveRequests() }, null, 1) + '\n';
  assert.equal(readFileSync(new URL('../vectors/archive-requests.json', import.meta.url), 'utf8'), text);
});

test('archive request vectors: hashes and keys', () => {
  for (const u of v.urls) assert.equal(archiveUrlHash(u.url), u.hash);
  for (const k of v.keys) {
    assert.equal(archiveRequestKey(k.value), k.key, k.name);
    assert.deepEqual(parseArchiveKey(k.key), { kind: 'request' });
    assert.deepEqual(check('archive-requests.json#/$defs/request', k.value), [], k.name);
  }
  assert.equal(new Set(v.keys.map((k) => k.key)).size, v.keys.length, 'each request has a key of its own');
});

test('archive request vectors: a request is one command, however often it is sent', () => {
  for (const a of v.asks) {
    assert.deepEqual(a.command, archiveAskCommand(a.key, a.value), a.name);
    assert.deepEqual(a.never, archiveNeverCommand(a.key), a.name);
    assert.equal(a.never.id, a.command.id, a.name);
    for (const body of [a.command, a.never]) assert.deepEqual(check('command.json', { v: 2, cause: body.id, ...body }), [], a.name);
  }
  assert.equal(new Set(v.asks.map((a) => a.command.id)).size, v.asks.length);
});

test('archive request vectors: what a reader makes of records', () => {
  for (const r of v.reads) {
    assert.deepEqual(readArchiveRecords(r.records), r.expect, r.name);
    for (const [key, value] of Object.entries(r.records)) {
      const kind = r.expect.requests[key]?.kind;
      if (kind === 'answered') assert.deepEqual(check('archive-requests.json#/$defs/answered', value), [], r.name);
    }
  }
  assert.ok(v.reads.filter((r) => Object.values(r.expect.requests).some((q) => q.kind === 'broken')).length >= 10);
});

test('archive request vectors: times', () => {
  for (const d of v.dates) assert.equal(archiveInDate(d.at, d.now), d.inDate, d.name);
  for (const c of v.can) assert.equal(archiveMayAsk(c.at, c.now), c.mayAsk, c.name);
});

test('archive request vectors: what the computer that has the tab does', () => {
  for (const s of v.steps) assert.equal(archiveHolderStep(s.input), s.expect, s.name);
  assert.deepEqual(v.steps.filter((s) => s.expect === 'archive').map((s) => s.name), ['a tab as it was asked for', 'from ten minutes ahead', 'used ten minutes before it was asked for']);
});

test('archive request vectors: what a joined desktop may send', () => {
  for (const o of v.ops) assert.equal(archiveOpsAllowed(o.ops, o.self), o.allowed, o.name);
  for (const bad of [undefined, [null], 'x']) assert.equal(archiveOpsAllowed(bad, 'device'), false);
});

test('archive request vectors: what nobody is left to clean up', () => {
  for (const d of v.dead) assert.equal(archiveIsDead(d.key, d.value, d), d.dead, d.name);
});

test('archive request vectors: the commands need no reader version', () => {
  for (const c of v.passedOn.commands) {
    assert.equal(c.minReaderVersion, 2);
    assert.deepEqual(check('command.json', c.command), []);
    assert.ok(c.command.ops.every((op) => op.op === 'collection.put' || op.op === 'collection.delete'));
  }
  assert.equal(readArchiveRequest('closetab.x', null).kind, 'broken');
});
