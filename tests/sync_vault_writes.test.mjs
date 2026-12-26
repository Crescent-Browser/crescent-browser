// The wiring of what mac_sync_smoke runs as functions (hub_claim.h): phone_sync.cc is browser code and is read here.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {join} from 'node:path';
import test from 'node:test';
import {fileURLToPath} from 'node:url';

const root = join(fileURLToPath(new URL('.', import.meta.url)), '..', 'chromium', 'crescent');
const read = file => readFileSync(join(root, file), 'utf8').replace(/\r\n/g, '\n');
const phone = read('phone_sync.cc');
const body = head => {
  const from = phone.indexOf(head);
  assert.ok(from >= 0, head);
  return phone.slice(from, phone.indexOf('\n}', from));
};

test('a write that waited outside the Hub\'s sequence goes only into the vault it was made from', () => {
  const apply = phone.slice(phone.indexOf('const uint64_t generation = ++commit_generation_;'), phone.indexOf('record_commit_pending_ = true;'));
  assert.match(apply, /JudgeRecordWrite\(self->claim_gate_, read_from, unwritten\.empty\(\)\)/);
  assert.ok(apply.indexOf('JudgeRecordWrite') < apply.indexOf('WriteFileAtomically'), 'judged before it is written');
  assert.match(apply, /generation, claim_gate_\.generation\(\), Directory\(\)/);
  assert.match(body('void PhoneSync::SendCommitted('), /claim_gate_\.MaySend\(hub_generation\)/);
});

test('hub.mac is chosen among the hosts the tree has, in the task that reads the tree', () => {
  assert.match(body('void PhoneSync::PublishHubMac('), /HubMacProfile\(candidates, crescent::sync::HubNodesOfAnswer\(holder->service->Call\("tree", "\{\}"\)\)\)/);
});

test('a vault that is moved takes what was waiting for it, and what memory held of it, with it', () => {
  assert.match(body('void PhoneSync::StopHost('), /if \(!archive\.empty\(\)\) claim_gate_\.Renew\(\);/);
  assert.match(body('void PhoneSync::Begin('), /device_labels_\.clear\(\);\n\s*device_labels_loaded_ = false;/);
});
