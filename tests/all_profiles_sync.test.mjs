// Copyright 2026 Crescent Authors. MIT License.
// Sync of every Profile from launch (docs/plans/all-profiles-sync.md, section 9). The rules are in the C++ smokes (cloud_account_smoke, phone_sync_collect_smoke, mac_sync_smoke) and the core
// test; these checks read the browser sources that cannot be built here, for what only they can get wrong: a path that asks for a Profile with no window where it must not, and the start of the account.
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', 'chromium', 'crescent');
const read = file => readFileSync(join(root, file), 'utf8').replace(/\r\n/g, '\n');
const macSync = read('mac_sync.cc');
const phoneSync = read('phone_sync.cc');
const collector = read('phone_sync_collector.cc');
const account = read('cloud_account.cc');
const services = read('settings_services.cc');
const settings = read('settings_view.cc');
const policy = read('mac_sync_policy.h');

function body(source, head) {
  const at = source.indexOf(head);
  assert.ok(at >= 0, `${head} not found`);
  let depth = 0;
  for (let i = source.indexOf('{', at); i < source.length; i++) {
    if (source[i] === '{') depth++;
    else if (source[i] === '}' && --depth === 0) return source.slice(at, i + 1);
  }
  throw Error('unbalanced');
}

test('only a send and the look that decides one ask for a Profile with no window; no apply round does', () => {
  // joined computer: the look, the send and the QA state; the apply step and the link steps read what a window shows
  assert.ok(body(macSync, 'void MacSync::SendStep(').includes('/*windowless=*/true'));
  assert.ok(body(macSync, 'void MacSync::Tick()').includes('/*windowless=*/true'));
  const apply = body(macSync, 'void MacSync::ApplyStep(');
  assert.match(apply, /CollectPublishSnapshot\(&seen, &r\.ids, &folders, nullptr\);/);
  assert.ok(!/CollectPublishSnapshot\(&seen[^;]*true/.test(apply), 'the snapshot an apply plan is made from has no Profile with no window');
  // host
  assert.ok(body(phoneSync, 'crescent::sync::PublishSnapshot PhoneSync::BuildSnapshot(').includes('windowless);'));
  assert.ok(phoneSync.includes('BuildSnapshot(nullptr, nullptr, &read_any, /*windowless=*/true)'));
  const applyRead = phoneSync.slice(phoneSync.indexOf('void PhoneSync::OnApplyRead('), phoneSync.indexOf('void PhoneSync::OnApplyRead(') + 3000);
  assert.ok(!/windowless=\*\/true/.test(applyRead), 'the host\'s apply round has no Profile with no window');
  // a Profile with no window never makes an apply round come early or late
  assert.ok(macSync.includes('coverage_.Due(phone_sync::WindowedCovered(snapshot))'));
  assert.ok(phoneSync.includes('apply_coverage_.Due(WindowedCovered(snapshot))'));
});

test('a send with no window of any linked Profile still goes when a Profile is read from its preferences', () => {
  const apply = body(macSync, 'void MacSync::ApplyStep(');
  const no_window = apply.slice(apply.indexOf('if (!phone_sync::ApplyRoundMayRun(snapshot))'));
  assert.ok(no_window.indexOf('SendStep(id)') > 0 && no_window.indexOf('SendStep(id)') < no_window.indexOf('EndRound(id, false)'));
  assert.ok(body(macSync, 'void MacSync::RefreshWindowlessLinked(').includes('phone_sync::RefreshWindowlessProfiles('), 'the joined computer reads the files of the Profiles that are not loaded, as the host does');
});

test('a Profile with no window is read only when its kept list is there, and never for its open tabs', () => {
  const send = body(collector, 'std::optional<CollectedProfile> ReadLoadedWithoutWindowForSend(');
  assert.ok(send.includes('RetainedProfilePins(profile)') && send.includes('ProfileIsRestoring') && send.includes('kProfileSpacesRemovedPref') && send.includes('/*with_tabs=*/false'));
  assert.ok(read('phone_sync_collect.cc').includes('snapshot->windowless.insert(read.id)'));
});

test('the account starts with the browser, from any window, and the loader lets go', () => {
  assert.ok(services.includes('cloud::CloudAccount::StartAtLaunch();'));
  const load = body(account, 'void CloudAccount::LoadAccountProfileAtLaunch(');
  assert.ok(load.includes('sync_set_up') && load.includes('LoadsAccountProfileAtLaunch(folder, facts)') && load.includes('IsFirstRunOpen') && load.includes('AccountProfileFolder(Candidates())') && load.includes('ProfileFolderUsable(folder)'));
  const usable = body(account, 'bool ProfileFolderUsable(');
  assert.ok(usable.includes('IsEphemeral') && usable.includes('IsProfileDirectoryMarkedForDeletion') && usable.includes('UserAcceptedAccountManagement'));
  assert.ok(body(account, 'void CloudAccount::OnAccountProfileLoaded(').includes('LaunchLoadRest(++g_launch_load_failures)'));
  assert.ok(body(account, 'void CloudAccount::HoldProfileForSync()').includes('launch_hold_.reset()'));
  assert.ok(body(account, 'void CloudAccount::ReleaseLaunchHold()').includes('launch_hold_.reset()'));
  assert.ok(body(macSync, 'Profile* MacSync::SignedInProfile() const').includes('AccountProfilePath()'), 'sync uses the one account Profile, not "exactly one signed in"');
});

test('Settings lists every Profile and says the real reason a pull failed, in plain words', () => {
  assert.ok(settings.includes('ProfileSyncRows(card, /*host=*/false)') && settings.includes('ProfileSyncRows(card, /*host=*/true)'));
  assert.ok(settings.includes('PullFailureLine(view.error, hosted'));
  assert.ok(body(macSync, 'std::vector<MacSync::ProfileLine> MacSync::ProfileLines(').includes('facts.sent = '), '"Synced" comes from what a send did');
  assert.ok(!/ Mac\b/.test(policy.slice(policy.indexOf('// ---- What Settings > Account says of each Profile'))), 'the words never say Mac');
});
