// Copyright 2026 Crescent Authors. MIT License.
// Moving the Hub (issue #274; docs/design/hub-switch.md section 8). Settings is native views that no page script can see, so these checks read the sources: where the rows are put, that every
// sentence comes from hub_move_policy.h (which hub_move_smoke checks), that the Hub computer is not offered a button while a device moves it, and that the account code, the sign-out and the
// Welcome words agree with the move.
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', 'chromium', 'crescent');
const read = file => readFileSync(join(root, file), 'utf8').replace(/\r\n/g, '\n');
const settings = read('settings_view.cc');
const policy = read('hub_move_policy.h');
const move = read('hub_move.cc');
const account = read('cloud_account.cc');
const phone = read('phone_sync.cc');
const patch = readFileSync(join(root, '..', 'patches', '0010-desktop-hub-client.patch'), 'utf8');

const functionBody = (source, signature) => {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, `${signature} not found`);
  let depth = 0, at = source.indexOf('{', start);
  const begin = at;
  for (; at < source.length; at++) {
    if (source[at] === '{') depth++;
    else if (source[at] === '}' && --depth === 0) return source.slice(begin, at + 1);
  }
  throw Error('unbalanced');
};

test('a joined computer is offered "Make this computer the Hub…" on its Account page, and only in the real browser (not the QA enrollment)', () => {
  const join = functionBody(settings, 'void JoinHubCard(views::View* card)');
  assert.match(join, /if \(!qa\) HubMoveRows\(card\);/);
  const rows = functionBody(settings, 'void HubMoveRows(views::View* card)');
  assert.match(rows, /crescent::hub_move::kMakeHubButton/);
  assert.match(rows, /crescent::hub_move::RowText\(hub_name\)/);
  assert.match(rows, /button->SetEnabled\(blocker == crescent::hub_move::Blocker::kNone/, 'the button is disabled, with the reason under it, when something stops the move');
  assert.match(rows, /crescent::hub_move::BlockerText\(blocker, hub_name\)/);
  assert.match(rows, /view\.may_cancel/, 'Cancel is offered while the Hub has not frozen');
});

test('the confirmation says what the move does, from the policy\'s words, and Cancel and the close button both call it off', () => {
  const plan = functionBody(settings, 'void OnHubMovePlan(crescent::hub_move::Plan plan)');
  assert.match(plan, /kConfirmTitle/);
  assert.match(plan, /ConfirmBody\(plan\.hub_name, plan\.to_add, plan\.kept_here, plan\.cannot_follow\)/);
  assert.match(plan, /kConfirmButton/);
  assert.match(plan, /AddOkButton\(base::BindOnce\(\[\] \{ crescent::hub_move::HubMove::Get\(\)->Confirm\(\); \}\)/);
  assert.match(plan, /AddCancelButton\(base::BindOnce\(\[\] \{ crescent::hub_move::HubMove::Get\(\)->Cancel\(\); \}\)/);
  // The sentences are the policy's, not Settings': none of them is written twice.
  for (const text of ['Make this computer your Hub?', 'Move Hub', 'Make this computer the Hub…']) assert.ok(!settings.includes(text), `"${text}" is written in settings_view.cc`);
  for (const text of ['Make this computer your Hub?', 'Move Hub', 'Make this computer the Hub…', 'This computer is your Hub.']) assert.ok(policy.includes(text), `"${text}" is not in hub_move_policy.h`);
  // The new Hub has no notice of its own: its row already says "This computer is your Hub." (owner, 2026-12-08).
  assert.ok(!policy.includes('This computer is now your Hub.'), 'the new Hub\'s notice is back');
});

test('the Hub computer says how to move its Hub, and offers nothing else while a device moves it', () => {
  const hub = functionBody(settings, 'bool HubMoveHubRows(views::View* card, bool account_hub)');
  assert.match(hub, /view\.active && view\.from/);
  assert.match(hub, /kHubRowText/);
  assert.match(hub, /kHubNoteText/);
  const on = functionBody(settings, 'void PhoneSyncOn(');
  assert.match(on, /if \(HubMoveHubRows\(card, \/\*account_hub=\*\/!OffersPhoneSyncTurnOff\(\)\)\) return;/);
  assert.ok(on.indexOf('HubMoveHubRows') < on.indexOf('On. Listening for your phone'), 'the move is checked before the card offers a pairing, a device or a Recovery Kit');
  assert.match(on, /else Note\(card, u"Phone sync is on"\);/, 'the Hub of an account still has no Turn Off');
});

test('while a move is under way, no answer of the account service is judged by the rules that host, join, retire or forget a Hub, and the sign-out waits', () => {
  assert.match(account, /bool CloudAccount::HubMoveUnderWay\(\)/);
  for (const name of ['void CloudAccount::SendSetup', 'void CloudAccount::OnSetupResponse', 'void CloudAccount::OnSetupAnswerChecked', 'void CloudAccount::SignOut']) {
    assert.match(functionBody(account, name), /HubMoveUnderWay\(\)/, `${name} does not stand aside`);
  }
});

test('the Hub of a move never runs its own rounds while it is held, and a freeze made before a restart is read back', () => {
  for (const name of ['void PhoneSync::PublishTick()', 'void PhoneSync::ApplyRound()', 'void PhoneSync::ReconcileTick()']) {
    assert.match(functionBody(phone, name), /Resting\(\)/, `${name} ignores the hold`);
  }
  // (the move's hold is one of the two things the Hub rests for; the other is the claim's judgement, hub_claim.h)
  assert.match(read('phone_sync.h'), /bool Resting\(\) const \{ return move_hold_ \|\| claim_gate_\.resting\(\); \}/);
  assert.match(phone, /HubMove::Get\(\)->OnHubStarted\(\)/);
  assert.match(functionBody(move, 'void HubMove::Resume()'), /SetMoveHold\(state != FromState::kPrepared\)/);
});

test('the move is built into the Mac browser only (the file is in the Mac sources, and every call to it is under a Mac guard)', () => {
  assert.match(patch, /"\/\/crescent\/hub_move\.cc"/);
  for (const [file, text] of [['phone_sync.cc', phone], ['settings_services.cc', read('settings_services.cc')]]) {
    for (const call of text.matchAll(/hub_move::HubMove::Get\(\)/g)) {
      const before = text.slice(0, call.index);
      assert.ok(before.lastIndexOf('#if BUILDFLAG(IS_MAC)') > before.lastIndexOf('#endif'), `${file}: a call to HubMove is not under #if BUILDFLAG(IS_MAC)`);
    }
  }
});

test('nothing secret is written to Local State by a move: no key, scalar, token or password field', () => {
  const keys = [...move.matchAll(/Put\("([A-Za-z]+)"/g)].map(m => m[1]).concat([...move.matchAll(/record_\.Set\("([A-Za-z]+)"/g)].map(m => m[1]));
  assert.ok(keys.length > 10);
  for (const key of keys) assert.ok(!/secret|scalar|token|password|private|key$/i.test(key), `Local State field ${key}`);
});
