// Copyright 2026 Crescent Authors. MIT License.
// The chip beside the sidebar toggle: nothing, the sync status, or the Hub indicator ("Hub · 3 devices") on the Mac that is the Hub. The decision and the words are sync_status_policy.h's and are
// checked by hub_chip_smoke (which tools/check-policy-smokes.sh builds without Chromium); these checks read the browser sources that cannot be built here, for what only they can get wrong: that
// the view takes its facts from the Hub and decides nothing, that the count is asked of the running Hub and only while one runs, and that the new smoke is registered where its neighbours are.
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';

const repo = join(dirname(fileURLToPath(import.meta.url)), '..');
// A Windows checkout has CRLF line endings; the patterns below are written for LF.
const read = file => readFileSync(join(repo, file), 'utf8').replace(/\r\n/g, '\n');
const view = read('chromium/crescent/prism_views.cc');
const policy = read('chromium/crescent/sync_status_policy.h');
const presence = read('chromium/crescent/hub_presence.h');
const presencePolicy = read('chromium/crescent/hub_presence_policy.h');
const presenceRead = read('chromium/crescent/hub_presence_read.h');
const phoneSync = read('chromium/crescent/phone_sync.h');
const smoke = read('chromium/crescent/hub_chip_smoke.cc');

test('the view takes the Hub facts and decides nothing: the words, and what shows, are the policy header\'s', () => {
  assert.match(view, /const SyncStatusFacts facts = SyncStatusFactsFor\(browser_->GetProfile\(\)\);\s*const SyncStatus next = SyncStatusOf\(facts\);/);
  assert.ok(!/u"Hub /.test(view) && !/u"Synced/.test(view), 'no sentence in the view');
  assert.match(view, /facts\.hub_service = HubService::kOn/);
  assert.match(view, /facts\.hub_devices = hub_presence::HubPresence::Get\(\)->connected\(\)/);
  assert.match(view, /facts\.hub_mac = account->HostsHubHere\(\)/);
  // It follows the Hub starting and stopping and the count changing, as it follows the rest.
  assert.match(view, /hub_subscription_ = phone_sync::PhoneSync::Get\(\)->Subscribe\(changed\)/);
  assert.match(view, /presence_subscription_ = hub_presence::HubPresence::Get\(\)->Subscribe\(changed\)/);
  // The name read aloud and the tooltip are the policy's sentence ("Hub, 3 devices connected"); a click goes where the status went.
  assert.match(view, /SetTooltipText\(status_\.sentence\)/);
  assert.match(view, /SetName\(status_\.sentence\.empty\(\) \? u"Sync status" : status_\.sentence\)/);
  assert.match(view, /ShowCrescentAccountSettings\(browser\.get\(\)\)/);
  // The Hub draws its own icon; the cloud is for the sync status.
  assert.match(view, /status_\.kind == SyncStatusKind::kHub \|\| status_\.kind == SyncStatusKind::kHubDown/);
  assert.match(view, /class HubIcon : public gfx::CanvasImageSource/);
});

