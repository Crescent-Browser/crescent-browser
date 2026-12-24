// Copyright 2026 Crescent Authors. MIT License.
// Following a library that another computer moved (chromium/crescent/hosted_follow.h). The rules and the order of the steps are checked by hosted_follow_smoke against
// hosted_follow_policy.h; these checks read the browser sources that cannot be built here, for what only they can get wrong: a path that releases, forgets or claims over a pairing that
// could follow, a write that is not on disk when the step after it runs, and the places the person is told.
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', 'chromium');
// A Windows checkout has CRLF line endings; the patterns below are written for LF.
const read = file => readFileSync(join(root, file), 'utf8').replace(/\r\n/g, '\n');
const account = read('crescent/cloud_account.cc');
const follow = read('crescent/hosted_follow.cc');
const followCore = read('crescent/hosted_follow_core.cc');
const join_ = read('crescent/desktop_sync_join.cc');
const macSync = read('crescent/mac_sync.cc');
const settings = read('crescent/settings_view.cc');
const sidebar = read('crescent/prism_views.cc');
const hubMove = read('crescent/hub_move.cc');
const hostedMove = read('crescent/hosted_move.cc');
const patch = read('patches/0010-desktop-hub-client.patch');
const buildGn = read('crescent/BUILD.gn');

// The body of the function whose definition starts with `head` (its braces matched).
function body(source, head) {
  const at = source.indexOf(head);
  assert.ok(at >= 0, `${head} not found`);
  let depth = 0;
  for (let i = source.indexOf('{', at + head.length); i < source.length; ++i) {
    if (source[i] === '{') ++depth;
    else if (source[i] === '}' && --depth === 0) return source.slice(at, i + 1);
  }
  assert.fail(`${head} has no end`);
}
const before = (text, first, second) => {
  const a = text.indexOf(first), b = text.indexOf(second);
  assert.ok(a >= 0, `${first} not found`);
  assert.ok(b >= 0, `${second} not found`);
  assert.ok(a < b, `${first} must come before ${second}`);
};

test('a pairing whose library moved is kept and gone after, not released', () => {
  const moved = body(account, 'void CloudAccount::HostedMoved(SetupReply done)');
  before(moved, 'HostedFollow::Get()->Takes(session_->account_id)', 'ReleaseAccount');
  const taken = body(moved, 'if (session_ && HostedFollow::Get()->Takes(session_->account_id))');
  assert.ok(!taken.includes('ReleaseAccount') && taken.includes('Reason::kPlacement') && taken.includes('return;'));
  // Nothing is sold for a library that left Crescent Cloud.
  assert.match(moved, /personal_hub_ = personal_hub_ \|\| HostedSlot\(\)/);
});

test('no answer of the account forgets or pairs over a pairing that only has to follow', () => {
  const answer = body(account, 'void CloudAccount::OnSetupAnswerChecked(');
  before(answer, 'hosted_follow::KeepsPairing(HostedSlot(), *role, *hosting)', 'ReplicaIsStale(');
  before(answer, 'hosted_follow::KeepsPairing(HostedSlot(), *role, *hosting)', 'DriveReplica(');
  const setup = body(account, 'void CloudAccount::OnboardingSetup(std::string action, SetupReply done)');
  // A look that stopped in the middle is finished before anything opens, claims or joins; signing out stays possible.
  assert.ok(setup.includes('action != "signOut" && HostedFollow::Get()->Repair(session_->account_id)'));
  for (const later of ['if (action == "cloud")', 'LookupHosted', 'SendSetup']) before(setup, 'HostedFollow::Get()->Repair(', later);
});

test('while a look holds its note, nothing else opens the pairing and no answer of the account is acted on', () => {
  const open = body(join_, 'bool DesktopSyncJoin::UseAccountRelationship(');
  before(open, 'hosted_follow::MayOpen(slot->follow, launched_ && slot_key_ == key && account_relationship_ == relationship)) return false;', 'CloseActive()');
  // An answer that was on its way when the note was written is judged by neither of its two handlers.
  const guard = 'action != "signOut" && HostedFollow::Get()->Repair(session_->account_id)';
  before(body(account, 'void CloudAccount::OnSetupResponse('), guard, 'DriveReplica(');
  before(body(account, 'void CloudAccount::OnSetupAnswerChecked('), guard, 'old_hub_on_disk_ = old_hub_on_disk;');
});

