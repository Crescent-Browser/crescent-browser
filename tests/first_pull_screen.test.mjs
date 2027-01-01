// Copyright 2026 Crescent Authors. MIT License.
// The first-pull screen (docs/plans/onboarding-first-pull.md, A1-A4): what chromium/crescent/onboarding/pull.js says for the facts the browser gives, and the places in Welcome's page and the Chromium
// glue that cannot be built here, read as text. The rules themselves (done, the two minutes, the restart) are checked by mac_sync_smoke (first_pull_policy.h).
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import vm from 'node:vm';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', 'chromium', 'crescent');
const read = file => readFileSync(join(root, file), 'utf8').replace(/\r\n/g, '\n');
const sandbox = {};
vm.runInNewContext(read('onboarding/pull.js'), sandbox);
const pull = sandbox.CrescentPull;
// (Objects made inside the vm context have another prototype: compare them as plain data.)
const plain = value => JSON.parse(JSON.stringify(value));

const base = {
  state: 'pending', phase: 'syncing', hubName: 'Mac mini', have: 0, total: 0, block: 'none', way: 'none', tryAgain: false, diagnostics: false, openNow: false, done: false, pending: true,
  rows: [], listed: [], ownSpaces: 0, ownPins: 0, details: {phase: 'syncing', error: '', snapshot: 40, expected: 2, mapped: 1, linked: 1, marker: false, actionsLeft: 0},
};
const facts = (change = {}) => ({...base, ...change});

test('before anything is known the screen says it is connecting, with no buttons', () => {
  const view = pull.describe(facts({state: 'none'}));
  assert.equal(view.status, 'Connecting to Mac mini…');
  assert.equal(view.progress, -1);
  assert.deepEqual(plain(view.buttons), {tryAgain: false, diagnostics: false, openNow: false});
  assert.equal(view.block, null);
  assert.equal(pull.describe({}).status, 'Connecting to your Hub Mac…');
});

test('each Hub Profile has a row with its own progress, and the total bar follows the items', () => {
  const view = pull.describe(facts({
    have: 30, total: 120,
    rows: [{name: 'Personal', state: 'done', have: 20, total: 20, hub: true}, {name: 'Work', state: 'bringing', have: 10, total: 100}, {name: 'Side project', state: 'waiting', have: 0, total: 0}],
  }));
  assert.deepEqual(plain(view.rows.map(row => [row.name, row.state, row.text])), [['Personal', 'done', 'Done'], ['Work', 'bringing', '10 of 100'], ['Side project', 'waiting', 'Waiting']]);
  assert.equal(view.rows[0].hub, true);
  assert.equal(view.progress, 0.25);
  assert.equal(view.status, 'Bringing in your Spaces and pins from Mac mini. 30 of 120.');
  const done = pull.describe(facts({state: 'done', done: true, rows: [{name: 'Personal', state: 'done', have: 1, total: 1}]}));
  assert.equal(done.status, 'Your library is on this Mac.');
  assert.equal(done.done, true);
});

