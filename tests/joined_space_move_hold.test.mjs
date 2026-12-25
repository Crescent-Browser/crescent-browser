// Copyright 2026 Crescent Authors. MIT License.
// Review 3 (B): a Space or row move to another Profile holds sync still on the joined computer too (not only on the Hub's role): its round starts nothing while a hold is under way, and looks again as soon as the last hold ends.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, 'chromium/crescent', name), 'utf8').replace(/\r\n/g, '\n');

test('the joined round is paused by the Space move hold, and looks again when the hold ends', () => {
  const mac = read('mac_sync.cc');
  assert.match(mac, /facts\.paused = move_paused_ \|\| phone_sync::PhoneSync::Get\(\)->SpaceMoveUnderWay\(\);/, 'no round (send or apply) starts while a move holds sync');
  assert.match(mac, /SetSpaceMovesEnded\(base::BindRepeating\(/, 'the end of the last hold wakes the joined role');
  const phone = read('phone_sync.cc');
  const end = phone.slice(phone.indexOf('void PhoneSync::EndSpaceMove('), phone.indexOf('// A token that no one gave back'));
  assert.match(end, /if \(space_moves_ended_\) space_moves_ended_\.Run\(\);/, 'the hold tells when the last one is let go (also after the minute: ExpireMoveHolds ends through the same function)');
  // Every move to another Profile (a row, a folder, tabs, a whole Space) takes its hold from the same place.
  const menu = read('space_menu.cc');
  assert.equal((menu.match(/PhoneSync::Get\(\)(->|\.)BeginSpaceMove\(\)|sync->BeginSpaceMove\(\)/g) ?? []).length >= 3, true, 'row moves and Space moves all begin a hold');
});