test('the chip uses the header up to the sidebar\'s edge, and shows the short word only when the full one does not fit there', () => {
  const chip = view.slice(view.indexOf('class SyncStatusButton'), view.indexOf('BEGIN_METADATA(SyncStatusButton)'));
  const controls = view.slice(view.indexOf('class SidebarNavigationControls'), view.indexOf('BEGIN_METADATA(SidebarNavigationControls)'));
  // The rule and the short words are the policy header's; the view only measures.
  assert.match(policy, /inline bool ChipIsCompact\(int room, int full_width\) \{ return room > 0 && full_width > room; \}/);
  assert.match(policy, /inline std::u16string ChipWord\(const SyncStatusFacts& facts, const SyncStatus& status, bool compact\)/);
  assert.match(policy, /return u"Hub · " \+ std::u16string\(digits\.begin\(\), digits\.end\(\)\)/);
  assert.ok(!/u"Hub/.test(chip) && !/u"Hub/.test(controls), 'no word in the view');
  assert.match(chip, /compact_ = ChipIsCompact\(room_, WidthFor\(status_\.word\)\)/, 'compact when the FULL word does not fit in the room');
  assert.match(chip, /const bool compact = ChipIsCompact\(room_, WidthFor\(status_\.word\)\);\s*if \(compact == compact_\) return;\s*compact_ = compact;\s*PreferredSizeChanged\(\);/, 'and again when the room changes');
  assert.match(chip, /short_word_ = ChipWord\(facts, status_, \/\*compact=\*\/true\)/);
  // What is measured and what is drawn is the same word.
  assert.match(chip, /return gfx::Size\(WidthFor\(Word\(\)\), 26\)/);
  assert.match(chip, /DrawStringRectWithFlags\(Word\(\), Font\(\)/);
  assert.match(chip, /const std::u16string& Word\(\) const \{ return compact_ \? short_word_ : status_\.word; \}/);
  // The tooltip and the accessible name are the sentence, whole, compact or not.
  assert.match(chip, /SetTooltipText\(status_\.sentence\)/);
  assert.ok(!/SetTooltipText\(Word|SetName\(Word|SetName\(short_word_/.test(chip));
  // The room comes from the header's width less the toggle and the gap, set before anything else when the header's size changes; never from the chip's own size (it follows its word, which would flip).
  assert.match(controls, /void FitChip\(\) \{ chip_->SetRoom\(std::max\(0, width\(\) - kToggleWidth - kSpacing\)\); \}/);
  assert.match(controls, /void OnBoundsChanged\(const gfx::Rect&\) override \{\s*FitChip\(\);\s*if \(on_right_ == SidebarIsOnRight\(\)\) return;/);
  assert.ok(!/chip_->(width|GetPreferredSize|size|bounds)/.test(controls), 'not from the chip');
  assert.match(controls, /views::BoxLayout::Orientation::kHorizontal, gfx::Insets\(\), kSpacing\)/);
  assert.match(controls, /button->SetPreferredSize\(gfx::Size\(kToggleWidth, 28\)\)/, 'the toggle the room is worked out from is the one that is drawn');
  // The header is laid out to the sidebar's edge: the patch gives the controls everything right of the window buttons, with nothing at the right.
  const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
  assert.match(patch, /const int width = std::max\(0, available_width - x\);/);
  assert.match(patch, /gfx::Rect\(x, y, width, 28\)/);
});

test('the Hub is the Mac that runs it or that the account names, never a Mac on Crescent Cloud, and its chip has no sync status', () => {
  assert.match(policy, /return !facts\.cloud && \(facts\.hub_mac \|\| facts\.hub_service == HubService::kOn \|\| facts\.hub_service == HubService::kStarting\);/);
  const decision = policy.slice(policy.indexOf('inline SyncStatus SyncStatusOf('));
  const needs = decision.indexOf('facts.plan');
  const hub = decision.indexOf('if (IsHubMac(facts)) return HubIndicatorOf(facts);');
  const paused = decision.indexOf('if (facts.paused)');
  assert.ok(needs >= 0 && hub > needs && paused > hub, 'what waits for the person, then the Hub, then the sync status');
  assert.ok(!/Synced\. This Mac is your Hub/.test(policy), 'the Hub Mac no longer says Synced');
});

test('N is asked of the running Hub, read only, and only while a Hub runs and a chip exists', () => {
  assert.match(phoneSync, /void AskDevices\(base::OnceCallback<void\(std::string\)> reply\) \{ Call\("devices", "\{\}", std::move\(reply\)\); \}/);
  assert.match(presence, /AskDevices\(base::BindOnce\(&HubPresence::Answered/);
  assert.match(presence, /if \(!HubRuns\(\) \|\| callbacks_\.empty\(\)\) \{\s*timer_\.Stop\(\);\s*Set\(0\);/);
  // The constructor that follows the Hub lives in prism_views.cc (Chromium's style keeps it out of the header).
  assert.match(view, /PhoneSync::Get\(\)->Subscribe\(base::BindRepeating\(&HubPresence::Follow/);
  assert.match(presence, /ConnectedNow\(\*reading, base::Time::Now\(\)\.InMillisecondsSinceUnixEpoch\(\)\)/);
  // An answer that is not one keeps the number: it is not read as "no devices".
  assert.match(presence, /if \(std::optional<Reading> reading = ReadDevices\(answer\)\) Set\(/);
  // Only the reader knows the answer's shape, and the policy stays free of browser types so that it builds anywhere.
  assert.match(presenceRead, /FindDouble\("seen"\)/);
  assert.ok(!/#include "base\//.test(presencePolicy) && !/#include "crescent\//.test(presencePolicy));
});

test('hub_chip_smoke is registered where its neighbours are', () => {
  assert.match(smoke, /^\/\/ BEGIN hub-chip-smoke$/m);
  assert.match(smoke, /^\/\/ END hub-chip-smoke$/m);
  assert.match(smoke, /printf\("%d checks, %d failures\\n", g_checks, g_failures\)/);
  assert.match(read('chromium/crescent/BUILD.gn'), /executable\("hub_chip_smoke"\) \{\n  testonly = true\n  sources = \[ "hub_chip_smoke\.cc", "hub_presence_policy\.h", "sync_status_policy\.h" \]\n\}/);
  assert.match(read('chromium/crescent/BUILD.gn'), /^    ":hub_chip_smoke",$/m);
  assert.match(read('tools/check-policy-smokes.sh'), /run_block hub-chip-smoke "\$crescent\/hub_chip_smoke\.cc" "hub_presence_policy\.h sync_status_policy\.h"/);
  assert.match(read('tools/chromium-sync-core-smoke.py'), /'hosted_move_text_smoke', 'hub_chip_smoke',/);
  // The calls main makes are the ones the script runs.
  const main = smoke.slice(smoke.indexOf('int main()'));
  const calls = [...main.matchAll(/^  (\w+)\(\);$/gm)].map(m => m[1]);
  const script = read('tools/check-policy-smokes.sh');
  assert.ok(calls.length >= 5);
  for (const name of calls) assert.ok(script.includes(name), `${name} is run by check-policy-smokes.sh`);
  assert.match(read('chromium/crescent/sidebar_policy_smoke.cc'), /^  HubPresenceRead\(\);$/m);
});