test('every blocked state has its way forward on the screen at once, and none offers Open the browser now yet', () => {
  const expected = {
    choose: {action: 'choose', choice: true},
    updateHub: {action: 'try-again', label: 'Check again'},
    offline: {action: 'try-again', label: 'Try again'},
    signedOut: {action: 'sign-in', label: 'Sign in again'},
    error: {action: 'try-again', label: 'Try again'},
    restricted: {action: 'try-again', label: 'Try again'},
  };
  for (const [block, want] of Object.entries(expected)) {
    const view = pull.describe(facts({block, ownSpaces: 2, ownPins: 5, details: {error: 'LINK_FAILED'}}));
    assert.ok(view.block, `${block} has no way forward`);
    assert.equal(view.block.action, want.action, block);
    if (want.label) assert.equal(view.block.label, want.label, block);
    assert.equal(!!view.block.choice, !!want.choice, block);
    assert.equal(view.buttons.openNow, false, `${block} is not slow yet`);
    assert.ok(view.status.length > 20, `${block} says what is wrong`);
  }
  assert.match(pull.describe(facts({block: 'offline'})).status, /^Your Hub on Mac mini isn’t answering\. Make sure it’s awake and on the same network or Tailscale\.$/);
  assert.match(pull.describe(facts({block: 'choose', ownSpaces: 1, ownPins: 3})).status, /1 Space and 3 pins of its own/);
  assert.match(pull.describe(facts({block: 'updateHub'})).status, /^Update Crescent Browser on Mac mini/);
  assert.match(pull.describe(facts({block: 'error', details: {error: 'LINK_FAILED'}})).status, /\(LINK_FAILED\)/);
  assert.match(pull.describe(facts({block: 'restricted', restricted: ['Work']})).status, /window for Work right now/, 'a window the browser may not make is said, with the Profile');
  assert.match(pull.describe(facts({block: 'restricted'})).status, /window for one of your Profiles right now/);
});

test('after two minutes without progress Try again, the diagnostics and Open the browser now come together, with the words that the pull goes on', () => {
  const view = pull.describe(facts({tryAgain: true, diagnostics: true, openNow: true}));
  assert.deepEqual(plain(view.buttons), {tryAgain: true, diagnostics: true, openNow: true});
  assert.equal(view.slow, true);
  assert.match(view.slowNote, /open the browser now/);
  assert.match(view.slowNote, /keeps arriving in the background/);
  assert.match(view.details, /snapshot 40/);
  assert.match(view.details, /profiles 1 linked of 2, 1 made/);
  assert.ok(!/token|secret|password|key/i.test(view.details), 'the diagnostics are codes and counts only');
  assert.equal(pull.describe(facts()).details, '');
});

test('what was refused, could not be placed or waits for the person is listed, never silently waited on', () => {
  const view = pull.describe(facts({listed: [{profile: 'Work', kind: 'unplaced', count: 3}, {profile: 'Personal', kind: 'held', count: 40}, {profile: 'Side project', kind: 'refused', count: 0}]}));
  assert.deepEqual(plain(view.listed), [
    'Work: 3 pages couldn’t be placed here yet.',
    'Personal: removing 40 items waits for your answer in Settings.',
    'Side project: a change was refused and will be tried again.',
  ]);
  assert.match(pull.listedLine({kind: 'unplaced', count: 1}), /^A Profile: 1 page couldn’t/);
});

test('what the page does with each answer: show the screen for a pending pull, finish when done, never for a pull that is not pending', () => {
  assert.equal(pull.nextStep(facts(), false), 'show');
  assert.equal(pull.nextStep(facts(), true), 'show');
  assert.equal(pull.nextStep(facts({state: 'done', done: true}), true), 'finish');
  assert.equal(pull.nextStep(facts({state: 'escaped', pending: false}), false), 'none');
  assert.equal(pull.nextStep(facts({state: 'background', pending: false}), false), 'none');
  assert.equal(pull.nextStep(facts({state: 'none', pending: false}), false), 'none');
  assert.equal(pull.nextStep({}, true), 'stay');
});

