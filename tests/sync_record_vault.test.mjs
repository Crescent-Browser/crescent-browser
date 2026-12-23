// The wiring of an apply round's record (phone_sync.cc is browser code and is read here): it goes only into the vault it was planned from.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';

const phone = readFileSync(new URL('../chromium/crescent/phone_sync.cc', import.meta.url), 'utf8').replace(/\r\n/g, '\n');
const between = (head, tail) => {
  const from = phone.indexOf(head);
  assert.ok(from >= 0, head);
  return phone.slice(from, phone.indexOf(tail, from));
};

test('a record that waited for the Profiles is not written into a vault made meanwhile', () => {
  const apply = between('const uint64_t generation = ++commit_generation_;', 'record_commit_pending_ = true;');
  const judged = apply.search(/self->hub_generation_ != read_from|JudgeRecordWrite\(self->claim_gate_, read_from/);
  assert.ok(judged >= 0 && judged < apply.indexOf('WriteFileAtomically'), 'judged before it is written');
  assert.match(apply, /generation, (read\.hub_generation|claim_gate_\.generation\(\)), Directory\(\)/);
});

test('a vault that is set aside ends what was waiting for it', () => {
  assert.match(between('void PhoneSync::StopHost(', '\n}'), /if \(!archive\.empty\(\)\) (\+\+hub_generation_|claim_gate_\.Renew\(\));/);
});