test('signing out drops the look before the pairing closes', () => {
  before(body(account, 'void CloudAccount::Forget()'), 'HostedFollow::Get()->Forget(session_->account_id)', 'ReleaseAccount(session_->account_id)');
});

test('following closes the pairing without giving anything up', () => {
  const close = body(join_, 'void DesktopSyncJoin::CloseForFollow(const std::string& account_id)');
  assert.ok(close.includes('CloseActive()') && !/PairingRetired|ForgetBeforeSignOut|DeleteFile|DeletePathRecursively/.test(close));
  for (const source of [follow, followCore]) {
    assert.ok(!/ForgetAccountReplica|ReleaseAccount|RetireRevokedAccountReplica|RetireForPromotion|DeleteFile|DeletePathRecursively|PairStart|->Pair\(|CancelPairing/.test(source));
  }
});

test('what is written beside the replica is on disk before the step that relies on it', () => {
  const note = body(follow, 'void HostedFollow::WriteNote(');
  before(note, 'cloud::SaveSlot(local, *slot)', 'CommitPendingWrite(');
  assert.ok(!/done\(true\)/.test(note.slice(0, note.indexOf('CommitPendingWrite('))), 'the note is answered before it is on disk');
  assert.match(body(follow, 'void HostedFollow::WriteMarker('), /WriteFileAtomically\(folder\.AppendASCII\("account"\)/);
  const flush = body(follow, 'void HostedFollow::Flush(');
  assert.ok(flush.includes('profile->GetPrefs()->CommitPendingWrite()') && flush.includes('local_state()->CommitPendingWrite('));
  // The replica is tried only after it has been closed here, and never made.
  assert.match(follow, /if \(!base::PathExists\(folder\.AppendASCII\("replica\.sqlite"\)\)\) return false;/);
});

test("receipts are asked for with the pairing's own account, and a change of account or a sign-out ends the look", () => {
  const receipts = body(follow, 'void HostedFollow::NextReceipts(');
  before(receipts, 'Acting(account_)', 'HostedMoveCall("GET"');
  assert.ok(body(follow, 'cloud::CloudAccount* HostedFollow::Acting(').includes('found->AccountId() != account'));
  const drop = body(follow, 'void HostedFollow::Drop()');
  for (const ends of ['++run_', '*cancelled_ = true', 'flow_.reset()', 'timer_.Stop()', 'browser_.reset()']) assert.ok(drop.includes(ends), ends);
  assert.match(follow, /AddAppTerminatingCallback/);
  // The account's own requests reach the link relay through the same guarded call.
  assert.match(account, /url\.path\(\) == "\/api\/link" \|\| url\.path\(\)\.starts_with\("\/api\/link\/"\)/);
  assert.match(body(account, 'void CloudAccount::FollowedLibrary()'), /hosted_sync_ = personal_hub_ = false;[\s\S]*session_->relationship\.clear\(\);[\s\S]*Store\(\)/);
});

test("the sync loop's pulls, a network change, waking and Sync now are the reasons", () => {
  assert.ok(macSync.includes('HostedFollow::Get()->PullDone(false, read.pull_error)') && macSync.includes('HostedFollow::Get()->PullDone(true, std::string())'));
  assert.ok(body(macSync, 'void MacSync::OnNetworkChanged(').includes('HostedFollow::Get()->Asked()'));
  assert.ok(body(macSync, 'void MacSync::OnResume()').includes('HostedFollow::Get()->Asked()'));
  assert.ok(body(macSync, 'void MacSync::SyncNowAsked()').includes('HostedFollow::Get()->Asked()'));
});

test('a computer that cannot be reached is said once, with Try Again, in Settings and the sidebar', () => {
  const row = body(settings, 'bool FollowWaitingRow(views::View* card)');
  assert.ok(row.includes('WaitingText(follow.computer)') && row.includes('kTryAgainText') && row.includes('HostedFollow::Get()->Asked()') && row.includes('Subscribe('));
  assert.ok(body(settings, 'void JoinHubCard(views::View* card)').includes('FollowWaitingRow(card)'));
  assert.ok(body(settings, 'void HostedCard(views::View* card, cloud::CloudAccount* hosted)').includes('FollowWaitingRow(card)'));
  assert.match(settings, /else if \(!HostedFollow::Get\(\)->view\(\)\.waiting\)[^\n]*\n\s*Note\(card, base::UTF8ToUTF16\(crescent::mac_sync::PullFailureLine\(view\.error, view\.pull_answered, hosted \? "Crescent Cloud"/);
  assert.ok(sidebar.includes('facts.moved_waiting = base::UTF8ToUTF16(hosted_follow::WaitingText(follow.computer))'));
  assert.ok(sidebar.includes('HostedFollow::Get()->Subscribe(changed)'));
  // The sentences are the policy header's.
  assert.ok(!/u"Your library/.test(follow));
});

test('the browser builds the driver, and the part that can throw with exceptions', () => {
  assert.ok(patch.includes('"//crescent/hosted_follow.cc"') && patch.includes('"//crescent:hosted_follow_core"'));
  assert.match(buildGn, /portable_cpp\("hosted_follow_core"\) \{/);
  assert.ok(!/\btry\s*\{|\bthrow\b/.test(follow), 'hosted_follow.cc is built without exceptions');
});

test('a Hub staged for a computer leaves out the Profiles deleted on it, in both moves that stage one', () => {
  const staging = body(hubMove, 'void HubMove::StartStaging(');
  before(staging, 'service->Links()', 'GoneFolders(LinkedFolders(links_json)');
  before(staging, 'GoneFolders(LinkedFolders(links_json)', 'StageTask(');
  assert.ok(staging.includes('ProfileDeleted(folder)'));
  assert.match(body(hubMove, 'std::string StageTask('), /records\.gone_folders = in\.gone_folders;/);
  assert.match(hostedMove, /GoneFolders\(hub_move::LinkedFolders\(facts->links_json\)/);
});

test('every computer of the vault looks for devices that ask to join, the one that made the vault too', () => {
  // The founder's way ends in its idempotent setup, each time; the others' in OnHostedBound. A way that leaves the look out keeps every new device waiting.
  const bound = body(account, 'void CloudAccount::OnHostedBound(');
  assert.match(bound, /if \(founder\) \{\s*SetupHostedFounder\("setup"/);
  assert.match(bound, /if \(ReplicaJoined\(\)\) LetDevicesIn\(/);
  assert.match(body(account, 'void CloudAccount::SetupHostedFounder('), /LetDevicesIn\([\s\S]*Run\("cloudReady"\)/);
});

test('the pairing with Crescent Cloud does not keep the network of a Profile, which may close while the pairing goes on (sync then stopped until a restart)', () => {
  const open = body(account, 'bool CloudAccount::OpenHostedReplica()');
  // Looked up by the Profile's folder at every request, with the browser's own while that Profile is not loaded.
  assert.match(open, /BindRepeating\(\[\]\(const base::FilePath& path\)[\s\S]*GetProfileByPath\(path\)[\s\S]*system_network_context_manager\(\)[\s\S]*profile_->GetPath\(\)\)/);
  assert.doesNotMatch(open, /profile_->GetDefaultStoragePartition/);
  assert.match(read('crescent/sync_replica_service.cc'), /return getter_ \? getter_\.Run\(\) : factory_;/);
});

test('the signed-in Profile stays loaded with no window open while it syncs, as a client and as the Hub, and is let go of when it is deleted', () => {
  assert.match(body(account, 'void CloudAccount::HoldProfileForSync()'), /KeepsProfileForSync\([\s\S]*ScopedProfileKeepAlive::TryAcquire\(profile_, ProfileKeepAliveOrigin::kBackgroundSync\)/);
  assert.match(body(account, 'void CloudAccount::Notify()'), /RefreshSyncHolds\(\)/);
  assert.match(body(account, 'void CloudAccount::ContinueSetup()'), /HoldProfileForSync\(\)/);
  assert.match(account, /void OnProfileMarkedForPermanentDeletion\(Profile\* profile\) override \{[\s\S]{0,200}sync_hold_\.reset\(\)/);
});