test("Welcome's page: the last step waits for the pull, a restart resumes it, and Open the browser now goes through the same finish", () => {
  const js = read('onboarding/welcome.js');
  const html = read('onboarding/welcome.html');
  assert.match(js, /if \(result === 'pull'\) \{[^}]*show\(14\);/s, "finish shows the pull screen when the browser answers 'pull'");
  assert.match(js, /state\.server\?\.pull \? 14/, 'a start that finds a pull pending opens on the pull screen');
  assert.match(js, /'pull-open-now': async \(\) => \{[\s\S]*?send\('pullOpenNow'\)[\s\S]*?completePull\(\)/, 'Open the browser now leaves the pull running and finishes setup');
  assert.match(js, /if \(view\.done\) completePull\(\)/, 'setup finishes when the browser says the pull is done');
  assert.match(js, /'pull-sign-in': \(\) => \{ stopPull\(\); show\(1\); \}/, 'a revoked sign-in asks to sign in again');
  assert.match(js, /pullFacts/);
  assert.ok(html.indexOf('src="pull.js"') > 0 && html.indexOf('src="pull.js"') < html.indexOf('src="welcome.js"'), 'pull.js loads before welcome.js');
  for (const id of ['pull-status', 'pull-rows', 'pull-bar', 'pull-choice', 'pull-try-again', 'pull-sign-in', 'pull-diagnostics', 'pull-open-now', 'pull-details', 'pull-listed', 'pull-slow']) {
    assert.ok(html.includes(`id="${id}"`), `${id} is on the page`);
  }
  // Nothing on this screen is the default action: Enter never leaves setup by itself.
  const screen = html.slice(html.indexOf('data-step="14"'), html.indexOf('data-step="13"'));
  assert.ok(!screen.includes('data-primary'));
  // The embedded resources list has the new script.
  assert.ok(read('BUILD.gn').includes('"onboarding/pull.js"'));
});

test('the browser side: Finish waits only for the first-run window of a first setup, and the flow ends without its own continuation only for a revealed pull', () => {
  const ui = read('onboarding_ui.cc');
  assert.match(ui, /if \(first && standalone\(\) && crescent::mac_sync::MacSync::Get\(\)->PullHoldsFinish\(profile\(\)\)\) \{\s*Resolve\(args\[0\], base::Value\("pull"\)\);/, 'Finish holds only first setup in the standalone window');
  assert.match(ui, /\.Set\("pull", PullPending\(\)\)/, 'getState tells the page a pull is pending');
  assert.match(ui, /return standalone\(\) && crescent::mac_sync::MacSync::Get\(\)->PullPending\(\);/, "the pull screen is the first-run window's, never a tab's");
  const flow = read('first_run_flow.cc');
  assert.match(flow, /reveal \? ProfilePicker::FirstRunExitStatus::kAbandonedFlow : ProfilePicker::FirstRunExitStatus::kCompleted/, 'a revealed pull ends as an abandoned flow: first run finished, the pending flag cleared, no continuation');
  assert.ok(!/FirstRunExitStatus::kAbortTask : ProfilePicker::FirstRunExitStatus::kCompleted/.test(flow), 'never an abort for a reveal (it leaves first run unfinished and Welcome could come back)');
  assert.match(flow, /if \(FirstPullHoldsClose\(\)\) \{\s*exited_\.Reset\(\);\s*chrome::AttemptUserExit\(\);/, 'closing the window during the pull, or before it has begun on a joining Mac, quits and keeps the flow unfinished');
  const patch = readFileSync(join(root, '..', 'patches', '0007-macos-shell-integration.patch'), 'utf8');
  assert.ok(patch.includes('crescent::FirstPullSwallowActivation()') && patch.includes('return NO;'), 'the Dock click is swallowed and AppKit is told NO while the windows are held');
  assert.ok(/crescent::FirstPullSwallowCommand\(/.test(patch), 'the menu commands are swallowed first, before they are forwarded to a hidden window');
  assert.ok(patch.includes('crescent::FirstPullHoldsWindows()') && patch.includes('crescent::FirstPullQueueUrl('), 'links and files from other apps are queued for the reveal');
  assert.ok(patch.includes('crescent::FirstPullQueueNotificationSettings()'), "a notification's settings page is queued, never shown");
  assert.ok(patch.includes('crescent::FirstPullKeepStartup('), "Chromium's original startup request is kept where the flow drops it");
  assert.ok(patch.includes('crescent::FirstPullHoldsWindow(browser())'), 'BrowserView::Show, ShowInactive and Activate are guarded');
  assert.ok(patch.includes('#include "crescent/first_pull_gate.h"'));
  assert.ok(/crescent::FirstPullQueueUrl\(tab\.url, tab\.is_untrusted_launch, profile\)/.test(patch), 'a queued link keeps the Profile it named');
});

test('Quit during the pull keeps first run unfinished, and a pending record with no flow holds nothing', () => {
  const stack = readFileSync(join(root, '..', 'patches', '0004-pinned-stash-lifecycle.patch'), 'utf8');
  assert.match(stack, /\+  if \(crescent::FirstPullHoldsClose\(\)\) \{\n\+    return;\n\+  \}\n\+#endif\n\+  g_browser_process->local_state\(\)->ClearPref\(kWelcomePending\);/, 'FinishFirstRun does not clear the pending flag or mark first run finished while the pull holds the flow');
  const sync = read('mac_sync.cc');
  assert.match(sync, /first_pull::HoldsWindows\(pull_\.state, holding_for_reveal_, FirstRunFlowLive\(\)\)/, 'the hold is bound to a live first-run flow');
  assert.match(sync, /ReleaseOrphanedPull\(\);\n  Profile\* candidate/, 'an orphaned pending record is let go of at every tick, signed in or not');
});

test('the Chromium glue keeps its order: the record is read back before anything follows, and nothing opens a window it may not make', () => {
  const sync = read('mac_sync.cc');
  assert.ok(sync.includes('base::BindOnce(&VerifyImportPreferences, std::move(file), std::move(expected))'), 'the pull record is read back from Local State');
  assert.ok(!/DesktopSyncJoin::Get\(\)->PostToReplica<bool>\(base::BindOnce\(&FirstJoinTask\), base::BindOnce\(\[\]\(bool\) \{\}\)\)/.test(sync), 'no marker is written without its result being checked');
  assert.ok(sync.includes('self->CommitProfilesVerified(id, std::move(profiles)'), "an apply round's Profile prefs are read back, for that round, before its record is written");
  assert.ok(!/MaybeOpenExternalLink/.test(sync), 'a held request is a tab in a prepared window, never a Quick Window');
  assert.ok(sync.includes('first_pull::PrependStartup(&queue_, startup)') && sync.includes('if (!std::exchange(startup_owed_, false)) return;'), "Chromium's startup request goes first, and only for the pull that owns the continuation");
  assert.ok(sync.includes('ClaimFolder, path, remote, /*exclusive=*/true') && sync.includes('ClaimFolder, path, remote, /*exclusive=*/false'), 'a reserved folder is claimed on disk, and a retry verifies the marker');
  const handoff = read('profile_handoff.cc');
  assert.match(handoff, /GetBrowserWindowCreationStatusForProfile\(\*profile\) == BrowserWindowInterface::CreationStatus::kOk[\s\S]*if \(!NeverShownWindowAllowed\(profile\)\) return nullptr;/, 'the browser is asked before the factory that ends the process');
});

test('the screen shows how the Hub is reached and each Profile\'s first Space icon', () => {
  const view = pull.describe(facts({route: 'vpn', routeName: 'Tailscale', rows: [{name: 'Personal', state: 'bringing', have: 1, total: 4, icon: '🏠'}, {name: 'Work', state: 'waiting', have: 0, total: 0}]}));
  assert.equal(view.route, 'Through Tailscale');
  assert.equal(pull.describe(facts({route: 'vpn'})).route, 'Through your VPN');
  assert.equal(pull.describe(facts({route: 'network'})).route, 'On the same network');
  assert.equal(pull.describe(facts({route: ''})).route, '');
  assert.equal(pull.describe(facts({route: 'network', cloud: true})).route, '', 'Crescent Cloud is not on this network');
  assert.deepEqual(plain(view.rows.map(row => row.icon)), ['🏠', '']);
  const js = read('onboarding/welcome.js');
  assert.ok(js.includes("$('pull-route')") && js.includes('pull-row-icon'), 'the page draws the route and the icon');
  assert.ok(read('onboarding/welcome.html').includes('id="pull-route"'));
});

test('the review fixes keep their glue: named destinations wait, claims are exclusive, markers are verified, the marker task refusal clears its flag, the hold is the pull\'s own Profiles', () => {
  const sync = read('mac_sync.cc');
  assert.ok(sync.includes('first_pull::PlaceRequest(request, prepared_folders)') && sync.includes('first_pull::Defer(&waiting_, request)') && sync.includes('void MacSync::DeliverWaiting()'), 'a request that named a Profile with no prepared window waits for that Profile, never the revealed one');
  assert.ok(!sync.includes('first_pull::DestinationFolder'), 'no fallback to the primary window for a named destination');
  assert.ok(sync.includes('::mkdir(path.value().c_str(), 0700) == 0'), 'a new claim is an exclusive mkdir, never check-then-create');
  assert.ok(sync.includes('facts.marker_of = pull_marker_owner_;') && sync.includes('first_pull::FoldersToVerify(pull_, facts)'), 'the ownership marker is read before a folder is noted, linked or adopted');
  assert.ok(sync.includes('first_pull::MarkerSubmitted(&marker_post_, accepted)'), 'a refused marker task clears its flag and schedules a retry');
  assert.ok(sync.includes('VerifyProfileNameInLocalState') && sync.includes('::prefs::kProfileUsingDefaultName') && sync.includes('ExpectOnDisk(*prefs,') && sync.includes('&check.present, &check.absent'), 'an apply round verifies the Profile name, the default-name flag, Local State and cleared values');
  assert.ok(read('prefs_on_disk.cc').includes('if (preference->IsDefaultValue()) absent->push_back(key);'), 'a cleared value is expected gone from the file');
  assert.ok(sync.includes('first_pull::HoldsFolder(pull_, linked'), 'the window hold covers only the pull\'s own Profiles');
  const view = read('browser_import_view.cc');
  assert.ok(view.includes('IconFingerprint(base::span<const uint8_t>(*current.bitmap_data))'), 'Undo compares page-icon content fingerprints, not a time or an address');
  assert.ok(view.includes('IconChecked') && view.includes('if(!service) {Finish(false);return;}'), 'Undo confirms icon removals and treats an unavailable store as retry later');
  assert.ok(!/\bLoginFingerprint|LoginIdentity|LoginsVerified|RemoveLogin|import_login_key|os_crypt|GetInstance/.test(view), 'Undo never removes a saved password and records nothing derived from one');
  assert.ok(view.includes('RecordImportedLogins') && view.includes('ScrubLegacyLoginFingerprints') && view.includes('KeptLoginsNote'), 'Undo counts the imported passwords it keeps, scrubs older fingerprints and says so');
});

test('review round 5 keeps its glue: rejected links are dropped durably, a blocked reveal keeps setup open, retirement clears the deferred launches', () => {
  const sync = read('mac_sync.cc');
  assert.ok(sync.includes('DropPendingTask') && sync.includes('RejectedPendingLinks(pull_, facts, pull_marker_read_)') && sync.includes('ForgetRejected(&pull_, link)'), 'a rejected pending entry is taken off the replica\'s list (read back) and out of the record');
  assert.ok(sync.includes('pull_.state != first_pull::State::kDone') && sync.includes('RejectedPendingLinks(pull_, facts, pull_marker_read_).empty()'), 'a finished pull still validates the entries it created');
  assert.ok(sync.includes('if (RevealRestricted()) return true;') && sync.includes('if (!RevealPossible()) {\n      reveal_refused_ = true;'), 'setup stays on the pull screen, and Open the browser now is refused, while no window can be shown');
  assert.ok(sync.includes('KeepWithoutWindow(&queue_)') && !/first_pull::Drain\(&queue_\);\s*return;/.test(sync), 'the queue is never drained without a window receiving it');
  assert.ok(/local->ClearPref\(kFirstPullPref\);\s*local->ClearPref\(kFirstPullWaitingPref\);/.test(sync), 'a retired pairing clears the deferred launches from Local State too');
});
