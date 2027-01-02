// Copyright 2026 Crescent Authors. MIT License.
// The rules of a joined Mac's sync (crescent/mac_sync_policy.h, change_origin.h, phone_sync_collect.h's limits), pure and with synthetic values: when the loop may run, which Profile links with no
// question, what is asked about a Profile with its own library, when a round runs and when it may send, the order of the writes, how much is made at once, how long a failure waits, and what the
// Hub Mac says about itself.
#include <stdio.h>

#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "build/build_config.h"
#include "crescent/change_origin.h"
#include "crescent/first_pull_policy.h"
#include "crescent/held_folders.h"
#include "crescent/hub_claim.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/mass_removal_policy.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/removal_markers.h"
#include <native/core/sync/removals.h>
#include "crescent/site_icon_sync_policy.h"
#include "crescent/synced_accounts.h"
#include "crescent/unplaced_policy.h"
#include "crescent/welcome_window_policy.h"
#include "crescent/workspace_registry.h"
#include <native/core/sync/providers/openssl_crypto.h>
#include <native/core/sync/test/icon_test_support.h>

namespace csync = ::crescent::sync;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

using namespace crescent::mac_sync;

void Eligible() {
  Eligibility e;
  Check(!MayRun(e), "nothing is running before the first pull");
  e.replica_past_first_pull = true;
  Check(!MayRun(e), "a replica past its first pull that has not joined does not run");
  Eligibility not_joined = e;
  not_joined.saved_replica_is_this_accounts = true;
  Check(!MayRun(not_joined), "this account's saved replica that has not joined (no first pull recorded for it) does not run");
  e.joined = true;
  Check(!MayRun(e), "joined, but the saved replica is not this account's: it does not run");
  e.saved_replica_is_this_accounts = true;
  Check(MayRun(e), "joined, this account's, past the first pull: it runs");
  Eligibility paused = e;
  paused.join_paused = true;
  Check(MayRun(paused), "a signed-in Mac cannot be stopped (2026-12-06): the old stop mark is not looked at");
  Eligibility revoked = e;
  revoked.revoked = true;
  Check(!MayRun(revoked), "a Mac the Hub removed stops");
  Eligibility quitting = e;
  quitting.shut_down = true;
  Check(!MayRun(quitting), "a browser that is quitting does not start a round");
  Eligibility forgetting = e;
  forgetting.forgetting = true;
  Check(!MayRun(forgetting), "a replica whose folder is being deleted does not run");
  Eligibility qa;
  qa.qa = true;
  qa.replica_past_first_pull = true;
  Check(MayRun(qa), "the manual QA enrollment runs with no account");
  qa.revoked = true;
  Check(!MayRun(qa), "and stops when revoked");
}

void TestEdits() {
  Check(MayEditForTest(true, "", ""), "a test Hub of the manual QA enrollment holds a test library");
  Check(IsTestHub("127.0.0.1", false) && IsTestHub("192.168.1.20", true), "a test Hub is on this computer, or said it is one");
  Check(!IsTestHub("192.168.1.20", false) && !IsTestHub("10.0.0.2", false) && !IsTestHub("", false), "the enrollment's flag alone makes no test Hub of a person's");
  Check(MayEditForTest(false, "http://127.0.0.1:4100/", "http://127.0.0.1:4100/"), "so is the sync service on this computer that the run named");
  Check(!MayEditForTest(false, "https://sync.crescentbrowser.com/", "http://127.0.0.1:4100/"), "a deployed Cloud library is not edited, whatever the run named");
  Check(!MayEditForTest(false, "http://127.0.0.1:4101/", "http://127.0.0.1:4100/"), "nor another server on this computer");
  Check(!MayEditForTest(false, "", "") && !MayEditForTest(false, "https://sync.crescentbrowser.com/", ""), "nor anything when the run named no service");
}

void Starter() {
  ProfileFacts f;
  f.may_be_published = true;
  f.registry_valid = true;
  f.spaces = 1;
  f.folders_known = true;
  f.pins_known = true;
  Check(IsStarterProfile(f) && !HasOwnLibrary(f), "one Space, nothing else: a starter Profile");
  ProfileFacts none = f;
  none.spaces = 0;
  Check(IsStarterProfile(none), "no Space yet is a starter Profile too");
  ProfileFacts renamed = f;
  renamed.space_customized = true;
  Check(!IsStarterProfile(renamed) && HasOwnLibrary(renamed), "a Space the person renamed or gave an icon: its own library, so it is asked about");
  base::DictValue space = base::DictValue().Set("id", "s1").Set("name", "Home");
  Check(crescent::IsUntouchedSpaceRecord(space), "the Space the browser made is untouched");
  space.Set(crescent::kSpaceStandInKey, true);
  Check(crescent::IsUntouchedSpaceRecord(space), "and still when a join marked it a stand-in");
  space.Set(crescent::kSpaceHubIdKey, "hub-space");
  space.Set(crescent::kSpaceStandInPinsKey, base::ListValue().Append("pin-1"));
  Check(crescent::IsUntouchedSpaceRecord(space), "and what sync notes in it does not make it the person's");
  for (const char* key : {"icon", "color", "look"}) {
    base::DictValue own = space.Clone();
    own.Set(key, "x");
    Check(!crescent::IsUntouchedSpaceRecord(own), std::string("a Space with its own ") + key + " is the person's");
  }
  space.Set("name", "Desk");
  Check(!crescent::IsUntouchedSpaceRecord(space), "and so is a renamed one");
  ProfileFacts two = f;
  two.spaces = 2;
  Check(!IsStarterProfile(two) && HasOwnLibrary(two), "two Spaces: its own library");
  ProfileFacts folder = f;
  folder.folders = 1;
  Check(!IsStarterProfile(folder) && HasOwnLibrary(folder), "a folder of its own: its own library");
  ProfileFacts pin = f;
  pin.pins = 1;
  Check(!IsStarterProfile(pin) && HasOwnLibrary(pin), "a pin: its own library");
  ProfileFacts favorite = f;
  favorite.favorites = 1;
  Check(!IsStarterProfile(favorite) && HasOwnLibrary(favorite), "a Favorite: its own library");
  ProfileFacts imported = f;
  imported.has_import_library = true;
  Check(!IsStarterProfile(imported) && HasOwnLibrary(imported), "an import's library: its own library");
  ProfileFacts closed = f;
  closed.pins_known = false;
  Check(!IsStarterProfile(closed) && !HasOwnLibrary(closed), "pins that cannot be counted yet (no window): neither, it waits");
  ProfileFacts restoring = f;
  restoring.may_be_published = false;
  Check(!IsStarterProfile(restoring) && !HasOwnLibrary(restoring), "a Profile still restoring, private or marked for deletion: neither");
  ProfileFacts damaged = f;
  damaged.registry_valid = false;
  Check(!IsStarterProfile(damaged) && !HasOwnLibrary(damaged), "a damaged registry: neither (it is not read)");
  ProfileFacts unreadable_folders = f;
  unreadable_folders.folders_known = false;
  Check(!IsStarterProfile(unreadable_folders), "a folder record that cannot be read is not 'no folders'");
}

void Linking() {
  using S = LinkStep;
  // (already linked, hub.mac known absent, hub.mac present, readable, starter, own library, choice)
  Check(NextLinkStep(true, false, true, true, true, false, Choice::kNone) == S::kNothing, "linked already: nothing");
  Check(NextLinkStep(false, false, false, true, true, false, Choice::kNone) == S::kWaitForHubMac, "no Hub record yet and the pull is not done: wait");
  Check(NextLinkStep(false, true, false, true, true, false, Choice::kNone) == S::kUpdateHubMac, "a complete pull with no Hub record: the Hub Mac is an older build, and nothing is linked");
  Check(NextLinkStep(false, false, true, false, true, false, Choice::kNone) == S::kWaitForProfile, "a Profile that cannot be read yet waits");
  Check(NextLinkStep(false, false, true, true, true, false, Choice::kNone) == S::kLinkNow, "a starter Profile links with no question");
  Check(NextLinkStep(false, false, true, true, false, true, Choice::kNone) == S::kAsk, "a Profile with its own library is asked, and nothing is linked");
  Check(NextLinkStep(false, false, true, true, false, true, Choice::kMerge) == S::kLinkNow, "merge links it");
  Check(NextLinkStep(false, false, true, true, false, true, Choice::kKeep) == S::kKeepApart, "keep leaves it and makes a new Profile for the Hub's library");
  Check(NextLinkStep(false, false, true, true, false, false, Choice::kMerge) == S::kWaitForProfile, "neither starter nor own library (cannot tell yet): wait, whatever was chosen");
  Check(NextLinkStep(false, false, true, true, true, false, Choice::kKeep) == S::kLinkNow, "a starter Profile links whatever the choice");
  Check(NextLinkStep(false, false, true, true, false, true, Choice::kNone, true) == S::kKeepApart && NextLinkStep(false, false, true, true, false, true, Choice::kMerge, true) == S::kKeepApart,
        "what another account's library put in a Profile is never merged into this one's: nothing is asked, and a new Profile gets the Hub's library");
  Check(NextLinkStep(false, false, true, true, true, false, Choice::kNone, true) == S::kLinkNow, "with nothing of its own left in it, it links");
  Check(HoldsAnotherAccountsLibrary("user-a", "user-b") && !HoldsAnotherAccountsLibrary("user-a", "user-a") && !HoldsAnotherAccountsLibrary("", "user-b") && !HoldsAnotherAccountsLibrary("user-a", ""),
        "another account's is one synced for a different account, when both are known");
}

void Rounds() {
  RoundFacts f;
  f.now_ms = 100 * 1000;
  f.last_pull_ms = 95 * 1000;
  Check(NextRound(f) == RoundReason::kNone, "5 s after a pull nothing is due");
  f.last_pull_ms = 85 * 1000;
  Check(NextRound(f) == RoundReason::kPull, "10 s after a pull the next is due");
  f.last_pull_ms = -1;
  Check(NextRound(f) == RoundReason::kPull, "no pull yet: one is due");
  f.local_change_ready = true;
  Check(NextRound(f) == RoundReason::kLocalChange, "a change that has held still is sent");
  f.send_owed = true;
  Check(NextRound(f) == RoundReason::kOwed, "what the record owes comes before a new change");
  f.coverage_due = true;
  Check(NextRound(f) == RoundReason::kCoverage, "a Profile that became readable is applied to first");
  f.requested = true;
  Check(NextRound(f) == RoundReason::kRequested, "Sync now comes first");
  f.busy = true;
  Check(NextRound(f) == RoundReason::kNone, "never two rounds at once");
  f.busy = false;
  f.not_before_ms = f.now_ms + 1000;
  Check(NextRound(f) == RoundReason::kRequested, "Sync now is not held back by a back-off");
  f.requested = false;
  Check(NextRound(f) == RoundReason::kNone, "a back-off holds everything else back");
  // While this Mac is being made the Hub (hub_move.h) the replica holds still: no round starts for any reason, the person's Sync now included.
  RoundFacts held;
  held.now_ms = 100 * 1000;
  held.last_pull_ms = -1;
  held.requested = held.send_owed = held.local_change_ready = held.coverage_due = true;
  Check(NextRound(held) == RoundReason::kRequested, "(without the pause everything is due)");
  held.paused = true;
  Check(NextRound(held) == RoundReason::kNone, "a pause for a move of the Hub holds every round, whatever was asked");
  held.paused = false;
  Check(NextRound(held) == RoundReason::kRequested, "and lifting it brings them back");
  Check(BackoffMs(0) == 0 && BackoffMs(1) == 10 * 1000 && BackoffMs(2) == 20 * 1000 && BackoffMs(3) == 40 * 1000, "a failure waits 10 s, doubling");
  Check(BackoffMs(10) == kMaxBackoffMs && BackoffMs(100) == kMaxBackoffMs && BackoffMs(-1) == 0, "and never longer than five minutes");
}

// Crescent Cloud: a socket says when something changed, so the clock only reconciles; without one the service is asked less often than a Hub in the same room.
void HostedRounds() {
  Check(HostedPullEveryMs(true) == kHostedReconcileMs && HostedPullEveryMs(false) == kHostedFallbackMs, "the socket decides how often Crescent Cloud is asked");
  RoundFacts f;
  f.now_ms = 1000 * 1000;
  f.pull_every_ms = HostedPullEveryMs(true);
  f.last_pull_ms = f.now_ms - 60 * 1000;
  Check(NextRound(f) == RoundReason::kNone, "with the socket open, a minute after a pull nothing is due");
  f.pull_pending = true;
  Check(NextRound(f) == RoundReason::kPull, "a change the socket announced (or an interrupted pull) is pulled at once");
  f.not_before_ms = f.now_ms + 1000;
  Check(NextRound(f) == RoundReason::kNone, "but a back-off still holds it");
  f.not_before_ms = 0;
  f.pull_pending = false;
  f.pull_every_ms = HostedPullEveryMs(false);
  Check(NextRound(f) == RoundReason::kPull, "without the socket, after half a minute");

  WatchFacts watch;
  watch.linked = watch.pulled_once = true;
  watch.now_ms = 1000;
  Check(MayWatch(watch), "a joined Mac long-polls its Hub");
  watch.hosted = true;
  Check(!MayWatch(watch), "Crescent Cloud has its own socket: no long poll");
}

// The sweep of unused saved pages: only for a library on Crescent Cloud, only while sync is up to date, and when the last look said to come back.
void Sweeps() {
  SweepFacts f;
  f.hosted = f.up_to_date = true;
  f.now_ms = 1800000000000;
  f.due_ms = f.now_ms + kSweepAfterStartMs;
  Check(!MaySweep(f), "not before some minutes after start");
  f.now_ms = f.due_ms;
  Check(MaySweep(f), "then it looks");
  SweepFacts busy = f, personal = f, behind = f;
  busy.busy = true;
  personal.hosted = false;
  behind.up_to_date = false;
  Check(!MaySweep(busy) && !MaySweep(personal) && !MaySweep(behind), "not while one is under way, for a Personal Hub, or while sync is not up to date");
  f.due_ms = f.now_ms + kSweepLatestMs;
  Check(!MaySweep(f), "the latest a look can ask for is waited out");
  f.due_ms += 1;
  Check(MaySweep(f), "a due time further off than that means the clock was set back: it looks");
  Check(SweepNextMs(true, 0) == kSweepSoonestMs && SweepNextMs(true, 3 * 60 * 60 * 1000) == 3 * 60 * 60 * 1000 && SweepNextMs(true, 100 * kSweepLatestMs) == kSweepLatestMs,
        "the answer says when, within bounds");
  Check(SweepNextMs(false, 0) == kSweepFailedAgainMs, "a look that failed outright is tried again in an hour");
}

void Sending() {
  // (pull reached the Hub, record readable, ids readable, actions left, the gate allows)
  Check(MaySend(true, true, true, false, true), "right after a pull that reached the Hub, with everything readable");
  Check(!MaySend(false, true, true, false, true), "nothing is sent after a pull that did not reach the Hub: nothing is queued while it is off");
  Check(!MaySend(true, false, true, false, true), "nothing is sent against a record that cannot be read");
  Check(!MaySend(true, true, false, false, true), "nor against ids that cannot be read");
  Check(!MaySend(true, true, true, true, true), "nor while the Hub's changes are still to be made here (what is not here yet must not read as deleted)");
  Check(!MaySend(true, true, true, false, false), "nor when the gate has not said the browser held still");
}

void Writes() {
  Check(WriteOrderOk({Write::kIds, Write::kPrefs, Write::kRecord}), "ids, prefs, record");
  Check(WriteOrderOk({Write::kIds, Write::kRecord}), "a round that changed no Profile's prefs skips that step");
  Check(WriteOrderOk({Write::kRecord}) && WriteOrderOk({}), "the record alone, or nothing");
  Check(!WriteOrderOk({Write::kRecord, Write::kPrefs}), "a record written ahead of the prefs it describes is never allowed");
  Check(!WriteOrderOk({Write::kRecord, Write::kIds}), "nor ahead of the ids");
  Check(!WriteOrderOk({Write::kPrefs, Write::kIds}), "nor the prefs ahead of the ids");
  Check(!WriteOrderOk({Write::kIds, Write::kIds}), "nor a write twice in a round");
  Check(kActionsAtOnce == 150, "150 actions at a time");
  Check(ActionsLeftAfter(0) == 0 && ActionsLeftAfter(150) == 0 && ActionsLeftAfter(151) == 1 && ActionsLeftAfter(400) == 250, "only what the limit left unrun is left");
  Check(NoProgress(151, 0) && !NoProgress(151, 1) && !NoProgress(150, 0) && !NoProgress(0, 0), "a batch that made nothing of a plan that is more than a batch makes no progress, and a smaller or a partly made one does");
  Check(MaySend(true, true, true, ActionsLeftAfter(3) > 0, true), "three actions the browser refused do not stop the send");
  Check(AnswersUsedBy(true, 150) && !AnswersUsedBy(true, 151) && !AnswersUsedBy(false, 3), "an answer is kept until its plan ran whole");
}

void HubMac() {
  Check(HubMacName("  Mac mini  ") == "Mac mini", "a name is trimmed");
  Check(HubMacName(std::string("Mac\x01 mini\x7f")) == "Mac mini", "control characters are dropped");
  Check(HubMacName("   ").empty() && HubMacName("").empty(), "a blank name is none");
  const std::string long_name(100, 'a');
  Check(HubMacName(long_name).size() == 64, "a long name is cut to 64 bytes");
  std::string accents;
  for (int i = 0; i < 40; ++i) accents += "\xC3\xA9";  // 80 bytes of two-byte letters
  const std::string cut = HubMacName(accents);
  Check(cut.size() <= 64 && cut.size() % 2 == 0, "and never in the middle of a character");
  Check(ValidProfileNodeId("0f1e2d3c-aaaa-bbbb-cccc-1234567890ab") && !ValidProfileNodeId("") && !ValidProfileNodeId("root") && !ValidProfileNodeId("trash") && !ValidProfileNodeId("a b") &&
            !ValidProfileNodeId(std::string(129, 'a')),
        "a Profile id is what the core accepts");
  const auto value = MakeHubMacValue("0f1e2d3c-aaaa-bbbb-cccc-1234567890ab", "Mac mini");
  Check(value && value->profile == "0f1e2d3c-aaaa-bbbb-cccc-1234567890ab" && value->name == "Mac mini", "the record says which Profile hosts the Hub and what the Mac is called");
  Check(!MakeHubMacValue("root", "Mac mini") && !MakeHubMacValue("0f1e2d3c-aaaa-bbbb-cccc-1234567890ab", "  "), "nothing is said without a Profile id or a name");
  struct Node { std::string type, parent; };
  const std::map<std::string, std::string> hosts{{"Profile 2", "second"}, {"Default", "first"}};
  const std::map<std::string, Node> both{{"first", {"profile", "root"}}, {"second", {"profile", "root"}}}, second_only{{"second", {"profile", "root"}}}, trashed{{"first", {"profile", "trash"}}, {"second", {"profile", "root"}}};
  const auto named = [](const std::map<std::string, std::string>& of, const std::set<std::string>& excluded, const std::map<std::string, Node>& tree) {
    return HubMacProfile(HubMacCandidates(of, excluded), tree);
  };
  Check(named(hosts, {}, both) == "first", "the record names the first host by folder name");
  Check(named(hosts, {"Default"}, both) == "second", "a host the Hub leaves out does not stand in the way of the next");
  Check(named(hosts, {}, second_only) == "second" && named(hosts, {}, trashed) == "second", "nor does one the tree does not have");
  Check(named(hosts, {"Default", "Profile 2"}, both).empty() && named(hosts, {}, {}).empty() && named({}, {}, both).empty(), "no host the Hub publishes and has: nothing is said");
}

void Origin() {
  using namespace crescent;
  Check(!CurrentChangeOrigin().from_sync() && CurrentChangeOrigin().actor == ChangeActor::kUser, "a change nobody tagged is the person's");
  {
    ScopedChangeOrigin sync_origin(ChangeActor::kSync, "hub");
    Check(CurrentChangeOrigin().from_sync() && CurrentChangeOrigin().name == "hub", "inside, it is sync's, from the hub");
    {
      ScopedChangeOrigin merge(ChangeActor::kSync, "mac-link");
      Check(CurrentChangeOrigin().name == "mac-link", "nested, the inner one");
    }
    Check(CurrentChangeOrigin().name == "hub" && CurrentChangeOrigin().from_sync(), "and the outer one is back");
  }
  Check(!CurrentChangeOrigin().from_sync() && CurrentChangeOrigin().name.empty(), "outside, the person's again");
  Check(std::string(ChangeActorName(ChangeActor::kUser)) == "user" && std::string(ChangeActorName(ChangeActor::kImport)) == "import" && std::string(ChangeActorName(ChangeActor::kSync)) == "sync" &&
            std::string(ChangeActorName(ChangeActor::kScript)) == "script" && std::string(ChangeActorName(ChangeActor::kAgent)) == "agent",
        "the names are the protocol's actor types");
}

// The whole library on every Mac: which Profiles go into the library by themselves, which are made here, and which get a window that is never shown.
void WholeLibrary() {
  using V = std::vector<std::string>;
  LibraryMoment m;
  m.linked = m.lists_known = m.up_to_date = true;
  Check(MayKeepLibraryWhole(m), "between rounds, once linked and up to date");
  for (bool LibraryMoment::*stop : {&LibraryMoment::round, &LibraryMoment::paused, &LibraryMoment::pull_running, &LibraryMoment::welcome_open, &LibraryMoment::working}) {
    LibraryMoment held = m;
    held.*stop = true;
    Check(!MayKeepLibraryWhole(held), "not while something else is under way");
  }
  for (bool LibraryMoment::*need : {&LibraryMoment::linked, &LibraryMoment::lists_known, &LibraryMoment::up_to_date}) {
    LibraryMoment early = m;
    early.*need = false;
    Check(!MayKeepLibraryWhole(early), "not before this Mac is in step");
  }

  // The Mac that made the library imported four Profiles: "Default" is linked, the three others go in, in order.
  LibraryMemory founder;
  Check(ProfilesToSync(true, {"Default", "Profile 1", "Profile 2", "Profile 3"}, {"Default"}, founder).empty(), "nothing before it is decided what stays local");
  founder.known = true;
  founder.local_only = KeptToItself(/*made_the_library=*/true, {"Profile 1", "Profile 2", "Profile 3"});
  Check(founder.local_only.empty(), "the Mac that made the library keeps nothing to itself");
  Check(ProfilesToSync(true, {"Default", "Profile 1", "Profile 2", "Profile 3"}, {"Default"}, founder) == V{"Profile 1", "Profile 2", "Profile 3"}, "every imported Profile goes into the library");
  Check(ProfilesToSync(true, {"Default", "Profile 1"}, {"Default", "Profile 1"}, founder).empty(), "one kept apart, waiting or resting does not");
  Check(ProfilesToSync(false, {"Default", "Profile 1"}, {"Default"}, founder).empty(), "not on a Mac joined to a Hub on another Mac");
  // A Mac that joined keeps what it had; what is made there later goes in.
  LibraryMemory joined;
  joined.known = true;
  joined.local_only = KeptToItself(false, {"Profile 1"});
  Check(ProfilesToSync(true, {"Default", "Profile 1", "Profile 2"}, {"Default"}, joined) == V{"Profile 2"}, "a joined Mac's own earlier Profiles stay its own");

  Check(ProfilesToBringIn({"b", "c", "d"}, {}, joined, 1) == V{"b", "c", "d"}, "every Profile of the library is made here");
  joined.let_go = {"c"};
  Check(ProfilesToBringIn({"b", "c", "d"}, {"d"}, joined, 1) == V{"b"}, "but not one deleted here, nor one being made or resting");
  V many, folders;
  for (int i = 0; i < 12; ++i) {
    many.push_back("r" + std::to_string(i));
    folders.push_back("Profile " + std::to_string(i + 1));
  }
  Check(ProfilesToBringIn(many, {}, founder, 1).size() == kFirstJoinProfiles && ProfilesToBringIn(many, {}, founder, 9).empty(), "at most 8 beside the first");
  Check(ProfilesToSync(true, folders, {}, founder).size() == folders.size(), "every Profile goes in, however many");

  Check(WantsNeverShownWindow(true, false, false), "a Profile that never had a window gets one nobody sees");
  Check(!WantsNeverShownWindow(false, false, false) && !WantsNeverShownWindow(true, true, false) && !WantsNeverShownWindow(true, false, true), "not one that does not sync, has one, or has saved tabs");
  Check(LibraryRestMs(1) == 15'000 && LibraryRestMs(2) == 30'000 && LibraryRestMs(20) == 600'000 && LibraryRestMs(0) == 15'000, "a failed step rests longer each time");
}

void Limits() {
  using namespace crescent::phone_sync;
  const std::set<std::string> linked = {"Default", "Profile 3"};
  Check(FolderMayBeRead(nullptr, nullptr, "anything"), "the Hub Mac reads every Profile");
  Check(FolderMayBeRead(&linked, nullptr, "Default") && FolderMayBeRead(&linked, nullptr, "Profile 3"), "a joined Mac reads the Profiles it linked");
  Check(!FolderMayBeRead(&linked, nullptr, "Profile 1") && !FolderMayBeRead(&linked, nullptr, "") && !FolderMayBeRead(&linked, nullptr, "default"), "and no other (not by a name that is nearly the same)");
  const std::set<std::string> none;
  Check(!FolderMayBeRead(&none, nullptr, "Default"), "with nothing linked, nothing is read");

  // A plan of 400 actions: 150 are made, the rest are not done and not refused, and the record plans the rest again.
  crescent::sync::PublishSnapshot snapshot;
  snapshot.covered = {"p"};
  crescent::sync::PublishNode profile;
  profile.id = "p";
  profile.type = "profile";
  profile.parent = "root";
  profile.name = "P";
  snapshot.nodes.push_back(profile);
  crescent::sync::ApplyPlan plan;
  for (int i = 0; i < 400; ++i) {
    crescent::sync::ApplyAction action;
    action.kind = crescent::sync::ApplyAction::Kind::kCreate;
    action.type = "pin";
    action.id = "pin" + std::to_string(i);
    action.profile = "p";
    action.parent = "p_s";
    plan.actions.push_back(action);
  }
  int ran = 0;
  size_t refused = 0;
  const std::vector<bool> done = RunApplyActions(plan, snapshot, [&ran](const crescent::sync::ApplyAction&) { ++ran; return true; }, &refused, kActionsAtOnce);
  Check(ran == 150 && refused == 0 && done.size() == 400, "150 of 400 actions are made");
  Check(std::count(done.begin(), done.end(), true) == 150 && done[0] && done[149] && !done[150] && !done[399], "the first 150, in order (parents before what is in them)");
  ran = 0;
  const std::vector<bool> all = RunApplyActions(plan, snapshot, [&ran](const crescent::sync::ApplyAction&) { ++ran; return true; }, &refused);
  Check(ran == 400 && std::count(all.begin(), all.end(), true) == 400, "with no limit all are made (the Hub Mac's way)");
  // An action for a Profile the round did not read is refused, and counts toward the limit.
  crescent::sync::ApplyPlan foreign;
  crescent::sync::ApplyAction other;
  other.kind = crescent::sync::ApplyAction::Kind::kCreate;
  other.type = "pin";
  other.id = "x";
  other.profile = "someone-else";
  other.parent = "q";
  foreign.actions.push_back(other);
  ran = 0;
  refused = 0;
  RunApplyActions(foreign, snapshot, [&ran](const crescent::sync::ApplyAction&) { ++ran; return true; }, &refused, kActionsAtOnce);
  Check(ran == 0 && refused == 1, "an action in a Profile that was not read is refused, never run");
}

// Welcome only ever appears in its own window: a main-page commit in a browser tab is moved out, and nothing else is.
void WelcomeWindow() {
  namespace ww = crescent::welcome_window;
  Check(ww::IsMainWelcomePath("") && ww::IsMainWelcomePath("welcome.html") && ww::IsMainWelcomePath("?step=8") && ww::IsMainWelcomePath("#look"), "the main Welcome page, with or without a step or a fragment, is Welcome");
  Check(!ww::IsMainWelcomePath("guide") && !ww::IsMainWelcomePath("practice") && !ww::IsMainWelcomePath("welcome.css") && !ww::IsMainWelcomePath("guide?x=1"), "Getting Started, the practice page and the resources are not Welcome");
  ww::Facts tab;
  tab.main_welcome_page = tab.in_tab_strip = tab.regular_profile = tab.picker_available = true;
  Check(ww::MoveToWindow(tab), "Welcome in a tab of a regular browser window moves to its own window");
  ww::Facts f = tab;
  f.in_tab_strip = false;
  Check(!ww::MoveToWindow(f), "the picker's own Welcome page (in no tab strip) is never touched");
  f = tab;
  f.main_welcome_page = false;
  Check(!ww::MoveToWindow(f), "Getting Started and the practice page stay tabs");
  f = tab;
  f.regular_profile = false;
  Check(!ww::MoveToWindow(f), "a Private or Guest window never gets the setup window");
  f = tab;
  f.picker_available = false;
  Check(!ww::MoveToWindow(f), "a build with no picker window (or the page-level QA switch) leaves the tab");
  f = tab;
  f.already_moved = true;
  Check(!ww::MoveToWindow(f), "a page that was moved once is not moved again (no loop)");
  Check(ww::KeepWindowOpen(1) && ww::KeepWindowOpen(0) && !ww::KeepWindowOpen(2), "the only tab of a window becomes a new tab page; another tab just closes");
}


// B3: a mass removal waits, its words, and what the person's answers do to a send.
csync::PublishNode PNode(const std::string& id, const std::string& type, const std::string& parent, const std::string& name = std::string()) {
  csync::PublishNode n;
  n.id = id; n.type = type; n.parent = parent; n.name = name;
  if (type == "pin") { n.url = "https://example.com/" + id; n.title = id; }
  return n;
}
void MassRemovals() {
  using namespace crescent::mass_removal;
  Check(csync::IsMassRemoval(26, 100) && !csync::IsMassRemoval(25, 40) && !csync::IsMassRemoval(30, 200) && csync::IsMassRemoval(51, 200) && !csync::IsMassRemoval(26, 104), "mass removal: more than 25 and more than a quarter");
  // The sending side asks nothing: what this computer's own large deletion is goes at once (the core has a marker for it, removals.h), and what is merely missing is brought back. Only what the Hub
  // brings in with no mark that a person made it is held; the answers for it:
  Answers both_ways;
  const Held both_question{"p", "Work", 45, 61};
  Answer(&both_ways, both_question, true);
  Check(both_ways.apply_remove.count("p") && !both_ways.apply_keep.count("p"), "remove: the answer is for the nodes the question showed");
  Answer(&both_ways, both_question, false);
  Check(both_ways.apply_keep.count("p") && !both_ways.apply_remove.count("p"), "the last answer for a Profile is the one that stands");
  // The words.
  Held apply{"p", "Work", 212, 600};
  Check(Question(apply, "your Hub").find("your Hub removed 212 pages and folders from Work") != std::string::npos && RemoveLabel() == "Remove them here" && KeepLabel() == "Keep them", "the question for what the Hub removed");
  Check(Question({"p", "", 1, 2}, "x").find("1 page or folder from this Profile") != std::string::npos, "one removal and no name");
  Check(Question(apply, "your Hub").find("fewer on this " CRESCENT_COMPUTER) == std::string::npos && RemoveLabel() != "Remove them everywhere", "no question is about what this Mac would send");
  // Spaces that went.
  Check(SpacesRemovedText({"Work"}, "your Hub").find("\xe2\x80\x9cWork\xe2\x80\x9d was deleted on your Hub. It is gone here too, and the pages it held are in the Archive.") == 0, "one Space that went, main Space not known");
  Check(SpacesRemovedText({"Work"}, "your Hub", {"Home"}) == "\xe2\x80\x9cWork\xe2\x80\x9d was deleted on your Hub. It is gone here too, and the pages it held are in the Archive of \xe2\x80\x9cHome\xe2\x80\x9d.", "one Space that went: its pages are in the main Space's Archive");
  Check(SpacesRemovedText({"A", "B"}, "your Hub", {"Home", "Home"}).find("held are in the Archive of \xe2\x80\x9cHome\xe2\x80\x9d.") != std::string::npos, "several Spaces of one main Space");
  Check(SpacesRemovedText({"A", "B"}, "your Hub", {"Home", "Main"}).find("held are in the Archive of each Profile's main Space.") != std::string::npos, "several Profiles' main Spaces");
  // Which Space keeps the pages of a Space that goes, as the held question and the notice say it.
  {
    csync::PublishSnapshot snap;
    snap.nodes = {PNode("pa", "profile", "root", "Work"), PNode("s1", "space", "pa", "Home"), PNode("s2", "space", "pa", "Reading"), PNode("s3", "space", "pa", "Later"), PNode("pb", "profile", "root", "Play"), PNode("t1", "space", "pb", "Fun"), PNode("t2", "space", "pb", "More")};
    Check(MainSpaceIn(snap, "pa")->name == "Home" && MainSpaceIn(snap, "pb")->name == "Fun" && !MainSpaceIn(snap, "nope"), "the main Space is the Profile's first");
    // Where a pull's Delete Space put the pages: a later removal of that Space takes them on.
    ArchivedSpaces archived;
    NoteArchived(&archived, "pa_s1", "s1", {"pa", "s2", "Reading"});
    NoteArchived(&archived, "pb_t2", "t2", {"pb", "t1", "Fun"});
    Check(archived["pa_s1"].name == "Reading" && archived["pb_t2"].name == "Fun", "the Space each removal named");
    NoteArchived(&archived, "pa_s2", "s2", {"pa", "s3", "Later"});
    Check(archived["pa_s1"].name == "Later" && archived["pa_s1"].space == "s3" && archived["pa_s2"].name == "Later" && archived["pb_t2"].name == "Fun", "pages put under a Space that goes next move on with it");
    // A browser's Space id is its Profile's own: another Profile's removal of the same id moves nothing here.
    NoteArchived(&archived, "pb_s3", "s3", {"pb", "t1", "Fun"});
    Check(archived["pa_s1"].name == "Later" && archived["pa_s2"].space == "s3" && archived["pb_s3"].name == "Fun", "two Profiles with a Space of one id are kept apart");
    // A round of two batches, the two removals on either side of the limit: Home's pages go to Reading by the last action of the first batch, and Reading goes with the first of the next.
    csync::ApplyPlan first;
    csync::ApplyAction filler;
    filler.kind = csync::ApplyAction::Kind::kSetContent;
    filler.type = "pin";
    filler.profile = "pa";
    first.actions.assign(kActionsAtOnce - 1, filler);
    csync::ApplyAction removal = filler;
    removal.kind = csync::ApplyAction::Kind::kRemove;
    removal.type = "space";
    removal.id = "s1";
    first.actions.push_back(removal);
    removal.id = "s2";
    first.actions.push_back(removal);
    csync::ApplyPlan rest;
    rest.actions = {removal};
    csync::PublishSnapshot browser = snap;
    browser.covered = {"pa"};
    csync::PublishSnapshot without_home = browser;
    without_home.nodes.erase(without_home.nodes.begin() + 1);
    // The browser's Spaces by (Profile, id), as they are when a notice is written, and the notices written.
    std::map<std::pair<std::string, std::string>, std::string> names = {{{"pa", "s2"}, "Reading"}, {{"pa", "s3"}, "Later"}, {{"pb", "s3"}, "Elsewhere"}};
    std::vector<std::string> told;
    // A round's record, as mac_sync.cc's Round holds it: it tells when the round is destroyed.
    const auto start_round = [&] {
      auto round = std::make_unique<SpacesGone>();
      round->at_end = [&](const SpacesGone& gone) {
        told.push_back(gone.Text("your Hub", [&](const std::string& profile, const std::string& space) {
          const auto found = names.find({profile, space});
          return found == names.end() ? std::string() : found->second;
        }));
      };
      return round;
    };
    const auto batch = [&](SpacesGone* round, const csync::ApplyPlan& plan, const csync::PublishSnapshot& has, bool works) {
      const auto run = [&](const csync::ApplyAction& a) {
        if (works && a.type == "space") NoteArchived(&round->archived, a.id, a.id, {"pa", a.id == "s1" ? "s2" : "s3", "as it was called"});
        return works;
      };
      round->Add(plan, crescent::phone_sync::RunApplyActions(plan, has, run, nullptr, kActionsAtOnce), has);
    };
    const std::string gone_both = "\xe2\x80\x9cHome\xe2\x80\x9d and \xe2\x80\x9cReading\xe2\x80\x9d were deleted";
    const std::string home = "\xe2\x80\x9cHome\xe2\x80\x9d was deleted";
    const auto in = [](const std::string& space) { return "held are in the Archive of \xe2\x80\x9c" + space + "\xe2\x80\x9d."; };
    const std::string in_no_name = "held are in the Archive.";
    auto round = start_round();
    batch(round.get(), first, browser, true);
    Check(ActionsLeftAfter(first.actions.size()) == 1 && round->names == std::vector<std::string>{"Home"} && told.empty(), "the first batch removes one of them, leaves one, and tells nothing yet");
    batch(round.get(), rest, without_home, true);
    Check(told.empty(), "nothing is told while the round goes on");
    round.reset();
    Check(told.size() == 1 && told[0].find(gone_both) == 0 && told[0].find(in("Later")) != std::string::npos, "one notice when the round ends, naming where the pages ended up");
    // The second batch keeps failing: the round that removed Home tells it as it ends, the rounds that remove nothing tell nothing, and the one that removes Reading tells only that.
    told.clear();
    round = start_round();
    batch(round.get(), first, browser, true);
    batch(round.get(), rest, without_home, false);
    round.reset();
    Check(told.size() == 1 && told[0].find(home) == 0 && told[0].find(in("Reading")) != std::string::npos, "a round cut short tells what it removed");
    round = start_round();
    batch(round.get(), rest, without_home, false);
    round.reset();
    Check(told.size() == 1, "a round that removed nothing tells nothing");
    round = start_round();
    batch(round.get(), rest, without_home, true);
    round.reset();
    Check(told.size() == 2 && told[1].find("\xe2\x80\x9cReading\xe2\x80\x9d was deleted") == 0 && told[1].find("Home") == std::string::npos && told[1].find(in("Later")) != std::string::npos,
          "nothing of an earlier round is carried into a later one");
    // The Space that keeps the pages is renamed between the batches, then (another round) is not there any more when the notice is written.
    told.clear();
    round = start_round();
    batch(round.get(), first, browser, true);
    batch(round.get(), rest, without_home, true);
    names[{"pa", "s3"}] = "Someday";
    round.reset();
    Check(told.size() == 1 && told[0].find(in("Someday")) != std::string::npos, "the name is the one the Space has when the notice is written");
    names.erase({"pa", "s3"});
    round = start_round();
    batch(round.get(), first, browser, true);
    batch(round.get(), rest, without_home, true);
    round.reset();
    Check(told.size() == 2 && told[1].find(in_no_name) != std::string::npos, "that Space is gone: only the Archive is said, and another Profile's Space of that id is not taken for it");
    Check(SpacesRemovedText({"A", "B"}, "your Hub", {"Home", ""}).find(in_no_name) != std::string::npos, "one of two is not known: only the Archive is said");
    Held asked{"pa", "Work", 40, 100, "Home"};
    Check(Question(asked, "your Hub").find("Nothing has been removed here. If a Space is among them, its pages go to the Archive of \xe2\x80\x9cHome\xe2\x80\x9d.") != std::string::npos, "the held question says where a deleted Space's pages go");
    // The name is given only when it is certain: not when that Space is itself to go, and not when the pull also reorders.
    const std::string unnamed = "If a Space is among them, its pages go to the Archive of the first Space that stays.";
    crescent::sync::ApplyPlan::Held waiting{"pa", 40, 100};
    waiting.spaces = {"s2"};
    const Held sure = HeldApply(snap, waiting);
    Check(sure.main_space == "Home" && !sure.first_that_stays && sure.profile_name == "Work" && sure.removed == 40 && sure.total == 100, "another Space is to go: the main Space is named");
    waiting.spaces = {"s2", "s1"};
    const Held leaves = HeldApply(snap, waiting);
    Check(leaves.main_space.empty() && Question(leaves, "your Hub").find(unnamed) != std::string::npos && Question(leaves, "your Hub").find("Home") == std::string::npos, "the main Space is to go: it is not named");
    waiting.spaces.clear();
    waiting.reorders_spaces = true;
    const Held moving = HeldApply(snap, waiting);
    Check(moving.main_space.empty() && Question(moving, "your Hub").find(unnamed) != std::string::npos && !(moving == sure), "the pull also reorders: no Space is named");
    // An unfinished Space is first: it is not among the synced ones, and the pages of a Space that goes are kept under it.
    waiting.reorders_spaces = false;
    waiting.spaces = {"s2"};
    csync::PublishSnapshot unfinished = snap;
    unfinished.unfinished_first = {"pa"};
    const Held draft = HeldApply(unfinished, waiting);
    Check(draft.main_space.empty() && Question(draft, "your Hub").find(unnamed) != std::string::npos && Question(draft, "your Hub").find("Home") == std::string::npos, "an unfinished Space is first: no Space is named");
    unfinished.unfinished_first = {"pb"};
    Check(HeldApply(unfinished, waiting).main_space == "Home", "another Profile's unfinished Space changes nothing");
  }
  const std::string many = SpacesRemovedText({"A", "B", "C", "D", "E"}, "your Hub");
  Check(many.find("and 2 more were deleted") != std::string::npos && many.find("They are gone here too") != std::string::npos, "several Spaces that went");
}

// B4/B6: notices, the look gap, wake sources and the long poll.
void Phase_B_Rules() {
  Check(LookGapMs(0) == kLookEveryMs && LookGapMs(10) == kLookEveryMs && LookGapMs(80) == 8000 && LookGapMs(400) == 40000 && LookGapMs(-5) == kLookEveryMs, "the look gap is 100 times what a look costs, never under 5 s");
  {
    DeviceLook look;
    Check(!DeviceLookDue(&look, 1000, 600), "nobody is at the computer: nothing is asked");
    Check(DeviceLookDue(&look, 6000, 0), "somebody came: asked at once");
    Check(!DeviceLookDue(&look, 11000, 0) && DeviceLookDue(&look, 16000, 3), "then every ten seconds");
    int asked = 0;
    for (int64_t now = 21000; now <= 126000; now += 5000) asked += DeviceLookDue(&look, now, 1);
    Check(asked == 10, "for two minutes: " + std::to_string(asked));
    asked = 0;
    for (int64_t now = 131000; now <= 731000; now += 5000) asked += DeviceLookDue(&look, now, 20);
    Check(asked == 20, "and twice a minute while it is used: " + std::to_string(asked));
    Check(!DeviceLookDue(&look, 900000, 61) && DeviceLookDue(&look, 905000, 0) && !DeviceLookDue(&look, 910000, 0) && DeviceLookDue(&look, 915000, 0), "away and back");
  }
  Check(LookGapMs(599) < kMaxLookGapMs && LookGapMs(3600) == kMaxLookGapMs && kMaxLookGapMs == 60000, "and never over a minute, whatever one look cost");
  Check(EffectOf(Wake::kLongPoll).pull_now && !EffectOf(Wake::kLongPoll).clear_backoff, "the long poll asks for a pull and keeps the back-off");
  Check(EffectOf(Wake::kNetworkChange).clear_backoff && EffectOf(Wake::kResume).clear_backoff && EffectOf(Wake::kResume).pull_now, "a network change and a wake forget the back-off");
  WatchFacts w;
  w.linked = w.pulled_once = true;
  w.now_ms = 1000;
  Check(MayWatch(w), "a long poll may start when nothing else is going on");
  WatchFacts busy = w; busy.busy = true;
  WatchFacts watching = w; watching.watching = true;
  WatchFacts unlinked = w; unlinked.linked = false;
  WatchFacts never = w; never.pulled_once = false;
  WatchFacts backing_off = w; backing_off.not_before_ms = 5000;
  Check(!MayWatch(busy) && !MayWatch(watching) && !MayWatch(unlinked) && !MayWatch(never) && !MayWatch(backing_off), "not while a round runs, one is under way, nothing is linked, nothing was pulled or a back-off waits");
  std::vector<Notice> notices;
  notices = AddNotice(notices, ProfileDeletedOnHub("pa", "Work"));
  Check(notices.size() == 1 && notices[0].id == "profile-deleted-on-hub:pa" && notices[0].text.find("was deleted on your Hub. It stays on this " CRESCENT_COMPUTER ", with everything in it, and no longer syncs.") != std::string::npos, "the notice for a Profile the Hub deleted");
  notices = AddNotice(notices, ProfileDeletedOnHub("pa", "Work"));
  Check(notices.size() == 1, "the same thing is not told twice");
  for (int i = 0; i < 20; ++i) notices = AddNotice(notices, {"n" + std::to_string(i), "text"});
  Check(notices.size() == kMaxNotices && notices.back().id == "n19", "at most twelve notices, the oldest go first");
  notices = DropNotice(notices, "n19");
  Check(notices.size() == kMaxNotices - 1, "dismissing one");
  Check(ProfileDeletedOnHub("x", "").text.find("A Profile was deleted") == 0, "a Profile with no name");
  {
    // Two notices that begin alike (a Space of one name in two Profiles, sent to different Archives) are both kept; the same one again replaces itself.
    const std::string lead = "\xe2\x80\x9cWork\xe2\x80\x9d was deleted on your Hub Mac. Its pages are in the Archive of ";
    std::vector<Notice> gone;
    gone = AddNotice(gone, SpacesRemoved(lead + "\xe2\x80\x9cHome\xe2\x80\x9d."));
    gone = AddNotice(gone, SpacesRemoved(lead + "\xe2\x80\x9cStudio\xe2\x80\x9d."));
    Check(lead.size() > 48 && gone.size() == 2 && gone.front().id != gone.back().id, "two removal notices that begin alike are both kept");
    gone = AddNotice(gone, SpacesRemoved(lead + "\xe2\x80\x9cHome\xe2\x80\x9d."));
    Check(gone.size() == 2 && gone.back().text.ends_with("Home\xe2\x80\x9d."), "the same removal notice again replaces itself");
    Check(SpacesRemoved("x").id.starts_with("spaces-removed:") && SpacesRemoved("x").id.size() == 15 + 16 && SpacesRemoved("x").id == SpacesRemoved("x").id, "its id is the kind and 16 hex digits, the same for the same text");
  }
  Check(kFirstJoinProfiles == 8, "the Hub's other Profiles at the first join: at most eight");
}

// BEGIN two-Mac run 2026-12-06 (docs/design/mac-to-mac-sync.md, section 13): checks that need only the pure rules
void RealMacRun() {
  // Bug 1: a joined Mac is shown the joined Mac's card (the Hub Mac's "Phone sync" card says "This directory belongs to a Hub client"). (There is no stopped state any more, 2026-12-06.)
  SyncCardFacts f;
  Check(!ShowsJoinedMacCard(f), "a Mac with no pairing shows the ordinary phone sync card");
  f.has_account_replica = true;
  Check(ShowsJoinedMacCard(f), "a joining Mac shows the joined Mac's card");
  f = SyncCardFacts();
  f.qa = true;
  Check(ShowsJoinedMacCard(f), "the QA enrollment always shows it");
  // What a send does with an answer: nothing (the sending side asks no question). An answer is used up only by a round that looked at its Profile.
  using namespace crescent::mass_removal;
  Answers two;
  Answer(&two, {"pb", "Reading", 30, 40, "", false, {"n2"}}, /*remove=*/true);
  Answer(&two, {"pa", "Work", 30, 40}, /*remove=*/false);
  crescent::sync::PublishSnapshot looked;
  for (const char* id : {"pa", "pb"}) {
    crescent::sync::PublishNode node;
    node.id = id;
    node.type = "profile";
    looked.nodes.push_back(node);
  }
  looked.removed_spaces = {{"s1", "pa"}, {"s2", "pb"}};
  looked.emptied = {"pb"};
  looked.removals_noted = true;
  looked.removals = {{"n1", {"m1", "pa"}}, {"n2", {"m2", "pb"}}};
  looked.removed_pins = {{"pa", {"x"}}, {"pb", {"y"}}};
  looked.no_open_tabs = {"pa", "pb"};
  Check(SpokenFor(looked) == std::set<std::string>{"pa", "pb"}, "a snapshot that names no Profile speaks for each it lists");
  for (const char* id : {"pa", "pb"}) {
    crescent::sync::PublishNode space, tab;
    space.id = std::string("space-") + id;
    space.type = "space";
    space.parent = id;
    tab.id = std::string("tab-") + id;
    tab.type = "tab";
    tab.parent = "today:" + space.id;
    looked.nodes.push_back(space);
    looked.nodes.push_back(tab);
  }
  crescent::sync::PublishSnapshot none_left = looked;
  Check(!LeaveOut(&none_left, {"pa", "pb"}), "with every Profile left out nothing may be sent");
  looked.windowless = {"pb"};
  Check(LeaveOut(&looked, {"pb"}) && looked.covered == std::set<std::string>{"pa"} && looked.windowless.empty() && looked.removed_spaces.size() == 1 && looked.removed_spaces.count("s1") && looked.emptied.empty() && looked.nodes.size() == 3 &&
            std::ranges::none_of(looked.nodes, [](const auto& node) { return node.id == "pb" || node.parent == "pb" || node.parent == "today:space-pb"; }), "one that could not be written, or is another account's, is left out whole: not a Space, not a name; the other is sent");
  {
    // A Profile that is only listed stays listed when another one is left out (a Space moved into it is then seen to have moved).
    crescent::sync::PublishSnapshot three = none_left;
    for (const char* id : {"pa", "pb", "pc"}) three.nodes.push_back({.id = id, .type = "profile", .parent = "root"});
    three.covered = {"pa", "pb"};
    Check(LeaveOut(&three, {"pb"}) && std::ranges::any_of(three.nodes, [](const auto& node) { return node.id == "pc"; }) && std::ranges::none_of(three.nodes, [](const auto& node) { return node.id == "pb"; }), "a Profile that is only listed is still listed");
  }
  Check(looked.removals.size() == 1 && looked.removals.count("n1") && looked.removed_pins.size() == 1 && looked.removed_pins.count("pa") && looked.no_open_tabs == std::set<std::string>{"pa"}, "(finding 2) what the person deleted from a Profile that could not be written is not sent: its markers, pin notes and tab-less mark go with it, those of the other stay");
  {
    // A plan whose first actions cannot be made: what was reported "not done" goes to the end, the others keep their order, and a container removal waits behind its contents.
    {
      const auto act = [](crescent::sync::ApplyAction::Kind kind, const char* type, const char* id) {
        crescent::sync::ApplyAction a;
        a.kind = kind;
        a.type = type;
        a.id = id;
        return a;
      };
      using Kind = crescent::sync::ApplyAction::Kind;
      const std::vector<crescent::sync::ApplyAction> plan = {act(Kind::kRemove, "pin", "p1"), act(Kind::kRemove, "pin", "p2"), act(Kind::kCreate, "pin", "p3"), act(Kind::kRemoveEmpty, "folder", "f1"), act(Kind::kRemove, "pin", "p4")};
      const auto text = [&](const std::vector<size_t>& order) { std::string out; for (size_t i : order) out += plan[i].id + " "; return out; };
      Check(text(ExecutionOrder(plan, {})) == "p1 p2 p3 f1 p4 ", "nothing was reported not done: the plan runs as it is");
      Check(text(ExecutionOrder(plan, {ActionKey(plan[0])})) == "p2 p3 p4 f1 p1 ", "the action that was tried and could not be made goes last, the others keep their order, and the folder waits behind them: " + text(ExecutionOrder(plan, {ActionKey(plan[0])})));
      // The plan itself is not reordered: a result by its run position is put back at the plan's own place.
      const std::vector<size_t> order = ExecutionOrder(plan, {ActionKey(plan[0])});
      std::vector<bool> made(plan.size(), false);
      std::vector<bool> run = {true, true, true, true, false};  // p2 p3 p4 f1 made, p1 not
      for (size_t i = 0; i < order.size(); ++i) made[order[i]] = run[i];
      Check(!made[0] && made[1] && made[2] && made[3] && made[4], "what was made is recorded at the plan's own index (the plan's p1 was not made, the rest were)");
      // 150 actions that cannot be made, then one deletion: the first round tries the 150 and fails them; the second round runs the deletion first.
      std::vector<crescent::sync::ApplyAction> big;
      for (int i = 0; i < 150; ++i) big.push_back(act(Kind::kCreate, "pin", ("x" + std::to_string(i)).c_str()));
      big.push_back(act(Kind::kRemove, "pin", "gone"));
      const std::vector<size_t> first = ExecutionOrder(big, {});
      const std::set<std::string> failed = TriedAndFailed(big, first, std::vector<bool>(big.size(), false), kActionsAtOnce);
      Check(failed.size() == 150 && !failed.count(ActionKey(big[150])), "only what was tried is put back: the deletion behind the 150 was never reached, and is not");
      const std::vector<size_t> second = ExecutionOrder(big, failed);
      Check(big[second[0]].id == "gone", "the second round runs the deletion first");
      // 300 that fail, then one deletion: the failed ones take turns (150 and 150, never the first 150 again), and the deletion is made in the third round.
      std::vector<crescent::sync::ApplyAction> many;
      for (int i = 0; i < 300; ++i) many.push_back(act(Kind::kCreate, "pin", ("y" + std::to_string(i)).c_str()));
      many.push_back(act(Kind::kRemove, "pin", "gone"));
      std::set<std::string> remembered;
      std::vector<size_t> pass = ExecutionOrder(many, remembered);
      UpdateNotDone(many, pass, std::vector<bool>(many.size(), false), kActionsAtOnce, &remembered);  // round 1: the first 150 fail
      pass = ExecutionOrder(many, remembered);
      size_t again = 0;
      for (size_t i = 0; i < kActionsAtOnce; ++i) again += remembered.count(ActionKey(many[pass[i]])) ? 1 : 0;
      Check(again == 0 && many[pass[0]].id == "y150", "round 2 runs the next 150, not the first 150 again");
      UpdateNotDone(many, pass, std::vector<bool>(many.size(), false), kActionsAtOnce, &remembered);  // round 2: they fail too
      pass = ExecutionOrder(many, remembered);
      Check(many[pass[0]].id == "gone", "round 3 makes the deletion first: it did not wait behind 300 for ever");
      // The parent of an ordering names its list.
      crescent::sync::ApplyAction list_a = act(Kind::kOrder, "pin", ""), list_b = list_a;
      list_a.parent = "list-a";
      list_b.parent = "list-b";
      Check(ActionKey(list_a) != ActionKey(list_b), "two orderings of two lists are two actions");
    }
    // Finding 15: a second read brings its own nodes AND its own evidence (one function takes both).
    std::map<std::string, crescent::sync::HubNode> hub;
    crescent::sync::RemovalEvidence evidence;
    TakeTree(&hub, &evidence, "{\"ok\":true,\"evidence\":{\"hidden\":[\"a\"],\"purged\":[],\"closed\":[]}}");
    Check(evidence.known && evidence.hidden.count("a") == 1, "the first read's evidence");
    TakeTree(&hub, &evidence, "{\"ok\":true,\"evidence\":{\"hidden\":[\"b\"],\"purged\":[],\"closed\":[]}}");
    Check(evidence.hidden == std::set<std::string>{"b"}, "the second read's evidence replaces the first's, it is not kept");
    TakeTree(&hub, &evidence, "not a tree");
    Check(!evidence.known && evidence.hidden.empty() && hub.empty(), "a tree that cannot be read leaves no evidence of an earlier one");
    // The rescue: which Profiles, when it may start, when it asks again.
    const std::map<std::string, std::string> known = {{"pa", "Default"}, {"pb", "Profile 2"}, {"pc", "Profile 3"}};
    const std::vector<LoadedProfile> loaded = {{"pa", "Default"}, {"pb", "Profile 9"}, {"pd", "Profile 4"}};
    Check(RescueProfiles(loaded, known, {}) == std::set<std::string>{"pa"}, "only a Profile that is loaded, known, and in the folder it was published from (pc is let go of, pb moved folders, pd is not known)");
    Check(RescueProfiles(loaded, known, {"Default"}).empty(), "and not one that is kept out");
    Check(RescueMayStart(false, false) && !RescueMayStart(true, false) && !RescueMayStart(false, true), "it starts only when none runs and no round's record waits to be written");
    Check(RescueDelaySeconds(5) == kRescueThrottleSeconds && RescueDelaySeconds(30) == 30, "a pass asked for after a move waits for the throttle too: it would find it shut and ask for nothing again");
    Check(RescueAgainInSeconds(2, 0, false) == 5 && RescueAgainInSeconds(0, 1, false) == 30 && RescueAgainInSeconds(0, 0, true) == 30 && RescueAgainInSeconds(0, 0, false) == 0, "it asks again after a move, a wait, or a failure, and not otherwise");
  }
  {
    // Other correctness: the host's rule for a marker's id and the core's say the same (the host's cannot include the core's: the two are compared here), "-" and the length limit included.
    for (const std::string id : {"", "-", "--", "a", "A_b-9", "abcdefghijklmnopqrst", "abcdefghijklmnopqrstu", "a b", "a/b", "caf\xc3\xa9", "0123456789ABCDEF"})
      Check(crescent::removals::ValidMarkerId(id) == crescent::sync::ValidMarkerId(id), "the host and the core agree on the marker id \"" + id + "\"");
  }
  {
    // Other correctness: a Space that went as an empty marked container (kRemoveEmpty) is told like one deleted as it was (SpacesGone::Add).
    crescent::sync::PublishSnapshot before;
    crescent::sync::PublishNode node;
    node.id = "sp1";
    node.type = "space";
    node.name = "Reading";
    before.nodes = {node};
    crescent::sync::ApplyPlan plan;
    crescent::sync::ApplyAction action;
    action.kind = crescent::sync::ApplyAction::Kind::kRemoveEmpty;
    action.type = "space";
    action.id = "sp1";
    plan.actions = {action};
    SpacesGone gone;
    gone.Add(plan, {true}, before);
    Check(gone.names == std::vector<std::string>{"Reading"} && gone.ids == std::vector<std::string>{"sp1"}, "a Space removed when it was empty is told as removed");
  }
  UseApplyAnswers(&two, {"pa"});
  Check(two.apply_keep.empty() && two.apply_remove.count("pb"), "and for a round that reaches it");
  Check(Question({"pa", "Work", 33, 45}, "a phone or another Mac").find("a phone or another Mac removed 33 pages and folders from Work") != std::string::npos, "the question reads the same on the Hub Mac");
  // The computer's word in what the person reads: a Mac's texts as they were, a PC's on Windows.
#if defined(_WIN32)
  Check(RemoveHint() == "They are removed on this PC too.", "Windows: this PC");
  Check(Question({"pa", "Work", 33, 45}, "your Hub").find("since this PC last synced") != std::string::npos, "Windows: the held question names no Mac");
  Check(std::string(kSignedOutByHubText) == "Your Hub computer signed this PC out. Everything on this PC stays here. Sign in again to rejoin your Hub.", "Windows: signed out by the Hub computer");
  Check(std::string(kRemovedByHubText).find("Mac") == std::string::npos && UnplacedText("Work", 1, "your Hub").find(" on this PC. ") != std::string::npos, "Windows: removed, and not placed");
#else
  Check(RemoveHint() == "They are removed on this Mac too.", "this Mac");
  Check(std::string(kSignedOutByHubText) == "Your Hub Mac signed this Mac out. Everything on this Mac stays here. Sign in again to rejoin your Hub.", "signed out by the Hub Mac");
#endif
  // Bug 4: a Profile whose send is refused rests for a while and then is tried again; the others are not held up.
  std::map<std::string, int64_t> until = {{"pb", 1000 + kRefusedRetryMs}, {"pc", 500}};
  std::set<std::string> resting = RestingProfiles(&until, 1000);
  Check(resting == std::set<std::string>{"pb"} && until.size() == 1, "a Profile rests until its time is up, and an expired one is dropped");
  Check(RestingProfiles(&until, 1000 + kRefusedRetryMs).empty() && until.empty(), "after the wait it is sent again");
  Check(kRefusedRetryMs >= 60 * 1000 && kRefusedRetryMs <= 15 * 60 * 1000, "the wait is minutes: not every round, not for ever");
}
// END two-Mac run 2026-12-06


// BEGIN second two-Mac run 2026-12-06 (docs/design/mac-to-mac-sync.md, section 14)
void AddedProfileRun() {
  // The Settings page of a Profile that syncs through this Mac's Hub link is the joined Mac's card, not the Hub Mac's "This directory belongs to a Hub client".
  SyncCardFacts f;
  f.profile_linked_here = true;
  Check(ShowsJoinedMacCard(f), "a Profile this Mac keeps in step with its Hub shows the joined Mac's card");
  f = SyncCardFacts();
  Check(!ShowsJoinedMacCard(f), "a Profile that is not linked, on a Mac with nothing joined, still shows the ordinary card");
  // The QA enrollment's own Stop stops the loop; its Connect starts it again.
  Eligibility qa;
  qa.qa = true;
  qa.replica_past_first_pull = true;
  Check(MayRun(qa), "the QA enrollment runs");
  qa.join_paused = true;
  Check(!MayRun(qa), "and rests while it is stopped");
  // A Profile that sends and receives but is not given what its Hub has is said, not "Up to date".
  std::vector<SkippedThing> skipped = {{"pn", "pin", "NO_PARENT"}, {"pn", "tab", "NOT_REPRESENTED"}, {"pn", "pin", "BROWSER_CHANGED"}, {"pq", "space", "NOT_REPRESENTED"}, {"pq", "pin", "BAD_URL"}};
  const std::map<std::string, int> counts = CountUnplaced(skipped);
  Check(counts.size() == 2 && counts.at("pn") == 1 && counts.at("pq") == 1, "only a page, folder or Space with no place counts: a Today tab, a change the browser made itself and a bad address do not");
  std::map<std::string, int> rounds;
  Check(UpdateUnplaced(&rounds, counts).empty(), "one round is not said (a page whose Space is made in the same round is placed in the next)");
  const std::map<std::string, int> said = UpdateUnplaced(&rounds, {{"pn", 3}});
  Check(said.size() == 1 && said.at("pn") == 3 && rounds.count("pq") == 0, "the second round in a row says it, with the latest count, and a Profile that was placed is forgotten");
  Check(UpdateUnplaced(&rounds, {}).empty() && rounds.empty(), "once it is placed nothing is said and nothing is remembered");
  Check(UnplacedText("Added Fresh", 1, "your Hub").find("1 page or folder from your Hub could not be placed in Added Fresh") == 0, "the words name the Profile and say what is missing");
  Check(UnplacedText("", 5, "your Hub").find("5 pages or folders") == 0 && UnplacedText("", 5, "your Hub").find("a Profile") != std::string::npos, "and a Profile with no name is still named");
}
// END second two-Mac run 2026-12-06

}  // namespace

// What a released build left on disk says whose library each Profile has synced, so that the next account to sign in here is not asked to merge it into its own.
void SyncedAccountsFromDisk() {
  using LinkStep = crescent::mac_sync::LinkStep;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a user data folder");
  const base::FilePath root = dir.GetPath();
  const auto put = [&root](const std::string& folder, const char* file, const std::string& text) {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  };
  const auto record = [](const std::vector<std::string>& profiles) {
    crescent::sync::Published published;
    for (const std::string& id : profiles) {
      crescent::sync::Published::Entry entry;
      entry.type = "profile";
      entry.parent = "root";
      entry.pos = "i";
      published.entries[id] = entry;
    }
    return published.Serialize();
  };
  const auto preferences = [](const std::string& id) { return "{\"crescent\":{\"profile_id\":\"" + id + "\"}}"; };
  bool made = put("Default", "Preferences", preferences("hub-profile-a")) &&
              put("Profile 1", "Preferences", preferences("own-hub-profile")) &&
              put("Profile 2", "Preferences", preferences("never-synced")) &&
              put("Profile 3", "Preferences", preferences("retired-hub-profile")) &&
              put("Profile 4", "Preferences", preferences("two-accounts")) &&
              put("Profile 5", "Preferences", "{}") &&
              // user-a's pairing, saved by the released build: its record, and a link a rejoin kept.
              put("Crescent Sync Client user-a", "published.json", record({"hub-profile-a", "two-accounts", "a-profile-not-here"})) &&
              put("Crescent Sync Client user-a", "relink-profiles.json", "{\"links\":[{\"folder\":\"Profile 5\",\"remote\":\"x\"}]}") &&
              put("Crescent Sync Client user-c", "published.json", record({"two-accounts"})) &&
              // This computer's own Hub, and one it retired (whose owner is no longer written anywhere).
              put("Crescent Sync", "published.json", record({"own-hub-profile"})) &&
              put("Crescent Retired Hub 20261201-101010", "published.json", record({"retired-hub-profile", "hub-profile-a"}));
  Check(made, "the folders of a released build");
  base::DictValue slots;
  for (const char* account : {"user-a", "user-c"}) {
    crescent::cloud::ReplicaSlot slot;
    slot.key = crescent::cloud::ReplicaSlotKey(account);
    slot.folder = crescent::cloud::ReplicaSlotFolder(slot.key);
    slot.relationship = "hub";
    slots = crescent::cloud::WriteSlot(std::move(slots), slot);
  }
  const auto scan = crescent::mac_sync::ScanSyncedAccounts(root, crescent::mac_sync::PairingsIn(slots, {}, "user-h"));
  const auto& found = scan.found;
  Check(scan.complete && scan.unsettled.empty(), "every file there is read, and a file that is not there is no gap");
  const auto owner = [&found](const std::string& folder) { return found.count(folder) ? found.at(folder) : std::string(); };
  Check(owner("Default") == "user-a", "a Profile an account's record names is that account's, also with a set-aside copy of no named owner");
  Check(owner("Profile 5") == "user-a", "and one its link list names");
  Check(owner("Profile 1") == "user-h", "what this computer's Hub published is its owner's");
  Check(owner("Profile 2").empty(), "a Profile no record names is nobody's");
  Check(owner("Profile 3") == "?" && owner("Profile 4") == "?", "synced for an owner that cannot be named, or claimed by two: unknown");
  base::DictValue map;
  Check(crescent::mac_sync::FillSyncedAccounts(&map, found) && !crescent::mac_sync::FillSyncedAccounts(&map, found), "written down once");
  for (const char* folder : {"Default", "Profile 3"}) {
    const std::string* synced = map.FindString(folder);
    const bool another = synced && HoldsAnotherAccountsLibrary(*synced, "user-b");
    Check(another && NextLinkStep(false, false, true, true, false, true, Choice::kNone, another) == LinkStep::kKeepApart, "after the upgrade another account's sign-in keeps it apart and asks nothing");
  }
  map.Set("Profile 6", "user-a");
  Check(!crescent::mac_sync::FillSyncedAccounts(&map, {{"Profile 6", "user-b"}, {"Default", "?"}}), "what is written down stays");
  map.Set("Profile 7", "?");
  Check(crescent::mac_sync::FillSyncedAccounts(&map, {{"Profile 7", "user-a"}}) && *map.FindString("Profile 7") == "user-a", "an unknown owner gives way to a named one");
  // The legacy pairing with no owner recorded: whose is unknown.
  Check(put("Crescent Sync Client", "published.json", record({"never-synced"})), "a pairing from before accounts were recorded");
  crescent::cloud::LegacyReplica legacy;
  legacy.relationship = "hub";
  const auto with_legacy = crescent::mac_sync::ScanSyncedAccounts(root, crescent::mac_sync::PairingsIn({}, legacy, "")).found;
  Check(with_legacy.count("Profile 2") && with_legacy.at("Profile 2") == "?" && with_legacy.at("Profile 1") == "?", "an owner never recorded is unknown, for the pairing and for the Hub");
}

// A Hub belongs to one account. A Profile that another account's library is in stays out of it, both ways, though no pairing is left to say so.
void HubLeavesAnotherAccountsProfiles() {
  using crescent::mac_sync::FoldersKeptFromHub;
  base::DictValue map;
  map.Set("Default", "user-a");
  map.Set("Profile 1", "user-b");
  map.Set("Profile 2", "?");
  const std::map<std::string, std::string> unsettled{{"Profile 3", "?"}, {"Profile 4", "user-a"}, {"Default", "user-b"}};
  Check(FoldersKeptFromHub(map, unsettled, "user-b", {}) == std::set<std::string>{"Default", "Profile 2", "Profile 3", "Profile 4"},
        "B's new Hub leaves out what A synced, what nobody can be named for, and what is held while a file cannot be read");
  Check(FoldersKeptFromHub(map, {}, "user-a", {}) == std::set<std::string>{"Profile 1", "Profile 2"}, "A's own Hub has A's Profiles");
  Check(FoldersKeptFromHub(map, unsettled, "", {}).empty(), "a Hub with no account keeps nothing apart");
  Check(FoldersKeptFromHub(base::DictValue(), {}, "user-b", {}).empty(), "the ordinary case: nothing was another's");
  // A Hub used without an account, then signed in: what it already publishes under no name is its own library, and another account's stays out whatever it published.
  Check(FoldersKeptFromHub(map, {}, "user-b", {"Profile 2", "Default"}) == std::set<std::string>{"Default"}, "a named other account stays out; the Hub's own unnamed library stays in");
  // The Hub and the reading of the browser: a folder kept out is not read, and nothing is applied to it (phone_sync_collect.h: FolderMayBeRead).
  const auto kept = FoldersKeptFromHub(map, {}, "user-b", {});
  Check(!crescent::phone_sync::FolderMayBeRead(nullptr, &kept, "Default") && crescent::phone_sync::FolderMayBeRead(nullptr, &kept, "Profile 1"), "neither read nor written");
}

// A file that is there and cannot be read is not a file that names nothing: what it might have named is its owner's and no other account's, and the replica's own links count.
void SyncedAccountsUnreadable() {
  using crescent::mac_sync::PairingsIn;
  using crescent::mac_sync::SavedLinks;
  using crescent::mac_sync::ScanSyncedAccounts;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a user data folder");
  const base::FilePath root = dir.GetPath();
  const auto put = [&root](const std::string& folder, const char* file, const std::string& text) {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  };
  const auto preferences = [](const std::string& id) { return "{\"crescent\":{\"profile_id\":\"" + id + "\"}}"; };
  crescent::cloud::ReplicaSlot slot;
  slot.key = crescent::cloud::ReplicaSlotKey("user-a");
  slot.folder = crescent::cloud::ReplicaSlotFolder(slot.key);
  slot.relationship = "hub";
  const base::DictValue slots = crescent::cloud::WriteSlot(base::DictValue(), slot);
  const auto pairings = PairingsIn(slots, {}, "");
  const std::string client = slot.folder;
  const auto owner = [](const std::map<std::string, std::string>& map, const std::string& folder) { return map.count(folder) ? map.at(folder) : std::string(); };
  Check(put("Default", "Preferences", preferences("linked")) && put("Profile 1", "Preferences", preferences("unlinked")) && put("Profile 2", "Preferences", "{}"), "the Profiles");
  // The first link is made and has left the pending list; no record yet. The replica's own link is all that says whose the Profile is.
  auto scan = ScanSyncedAccounts(root, pairings, SavedLinks{{client, std::vector<std::string>{"Default"}}});
  Check(scan.complete && owner(scan.found, "Default") == "user-a" && owner(scan.found, "Profile 1").empty(), "a link the replica holds names its Profile");
  // The record is there and cannot be read (a folder stands where it belongs).
  const base::FilePath record = root.AppendASCII(client).AppendASCII("published.json");
  Check(base::CreateDirectory(record), "a record that cannot be read");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{client, std::vector<std::string>{"Default"}}});
  Check(!scan.complete && owner(scan.found, "Default") == "user-a" && owner(scan.unsettled, "Profile 1") == "user-a", "an unreadable record may name any Profile that has synced: its owner's");
  Check(!scan.found.count("Profile 1") && !scan.unsettled.count("Default"), "that is a guess: held, and not written down");
  Check(owner(scan.found, "Profile 2").empty() && owner(scan.unsettled, "Profile 2").empty(), "a Profile that never had a sync id is nobody's");
  Check(!HoldsAnotherAccountsLibrary(owner(scan.unsettled, "Profile 1"), "user-a") && HoldsAnotherAccountsLibrary(owner(scan.unsettled, "Profile 1"), "user-b"),
        "so its owner syncs it as before and no other account may");
  // Cut to nothing: a file that is there and holds no byte is not the empty record of a pairing that has sent nothing.
  Check(base::DeletePathRecursively(record) && put(client, "published.json", ""), "a record of no bytes");
  scan = ScanSyncedAccounts(root, pairings);
  Check(!scan.complete && owner(scan.unsettled, "Profile 1") == "user-a", "a record cut to nothing may have named any Profile that has synced");
  // Cut short, and a link list that is no list: the same.
  Check(base::DeleteFile(record) && base::CreateDirectory(record), "the record back as it was");
  Check(base::DeletePathRecursively(record) && put(client, "published.json", "{\"v\":1,\"nodes\":[{\"id\""), "a record cut short");
  Check(!ScanSyncedAccounts(root, pairings).complete, "a damaged record is not a missing one");
  Check(base::DeleteFile(record) && put(client, "pending-links.json", "not json"), "a damaged list");
  scan = ScanSyncedAccounts(root, pairings);
  Check(!scan.complete && owner(scan.unsettled, "Default") == "user-a", "a damaged list is not a missing one");
  // The replica cannot be opened.
  Check(base::DeleteFile(root.AppendASCII(client).AppendASCII("pending-links.json")), "the list gone");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{client, std::nullopt}});
  Check(!scan.complete && owner(scan.unsettled, "Default") == "user-a" && owner(scan.unsettled, "Profile 1") == "user-a", "links that cannot be read are not no links");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{client, std::vector<std::string>()}});
  Check(scan.complete && scan.found.empty(), "read again, nothing is held");
  // A set-aside copy names no owner: what it might name is held while it cannot be read, and not written down.
  const base::FilePath retired = root.AppendASCII("Crescent Retired Client 20261201-101010");
  Check(base::CreateDirectory(retired.AppendASCII("published.json")), "an unreadable set-aside copy");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{client, std::vector<std::string>{"Default"}}});
  Check(!scan.complete && owner(scan.found, "Profile 1").empty() && owner(scan.unsettled, "Profile 1") == "?", "held, and not written down");
  Check(owner(scan.found, "Default") == "user-a" && !scan.unsettled.count("Default"), "what an account is known to have synced stays that account's");
  Check(base::DeletePathRecursively(retired), "the copy gone");
  // This computer's Hub: its record is its owner's.
  Check(base::CreateDirectory(root.AppendASCII("Crescent Sync").AppendASCII("published.json")), "an unreadable Hub record");
  scan = ScanSyncedAccounts(root, PairingsIn({}, {}, "user-h"));
  Check(!scan.complete && owner(scan.unsettled, "Default") == "user-h" && owner(scan.unsettled, "Profile 1") == "user-h" && scan.found.empty(), "what a Hub might have published is its owner's");
  // A Profile whose own file cannot be read may be any library's.
  Check(base::DeletePathRecursively(root.AppendASCII("Crescent Sync")) && base::CreateDirectory(root.AppendASCII("Profile 3").AppendASCII("Preferences")), "unreadable Preferences");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{client, std::vector<std::string>()}});
  Check(!scan.complete && owner(scan.unsettled, "Profile 3") == "user-a" && owner(scan.unsettled, "Profile 1").empty() && scan.found.empty(), "a Profile that cannot be read is held for the pairing's account");
  // A failure that passes leaves nothing behind: what was guessed is not written down, and the next look does not guess it again.
  base::DictValue map;
  crescent::mac_sync::FillSyncedAccounts(&map, scan.found);
  Check(base::DeletePathRecursively(root.AppendASCII("Profile 3").AppendASCII("Preferences")) && put("Profile 3", "Preferences", preferences("unrelated")), "readable again");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{client, std::vector<std::string>()}});
  crescent::mac_sync::FillSyncedAccounts(&map, scan.found);
  Check(scan.complete && scan.unsettled.empty() && !map.FindString("Profile 3"), "nobody's Profile stays nobody's");
  Check(base::DeletePathRecursively(root.AppendASCII("Profile 3")) && base::CreateDirectory(root.AppendASCII("Profile 3").AppendASCII("Preferences")), "unreadable again");
  Check(base::DeletePathRecursively(root.AppendASCII(client)), "the pairing's folder gone");
  Check(ScanSyncedAccounts(root, PairingsIn({}, {}, "")).complete, "with nothing that ever synced here there is nothing to hold");
}

// Two pairings name one Profile and one of them cannot be read for a moment: the other's name is not written down, because what is written stays.
void SyncedAccountsContested() {
  using crescent::mac_sync::PairingsIn;
  using crescent::mac_sync::SavedLinks;
  using crescent::mac_sync::ScanSyncedAccounts;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a user data folder");
  const base::FilePath root = dir.GetPath();
  const auto put = [&root](const std::string& folder, const char* file, const std::string& text) {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  };
  const auto owner = [](const std::map<std::string, std::string>& map, const std::string& folder) { return map.count(folder) ? map.at(folder) : std::string(); };
  const std::string a = crescent::cloud::ReplicaSlotFolder(crescent::cloud::ReplicaSlotKey("user-a"));
  const std::string b = crescent::cloud::ReplicaSlotFolder(crescent::cloud::ReplicaSlotKey("user-b"));
  base::DictValue slots;
  slots.Set(crescent::cloud::ReplicaSlotKey("user-a"), base::DictValue().Set("relationship", "rel-a").Set("folder", a));
  slots.Set(crescent::cloud::ReplicaSlotKey("user-b"), base::DictValue().Set("relationship", "rel-b").Set("folder", b));
  const auto pairings = PairingsIn(slots, {}, "");
  const std::string named = "{\"links\":[{\"folder\":\"Default\",\"remote\":\"x\"}]}";
  Check(put("Default", "Preferences", "{\"crescent\":{\"profile_id\":\"mine\"}}") && put(a, "pending-links.json", named) && put(b, "account", "rel-b"), "two saved pairings");
  base::DictValue map;
  auto scan = ScanSyncedAccounts(root, pairings, SavedLinks{{b, std::nullopt}});
  crescent::mac_sync::FillSyncedAccounts(&map, scan.found);
  Check(!scan.complete && !map.FindString("Default") && owner(scan.unsettled, "Default") == "?", "the other pairing's replica cannot be read: the name is not written down");
  Check(crescent::mac_sync::FoldersKeptFromHub(map, scan.unsettled, "user-a", {}).contains("Default"), "and no account's Hub takes the Profile meanwhile");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{b, std::vector<std::string>{"Default"}}});
  crescent::mac_sync::FillSyncedAccounts(&map, scan.found);
  Check(scan.complete && owner(scan.found, "Default") == "?" && map.FindString("Default") && *map.FindString("Default") == "?", "read: two accounts, so nobody can tell");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{b, std::vector<std::string>()}});
  Check(scan.complete && owner(scan.found, "Default") == "user-a" && scan.unsettled.empty(), "read and naming nothing: the one claim stands");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{a, std::nullopt}});
  Check(owner(scan.found, "Default") == "user-a", "what cannot be read of the same account's changes nothing");
  // The Profile's own file cannot be read: the other pairing's record may name it by an id that cannot be matched.
  Check(base::DeleteFile(root.AppendASCII("Default").AppendASCII("Preferences")) && base::CreateDirectory(root.AppendASCII("Default").AppendASCII("Preferences")), "unreadable Preferences");
  scan = ScanSyncedAccounts(root, pairings);
  Check(!scan.found.count("Default") && owner(scan.unsettled, "Default") == "?", "held until the Profile can be read");
  Check(base::DeletePathRecursively(root.AppendASCII("Default")) && put("Default", "Preferences", "{}") &&
            base::CreateDirectory(root.AppendASCII("Crescent Retired Client 20261223-000000").AppendASCII(crescent::mac_sync::kSetAsideFile)),
        "a set-aside record that cannot be read");
  scan = ScanSyncedAccounts(root, pairings);
  Check(!scan.found.count("Default") && owner(scan.unsettled, "Default") == "?", "which may name anybody");
}

// A rejoin of a released build that quit after the removed pairing was dropped and before the new one was saved: the old links wait in the account's own folder, and the
// set-aside copy beside it names no owner.
void SyncedAccountsOfARejoinCutShort() {
  using crescent::mac_sync::PairingsIn;
  using crescent::mac_sync::ScanSyncedAccounts;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a user data folder");
  const base::FilePath root = dir.GetPath();
  const auto put = [&root](const std::string& folder, const char* file, const std::string& text) {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  };
  const std::string next = crescent::cloud::ReplicaSlotFolder(crescent::cloud::ReplicaSlotKey("user@a"));
  crescent::sync::Published retired;
  retired.entries["mine"].type = "profile";
  retired.entries["mine"].parent = "root";
  retired.entries["mine"].pos = "i";
  Check(put("Default", "Preferences", "{\"crescent\":{\"profile_id\":\"mine\"}}") && put("Crescent Retired Client 20261201-101010", "published.json", retired.Serialize()) &&
            put(next, "relink-profiles.json", "{\"links\":[{\"folder\":\"Default\",\"remote\":\"mine\"}]}") &&
            put("Crescent Sync Client not a key", "relink-profiles.json", "{\"links\":[{\"folder\":\"Profile 1\",\"remote\":\"x\"}]}"),
        "a rejoin cut short");
  const auto scan = ScanSyncedAccounts(root, PairingsIn({}, {}, ""));
  Check(scan.complete && scan.found.count("Default") && scan.found.at("Default") == "user@a", "the staged links name the account before its pairing is saved");
  Check(!scan.found.count("Profile 1"), "a folder no slot could have made names nobody");
  base::DictValue map;
  map.Set("Default", "?");
  Check(crescent::mac_sync::FillSyncedAccounts(&map, scan.found) && !HoldsAnotherAccountsLibrary(*map.FindString("Default"), "user@a"), "so the account that finishes the rejoin is not kept apart from its own library");
}

// A rejoin sets the old pairing aside before the old links are staged for the new one. Whose it was and what it had linked go into it first, so a browser that quits in between
// still knows; one a released build interrupted is told apart by the relationship it is bound to.
void SyncedAccountsOfASetAsideCutShort() {
  using crescent::mac_sync::PairingsIn;
  using crescent::mac_sync::SavedLinks;
  using crescent::mac_sync::ScanSyncedAccounts;
  using crescent::mac_sync::SetAsideClient;
  using crescent::mac_sync::WithSetAsidePairings;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a user data folder");
  const base::FilePath root = dir.GetPath();
  const auto put = [&root](const std::string& folder, const char* file, const std::string& text) {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  };
  const auto preferences = [](const std::string& id) { return "{\"crescent\":{\"profile_id\":\"" + id + "\"}}"; };
  const std::string key = crescent::cloud::ReplicaSlotKey("user@a");
  const std::string folder = crescent::cloud::ReplicaSlotFolder(key);
  const std::string retired = "Crescent Retired Client 20261223-000000";
  const base::DictValue slots = base::DictValue().Set(key, base::DictValue().Set("relationship", "rel-a").Set("folder", folder));
  Check(put("Default", "Preferences", preferences("mine")) && put("Profile 1", "Preferences", preferences("one")) && put("Profile 2", "Preferences", preferences("two")) && put(folder, "account", "rel-a") &&
            put(folder, "pending-links.json", "{\"links\":[{\"folder\":\"Profile 2\",\"remote\":\"two\"}]}"),
        "a removed pairing with a linked Profile and one not linked yet");
  base::ListValue links;
  Check(SetAsideClient(root.AppendASCII(folder), root.AppendASCII(retired), "user@a", "{\"links\":[{\"folder\":\"Profile 1\",\"remote\":\"one\"}]}", &links) && links.size() == 2 &&
            !base::PathExists(root.AppendASCII(folder)),
        "it is set aside, and its pairs go on to the next pairing");
  // Quit here: nothing is staged for the next pairing.
  for (const base::DictValue* saved : {&slots, static_cast<const base::DictValue*>(nullptr)}) {
    const auto pairings = WithSetAsidePairings(root, saved ? PairingsIn(*saved, {}, "") : PairingsIn({}, {}, ""));
    const auto scan = ScanSyncedAccounts(root, pairings);
    Check(scan.found.count("Profile 1") && scan.found.at("Profile 1") == "user@a" && scan.found.count("Profile 2") && scan.found.at("Profile 2") == "user@a" && !scan.found.count("Default"),
          "quit after the rename: the Profiles it had linked are still that account's");
  }
  // A released build wrote no record: the saved relationship names the set-aside folder, whose replica is asked for its links.
  Check(base::DeleteFile(root.AppendASCII(retired).AppendASCII(crescent::mac_sync::kSetAsideFile)) && base::DeleteFile(root.AppendASCII(retired).AppendASCII("pending-links.json")), "as a released build leaves it");
  const SavedLinks stored{{retired, std::vector<std::string>{"Profile 1"}}};
  const auto pairings = WithSetAsidePairings(root, PairingsIn(slots, {}, ""));
  Check(std::ranges::any_of(pairings.clients, [&retired](const auto& client) { return client.first == retired && client.second == "user@a"; }), "the archive of a saved pairing is read as that pairing");
  const auto found = ScanSyncedAccounts(root, pairings, stored).found;
  Check(found.count("Profile 1") && found.at("Profile 1") == "user@a", "and what its replica names is that account's");
  const base::DictValue other = base::DictValue().Set(key, base::DictValue().Set("relationship", "rel-b").Set("folder", folder));
  Check(WithSetAsidePairings(root, PairingsIn(other, {}, "")).clients.size() == 1, "an archive bound to no saved relationship stays unnamed");
  {  // a record that cannot be written: the pairing stays where it is
    Check(put(folder, "account", "rel-a") && base::CreateDirectory(root.AppendASCII(folder).AppendASCII(crescent::mac_sync::kSetAsideFile).AppendASCII("in the way")), "a record that cannot be saved");
    base::ListValue kept;
    const base::FilePath to = root.AppendASCII("Crescent Retired Client 20261223-000001");
    Check(!SetAsideClient(root.AppendASCII(folder), to, "user@a", "", &kept) && base::PathExists(root.AppendASCII(folder).AppendASCII("account")) && !base::PathExists(to),
          "without its record the pairing is not moved");
  }
}

// An archive's binding file is read once a look. Held by another program then, and let go before the scan, the archive has been matched to no pairing and its replica not
// asked: it must not count as read.
void SyncedAccountsOfABindingHeld() {
  using crescent::mac_sync::PairingsIn;
  using crescent::mac_sync::SavedLinks;
  using crescent::mac_sync::ScanSyncedAccounts;
  using crescent::mac_sync::WithSetAsidePairings;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a user data folder");
  const base::FilePath root = dir.GetPath();
  const auto put = [&root](const std::string& folder, const char* file, const std::string& text) {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  };
  const auto owner = [](const std::map<std::string, std::string>& map, const std::string& folder) { return map.count(folder) ? map.at(folder) : std::string(); };
  const std::string a = crescent::cloud::ReplicaSlotFolder(crescent::cloud::ReplicaSlotKey("user-a"));
  const std::string b = crescent::cloud::ReplicaSlotFolder(crescent::cloud::ReplicaSlotKey("user-b"));
  const std::string retired = "Crescent Retired Client 20261223-000000";
  const base::FilePath binding = root.AppendASCII(retired).AppendASCII("account");
  base::DictValue slots;
  slots.Set(crescent::cloud::ReplicaSlotKey("user-a"), base::DictValue().Set("relationship", "rel-a").Set("folder", a));
  slots.Set(crescent::cloud::ReplicaSlotKey("user-b"), base::DictValue().Set("relationship", "rel-b").Set("folder", b));
  Check(put("Default", "Preferences", "{\"crescent\":{\"profile_id\":\"mine\"}}") && put(b, "account", "rel-b") &&
            put(b, "pending-links.json", "{\"links\":[{\"folder\":\"Default\",\"remote\":\"x\"}]}") && base::CreateDirectory(binding),
        "one pairing names the Profile; an archive's binding file cannot be read");
  auto pairings = WithSetAsidePairings(root, PairingsIn(slots, {}, ""));
  Check(base::DeleteFile(binding) && put(retired, "account", "rel-a"), "let go before the scan");
  base::DictValue map;
  auto scan = ScanSyncedAccounts(root, pairings);
  crescent::mac_sync::FillSyncedAccounts(&map, scan.found);
  Check(!scan.complete && !map.FindString("Default") && owner(scan.unsettled, "Default") == "?", "the archive was not matched: the other pairing's name is not written down");
  pairings = WithSetAsidePairings(root, PairingsIn(slots, {}, ""));
  const SavedLinks stored{{retired, std::vector<std::string>{"Default"}}};
  scan = ScanSyncedAccounts(root, pairings, stored);
  Check(scan.complete && owner(scan.found, "Default") == "?", "the next look matches it and asks its replica: two accounts");
  // The same of a matched archive whose own record cannot be read.
  Check(base::CreateDirectory(root.AppendASCII(retired).AppendASCII(crescent::mac_sync::kSetAsideFile)), "its record cannot be read");
  scan = ScanSyncedAccounts(root, pairings, SavedLinks{{retired, std::vector<std::string>()}});
  Check(!scan.complete && !scan.found.count("Default") && owner(scan.unsettled, "Default") == "?", "nor is a matched archive with an unreadable record read");
  // A guess is no better than a name while such a copy is not read.
  Check(base::DeletePathRecursively(root.AppendASCII(retired)) && base::CreateDirectory(binding) && put("Profile 1", "Preferences", "{\"crescent\":{\"profile_id\":\"other\"}}") &&
            put(b, "published.json", ""),
        "a record cut short beside an archive whose binding cannot be read");
  pairings = WithSetAsidePairings(root, PairingsIn(slots, {}, ""));
  scan = ScanSyncedAccounts(root, pairings);
  Check(owner(scan.unsettled, "Profile 1") == "?" && crescent::mac_sync::FoldersKeptFromHub({}, scan.unsettled, "user-b", {}).contains("Profile 1"),
        "a Profile nothing names is not taken for the account of the file that is cut short");
}

// Every name written down goes through FillSyncedAccounts with what the run's looks hold: the open pairing's links, the Hub's reads and a claim's Profiles alike.
void SyncedAccountsHeldAreNotWritten() {
  using crescent::mac_sync::FillSyncedAccounts;
  using crescent::mac_sync::JudgeHubClaim;
  using crescent::mac_sync::PairingsIn;
  base::DictValue map;
  const auto written = [&map](const char* folder) {
    const std::string* account = map.FindString(folder);
    return account ? *account : std::string();
  };
  const std::map<std::string, std::string> held{{"Default", "?"}, {"Profile 1", "user-a"}};
  Check(FillSyncedAccounts(&map, {{"Default", "user-a"}, {"Profile 1", "user-a"}, {"Profile 2", "user-a"}}, held, /*linked=*/true) && written("Default") == "?",
        "a link to a Profile nobody can tell about is not written down as the pairing's");
  Check(written("Profile 1") == "user-a" && written("Profile 2") == "user-a", "one held as that account, or not held, is");
  Check(!FillSyncedAccounts(&map, {{"Default", "user-a"}}, held, /*linked=*/true) && written("Default") == "?", "nor on the next pull");
  Check(FillSyncedAccounts(&map, {{"Profile 1", "user-b"}}, held, /*linked=*/true) && written("Profile 1") == "?", "linked to another account than the one it is held as: nobody can tell");
  map.Set("Profile 3", "user-a");
  Check(!FillSyncedAccounts(&map, {{"Profile 3", "user-a"}}, {{"Profile 3", "?"}}, /*linked=*/true) && written("Profile 3") == "user-a", "what was written before the hold stays");
  Check(FillSyncedAccounts(&map, {{"Default", "user-a"}}) && written("Default") == "user-a", "a later look that reads everything names it");

  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a user data folder");
  const base::FilePath root = dir.GetPath();
  const auto put = [&root](const std::string& folder, const char* file, const std::string& text) {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  };
  Check(put("Default", "Preferences", "{\"crescent\":{\"profile_id\":\"mine\"}}") && put("Crescent Sync", "hub.sqlite", "vault") &&
            put("Crescent Sync", "profiles.json", "{\"profiles\":{\"mine\":\"Default\"}}"),
        "nobody's Hub, which has read the Profile");
  const auto none = PairingsIn({}, {}, "");
  auto claim = JudgeHubClaim(root, none, {}, "user-b", "Default");
  Check(!claim.set_aside && claim.eligible, "with nothing held the account takes it");
  claim = JudgeHubClaim(root, none, {}, "user-b", "Default", {{"Default", "?"}});
  Check(claim.set_aside && claim.own.empty() && !claim.eligible, "held: the vault is not given, the Profile not written down as the account's, and no Hub starts from it");
  claim = JudgeHubClaim(root, none, {}, "user-b", "Default", {{"Default", "user-b"}});
  Check(!claim.set_aside && claim.eligible, "held as this account's own: nothing changes");
}

// A Hub turned on with no account took every Profile there was. Before it is given to an account, what it holds is looked at: another account's library in it, and it is
// set aside.
void HubClaimLooksIntoTheVault() {
  using crescent::mac_sync::JudgeHubClaim;
  using crescent::mac_sync::PairingsIn;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a user data folder");
  const base::FilePath root = dir.GetPath();
  const auto put = [&root](const std::string& folder, const char* file, const std::string& text) {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  };
  const auto preferences = [](const std::string& id) { return "{\"crescent\":{\"profile_id\":\"" + id + "\"}}"; };
  const auto record = [](std::initializer_list<const char*> ids) {
    crescent::sync::Published published;
    for (const char* id : ids) {
      crescent::sync::Published::Entry entry;
      entry.type = "profile";
      entry.parent = "root";
      entry.pos = "i";
      published.entries[id] = entry;
    }
    return published.Serialize();
  };
  Check(put("Default", "Preferences", preferences("mine")) && put("Profile 1", "Preferences", preferences("as")), "the Profiles");
  const auto none = PairingsIn({}, {}, "");
  // What LearnSyncedAccounts writes while the Hub here has no owner: its own Profiles are "?", another account's keeps its name.
  base::DictValue map;
  map.Set("Default", "?");
  map.Set("Profile 1", "user-a");
  Check(!JudgeHubClaim(root, none, map, "user-b", "Default").set_aside, "with no Hub here there is nothing to look into");
  Check(put("Crescent Sync", "hub.sqlite", "vault") && put("Crescent Sync", "published.json", record({"mine", "as"})) &&
            put("Crescent Sync", "profiles.json", "{\"profiles\":{\"mine\":\"Default\",\"as\":\"Profile 1\"}}"),
        "a Hub turned on with no account");
  auto claim = JudgeHubClaim(root, none, map, "user-b", "Default");
  Check(claim.set_aside, "it holds another account's library: it is not given to this one");
  Check(claim.own == std::map<std::string, std::string>{{"Default", "user-b"}}, "what only it had synced goes to the new Hub, the other account's Profile does not");
  Check(!JudgeHubClaim(root, none, map, "user-a", "Default").set_aside, "that account may have it");
  // The ordinary case: a Hub used with no account, then signed in.
  map.Set("Profile 1", "?");
  claim = JudgeHubClaim(root, none, map, "user-b", "Default");
  Check(!claim.set_aside && claim.own.empty(), "a Hub that holds nobody's library is kept as it is");
  // Its library is known only from a set-aside copy, which names no owner.
  Check(put("Crescent Retired Client 20261201-101010", "published.json", record({"as"})), "a set-aside copy");
  claim = JudgeHubClaim(root, none, map, "user-b", "Default");
  Check(claim.set_aside && claim.own.size() == 1 && claim.own.count("Default"), "whose it is cannot be told: set aside");
  Check(base::DeletePathRecursively(root.AppendASCII("Crescent Retired Client 20261201-101010")), "the copy gone");
  // A pairing's folder left by a rejoin cut short names it.
  Check(put(crescent::cloud::ReplicaSlotFolder("user-a"), "relink-profiles.json", "{\"links\":[{\"folder\":\"Profile 1\",\"remote\":\"as\"}]}"), "staged links");
  Check(JudgeHubClaim(root, none, map, "user-b", "Default").set_aside && !JudgeHubClaim(root, none, map, "user-a", "Default").set_aside, "what else is here counts too");
  Check(base::DeletePathRecursively(root.AppendASCII(crescent::cloud::ReplicaSlotFolder("user-a"))), "the staged links gone");
  // A record that cannot be read.
  for (const char* cut : {"published.json", "profiles.json"}) {
    Check(put("Crescent Sync", cut, ""), "a file of the Hub cut to nothing");
    Check(JudgeHubClaim(root, none, map, "user-b", "Default").set_aside, "what the Hub holds cannot be told: set aside");
    Check(base::DeleteFile(root.AppendASCII("Crescent Sync").AppendASCII(cut)), "gone again");
  }
  Check(!JudgeHubClaim(root, PairingsIn({}, {}, "user-b"), map, "user-b", "Default").set_aside, "the account's own Hub is its own");
  Check(JudgeHubClaim(root, PairingsIn({}, {}, "user-a"), base::DictValue(), "user-b", "Default").set_aside &&
            JudgeHubClaim(root, PairingsIn({}, {}, "user-a"), base::DictValue(), "user-b", "Default").own.empty(),
        "another account's Hub is never given over, and nothing of it is taken");
}

// A Hub starts from the Profile it is claimed from, and names it (hub.mac) for the other computers to link to: one the Hub leaves out is refused, and only one the Hub
// has is named.
void HubStartsFromAProfileItReads() {
  using crescent::mac_sync::JudgeHubClaim;
  using crescent::mac_sync::PairingsIn;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a user data folder");
  const base::FilePath root = dir.GetPath();
  const auto put = [&root](const std::string& folder, const char* file, const std::string& text) {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  };
  const auto none = PairingsIn({}, {}, "");
  base::DictValue map;
  const auto eligible = [&](const std::string& account, const std::string& primary) { return JudgeHubClaim(root, none, map, account, primary).eligible; };
  Check(eligible("user-b", "Default"), "a Profile nothing has synced");
  map.Set("Default", "user-a");
  Check(!eligible("user-b", "Default") && eligible("user-a", "Default"), "one that holds another account's library hosts no Hub for this one");
  map.Set("Default", "?");
  Check(!eligible("user-b", "Default"), "nor one whose library cannot be told");
  Check(put("Default", "Preferences", "{\"crescent\":{\"profile_id\":\"mine\"}}") && put("Crescent Sync", "hub.sqlite", "vault") &&
            put("Crescent Sync", "profiles.json", "{\"profiles\":{\"mine\":\"Default\",\"as\":\"Profile 1\"}}"),
        "a Hub turned on with no account");
  Check(eligible("user-b", "Default"), "what only that Hub synced is its own library, and the account's with it");
  map.Set("Profile 1", "user-a");
  const auto claim = JudgeHubClaim(root, none, map, "user-b", "Default");
  Check(claim.set_aside && claim.eligible, "also when the Hub is set aside for another account's library in it");
  Check(!JudgeHubClaim(root, none, map, "user-b", "Profile 1").eligible, "from that account's Profile there is no Hub for this one");

  std::map<std::string, crescent::sync::HubNode> hub;
  Check(!crescent::mac_sync::IsLiveHubProfile(hub, "mine"), "a Profile the Hub has not been sent is not named");
  hub["mine"].type = "profile";
  hub["mine"].parent = "trash";
  Check(!crescent::mac_sync::IsLiveHubProfile(hub, "mine"), "nor one in its Trash");
  hub["mine"].parent = "root";
  Check(crescent::mac_sync::IsLiveHubProfile(hub, "mine"), "a Profile the Hub has is");
}

// A computer's Hub and Local State, as far as a claim of the Hub touches them (hub_claim.h). The files are real, the Hub's sequence is a queue run by hand, and a publish round
// whose Profile prefs are still being written is a Send() that has not been called yet.
struct ClaimRig {
  base::ScopedTempDir dir;
  base::FilePath root, hub;
  crescent::hub_claim::Gate gate;
  std::deque<base::OnceClosure> sequence;           // the Hub's
  std::map<std::string, std::string> vault;         // Hub id -> folder: the Profiles the vault holds (profiles.json)
  std::string log, owner, end;
  base::DictValue map;                              // crescent.synced_accounts
  bool wanted = true, moves = true, answers = true;  // the account stays signed in; the vault can be moved; the move answers
  int stop_after = 0;  // the browser quits after this step (1 rest, 2 judge, 3 record, 4 move, 5 owners, 6 owner of the Hub); 0: it does not
  crescent::mac_sync::HubClaim claim;
  // An apply round's record, planned from the vault that was there then, written when the Profiles' files are (ApplyRound).
  void KeepRecord(uint64_t read_from, const std::string& text) {
    if (crescent::hub_claim::JudgeRecordWrite(gate, read_from, true) != crescent::hub_claim::Record::kWrite) return;
    Check(base::WriteFile(hub.AppendASCII("published.json"), text), "the record");
  }
  bool Gone(int step) const { return stop_after && step > stop_after; }
  base::FilePath Archive() const { return root.AppendASCII("Crescent Retired Hub 20261223-000000"); }

  ClaimRig() {
    Check(dir.CreateUniqueTempDir(), "a user data folder");
    root = dir.GetPath();
    hub = root.AppendASCII("Crescent Sync");
    Check(Put("Default", "Preferences", "{\"crescent\":{\"profile_id\":\"mine\"}}") && Put("Profile 1", "Preferences", "{\"crescent\":{\"profile_id\":\"as\"}}") &&
              Put("Crescent Sync", "hub.sqlite", "vault"),
          "a computer with a Hub turned on with no account");
    map.Set("Default", "?");
    map.Set("Profile 1", "user-a");
    Sent("mine", "Default");
  }
  bool Put(const std::string& folder, const char* file, const std::string& text) const {
    const base::FilePath to = root.AppendASCII(folder);
    return base::CreateDirectory(to) && base::WriteFile(to.AppendASCII(file), text);
  }
  void Sent(const std::string& id, const std::string& folder) {
    vault[id] = folder;
    base::DictValue profiles;
    for (const auto& [one, where] : vault) profiles.Set(one, where);
    Check(Put("Crescent Sync", "profiles.json", base::WriteJson(base::DictValue().Set("profiles", std::move(profiles))).value_or("")), "the Hub's list");
  }
  // PhoneSync::SendCommitted: what a round collected at `collected` goes to the Hub's sequence only if it still may.
  void Send(uint64_t collected, std::string id, std::string folder) {
    if (gate.MaySend(collected)) sequence.push_back(base::BindOnce(&ClaimRig::Sent, base::Unretained(this), std::move(id), std::move(folder)));
  }
  void Run() {
    while (!sequence.empty()) {
      base::OnceClosure task = std::move(sequence.front());
      sequence.pop_front();
      std::move(task).Run();
    }
  }

  base::ScopedClosureRunner Rest() {
    log += "rest ";
    gate.Rest();
    return base::ScopedClosureRunner(base::BindOnce(&ClaimRig::Wake, base::Unretained(this)));
  }
  void Wake() {
    log += "wake ";
    gate.Wake();
  }
  void Judge(base::OnceCallback<void(crescent::mac_sync::HubClaim)> done) {
    sequence.push_back(base::BindOnce(&ClaimRig::Look, base::Unretained(this), std::move(done)));
  }
  void Look(base::OnceCallback<void(crescent::mac_sync::HubClaim)> done) {
    if (Gone(2)) return;
    log += "judge ";
    std::move(done).Run(crescent::mac_sync::JudgeHubClaim(root, crescent::mac_sync::PairingsIn({}, {}, owner), map, "user-b", "Default"));
  }
  bool Wanted() { return wanted; }
  void Retire(const crescent::mac_sync::HubClaim& judged, base::OnceCallback<void(bool)> moved) {
    log += "retire ";
    if (!answers || Gone(3)) return;  // (dropped: the browser is going away)
    const std::string record = crescent::mac_sync::HubSetAsideRecord(judged.own);
    if (Gone(4)) {  // quit between the record and the move
      Check(crescent::mac_sync::WriteSetAsideRecord(hub, record), "the record written");
      return;
    }
    const bool ok = crescent::mac_sync::SetAsideFolder(hub, moves ? Archive() : root.AppendASCII("no such place").AppendASCII("x"), record);
    if (ok) vault.clear();
    if (Gone(5)) return;
    std::move(moved).Run(ok);
  }
  void Retired(const crescent::mac_sync::HubClaim& judged) {
    if (Gone(5)) return;
    log += "retired ";
    crescent::mac_sync::FillSyncedAccounts(&map, judged.own);
  }
  void Assign() {
    if (Gone(6)) return;
    log += "assign ";
    owner = "user-b";
  }
  void Ended(crescent::hub_claim::End how, crescent::mac_sync::HubClaim judged) {
    end = how == crescent::hub_claim::End::kGiven ? "given" : how == crescent::hub_claim::End::kNotMoved ? "not moved" : "changed";
    claim = std::move(judged);
  }
  void Give() {
    crescent::hub_claim::Steps steps;
    steps.rest = base::BindOnce(&ClaimRig::Rest, base::Unretained(this));
    steps.judge = base::BindOnce(&ClaimRig::Judge, base::Unretained(this));
    steps.wanted = base::BindRepeating(&ClaimRig::Wanted, base::Unretained(this));
    steps.retire = base::BindOnce(&ClaimRig::Retire, base::Unretained(this));
    steps.retired = base::BindOnce(&ClaimRig::Retired, base::Unretained(this));
    steps.assign = base::BindOnce(&ClaimRig::Assign, base::Unretained(this));
    crescent::hub_claim::Give(std::move(steps), base::BindOnce(&ClaimRig::Ended, base::Unretained(this)));
  }
};

// What the vault holds cannot change between the look and what is done with it: the Hub rests first, the look runs behind what was queued, and what a round collected before
// is never sent, also not once the Hub is the account's.
void HubRestsWhileItIsJudged() {
  {  // a round collected another account's Profile and is still writing its prefs when the claim begins
    ClaimRig rig;
    const uint64_t collected = rig.gate.generation();
    rig.Give();
    Check(rig.gate.resting() && !rig.gate.MaySend(rig.gate.generation()), "the Hub rests from the first step: nothing collected now goes either");
    rig.Send(collected, "as", "Profile 1");  // its prefs are written, ahead of the look
    rig.Run();
    rig.Send(collected, "as", "Profile 1");  // or only after the whole claim
    rig.Run();
    Check(rig.log == "rest judge assign wake " && rig.end == "given" && rig.owner == "user-b", "a Hub that holds nobody's library is kept, and given: " + rig.log);
    Check(!rig.vault.contains("as") && !rig.claim.set_aside, "what was collected before never reaches the account's vault");
    Check(!rig.gate.resting() && rig.gate.MaySend(rig.gate.generation()), "and the Hub wakes");
  }
  {  // the same round had already handed its send to the Hub's sequence: the look is behind it
    ClaimRig rig;
    rig.Send(rig.gate.generation(), "as", "Profile 1");
    rig.Give();
    rig.Run();
    Check(rig.claim.set_aside && rig.log == "rest judge retire retired assign wake " && rig.end == "given", "a write already queued is part of what is judged: " + rig.log);
    Check(rig.vault.empty() && base::PathExists(rig.root.AppendASCII("Crescent Retired Hub 20261223-000000").AppendASCII("hub.sqlite")), "that vault is set aside whole");
    Check(rig.map.FindString("Default") && *rig.map.FindString("Default") == "user-b", "and what only it had synced is the account's");
  }
  {  // it could not be moved: nothing is given, and the Hub goes on
    ClaimRig rig;
    rig.Sent("as", "Profile 1");
    rig.moves = false;
    rig.Give();
    rig.Run();
    Check(rig.end == "not moved" && rig.owner.empty() && rig.log == "rest judge retire wake " && !rig.gate.resting(), "not moved: nothing given, awake: " + rig.log);
  }
  {  // signed out while it was looked into
    ClaimRig rig;
    rig.Sent("as", "Profile 1");
    rig.Give();
    rig.wanted = false;
    rig.Run();
    Check(rig.end == "changed" && rig.owner.empty() && rig.log == "rest judge wake " && !rig.gate.resting() && base::PathExists(rig.hub), "signed out: nothing moved or given, awake: " + rig.log);
  }
  {  // an answer that never comes takes the rest with it
    ClaimRig rig;
    rig.Give();
    rig.sequence.clear();
    Check(rig.log == "rest wake " && !rig.gate.resting(), "a look that is dropped: awake: " + rig.log);
    ClaimRig moving;
    moving.Sent("as", "Profile 1");
    moving.answers = false;
    moving.Give();
    moving.Run();
    Check(moving.log == "rest judge retire wake " && !moving.gate.resting() && moving.owner.empty(), "a move that is dropped: awake: " + moving.log);
  }
}

// What an apply round planned waits for the Profiles' files. An account's claim that sets the vault aside in that wait, and a new vault after it, get none of it.
void HubRecordWaitsOnTheProfiles() {
  namespace claim = crescent::hub_claim;
  {  // no claim: written into the vault it was read from
    ClaimRig rig;
    rig.KeepRecord(rig.gate.generation(), "plan");
    Check(base::PathExists(rig.hub.AppendASCII("published.json")), "the record of a Hub that stayed is written");
  }
  {  // the vault is set aside and a new one made while the files are being written
    ClaimRig rig;
    rig.Sent("as", "Profile 1");  // the vault holds another account's Profile
    const uint64_t read_from = rig.gate.generation();
    rig.Give();
    rig.Run();
    Check(rig.end == "given" && !base::PathExists(rig.hub), "the old vault went");
    Check(base::CreateDirectory(rig.hub), "the account's new one");
    rig.gate.Renew();
    rig.KeepRecord(read_from, "the old Hub's baseline");
    Check(!base::PathExists(rig.hub.AppendASCII("published.json")), "the old vault's record is not written into the new one");
  }
  claim::Gate gate;
  const uint64_t read_from = gate.generation();
  Check(claim::JudgeRecordWrite(gate, read_from, false) == claim::Record::kNotOnDisk, "files that could not be written keep the record as it was");
  gate.Rest();
  Check(claim::JudgeRecordWrite(gate, read_from, true) == claim::Record::kOtherHub, "nothing is written while the Hub is looked into");
  gate.Wake();
  Check(claim::JudgeRecordWrite(gate, read_from, true) == claim::Record::kOtherHub, "nor what was planned before it was");
}

// The vault is moved before anything says whose its Profiles were: the record goes into it first, so that a browser that quits after any step and is started again gives the
// account a Hub that takes its own Profile, and never one that holds another account's.
void HubClaimCutShort() {
  using crescent::mac_sync::FoldersKeptFromHub;
  using crescent::mac_sync::PairingsIn;
  using crescent::mac_sync::ScanSyncedAccounts;
  for (int step = 1; step <= 6; ++step) {
    const std::string at = "quit after step " + std::to_string(step) + ": ";
    ClaimRig rig;
    rig.Sent("as", "Profile 1");  // the vault holds another account's Profile too
    const base::DictValue on_disk = rig.map.Clone();  // what LearnSyncedAccounts wrote before the claim: the Hub's own are "?"
    rig.stop_after = step;
    rig.Give();
    rig.Run();
    // Started again. What the claim wrote to Local State after the move may not have reached the disk.
    rig.stop_after = 0;
    rig.map = on_disk.Clone();
    rig.owner.clear();
    rig.log.clear();
    if (!base::PathExists(rig.hub)) rig.vault.clear();
    const auto learn = [&rig] {
      const auto scan = ScanSyncedAccounts(rig.root, PairingsIn({}, {}, rig.owner));
      crescent::mac_sync::FillSyncedAccounts(&rig.map, scan.found);
      return scan;
    };
    learn();
    // The account's lookup says "host": the Hub here is judged, or there is none and the account starts with an empty one.
    if (base::PathExists(rig.hub)) {
      rig.Give();
      rig.Run();
      Check(rig.end == "given", at + "the claim is made again");
    } else {
      rig.owner = "user-b";
    }
    const auto scan = learn();
    std::set<std::string> published;
    for (const auto& [id, folder] : rig.vault) published.insert(folder);
    const auto kept = FoldersKeptFromHub(rig.map, scan.unsettled, rig.owner, published);
    Check(rig.owner == "user-b" && !kept.contains("Default"), at + "the account's Hub takes its own Profile");
    Check(kept.contains("Profile 1") && !rig.vault.contains("as"), at + "and never the other account's");
    Check(base::PathExists(rig.Archive().AppendASCII("hub.sqlite")) && !base::PathExists(rig.hub), at + "the old vault is set aside whole");
  }
  {  // a record that cannot be written: the vault stays where it is
    ClaimRig rig;
    rig.Sent("as", "Profile 1");
    Check(base::CreateDirectory(rig.hub.AppendASCII(crescent::mac_sync::kSetAsideFile).AppendASCII("in the way")), "a record that cannot be saved");
    rig.Give();
    rig.Run();
    Check(rig.end == "not moved" && base::PathExists(rig.hub.AppendASCII("hub.sqlite")) && !base::PathExists(rig.Archive()) && rig.owner.empty(), "without its record the vault is not moved");
  }
  {  // a move that fails leaves no record behind in a Hub that goes on
    ClaimRig rig;
    rig.Sent("as", "Profile 1");
    rig.moves = false;
    rig.Give();
    rig.Run();
    Check(rig.end == "not moved" && base::PathExists(rig.hub.AppendASCII("hub.sqlite")) && !base::PathExists(rig.hub.AppendASCII(crescent::mac_sync::kSetAsideFile)), "no record of a move that did not happen");
#if BUILDFLAG(IS_WIN)
    // Windows: a file another program holds open keeps its folder where it is.
    rig.moves = true;
    base::File held(rig.hub.AppendASCII("hub.sqlite"), base::File::FLAG_OPEN | base::File::FLAG_READ);
    Check(held.IsValid() && !crescent::mac_sync::SetAsideFolder(rig.hub, rig.Archive(), "{}") && base::PathExists(rig.hub.AppendASCII("hub.sqlite")), "a held file: not moved");
#endif
  }
  {  // a record that cannot be read may name anybody
    ClaimRig rig;
    Check(base::CreateDirectory(rig.Archive().AppendASCII(crescent::mac_sync::kSetAsideFile)), "an unreadable record");
    Check(!ScanSyncedAccounts(rig.root, PairingsIn({}, {}, "")).complete, "the look is not complete");
  }
}

// 2026-12-06 (real two-Mac run, fixed): the Hub Mac's J16/J13 and the added Profile's words.
void RemovedRejoinAndKeep() {
  // J16: the removed Mac is told in words, never by the code, and the way back is said.
  Check(std::string(kRemovedByHubText).find("DEVICE_REVOKED") == std::string::npos && std::string(kRemovedByHubText).starts_with("Your " CRESCENT_HUB_COMPUTER " removed this " CRESCENT_COMPUTER ", so it no longer syncs."), "a Mac the Hub removed is told in words");
  Check(std::string(kRemovedByHubText).find("stays as it is") != std::string::npos, "what is kept");
  SyncCardFacts removed;
  removed.replica_revoked = true;
  Check(ShowsJoinedMacCard(removed) && !ShowsJoinedMacCard(SyncCardFacts()), "a removed Mac shows the joined Mac's card (the one that has the words and the way back), not the Hub Mac's");
  // J13: keep needs no window.
  Check(WindowForKeptLibrary(true, true) == KeepWindow::kAsking && WindowForKeptLibrary(true, false) == KeepWindow::kAsking, "keep from Settings: the window that asked");
  Check(WindowForKeptLibrary(false, true) == KeepWindow::kMostRecent, "keep from Welcome (no window): the most recent normal window");
  Check(WindowForKeptLibrary(false, false) == KeepWindow::kOpenNew, "keep from Welcome with no window anywhere: the new Profile opens its own");
  // Bug 1: an added Profile is never offered a second sign-in.
  SignedOutProfileFacts f;
  Check(AccountLineOf(f) == ProfileAccountLine::kOwn, "no other Profile is signed in: on its own");
  f.another_profile_signed_in = true;
  Check(AccountLineOf(f) == ProfileAccountLine::kOwn, "another Profile is signed in but this Mac neither hosts nor joined: on its own");
  f.hub_mac = true;
  Check(AccountLineOf(f) == ProfileAccountLine::kThroughMacAccount, "the Hub Mac hosts every Profile (Add Profile…)");
  f.kept_from_hub = true;
  Check(AccountLineOf(f) == ProfileAccountLine::kNotSynced, "except one that holds another account's library: no sync promise");
  f.kept_from_hub = false;
  f.hub_mac = false;
  f.joined_mac = true;
  Check(AccountLineOf(f) == ProfileAccountLine::kNotSynced, "a joined Mac's Profile that is not linked (let go after the Hub Mac deleted its Profile): the account line, no sync promise");
  f.linked = true;
  Check(AccountLineOf(f) == ProfileAccountLine::kThroughMacAccount, "a joined Mac's linked Profile (Add)");
  f.regular = false;
  Check(AccountLineOf(f) == ProfileAccountLine::kOwn, "a private or Guest window is not an added Profile");
}

// 2026-12-06 owner decision: the Hub is the single source of truth for an account (docs/design/mac-to-mac-sync.md, "Leaving the Hub").
void LeavingTheHub() {
  // 2. A removed Mac is signed out the first time it learns, and told; signing in again to the same account joins again. Never "signed in, account without a Hub".
  Check(StepForRemovedMac(true, true, false) == RemovedMacStep::kSignOutAndTell, "signed in, removed by the Hub, and nobody signed in since (a session read from the disk is no sign-in): signed out and told");
  Check(StepForRemovedMac(true, true, true) == RemovedMacStep::kRejoin, "a person signed in again after that: it joins again as a new Mac");
  Check(StepForRemovedMac(true, false, false) == RemovedMacStep::kNothing && StepForRemovedMac(true, false, true) == RemovedMacStep::kNothing, "a Mac the Hub did not remove is left alone");
  Check(StepForRemovedMac(false, true, false) == RemovedMacStep::kNothing && StepForRemovedMac(false, true, true) == RemovedMacStep::kNothing, "a signed-out Mac has nothing to sign out of or join");
  const std::string told(kSignedOutByHubText);
  Check(told == "Your " CRESCENT_HUB_COMPUTER " signed this " CRESCENT_COMPUTER " out. Everything on this " CRESCENT_COMPUTER " stays here. Sign in again to rejoin your Hub.", "the removed Mac is told in the owner's plain words");
  Check(told.find("DEVICE_REVOKED") == std::string::npos && told.find("Join your Hub again") == std::string::npos, "never the code, and no button that is not there");
  // 5. The Hub Mac does not sign out while it hosts, and says why in one line.
  Check(!MaySignOut(true) && MaySignOut(false), "the Mac that hosts the Hub cannot sign out; any other Mac can");
  // Two Profiles signed in to the Hub's account (2026-12-12): one may sign out, the other keeps the Hub; the last one is held. A computer that is not the Hub signs out whatever the count.
  Check(!MaySignOut(true, 1) && MaySignOut(true, 2) && MaySignOut(true, 3), "a Hub computer: the last signed-in Profile of the account is held, one of two may sign out");
  Check(MaySignOut(false, 1) && MaySignOut(false, 2) && MaySignOut(false), "a computer that is not the Hub signs out with one or two Profiles signed in");
  Check(!MaySignOut(true, 0), "no count that is below two lets the Hub computer's Profile go");
  const std::string blocked(kHubMacSignOutBlockedText);
  Check(blocked.find("This computer is your Hub, so it stays signed in") == 0 && blocked.find("retire") == std::string::npos && blocked.find("first make another computer your Hub in its Settings › Account") != std::string::npos &&
            blocked.find("isn’t available yet") == std::string::npos && blocked.find('\n') == std::string::npos,
        "one line: why, and where to go");
  // The Hub Mac has no Turn Off (2026-12-06): an account's Hub is every device's source of truth, so the person cannot stop it for them.
  Check(!OffersTurnOff(true, true) && !OffersTurnOff(true, false), "the Mac that hosts the signed-in account's Hub has no Turn Off");
  Check(!OffersTurnOff(false, true), "a Hub that belongs to an account has no Turn Off even when no account is signed in now (a session that ended does not loosen it)");
  Check(OffersTurnOff(false, false), "phone sync turned on by hand, with no account's Hub on this Mac, keeps its Turn Off");
  // A Hub an earlier build's Turn Off left off (the mark is gone, the vault is on disk) starts again when an account owns it; nothing else starts by itself.
  Check(StartsHubAtLaunch(true, false, false) && StartsHubAtLaunch(true, true, true), "a Hub with its mark starts, as it always did");
  Check(StartsHubAtLaunch(false, true, true), "an account's Hub that an earlier build turned off (no mark, vault on disk) starts again");
  Check(!StartsHubAtLaunch(false, true, false), "an owner record with no vault is nothing to start: it is not founded here (or was moved aside)");
  Check(!StartsHubAtLaunch(false, false, true), "a vault with no account's Hub on this Mac (phone sync the person turned off by hand) stays off until they turn it on");
  Check(!StartsHubAtLaunch(false, false, false), "nothing on disk and no mark: nothing starts");
  // 1 and 4. A Mac an earlier build left stopped is not stopped now.
  Check(TreatLegacyStop(false, true, true, true, true) == LegacyStop::kNone, "no old mark: nothing to do");
  Check(TreatLegacyStop(true, false, true, true, true) == LegacyStop::kNone, "an old mark on a signed-out Mac waits for the sign-in (sign-out cleared it anyway)");
  Check(TreatLegacyStop(true, true, true, true, true) == LegacyStop::kResume, "a joined Mac that was stopped resumes with its kept pairing and links");
  Check(TreatLegacyStop(true, true, true, false, false) == LegacyStop::kResume, "a Mac that skipped the connecting step before Welcome ended is on that step again by itself");
  Check(TreatLegacyStop(true, true, true, false, true) == LegacyStop::kResumeAndReopenWelcome, "a Mac that finished Welcome without joining gets Welcome again, on the connecting step");
  Check(TreatLegacyStop(true, true, false, false, true) == LegacyStop::kResume, "an account that is not known yet is never guessed at: it resumes, Welcome is not reopened");
}

// 3. A rejoin links its Profiles again by ID, never by name.
void RelinkByID() {
  const std::vector<LinkPair> old_pairs = {{"Default", "pDefault"}, {"Profile 1", "pWork"}, {"Profile 2", "pGone"}, {"Profile 3", "pPlay"}, {"Deleted", "pOther"}};
  const std::set<std::string> present = {"Default", "Profile 1", "Profile 2", "Profile 3"};  // "Deleted" is not a Profile folder any more
  const std::set<std::string> live = {"pDefault", "pWork", "pPlay", "pOther", "pNew"};        // "pGone" is no longer a Profile of the Hub
  auto due = RelinkablePairs(old_pairs, present, live, {}, {});
  Check(due == std::vector<LinkPair>({{"Default", "pDefault"}, {"Profile 1", "pWork"}, {"Profile 3", "pPlay"}}), "only a pair whose Profile folder still exists and whose Hub Profile is still live is linked again");
  Check(RelinkablePairs(old_pairs, present, {}, {}, {}).empty() && RelinkablePairs(old_pairs, {}, live, {}, {}).empty(), "no Hub Profile alive, or no Profile folder: nothing is linked");
  // Never by name: nothing but the two ids and the folder is looked at, so a Profile that has the Hub Profile's name and no old pair is not linked.
  Check(RelinkablePairs({}, present, live, {}, {}).empty(), "no old pair: nothing is linked, whatever the Profiles are called");
  // A Profile and a Hub Profile are linked once, to each other.
  Check(RelinkablePairs(old_pairs, present, live, {"Default"}, {}).size() == 2, "a folder that is linked already is left");
  Check(RelinkablePairs(old_pairs, present, live, {}, {"pWork"}).size() == 2, "a Hub Profile that something is linked to already (or about to be) is left");
  Check(RelinkablePairs({{"A", "p1"}, {"B", "p1"}, {"A", "p2"}}, {"A", "B"}, {"p1", "p2"}, {}, {}) == std::vector<LinkPair>({{"A", "p1"}}), "a map that names a Hub Profile or a folder twice links the first only");
  Check(RelinkablePairs({{"", "p1"}, {"A", ""}}, {"A", ""}, {"p1", ""}, {}, {}).empty(), "an empty folder or id is never a pair");
  Check(std::string(kRelinkFile) == "relink-profiles.json", "the map is the one file the next join looks for");
}


// The invariant (mac_sync_policy.h): a folder that holds a Hub Profile's id and is neither linked nor Hub-owned (pending or kept apart) is never collected, applied, deleted-to-Hub, or linked at demotion.
// The pure parts of it: which id a Profile made for a Hub Profile gets and when a failed link takes an id back, the lists and what they exclude, and the pairs a rejoin keeps until their Hub Profile is live.
void HeldProfiles() {
  using namespace crescent::phone_sync;
  const std::string remote = "0f8fad5b-d9cb-469f-a165-70867728950e";
  const std::string other = "7c9e6679-7425-40de-944b-e07fc1f90ae7";
  // OnNewProfile: the new Profile has no id and takes the Hub Profile's at once; ProfileReadable then reads it and makes none.
  Check(IdForPendingProfile("", remote, false) == std::optional<std::string>(remote), "a Profile made for a Hub Profile takes that Profile's id when it has none");
  Check(!IdForPendingProfile("", remote, true), "never when another Profile here holds that id (two Profiles never hold one id)");
  Check(!IdForPendingProfile(remote, remote, false), "a Profile that holds it already is left as it is");
  Check(!IdForPendingProfile(other, remote, false), "a Profile that has an id made up by an earlier build is left alone: repairing it is a later piece of work");
  Check(!IdForPendingProfile("", "", false) && !IdForPendingProfile("", "not a uuid", false) && !IdForPendingProfile("", "0F8FAD5B-D9CB-469F-A165-70867728950E", false),
        "an id the Profile cannot keep (ProfileSyncIdOf would make another) is not written");
  Check(IsStorableProfileId(remote) && !IsStorableProfileId(remote + "0") && !IsStorableProfileId("0f8fad5b_d9cb_469f_a165_70867728950e"), "what a storable id is");
  // The link's rollback and cut-short logic with a pending Profile that already holds the Hub Profile's id.
  Check(!RestoresLinkId(/*current=*/remote, /*old=*/remote, remote), "a pending Profile that held the Hub Profile's id before the link keeps it when the link fails");
  Check(RestoresLinkId(remote, other, remote), "a Profile whose id the link changed gets its old one back");
  Check(!RestoresLinkId(other, other, remote) && !RestoresLinkId("someone else's", other, remote), "an id that is not the Hub Profile's now (the person changed it) is theirs");
  Check(!RestoresLinkId(remote, "", remote), "nothing is restored to no id");
  const std::string old_id = remote;  // (a pending Profile: it held the Hub Profile's id when the link began)
  Check(LinkCutShort(/*id_changed=*/old_id != remote, false, true) == LinkCancel::kNothingToUndo, "a link cut short for a pending Profile has nothing to undo: its id was not changed");

  // What a Hub keeps out: the pending and the rejoin pairs' folders (and, guarded, a kept-apart one). A kept-apart folder is not held by itself (owner decision D4).
  const std::vector<LinkPair> pending = {{"Profile 2", remote}, {"Profile 3", other}, {"", "x"}};
  const std::vector<LinkPair> relink = {{"Profile 6", "r6"}, {"Profile 2", "dup"}};
  const std::set<std::string> held = HeldFolderNames(pending, relink);
  Check(held == std::set<std::string>({"Profile 2", "Profile 3", "Profile 6"}), "the held folders are the pending ones and a rejoin's, each once");
  Check(HeldRemotes(pending, relink) == std::set<std::string>({remote, other, "r6", "dup"}), "the Hub Profile ids they own");
  Check(!FolderMayBeRead(nullptr, &held, "Profile 2") && !FolderMayBeRead(nullptr, &held, "Profile 6") && FolderMayBeRead(nullptr, &held, "Profile 5") && FolderMayBeRead(nullptr, &held, "Default"),
        "the Hub's own reading (no folder list) skips them, and reads a kept-apart folder");
  const std::set<std::string> linked = {"Default", "Profile 2"};
  Check(!FolderMayBeRead(&linked, &held, "Profile 2") && FolderMayBeRead(&linked, &held, "Default") && !FolderMayBeRead(&linked, &held, "Profile 9"), "the exclusion wins over a folder list");
  Check(FolderMayBeRead(&linked, nullptr, "Profile 2"), "and nothing is excluded when no set is given (a joined Mac names its folders)");
  Check(HeldFolderNames({}, {}).empty() && HeldRemotes({}, {}).empty(), "no lists, nothing held");
  // The kept-apart guard: only a folder that holds a held pair's id (or whose id is not known yet).
  const std::vector<std::string> kept = {"Profile 5", "Profile 7", ""};
  Check(GuardedKeptFolders(kept, HeldRemotes(pending, relink), {{remote, {"Profile 2", "Profile 7"}}}, {}) == std::set<std::string>({"Profile 7"}), "a kept-apart folder that holds a held pair's id is guarded");
  Check(GuardedKeptFolders(kept, HeldRemotes(pending, relink), {}, {"Profile 5"}) == std::set<std::string>({"Profile 5"}), "one whose id is not known is held back until it is");
  Check(GuardedKeptFolders(kept, {}, {{remote, {"Profile 7"}}}, {"Profile 5"}).empty(), "nothing held, nothing guarded");
  // A kept-apart folder that still holds an id the Hub deleted is never collected under it (the Hub that this Mac becomes would put the deleted Profile back).
  const std::string gone_id = "16fd2706-8baf-433b-82eb-8c7fada847da";
  const std::map<std::string, std::set<std::string>> claims = {{gone_id, {"Profile 5"}}, {remote, {"Profile 7"}}, {other, {"Profile 8", "Profile 9"}}};
  Check(FoldersHoldingDeletedIds({gone_id}, claims) == std::set<std::string>({"Profile 5"}), "a folder that holds a deleted id is kept out of the Hub's collection");
  Check(FoldersHoldingDeletedIds({gone_id, other}, claims) == std::set<std::string>({"Profile 5", "Profile 8", "Profile 9"}), "every folder that holds one is, whatever its number");
  Check(FoldersHoldingDeletedIds({}, claims).empty() && FoldersHoldingDeletedIds({"aaaaaaaa-1111-4111-8111-aaaaaaaaaaaa"}, claims).empty() && FoldersHoldingDeletedIds({gone_id}, {}).empty(),
        "no deleted ids, or none that a folder holds, keeps nothing out");

  // The lists as files.
  const auto pairs = ParsePairs(R"({"links":[{"folder":"Profile 2","remote":"r2"},{"folder":"","remote":"r3"},{"folder":"Profile 4"},{"folder":"Profile 6","remote":"r6","reads":3,"first_seen":5.0}]})");
  Check(pairs && *pairs == std::vector<LinkPair>({{"Profile 2", "r2"}, {"Profile 6", "r6"}}), "pairs are read, an entry without both ends is dropped and extra keys are ignored");
  Check(!ParsePairs("not json") && ParsePairs("{}") && ParsePairs("{}")->empty(), "text that is not a dictionary holds nothing to judge; an empty one has no pairs");
  Check(ParsePairs(SerializePairs(pending)) == std::optional<std::vector<LinkPair>>(std::vector<LinkPair>({{"Profile 2", remote}, {"Profile 3", other}})), "pairs are written in the shape the client's own file has");
  Check(ParseFolderList(SerializeFolderList({"A", "B"})) == std::optional<std::vector<std::string>>(std::vector<std::string>({"A", "B"})), "kept-apart folders are written in the shape the client's own file has");
  Check(MergePairs({{"A", "1"}}, {{"A", "2"}, {"B", "3"}}) == std::vector<LinkPair>({{"A", "1"}, {"B", "3"}}), "a folder is listed once, the first pair wins");
  Check(MergeFolders({"A"}, {"A", "B"}) == std::vector<std::string>({"A", "B"}), "kept folders likewise");
  Check(std::string(kPendingFile) == "pending-links.json" && std::string(kKeptFile) == "kept-apart.json", "the Hub keeps the lists under the names the client has");
}

// A pair whose Hub Profile is not live yet is kept (not thrown away with the file), and given up after ten looks that were apart, or a week.
void RelinkKeepsUntilLive() {
  const std::set<std::string> present = {"Default", "Profile 1", "Profile 3"};
  const std::set<std::string> live = {"pDefault"};  // "pWork" is not live yet
  const int64_t t0 = 1'800'000'000'000;
  const std::vector<RelinkEntry> start = {{{"Default", "pDefault"}, 0, 0, 0}, {{"Profile 1", "pWork"}, 0, 0, 0}};
  RelinkVerdict first = JudgeRelinks(start, present, live, {}, {}, t0);
  Check(first.due == std::vector<LinkPair>({{"Default", "pDefault"}}), "a pair whose Hub Profile is live goes to the pending list");
  Check(first.keep.size() == 1 && first.keep[0].pair == LinkPair({"Profile 1", "pWork"}) && first.keep[0].reads == 1 && first.keep[0].first_seen_ms == t0 && first.keep[0].last_read_ms == t0,
        "a pair whose Hub Profile is not live yet is kept, with its first look counted");
  // Looked at again at once: not counted twice, so the rounds of a few seconds do not use the looks up.
  RelinkVerdict same = JudgeRelinks(first.keep, present, live, {}, {}, t0 + 10'000);
  Check(same.due.empty() && same.keep == first.keep, "a look soon after the last one changes nothing (the file is not written again)");
  // Ten looks that are apart: given up at the tenth.
  std::vector<RelinkEntry> now = first.keep;
  int64_t at = t0;
  int looks = 1;
  for (; looks < 20 && !now.empty(); ++looks) {
    at += kRelinkReadGapMs;
    now = JudgeRelinks(now, present, live, {}, {}, at).keep;
  }
  Check(now.empty() && looks == kRelinkMaxReads, "it is given up at the tenth look");
  // A week.
  RelinkVerdict old = JudgeRelinks(first.keep, present, live, {}, {}, t0 + kRelinkMaxAgeMs);
  Check(old.keep.empty() && old.due.empty(), "or when a week has passed since it was first seen, whichever comes first");
  Check(JudgeRelinks(first.keep, present, live, {}, {}, t0 + kRelinkMaxAgeMs - 1).keep.size() == 1, "(a moment before, it is still kept)");
  // It becomes due when the Hub Profile turns live.
  RelinkVerdict later = JudgeRelinks(first.keep, present, {"pDefault", "pWork"}, {}, {}, t0 + 60'000);
  Check(later.due == std::vector<LinkPair>({{"Profile 1", "pWork"}}) && later.keep.empty(), "and goes to the pending list when its Hub Profile turns live");
  // Done at once: the folder is linked (or on the pending list) already, or the Hub Profile is taken by another folder.
  Check(JudgeRelinks(first.keep, present, live, {"Profile 1"}, {}, t0 + 60'000).keep.empty(), "a pair whose folder is linked already is not kept");
  Check(JudgeRelinks(first.keep, present, live, {}, {"pWork"}, t0 + 60'000).keep.empty(), "nor one whose Hub Profile something else holds");
  Check(JudgeRelinks({{{"", "pWork"}, 0, 0, 0}, {{"Default", ""}, 0, 0, 0}}, present, live, {}, {}, t0).keep.empty(), "an empty folder or id is never a pair");
  Check(JudgeRelinks({{{"Profile 1", "pWork"}, 0, 0, 0}, {{"Profile 1", "pWork"}, 0, 0, 0}}, present, live, {}, {}, t0).keep.size() == 1, "the same pair twice is kept once");
  // A read of a Hub tree that has no live Profile in it is not counted: it says nothing of whether this pair's Hub Profile is live (and nothing is made due).
  RelinkVerdict blind = JudgeRelinks(start, present, {}, {}, {}, t0);
  Check(blind.due.empty() && blind.keep.size() == 2 && blind.keep[0].reads == 0 && blind.keep[1].reads == 0 && blind.keep[0].last_read_ms == 0 && blind.keep[0].first_seen_ms == t0,
        "a look at a Hub with no live Profile counts no read (the age still runs)");
  std::vector<RelinkEntry> blind_now = start;
  for (int i = 0; i < 30; ++i) blind_now = JudgeRelinks(blind_now, present, {}, {}, {}, t0 + i * kRelinkReadGapMs / 2).keep;
  Check(blind_now.size() == 2, "so a Hub that reads as empty, however often, does not use the looks up");
  // A pair of a folder that is not there any more is kept as well (the Profile may be restored), and goes the same way.
  Check(JudgeRelinks({{{"Gone", "pDefault"}, 0, 0, 0}}, present, live, {}, {}, t0).keep.size() == 1, "a pair whose folder is gone is kept until it is given up");
}

// 4. A link cut short: the Profile does not keep the Hub's id for a link that never completed (third review, 2026-12-09).
void LinkCutShortRules() {
  Check(LinkCutShort(/*id_changed=*/false, false, false) == LinkCancel::kNothingToUndo && LinkCutShort(false, false, true) == LinkCancel::kNothingToUndo, "an id that was not changed has nothing to put back");
  Check(LinkCutShort(true, /*committed=*/true, true) == LinkCancel::kNothingToUndo, "a link that was made keeps the Hub's id");
  Check(LinkCutShort(true, false, /*task_asked=*/false) == LinkCancel::kRestoreNow, "the round goes before the link task was asked for (the preference write or the ids write was pending): the old id goes back at once");
  Check(LinkCutShort(true, false, /*task_asked=*/true) == LinkCancel::kRestoreByResult, "the link task is queued or running: its own answer decides");
  Check(RestoreIdAfterLinkTask(/*link_made=*/false) && !RestoreIdAfterLinkTask(/*link_made=*/true), "a task that did not make the link puts the old id back, one that did leaves the Hub's");
}

// A Profile's last Space deleted with Delete Space on another computer (real run, 2026-12-14): this Mac, which has the same Space as its only one, deletes it too (through Delete Space: its pages in the
// Archive) and is left with the Profile and no Space; what the Hub shows is what says the person meant it (the Space in its Trash, the Profile with no live Space). A pin of its own that the Hub was never told of
// keeps the Space, a tree that merely lacks the Space deletes nothing, and a Profile whose Hub copy still has a Space never loses its last one.
void LastSpaceDeletedElsewhere() {
  auto node = [](const std::string& id, const std::string& type, const std::string& parent, const std::string& name) {
    csync::PublishNode out;
    out.id = id; out.type = type; out.parent = parent; out.name = name;
    return out;
  };
  auto page = [&](const std::string& id, const std::string& parent) {
    csync::PublishNode out = node(id, "pin", parent, "");
    out.url = "https://example.com/" + id;
    out.title = id;
    return out;
  };
  csync::ApplyOptions options;  // what MacSync::ApplyStep sets
  options.spaces_follow_trash = true;
  options.last_space_follows_trash = true;
  for (const int variant : {0, 1, 2, 3, 4, 5, 6}) {
    // variant 0: the Hub has the Space in the Trash and the Profile with none; 1: a pin of a phone the Mac never saw is under it too; 2: the Mac holds a pin of its own the Hub never heard of;
    // 3: the Hub still has another Space in the Profile (nothing says the person emptied it); a host that cannot delete a last Space (no option) is variant 4 below.
    csync::PublishSnapshot snapshot;
    snapshot.covered = {"p"};
    snapshot.nodes = {node("p", "profile", "root", "Your Crescent"), node("s", "space", "p", "Home"), page("a", "s")};
    std::map<std::string, csync::HubNode> hub;
    hub["p"] = csync::HubNode{"profile", "root", "m", "{\"name\":\"Your Crescent\"}", ""};
    hub["s"] = csync::HubNode{"space", "p", "a", "{\"name\":\"Home\"}", ""};
    hub["a"] = csync::HubNode{"pin", "s", "a", "", "{\"title\":\"a\",\"url\":\"https://example.com/a\"}"};
    csync::Published record = csync::Published::Parse(csync::LinkBaseline("", "p", snapshot, hub).record);
    hub["s"].parent = "trash";  // Delete Space on the other computer
    hub["a"].parent = "trash";
    if (variant == 1) hub["ph"] = csync::HubNode{"pin", "s", "b", "", "{\"title\":\"ph\",\"url\":\"https://example.com/ph\"}"};  // a phone's pin, in the Space, in the Trash with it
    if (variant == 2) snapshot.nodes.push_back(page("own", "s"));
    if (variant == 3) hub["t"] = csync::HubNode{"space", "p", "b", "{\"name\":\"Other\"}", ""};
    if (variant == 4) { hub.erase("s"); hub.erase("a"); }  // a tree that shows the Profile and not the Space (stale, cut short): the Space is not in the Trash, it is just not there
    if (variant >= 5) {  // an open page of this Mac's: not sent (5), or the Hub has a row for it (6)
      csync::PublishNode tab = node("t1", "tab", "today:s", "");
      tab.url = "https://example.com/today";
      tab.title = "Today";
      snapshot.nodes.push_back(tab);
      if (variant == 6) record.tabs["t1"] = csync::Published::Tab{"today:s", "a", "{\"title\":\"Today\",\"url\":\"https://example.com/today\"}", "p"};
    }
    const csync::ApplyPlan plan = csync::PlanApply(snapshot, record, hub, options);
    auto removes_space = [](const csync::ApplyPlan& p) {
      return std::any_of(p.actions.begin(), p.actions.end(), [](const csync::ApplyAction& a) { return a.kind == csync::ApplyAction::Kind::kRemove && a.id == "s"; });
    };
    const bool removes = removes_space(plan);
    if (variant <= 1) {
      Check(plan.actions.size() == 1 && removes && plan.actions[0].may_be_last, variant == 0 ? "the Mac deletes the Space too, as its Profile's last" : "and the phone's pin the first Mac never saw goes into the Archive with the Space");
      csync::ApplyOptions off = options;
      off.last_space_follows_trash = false;
      Check(!removes_space(csync::PlanApply(snapshot, record, hub, off)), "a host that cannot delete a Profile's last Space keeps it, whatever the Hub says");
    } else if (variant == 2) {
      Check(!removes, "a page of the Mac's own that the Hub was never told of keeps the Space");
    } else if (variant == 4) {
      Check(!removes, "a Hub tree that does not show the Space (it is not in the Trash) never deletes the Profile's last Space");
    } else if (variant == 5 || variant == 6) {
      Check(removes && plan.actions[0].may_be_last, variant == 5 ? "an open page that was never sent goes with the Space (Delete Space puts every tab of it in the Archive)" : "an open page the Hub has a row for goes with it");
    } else {
      Check(removes && plan.actions[0].kind == csync::ApplyAction::Kind::kCreate && !plan.actions.back().may_be_last, "a Hub that has another Space gives this Mac that Space first: the Profile is never left with none by that");
    }
    // The Mac that deleted it names the Space (kProfileTrashedSpacePref): it makes none of what the Hub still has of it.
    csync::PublishSnapshot deleter;
    deleter.covered = {"p"};
    deleter.nodes = {node("p", "profile", "root", "Your Crescent")};
    deleter.removed_spaces = {{"s", "p"}};
    csync::Published deleter_record = record;
    for (auto& [id, entry] : deleter_record.entries) entry.gone_at = id == "p" ? 0 : 1;
    hub["s"].parent = "p";  // the other Mac kept it (variant 2), so the Hub has it live again
    hub["a"].parent = "s";
    const csync::ApplyPlan back = csync::PlanApply(deleter, deleter_record, hub, options);
    Check(std::none_of(back.actions.begin(), back.actions.end(), [](const csync::ApplyAction& a) { return a.kind == csync::ApplyAction::Kind::kCreate && (a.id == "s" || a.id == "a"); }),
          "the Mac that deleted it does not get it back, nor a Home");
  }
}

// A fresh Mac that links its starter Profile to a Hub Profile with no Space (its last one deleted elsewhere) must not send a starter Space: it keeps one only as a place to open pages in, until it is the person's.
void AStarterLinkingToAnEmptiedProfile() {
  using crescent::mac_sync::StarterSpaceIsStandIn;
  Check(StarterSpaceIsStandIn(true, /*hub_has_a_space=*/false, /*spaces=*/0, 0, 0) && StarterSpaceIsStandIn(true, false, 1, 0, 0), "a starter's own first Space (made now, or already there) is a stand-in when the Hub's Profile has none");
  Check(!StarterSpaceIsStandIn(true, /*hub_has_a_space=*/true, 1, 0, 0), "a Hub Profile that has a Space gives the starter that one to bind to: nothing is a stand-in");
  Check(!StarterSpaceIsStandIn(true, false, 1, /*pins=*/1, 0) && !StarterSpaceIsStandIn(true, false, 1, 0, /*folders=*/1), "a Space with a pin or a folder of the person's in it is theirs");
  Check(!StarterSpaceIsStandIn(true, false, 2, 0, 0), "and so is one of several");
  Check(!StarterSpaceIsStandIn(/*starter=*/false, false, 1, 0, 0), "a Profile that is not a starter (it has its own library) is left as it is");
  // What the link counts as a Space of the Hub's Profile: the applier's rule, so that a pristine Home an older build made up is neither bound to nor taken for one.
  std::map<std::string, csync::HubNode> hub;
  hub["p"] = csync::HubNode{"profile", "root", "m", "{\"name\":\"Main\"}", ""};
  hub["home-p"] = csync::HubNode{"space", "p", "a", "{\"name\":\"Home\"}", ""};
  Check(!csync::IsHubSpaceOf("home-p", "p", hub), "a pristine Home is not a Space of the Hub's Profile (nothing to bind a starter to)");
  hub["home-p"].meta = "{\"name\":\"Reading\"}";
  Check(csync::IsHubSpaceOf("home-p", "p", hub), "a renamed one is");
  hub["home-p"].meta = "{\"name\":\"Home\"}";
  hub["s"] = csync::HubNode{"space", "p", "b", "{\"name\":\"Work\"}", ""};
  Check(csync::IsHubSpaceOf("s", "p", hub) && !csync::IsHubSpaceOf("s", "other", hub) && !csync::IsHubSpaceOf("p", "p", hub), "a real Space of the Profile is; a Profile, and a Space of another Profile, are not");
}

// A linked Profile's NAME is synced both ways (mac_sync_policy.h: the rule; the core does it). What this Mac asks of the core, with a Hub's tree made by hand: the Hub's name is made this Mac's
// first (a link, or an earlier build's link, never sends this Mac's own), then a rename here is sent and a rename on the Hub is taken, and a Profile with no window is left alone.
void ProfileNames() {
  csync::PublishSnapshot snapshot;
  snapshot.covered = {"p"};
  csync::PublishNode profile;
  profile.id = "p";
  profile.type = "profile";
  profile.parent = "root";
  profile.name = "Your Crescent";  // this Mac's own name for it
  snapshot.nodes.push_back(profile);
  std::map<std::string, csync::HubNode> hub;
  hub["p"] = csync::HubNode{"profile", "root", "m", "{\"name\":\"Main\"}", ""};
  const std::set<std::string> linked = {"p"};
  csync::ApplyOptions options;  // what MacSync::ApplyStep sets
  options.profile_names = true;
  options.adopt_profile_names = true;
  const csync::LinkResult seeded = csync::LinkBaseline("", "p", snapshot, hub);
  csync::Published record = csync::Published::Parse(seeded.record);
  Check(seeded.error.empty() && record.entries.count("p") && !record.entries.at("p").name_synced, "a link seeds the Profile with the Hub's text and does not mark it");

  auto view = [&]() {
    csync::PublishSnapshot out = snapshot;
    csync::MatchProfileText(&out, hub, linked, &record);
    out.keep_profile_places = true;
    return out;
  };
  // 1. The first round makes the Hub's name this Mac's, and nothing of this Mac's own is sent.
  csync::ApplyPlan plan = csync::PlanApply(view(), record, hub, options);
  Check(plan.actions.size() == 1 && plan.actions[0].kind == csync::ApplyAction::Kind::kSetMeta && plan.actions[0].type == "profile" && plan.actions[0].name == "Main" && plan.actions[0].profile == "p",
        "the first round renames the Profile to the Hub's name");
  Check(csync::PlanPublish(view(), record, "joined1").ops == 0, "and sending now sends no name");
  size_t refused = 0;
  std::vector<bool> done = crescent::phone_sync::RunApplyActions(plan, view(), [&snapshot](const csync::ApplyAction& action) { snapshot.nodes[0].name = action.name; return true; }, &refused, kActionsAtOnce);
  record = csync::Published::Parse(csync::RecordTextAfterApply(plan, record.Serialize(), done, view()));
  Check(done.size() == 1 && done[0] && snapshot.nodes[0].name == "Main" && record.entries.at("p").name_synced, "it is made, and the Profile is marked");
  Check(csync::PlanApply(view(), record, hub, options).actions.empty() && csync::PlanPublish(view(), record, "joined1").ops == 0, "after it nothing is left to apply or send");
  // 2. A rename made on this Mac is sent, as the Profile's name alone.
  snapshot.nodes[0].name = "Renamed here";
  Check(csync::PlanApply(view(), record, hub, options).actions.empty(), "a rename made here is nothing to apply");
  const csync::PublishPlan sent = csync::PlanPublish(view(), record, "joined1");
  const std::string command = sent.commands.empty() ? std::string() : csync::CanonicalJson(sent.commands[0]);
  Check(sent.ops == 1 && sent.commands.size() == 1 && command.find("\"op\":\"node.setMeta\"") != std::string::npos && command.find("\"id\":\"p\"") != std::string::npos &&
            command.find("Renamed here") != std::string::npos,
        "a rename made here is one setMeta of the Profile");
  // 3. Both renamed: this Mac's stands; the Hub's later one is then taken.
  hub["p"].meta = "{\"name\":\"Hub's new name\"}";
  Check(csync::PlanApply(view(), record, hub, options).actions.empty(), "both renamed: this Mac's name stands");
  record = csync::Confirm(sent, record, [&] { auto confirmed = hub; confirmed["p"].meta = "{\"name\":\"Renamed here\"}"; return confirmed; }());
  hub["p"].meta = "{\"name\":\"The Hub Mac renamed last\"}";
  plan = csync::PlanApply(view(), record, hub, options);
  Check(plan.actions.size() == 1 && plan.actions[0].name == "The Hub Mac renamed last", "the rename the Hub got last is taken");
  // 4. A Profile with no window is not renamed, and a Profile this Mac keeps to itself is not linked, so none of this reaches it.
  csync::PublishSnapshot closed = view();
  closed.covered = {"nobody"};
  Check(csync::PlanApply(closed, record, hub, options).actions.empty(), "a Profile with no window is not renamed");
}

// Site icons travel with sync (crescent/site_icon_sync_policy.h, SPEC 6.12): which pages qualify, how a page is keyed, where a received picture goes, and when a pass looks.
void SiteIcons() {
  namespace icons = crescent::site_icons;
  csync::providers::OpenSslCrypto provider;
  const csync::Crypto crypto(provider.table());
  const std::string profile = "11111111-1111-4111-8111-111111111111";
  const std::string home = "aaaaaaaa-0000-4000-8000-000000000001";

  // The synthetic icon address is one per picture, and never a page's own.
  Check(icons::SyncedIconUrl("0123456789abcdef0123456789abcdef") == "crescent-sync-icon://0123456789abcdef0123456789abcdef", "one synthetic icon address per picture");
  Check(icons::IsSyncedIconUrl("crescent-sync-icon://0123") && !icons::IsSyncedIconUrl("https://example.com/favicon.ico") && !icons::IsSyncedIconUrl(""), "which addresses are synthetic");

  // The pages of a snapshot that can have an icon: pins of Spaces and folders and Favorites, in an http or https page; not the Spaces, folders or the Profile themselves.
  crescent::phone_sync::CollectedProfile collected;
  collected.id = profile;
  collected.name = "Personal";
  collected.spaces = {{home, "Home", ""}};
  collected.folders = {{"f1", "Reading", home, "", std::nullopt, std::nullopt}};
  collected.pins = {{"pin-1", "https://example.com/a#section", "A", "", home, "", false},
                    {"pin-2", "https://example.com/b", "B", "", home, "f1", false},
                    {"pin-3", "https://user:secret@example.com/c?x=1", "C", "", home, "", true},
                    {"pin-4", "ftp://example.com/d", "D", "", home, "", false}};
  csync::PublishSnapshot snapshot;
  crescent::phone_sync::AppendProfile(collected, &snapshot);
  const std::vector<icons::KeptPage> kept = icons::KeptPages(snapshot);
  Check(kept.size() == 3, "three pages qualify: a pin, a pin in a folder and a Favorite; not the page that is no http page");
  bool all_in_profile = true;
  for (const icons::KeptPage& page : kept) all_in_profile = all_in_profile && page.profile == profile && !page.url.empty() && !page.node.empty();
  Check(all_in_profile, "each is in its Profile");

  // Keys: the fragment is dropped, credentials go, the other spelling of the same page is the same key, and an address that is no page has none.
  const std::string a = csync::IconPageKey(crypto, profile, "https://example.com/a");
  Check(icons::PageKeys(crypto, profile, {"https://example.com/a#section", "https://example.com/a"}) == std::vector<std::string>{a}, "page keys: the fragment is dropped, and a repeat is not listed twice");
  Check(icons::PageKeys(crypto, profile, {"https://u:p@example.com/a", "HTTPS://EXAMPLE.com:443/a"}) == std::vector<std::string>{a}, "page keys: credentials, case and the default port do not make another page");
  Check(icons::PageKeys(crypto, profile, {"ftp://example.com/a", ""}).empty(), "page keys: none for an address that is no page");
  Check(icons::PageKeys(crypto, "other-profile", {"https://example.com/a"}) != icons::PageKeys(crypto, profile, {"https://example.com/a"}), "page keys: another Profile, another key");
  const std::vector<std::string> two = icons::PageKeys(crypto, profile, {"https://example.com/caf\xc3\xa9", "https://example.com/caf%C3%A9"});
  Check(two.size() == 2 && two[0] != two[1], "page keys: the two spellings of a UTF-8 address are two keys, tried in this order");
  Check((icons::MergeTargets("https://example.com/a#s") == std::vector<std::string>{"https://example.com/a#s", "https://example.com/a"}) &&
            (icons::MergeTargets("https://example.com/a") == std::vector<std::string>{"https://example.com/a"}),
        "a received picture is stored for the address and the address without its fragment");

  // A page is given the vault's picture only when the icon store has none for it, and only through a live mapping to a live picture.
  const csync::Bytes png = csync::testing::MakePng(1);
  const std::string img = csync::IconImageKey(crypto, png);
  csync::Json records = csync::Json::MakeObject();
  records.Set(csync::IconImageRecordKey(img), *csync::IconImageValue(png));
  records.Set(csync::IconPageRecordKey(a), csync::IconPageValue(img));
  records.Set(csync::IconPageRecordKey(std::string(32, 'b')), csync::IconPageValue(std::string(32, 'c')));  // a mapping to a picture the vault does not have
  const csync::IconRecords vault = csync::IconRecordsFrom(crypto, records);
  const std::optional<icons::Received> given = icons::PictureToReceive(vault, {a}, /*store_has_icon=*/false);
  Check(given && given->img == img && given->png == png, "a page the store has no icon for is given the vault's picture");
  Check(!icons::PictureToReceive(vault, {a}, /*store_has_icon=*/true), "an icon the store has is never overwritten");
  Check(!icons::PictureToReceive(vault, {std::string(32, 'b')}, false) && !icons::PictureToReceive(vault, {std::string(32, 'd')}, false), "no picture without a live mapping to a live picture");
  Check(icons::PictureToReceive(vault, {std::string(32, 'd'), a}, false).has_value(), "any of a page's keys will do");
  // Records that are wrong are not read as pictures: a hash that is not the key, a picture that is not 32 x 32, a later version.
  csync::Json bad = csync::Json::MakeObject();
  bad.Set(csync::IconImageRecordKey(std::string(32, '1')), *csync::IconImageValue(png));
  bad.Set(csync::IconPageRecordKey(a), csync::IconPageValue(std::string(32, '1')));
  Check(!icons::PictureToReceive(csync::IconRecordsFrom(crypto, bad), {a}, false), "a picture under another hash is not used");
  csync::Json small = csync::Json::MakeObject();
  const csync::Bytes sixteen = csync::testing::MakePng(2, 16, 16);
  csync::Json small_value = *csync::IconImageValue(png);
  small_value.Set("png", csync::Base64(sixteen));
  small.Set(csync::IconImageRecordKey(csync::IconImageKey(crypto, sixteen)), small_value);
  small.Set(csync::IconPageRecordKey(a), csync::IconPageValue(csync::IconImageKey(crypto, sixteen)));
  Check(!icons::PictureToReceive(csync::IconRecordsFrom(crypto, small), {a}, false), "a picture that is not 32 x 32 is not used");
  csync::Json later = csync::Json::MakeObject();
  later.Set(csync::IconImageRecordKey(img), csync::Json::MakeObject());
  later.Get(csync::IconImageRecordKey(img))->Set("v", 2);
  later.Set(csync::IconPageRecordKey(a), csync::IconPageValue(img));
  Check(!icons::PictureToReceive(csync::IconRecordsFrom(crypto, later), {a}, false), "a picture of a later version is not used");
  // A picture this session has found undecodable is not tried again, for any page; another picture is still given.
  Check(!icons::PictureToReceive(vault, {a}, false, {img}) && icons::PictureToReceive(vault, {a}, false, {std::string(32, 'f')}).has_value(), "a picture the sandbox could not decode is not given again");
  Check(icons::UndecodableImages({"x", "y", "z"}, {"y"}) == std::vector<std::string>({"x", "z"}) && icons::UndecodableImages({"x"}, {"x"}).empty() && icons::UndecodableImages({}, {"x"}).empty(),
        "the pictures of an answered batch that did not come back are the undecodable ones");
  // Only a picture stored at 32 pixels or more is taken from the icon store: a 1x computer's 16 pixel icon would be enlarged and blurred everywhere.
  Check(icons::SourceIsSharp(32, 32) && icons::SourceIsSharp(64, 64) && icons::SourceIsSharp(48, 32) && !icons::SourceIsSharp(16, 16) && !icons::SourceIsSharp(31, 32) && !icons::SourceIsSharp(32, 0),
        "an icon is sent only from a picture of at least 32 pixels");

  // What a pass looks up: everything, except pages it settled while the vault still has their mapping.
  const std::vector<std::vector<std::string>> keys = {{a}, {std::string(32, 'e')}, {}};
  Check(icons::PagesToLookUp(keys, {}, vault) == std::vector<size_t>({0, 1}), "a first pass looks at every page that has a key");
  Check(icons::PagesToLookUp(keys, {a}, vault) == std::vector<size_t>({1}), "a settled page whose mapping is in the vault is not looked up again");
  Check(icons::PagesToLookUp(keys, {a}, csync::IconRecords()) == std::vector<size_t>({0, 1}), "a settled page whose mapping is gone is looked up again");

  // A pass has nothing new when the vault's answer and the pages are as the last complete one left them.
  icons::LastLook last;
  Check(!icons::NothingNew(last, 1, 2, 1000), "no look yet");
  last = {1, 2, 1000};
  Check(icons::NothingNew(last, 1, 2, 2000) && !icons::NothingNew(last, 3, 2, 2000) && !icons::NothingNew(last, 1, 4, 2000), "the same answer and pages: nothing new; either changed: look");
  Check(!icons::NothingNew(last, 1, 2, 1000 + icons::kFullLookEveryMs), "a page visited meanwhile has an icon of its own: a full look every ten minutes");
  Check(icons::NothingNew(last, 1, 2, 1000 + icons::kFullLookEveryMs - 1), "and not a moment before");
  Check(icons::FullLookDue(-1, 5) && !icons::FullLookDue(1000, 1000 + icons::kFullLookEveryMs - 1) && icons::FullLookDue(1000, 1000 + icons::kFullLookEveryMs) && icons::FullLookDue(1000, 999),
        "a look at everything is due at the first pass, every ten minutes, and when the clock went back (what was settled is cleared then)");

  // What a pass compares with the last is the icon records and the waiting icon commands, not the vault's answer as a whole: its size and the Hub's pages change with every edit.
  csync::Json answer = csync::Json::MakeObject();
  answer.Set("ok", true);
  answer.Set("records", records);
  answer.Set("queued", csync::Json::MakeArray());
  answer.Set("stateBytes", 1000);
  answer.Set("stateBudget", 16 * 1024 * 1024);
  csync::IconAnswer first, same, edited, queued_more, changed;
  Check(csync::ReadIconRecords(provider.table(), csync::CanonicalJson(answer), &first), "the answer reads");
  answer.Set("stateBytes", 2000);
  Check(csync::ReadIconRecords(provider.table(), csync::CanonicalJson(answer), &same) && icons::RecordsFingerprint(same.records) == icons::RecordsFingerprint(first.records),
        "an edit elsewhere in the vault (its size) does not change what a pass compares");
  csync::Json held = csync::Json::MakeArray();
  held.Push(a);
  answer.Set("held", held);
  answer.Set("whole", true);
  Check(csync::ReadIconRecords(provider.table(), csync::CanonicalJson(answer), &edited) && icons::RecordsFingerprint(edited.records) == icons::RecordsFingerprint(first.records), "nor do the pages the Hub keeps");
  csync::Json queue = csync::Json::MakeArray();
  queue.Push(csync::IconPageRecordKey(a));
  answer.Set("queued", queue);
  Check(csync::ReadIconRecords(provider.table(), csync::CanonicalJson(answer), &queued_more) && icons::RecordsFingerprint(queued_more.records) != icons::RecordsFingerprint(first.records), "a waiting command of this computer's does");
  csync::Json records_changed = records;
  records_changed.Set(csync::IconPageRecordKey(std::string(32, '7')), csync::IconPageValue(img));
  answer.Set("queued", csync::Json::MakeArray());
  answer.Set("records", records_changed);
  Check(csync::ReadIconRecords(provider.table(), csync::CanonicalJson(answer), &changed) && icons::RecordsFingerprint(changed.records) != icons::RecordsFingerprint(first.records), "and so does a record that is new");

  // The Hub computer's clean-up memory: what it remembers of "unreferenced since" does not survive a gap of more than two days between its passes (a Hub that was moved away and back).
  const int64_t hour = 3600LL * 1000, day = 24 * hour;
  icons::MemoryUpkeep upkeep = icons::UpkeepOfMemory(1000 * day, true, 1000 * day + 10 * 60 * 1000);
  Check(!upkeep.drop_since && !upkeep.save, "ten minutes after a pass: nothing remembered is dropped, and the time is not written yet");
  upkeep = icons::UpkeepOfMemory(1000 * day, true, 1000 * day + hour);
  Check(!upkeep.drop_since && upkeep.save, "an hour after it the time of the pass is saved");
  upkeep = icons::UpkeepOfMemory(1000 * day, true, 1000 * day + 2 * day);
  Check(!upkeep.drop_since, "two days after a pass is still one run");
  upkeep = icons::UpkeepOfMemory(1000 * day, true, 1000 * day + 2 * day + 1);
  Check(upkeep.drop_since && upkeep.save, "more than two days after: nothing remembered counts");
  upkeep = icons::UpkeepOfMemory(0, true, 1000 * day);
  Check(upkeep.drop_since && upkeep.save, "a memory with no time of a pass (an older file) is not trusted");
  upkeep = icons::UpkeepOfMemory(1000 * day, true, 999 * day);
  Check(upkeep.drop_since && upkeep.save, "nor one from the future (the clock went back)");
  upkeep = icons::UpkeepOfMemory(0, false, 1000 * day);
  Check(!upkeep.drop_since && upkeep.save, "an empty memory has nothing to drop; the time of the first pass is saved");
}

// BEGIN first-pull-smoke (docs/plans/onboarding-first-pull.md; first_pull_policy.h). Uses only <first_pull_policy.h> and Check(): tools/check-policy-smokes.sh compiles exactly this block on a computer with no Chromium.
namespace fp = ::crescent::first_pull;

// The facts as if every folder the stores name for a Hub Profile had been claimed for it (its reservation marker names that Hub Profile): what the browser reads off the disk for a folder it made itself.
std::vector<fp::Reconcile> PlanOwned(const fp::Record& record, fp::CreationFacts facts) {
  std::set<std::string> remotes(record.expected.begin(), record.expected.end());
  if (!record.hub_profile.empty()) remotes.insert(record.hub_profile);
  for (const std::string& remote : remotes) {
    if (const auto at = facts.pending.find(remote); at != facts.pending.end()) facts.marker_of.emplace(at->second, remote);
    if (const auto at = record.mapped.find(remote); at != record.mapped.end()) facts.marker_of.emplace(at->second, remote);
    if (const auto at = record.reserved.find(remote); at != record.reserved.end()) facts.marker_of.emplace(at->second, remote);
  }
  return fp::PlanReconcile(record, facts);
}

fp::Record BegunRecord(bool with_screen, int64_t up_to, const std::vector<std::string>& live) {
  fp::Record record;
  // (A normal first join: the signed-in Profile, Default, is linked to the Hub's own Profile, so the Hub's own Profile is never made.)
  Check(fp::Begin(&record, with_screen, up_to, "hub", live, "Default"), "a pull is begun with the Hub's own Profile and the snapshot");
  return record;
}

std::map<std::string, fp::TargetFacts> AllDone(const fp::Record& record) {
  std::map<std::string, fp::TargetFacts> targets;
  for (const std::string& remote : record.expected) {
    fp::TargetFacts target;
    target.linked = target.covered = true;
    targets[remote] = target;
  }
  return targets;
}

void FirstPullDoneRule() {
  fp::Record record = BegunRecord(true, 100, {"hub", "a", "b"});
  Check(record.state == fp::State::kPending && record.snapshot_up_to == 100 && record.hub_profile == "hub", "the record holds the snapshot and the Hub's own Profile");
  Check((record.expected == std::vector<std::string>{"hub", "a", "b"}), "the expected ids are the Hub's own Profile first, then the others");
  Check(!record.marker, "a Hub with other Profiles has no marker until their mappings are saved");
  std::map<std::string, fp::TargetFacts> targets = AllDone(record);
  Check(!fp::IsDone(record, targets), "nothing applied, nothing mapped: not done");
  Check(fp::NoteMapped(&record, "a", "Profile 1") && fp::NoteMapped(&record, "b", "Profile 2"), "the mappings are saved after the Profiles were made");
  Check(fp::MarkerReady(record), "the marker may be written once every mapping is saved");
  record.marker = true;
  for (const std::string& remote : record.expected) fp::NoteApplied(&record, remote, 99);
  Check(!fp::IsDone(record, targets), "applied only through a cursor below the saved snapshot: not done");
  for (const std::string& remote : record.expected) fp::NoteApplied(&record, remote, 100);
  Check(fp::IsDone(record, targets), "every target linked, covered and applied through the snapshot: done");
  fp::NoteApplied(&record, "a", 50);
  Check(record.applied["a"] == 100, "an applied cursor never goes back");
  // Any one thing missing is not done.
  auto missing = [&](const char* what, auto change) {
    std::map<std::string, fp::TargetFacts> copy = targets;
    change(copy["b"]);
    Check(!fp::IsDone(record, copy), what);
  };
  missing("a target that is not linked is not done", [](fp::TargetFacts& t) { t.linked = false; });
  missing("a target with no readable window is not done", [](fp::TargetFacts& t) { t.covered = false; });
  missing("a target with applicable actions left (a batch still to drain) is not done", [](fp::TargetFacts& t) { t.actions_left = 1; });
  {
    auto copy = targets;
    for (auto& [remote, target] : copy) target = remote == record.hub_profile ? target : fp::TargetFacts{.gone = true};
    Check(fp::IsDone(record, copy), "a target deleted on the Hub before it was linked here holds nothing back");
  }
  std::map<std::string, fp::TargetFacts> listed = targets;
  listed["b"].listed = 3;
  Check(fp::IsDone(record, listed), "refused, unplaceable and held items are listed on the screen, never waited on");
  std::map<std::string, fp::TargetFacts> short_of = targets;
  short_of.erase("b");
  Check(!fp::IsDone(record, short_of), "a target nobody has facts for is not done");
  fp::Record unmarked = record;
  unmarked.marker = false;
  Check(!fp::IsDone(unmarked, targets), "the first-join marker is part of done");
  fp::Record other = record;
  other.state = fp::State::kDone;
  Check(!fp::IsDone(other, targets), "a pull that is done is not finished again");
  // One Hub snapshot: begun once, never moved.
  Check(!fp::Begin(&record, true, 500, "hub", {"hub", "z"}) && record.snapshot_up_to == 100 && record.expected.size() == 3, "a begun pull keeps its one saved snapshot and its ids");
  // A Hub with no other Profile: the Hub's own alone; its marker needs no Profile, but is written only after the record that begins the pull is on disk.
  fp::Record alone = BegunRecord(true, 7, {"hub"});
  Check(alone.expected.size() == 1 && !alone.marker && fp::MarkerReady(alone), "a Hub with no other Profile expects its own alone; the record that begins the pull has no marker, which is written after the record is saved");
  Check(fp::NoteMarker(&alone) && alone.marker && !fp::MarkerReady(alone) && !fp::NoteMarker(&alone), "the marker is noted once the file was written and checked");
  std::map<std::string, fp::TargetFacts> alone_targets = AllDone(alone);
  fp::NoteApplied(&alone, "hub", 7);
  Check(fp::IsDone(alone, alone_targets), "and it is done when its one Profile is");
  // At most kFirstJoinProfiles other Profiles are expected.
  std::vector<std::string> many = {"hub"};
  for (int i = 0; i < 12; ++i) many.push_back("p" + std::to_string(i));
  Check(fp::ExpectedProfiles("hub", many).size() == 1 + kFirstJoinProfiles, "no more than eight other Hub Profiles are made");
  fp::Record refused_begin;
  Check(!fp::Begin(&refused_begin, true, -1, "hub", {}) && !fp::Begin(&refused_begin, true, 0, "", {}), "no snapshot or no Hub Profile: nothing is begun");
}

void FirstPullInterrupted() {
  // A Hub library of 400 actions on one Profile and 20 on another: the plan runs in batches of kActionsAtOnce, across rounds, across a quit.
  fp::Record record = BegunRecord(true, 40, {"hub", "a"});
  size_t left_hub = 400, left_a = 20;
  std::map<std::string, fp::TargetFacts> targets = AllDone(record);
  auto round = [&](int64_t cursor) {
    // One apply round: what the plan has, what is made (at most kActionsAtOnce), and what is left of it.
    const size_t plan_hub = left_hub, plan_a = left_a;
    left_hub -= std::min(left_hub, kActionsAtOnce);
    left_a -= std::min(left_a, kActionsAtOnce);
    targets["hub"].actions_left = ActionsLeftAfter(plan_hub);
    targets["a"].actions_left = ActionsLeftAfter(plan_a);
    if (targets["hub"].actions_left == 0) fp::NoteApplied(&record, "hub", cursor);
    if (targets["a"].actions_left == 0) fp::NoteApplied(&record, "a", cursor);
  };
  Check(fp::NoteMapped(&record, "a", "Profile 1"), "the Profile for the other Hub Profile was made");
  record.marker = fp::MarkerReady(record);
  round(40);
  Check(!fp::IsDone(record, targets) && !record.applied.contains("hub") && record.applied.contains("a"), "the small Profile is applied, the big one has two batches left: not done");
  // The browser quits here. The record is the only memory.
  const std::string saved = fp::Serialize(record);
  std::optional<fp::Record> restored = fp::Parse(saved);
  Check(restored && *restored == record, "the record survives a restart exactly");
  record = *restored;
  Check(fp::AtStart(record) == fp::Start::kShowPullScreen, "and the next start goes straight back to the pull screen");
  round(41);
  Check(!fp::IsDone(record, targets), "the second batch still leaves one");
  round(42);
  Check(left_hub == 0 && fp::IsDone(record, targets) && record.applied["hub"] == 42, "the third batch drains the Profile: done, applied through a cursor at or past the snapshot");
  // Too early a cursor: a round that read the Hub before the snapshot never counts.
  fp::Record early = BegunRecord(true, 40, {"hub"});
  fp::NoteApplied(&early, "hub", 39);
  Check(!fp::IsDone(early, AllDone(early)), "a round that read the Hub before the snapshot does not finish the pull");
  // A creation that failed has no mapping: the marker waits, and the next start makes it again.
  fp::Record failed = BegunRecord(true, 5, {"hub", "a", "b"});
  Check(fp::NoteMapped(&failed, "a", "Profile 1") && !fp::MarkerReady(failed), "a Profile whose creation failed holds the marker back");
  fp::Record again = *fp::Parse(fp::Serialize(failed));
  fp::CreationFacts facts;
  facts.existing_folders = {"Default", "Profile 1"};
  facts.linked_remotes = {"hub"};
  const std::vector<fp::Reconcile> plan = PlanOwned(again, facts);
  Check(plan.size() == 2 && plan[0].remote == "a" && plan[0].step == fp::Step::kNote && plan[1] == fp::Reconcile{"b", fp::Step::kCreate, ""},
        "after a restart the Profile that exists is noted again and only the one that was never made is made");
  // Closing an unreadable or foreign record never traps the person.
  Check(!fp::Parse("") && !fp::Parse("crescent-first-pull 2\nstate pending\n") && !fp::Parse("crescent-first-pull 1\nstate pending\nsnapshot x\n") &&
            !fp::Parse("crescent-first-pull 1\nstate pending\nsnapshot 1\nhub h\nexpect h\nwhat 1\n"),
        "a record that cannot be read is nothing");
  Check(fp::AtStart(std::nullopt) == fp::Start::kNormal, "and with nothing to read the start is the normal one");
}

void FirstPullNoExtraProfiles() {
  fp::CreationFacts facts;
  facts.existing_folders = {"Default"};
  facts.linked_remotes = {"hub"};
  fp::Record alone = BegunRecord(true, 1, {"hub"});
  Check(PlanOwned(alone, facts).empty(), "a Hub with no other Profile makes no Profile at all: the signed-in one links to the Hub's own");
  fp::Record record = BegunRecord(true, 1, {"hub", "a", "b", "hub", "a"});
  Check((record.expected == std::vector<std::string>{"hub", "a", "b"}), "an id the Hub lists twice is expected once");
  auto remotes_of = [](const std::vector<fp::Reconcile>& plan) {
    std::vector<std::string> out;
    for (const fp::Reconcile& step : plan) out.push_back(step.remote);
    return out;
  };
  Check((remotes_of(PlanOwned(record, facts)) == std::vector<std::string>{"a", "b"}), "exactly the other Hub Profiles are made, never the Hub's own");
  fp::CreationFacts unlinked;
  Check(PlanOwned(record, unlinked).empty(), "none is made before the Hub's own Profile is linked (the first link is always the Hub's own)");
  facts.in_flight = {"a", "b"};
  Check(PlanOwned(record, facts).empty(), "one that is being made now is not made a second time");
  facts.in_flight.clear();
  fp::NoteMapped(&record, "a", "Profile 1");
  fp::NoteMapped(&record, "b", "Profile 2");
  facts.existing_folders = {"Default", "Profile 1", "Profile 2"};
  facts.pending = {{"a", "Profile 1"}, {"b", "Profile 2"}};
  Check(PlanOwned(record, facts).empty(), "once mapped, noted in the replica and present, no Profile is made or noted again, round after round");
  facts.existing_folders = {"Default", "Profile 1"};
  const std::vector<fp::Reconcile> gone = PlanOwned(record, facts);
  Check(gone.size() == 1 && gone[0] == fp::Reconcile{"b", fp::Step::kCreate, ""}, "a mapped Profile that was deleted before it linked is made again, in a new folder (the old one may be being deleted)");
  facts.linked_remotes = {"hub", "b"};
  Check(PlanOwned(record, facts).empty(), "a Hub Profile that is linked needs no Profile");
  facts.linked_remotes = {"hub"};
  facts.held_remote_ids = {"b"};
  Check(PlanOwned(record, facts).empty(), "a Profile that already holds the Hub Profile's id is linked, not made twice");
  fp::Record done = record;
  fp::Finish(&done);
  facts.held_remote_ids.clear();
  Check(PlanOwned(done, facts).empty(), "after the pull is done, later Hub Profiles are Add rows, never made by this");
  fp::Record escaped = BegunRecord(true, 1, {"hub", "a"});
  facts.existing_folders = {"Default"};
  facts.pending.clear();
  Check(fp::Escape(&escaped) && PlanOwned(escaped, facts).size() == 1, "a pull that went to the background still makes what is missing");
  fp::NoteMapped(&escaped, "ghost", "Profile 9");
  Check(escaped.mapped.size() == 0 || !escaped.mapped.contains("ghost"), "a Profile is never mapped for an id the snapshot did not hold");
}

// A crash between making a Profile and saving its mapping must not leave an orphan: the folder is reserved first, and a retry adopts it. Both stores (the record and the replica's pending list) are reconciled.
void FirstPullCrashIdempotent() {
  fp::Record record = BegunRecord(true, 10, {"hub", "a", "b"});
  Check(fp::NoteReserved(&record, "a", "Profile 3") && fp::NoteReserved(&record, "b", "Profile 4") && !fp::NoteReserved(&record, "hub", "Profile 5") && !fp::NoteReserved(&record, "ghost", "Profile 6"),
        "a folder is reserved for each other Hub Profile before anything is made, never for the Hub's own or for an id that is not expected");
  fp::CreationFacts facts;
  facts.linked_remotes = {"hub"};
  facts.existing_folders = {"Default"};
  std::vector<fp::Reconcile> plan = PlanOwned(record, facts);
  Check(plan.size() == 2 && plan[0] == fp::Reconcile{"a", fp::Step::kCreate, "Profile 3"} && plan[1] == fp::Reconcile{"b", fp::Step::kCreate, "Profile 4"}, "nothing made yet: each is made in its own reserved folder");
  // The browser quit after making Profile 3 and before saving its mapping or telling the replica.
  facts.existing_folders = {"Default", "Profile 3"};
  const fp::Record restarted = *fp::Parse(fp::Serialize(record));
  plan = PlanOwned(restarted, facts);
  Check(plan.size() == 2 && plan[0] == fp::Reconcile{"a", fp::Step::kNote, "Profile 3"} && plan[1] == fp::Reconcile{"b", fp::Step::kCreate, "Profile 4"},
        "the Profile that was made is adopted (never a second one), and only the one that was not made is made");
  // The replica's pending list has it, the record does not (the crash was between the two writes).
  fp::CreationFacts pending_only = facts;
  pending_only.pending = {{"a", "Profile 3"}};
  fp::Record without_reservation = BegunRecord(true, 10, {"hub", "a"});
  plan = PlanOwned(without_reservation, pending_only);
  Check(plan.size() == 1 && plan[0] == fp::Reconcile{"a", fp::Step::kNote, "Profile 3"}, "a Profile only the replica's pending list knows is adopted into the record");
  // The record has it, the replica's list does not.
  fp::Record record_only = restarted;
  fp::NoteMapped(&record_only, "a", "Profile 3");
  plan = PlanOwned(record_only, facts);
  Check(plan.size() == 2 && plan[0] == fp::Reconcile{"a", fp::Step::kNote, "Profile 3"}, "a Profile only the record knows is told to the replica's list");
  // Both have it: nothing to do for it.
  fp::CreationFacts both = facts;
  both.pending = {{"a", "Profile 3"}};
  plan = PlanOwned(record_only, both);
  Check(plan.size() == 1 && plan[0].remote == "b", "both stores agree: nothing for it");
  // The reservation and the join folder survive a restart exactly.
  fp::Record joined = BegunRecord(true, 4, {"hub", "a"});
  joined.joining_folder = "Default";
  fp::NoteReserved(&joined, "a", "Profile 1 (work)");
  const std::optional<fp::Record> parsed = fp::Parse(fp::Serialize(joined));
  Check(parsed && *parsed == joined && parsed->reserved.at("a") == "Profile 1 (work)" && parsed->joining_folder == "Default", "the reservation and the joining Profile are saved with the record");
}

// A fresh join: the relationship and the screen state are saved BEFORE the link, the signed-in Profile gets its hidden window while it waits to be linked, the snapshot is taken before any other Profile is
// made, and a restart loads the Profiles asynchronously.
void FirstPullJoinBeforeLink() {
  fp::Record record;
  Check(!fp::Begin(&record, true, -1, "hub", {"hub", "a"}, "Default") && record.state == fp::State::kNone, "no readable cursor: nothing is begun, no Profile is made, the caller tries again");
  Check(fp::Begin(&record, true, 12, "hub", {"hub", "a"}, "Default") && record.state == fp::State::kPending && record.snapshot_up_to == 12 && record.joining_folder == "Default",
        "the pull is begun before the link, with the snapshot and the Profile that is to be linked");
  std::map<std::string, bool> has_window = {{"Default", false}};
  Check((fp::WindowsToPrepare(record, has_window, {}) == std::vector<std::string>{"Default"}), "the joining Profile gets its hidden window before it is linked (otherwise it could never be read, and never linked)");
  fp::CreationFacts facts;
  Check(PlanOwned(record, facts).empty(), "no other Profile is made before the Hub's own is linked");
  facts.linked_remotes = {"hub"};
  Check(PlanOwned(record, facts).size() == 1, "and they are made after it");
  Check(fp::PlanReveal(record, {}).primary == "Default", "the reveal finds the joining Profile when nothing is linked or mapped yet");
  // A restart: the mapped Profiles exist on disk but are not loaded.
  fp::NoteMapped(&record, "a", "Profile 1");
  const std::map<std::string, std::string> linked = {{"hub", "Default"}};
  Check((fp::FoldersToLoad(record, linked, {"Default"}, {"Default", "Profile 1"}) == std::vector<std::string>{"Profile 1"}), "a target Profile that exists and is not loaded is loaded first (GetProfileByPath finds only loaded ones)");
  Check(fp::FoldersToLoad(record, linked, {"Default", "Profile 1"}, {"Default", "Profile 1"}).empty() && fp::FoldersToLoad(record, linked, {"Default"}, {"Default"}).empty(), "a loaded one, or one that no longer exists, is not loaded");
  fp::Record escaped = record;
  fp::Escape(&escaped);
  Check(fp::FoldersToLoad(escaped, linked, {}, {"Default", "Profile 1"}).empty(), "after Open the browser now nothing is loaded for the pull");
}

// One apply round: what it left, what it wrote, and when it may count.
void FirstPullApplyOutstanding() {
  // A plan of exactly kActionsAtOnce actions whose LAST one failed: nothing is "left after the limit", but the action is not made.
  std::vector<bool> done(kActionsAtOnce, true);
  done[kActionsAtOnce - 1] = false;
  const fp::Outstanding last_failed = fp::OutstandingAfter(kActionsAtOnce, done, kActionsAtOnce);
  Check(ActionsLeftAfter(kActionsAtOnce) == 0 && last_failed.unrun == 0 && last_failed.failed == 1 && last_failed.Total() == 1, "150 of 150 with the last one failed leaves one retryable action, whatever the old count says");
  fp::Record record = BegunRecord(true, 5, {"hub"});
  fp::TargetFacts target;
  target.linked = target.covered = true;
  target.actions_left = last_failed.Total();
  fp::NoteApplied(&record, "hub", 5);
  Check(!fp::TargetDone(record, "hub", target), "the target is not done while a retryable action is left");
  fp::RoundWrites writes;
  Check(!fp::CountsAsApplied(writes, kActionsAtOnce, last_failed), "and the round does not count: the plan it made is not empty");
  // Every action made, still a plan after it: redone, then the empty one counts.
  const std::vector<bool> all_made(kActionsAtOnce, true);
  const fp::Outstanding none = fp::OutstandingAfter(kActionsAtOnce, all_made, kActionsAtOnce);
  Check(none.Total() == 0 && !fp::CountsAsApplied(writes, kActionsAtOnce, none) && fp::RedoPlan(kActionsAtOnce, kActionsAtOnce, 1, 40), "a round that made everything it planned redoes the plan: what it uncovered is not applied yet");
  Check(fp::CountsAsApplied(writes, 0, fp::OutstandingAfter(0, {}, kActionsAtOnce)) && !fp::RedoPlan(0, 0, 1, 40), "the plan made after the last batch is empty: that round counts");
  Check(!fp::RedoPlan(10, 0, 1, 40) && !fp::RedoPlan(10, 3, 40, 40), "a round that made nothing, or the 40th, is not redone at once (the next round does it)");
  const fp::Outstanding more = fp::OutstandingAfter(400, std::vector<bool>(kActionsAtOnce, true), kActionsAtOnce);
  Check(more.unrun == 400 - kActionsAtOnce && more.failed == 0, "what the limit left unrun is counted as left");
  const fp::Outstanding short_done = fp::OutstandingAfter(3, {true}, kActionsAtOnce);
  Check(short_done.failed == 2, "an action with no answer is not made");
}

void FirstPullWriteFailures() {
  fp::RoundWrites ids_failed;
  ids_failed.ids_written = false;
  Check(!fp::CountsAsApplied(ids_failed, 0, fp::Outstanding{}), "the ids file was not written (its callback said no): the round never counts, the cursor never moves");
  fp::RoundWrites record_failed;
  record_failed.record_written = false;
  Check(!fp::CountsAsApplied(record_failed, 0, fp::Outstanding{}), "the record was not written: not durable");
  fp::RoundWrites prefs_failed;
  prefs_failed.prefs_written = false;
  Check(!fp::CountsAsApplied(prefs_failed, 0, fp::Outstanding{}) && fp::CountsAsApplied(fp::RoundWrites{}, 0, fp::Outstanding{}), "all three written and nothing left: it counts");
  // The saved cursor stays where it was after a failed write.
  fp::Record record = BegunRecord(true, 9, {"hub"});
  fp::NoteApplied(&record, "hub", 4);
  if (fp::CountsAsApplied(ids_failed, 0, fp::Outstanding{})) fp::NoteApplied(&record, "hub", 9);
  fp::TargetFacts target;
  target.linked = target.covered = true;
  Check(record.applied.at("hub") == 4 && !fp::TargetDone(record, "hub", target), "so the pull is not done on a write that failed");
}

// What is asked while the browser is held back waits, and is delivered once, in the window that is revealed.
void FirstPullQueue() {
  Check(fp::HoldsWindows(fp::State::kPending, false, true) && fp::HoldsWindows(fp::State::kDone, true, true) && fp::HoldsWindows(fp::State::kDone, true, false) && !fp::HoldsWindows(fp::State::kDone, false, true) &&
            !fp::HoldsWindows(fp::State::kEscaped, false, true),
        "the windows are held while the pull is pending (with its flow open) and until its window is revealed, never after");
  fp::Queue queue;
  const fp::Request startup{fp::Intent::kUrl, "https://example.com/first", false, ""};
  const fp::Request link{fp::Intent::kUrl, "https://example.org/link", true, ""};
  Check(!fp::Enqueue(&queue, false, startup) && queue.items.empty(), "nothing held: the request is the caller's, as always");
  Check(fp::Enqueue(&queue, true, startup) && fp::Enqueue(&queue, true, link) && fp::Enqueue(&queue, true, link), "held: Chromium's original startup page and a link another app opens are queued (the same one twice is one)");
  Check(fp::Enqueue(&queue, true, {fp::Intent::kNewTab, "", false, ""}) && fp::Enqueue(&queue, true, {fp::Intent::kUrl, "file:///tmp/a.html", true, ""}) && fp::Enqueue(&queue, true, {fp::Intent::kUrl, "file:///tmp/b.html", false, ""}) &&
            fp::Enqueue(&queue, true, {fp::Intent::kNewTab, "", false, ""}) && fp::Enqueue(&queue, true, {fp::Intent::kNotificationSettings, "", false, ""}),
        "the Dock, the menu, an untrusted file, a file the person opened and a notification's settings are queued too");
  const std::vector<fp::Request> out = fp::Drain(&queue);
  Check(out.size() == 5 && out[0] == startup && out[1] == link && out[2].intent == fp::Intent::kNewTab && out[3].url == "file:///tmp/b.html" && out[4].intent == fp::Intent::kNotificationSettings,
        "delivered in order: an untrusted launch opens only web pages, New Tab and New Window are one tab, the settings once");
  Check(fp::Drain(&queue).empty() && !fp::Enqueue(&queue, true, startup) && queue.items.empty(), "delivered once: a second drain is empty, and nothing queues after it");
  fp::Queue full;
  for (size_t i = 0; i < fp::kMaxQueued + 10; ++i) fp::Enqueue(&full, true, {fp::Intent::kUrl, "https://example.com/" + std::to_string(i), false, ""});
  Check(full.items.size() == fp::kMaxQueued && fp::Enqueue(&full, true, startup), "a flood is bounded, and still never opens a window of its own");
  Check(!fp::UrlMayOpen("", false) && !fp::UrlMayOpen("javascript:alert(1)", false) && !fp::UrlMayOpen("chrome://settings", true) && fp::UrlMayOpen("chrome://settings", false) && fp::UrlMayOpen("https://a.test/", true), "which addresses may open");
}

void FirstPullEscape() {
  fp::Progress progress;
  Check(!fp::EscapeOffered(progress, 10 * fp::kEscapeAfterMs), "before the screen is entered the two minutes have not begun (Mac settings take as long as they take)");
  fp::StartClock(&progress, 0, 1);
  fp::StartClock(&progress, 50 * 1000, 9);
  Check(progress.last_progress_ms == 0 && progress.signature == 1, "the clock starts once, when the screen is entered");
  fp::NoteProgress(&progress, 0, 1);
  Check(!fp::EscapeOffered(progress, fp::kEscapeAfterMs - 1), "before two minutes without progress, nothing is offered");
  Check(fp::EscapeOffered(progress, fp::kEscapeAfterMs), "after two minutes without progress, it is");
  fp::NoteProgress(&progress, 100 * 1000, 1);
  Check(fp::EscapeOffered(progress, fp::kEscapeAfterMs), "the same signature is not progress");
  fp::NoteProgress(&progress, 100 * 1000, 0);
  Check(fp::EscapeOffered(progress, fp::kEscapeAfterMs), "a signature that fell (an item the person removed) is not progress either");
  fp::NoteProgress(&progress, 100 * 1000, 2);
  Check(!fp::EscapeOffered(progress, 100 * 1000 + fp::kEscapeAfterMs - 1) && fp::EscapeOffered(progress, 100 * 1000 + fp::kEscapeAfterMs), "progress restarts the two minutes");
  fp::Record record = BegunRecord(true, 1, {"hub", "a"});
  const uint64_t before = fp::SignatureOf(record, 10, 0, 1);
  fp::NoteMapped(&record, "a", "Profile 1");
  Check(fp::SignatureOf(record, 10, 0, 1) != before && fp::SignatureOf(record, 11, 0, 1) != before && fp::SignatureOf(record, 10, 1, 1) != before && fp::SignatureOf(record, 10, 0, 2) != before,
        "a mapping, an item, a finished row and a link are each progress");
  const fp::Screen quick = fp::DecideScreen(fp::Block::kNone, progress, 100 * 1000 + 1000);
  Check(!quick.try_again && !quick.diagnostics && !quick.open_now && quick.way == fp::Way::kNone, "a pull that moves shows its progress and no buttons");
  const fp::Screen slow = fp::DecideScreen(fp::Block::kNone, progress, 100 * 1000 + fp::kEscapeAfterMs);
  Check(slow.try_again && slow.diagnostics && slow.open_now, "after two minutes: Try again, the diagnostics and Open the browser now come together");
  for (fp::Block block : {fp::Block::kChoose, fp::Block::kUpdateHub, fp::Block::kOffline, fp::Block::kSignedOut, fp::Block::kError, fp::Block::kRestricted}) {
    const fp::Screen screen = fp::DecideScreen(block, progress, 100 * 1000 + 1000);
    Check(screen.way != fp::Way::kNone && screen.block == block, "every blocked state has a way forward on the screen at once");
    Check(!screen.open_now, "and Open the browser now is still for a pull that is slow, not for one that has just met a block");
  }
  Check(fp::DecideScreen(fp::Block::kOffline, progress, 100 * 1000 + 1000).try_again && fp::DecideScreen(fp::Block::kChoose, progress, 100 * 1000 + 1000).way == fp::Way::kChoose &&
            fp::DecideScreen(fp::Block::kUpdateHub, progress, 100 * 1000 + 1000).way == fp::Way::kUpdateHubHowTo && fp::DecideScreen(fp::Block::kSignedOut, progress, 100 * 1000 + 1000).way == fp::Way::kSignInAgain,
        "offline offers Try again, a choice asks the choice, an old Hub says how to update it, a signed-out account asks to sign in");
  // Open the browser now: the pull goes on in the background, nothing more is gated.
  fp::Record escaping = BegunRecord(true, 9, {"hub", "a"});
  Check(!fp::BrowserWindowsMayShow(escaping.state), "while the pull is pending no browser window shows");
  Check(fp::Escape(&escaping) && escaping.state == fp::State::kEscaped && fp::BrowserWindowsMayShow(escaping.state) && fp::Running(escaping.state), "Open the browser now opens the browser and the pull keeps running");
  Check(!fp::Escape(&escaping) && fp::AtStart(escaping) == fp::Start::kNormal && !fp::FlagFor(escaping), "it is not pressed twice, and the next start does not show the screen again");
  fp::Record finished = BegunRecord(true, 9, {"hub"});
  Check(fp::Finish(&finished) && finished.state == fp::State::kDone && !fp::Running(finished.state) && !fp::Finish(&finished), "done is final");
  fp::Record background = BegunRecord(false, 9, {"hub", "a"});
  Check(background.state == fp::State::kBackground && !fp::Escape(&background) && fp::BrowserWindowsMayShow(background.state), "a join made outside Welcome never had a screen to leave");
}

void FirstPullFlagAcrossRestart() {
  // (An id has no space; a folder may.)
  fp::Record real = BegunRecord(true, 12, {"hub", "a"});
  fp::NoteMapped(&real, "a", "Profile 1 (work)");
  fp::NoteApplied(&real, "hub", 12);
  real.marker = true;
  const std::optional<fp::Record> parsed = fp::Parse(fp::Serialize(real));
  Check(parsed && *parsed == real && parsed->mapped.at("a") == "Profile 1 (work)", "a record with a folder that has spaces survives a restart");
  Check(fp::FlagFor(real) && fp::AtStart(parsed) == fp::Start::kShowPullScreen, "pending: the flag is set and the next start shows the pull screen");
  for (fp::State state : {fp::State::kEscaped, fp::State::kBackground, fp::State::kDone, fp::State::kNone}) {
    fp::Record other = real;
    other.state = state;
    if (state == fp::State::kNone) other = fp::Record();
    const std::optional<fp::Record> again = fp::Parse(fp::Serialize(other));
    Check(again && !fp::FlagFor(*again) && fp::AtStart(again) == fp::Start::kNormal, std::string("a pull that is ") + fp::StateName(state) + " does not show the screen at the next start");
  }
  Check(fp::Parse("crescent-first-pull 1\nstate pending\nsnapshot 3\nhub h\nexpect other\n") == std::nullopt, "an expected list that does not start with the Hub's own Profile is not a record");
}

void FirstPullWindowsAndReveal() {
  fp::Record record = BegunRecord(true, 3, {"hub", "a", "b"});
  fp::NoteMapped(&record, "a", "Profile 1");
  fp::NoteMapped(&record, "b", "Profile 2");
  std::map<std::string, bool> has_window = {{"Default", false}, {"Profile 1", false}, {"Profile 2", true}};
  std::map<std::string, std::string> linked = {{"hub", "Default"}};
  const std::vector<std::string> prepare = fp::WindowsToPrepare(record, has_window, linked);
  Check((prepare == std::vector<std::string>{"Default", "Profile 1"}), "a hidden window is made for each target Profile that has none: the linked one and the one just made");
  fp::Record escaped = record;
  fp::Escape(&escaped);
  Check(fp::WindowsToPrepare(escaped, has_window, linked).empty(), "after Open the browser now no hidden window is made");
  linked["a"] = "Profile 1";
  linked["b"] = "Profile 2";
  const fp::Reveal reveal = fp::PlanReveal(record, linked);
  Check(reveal.primary == "Default" && (reveal.hidden == std::vector<std::string>{"Profile 1", "Profile 2"}), "the Hub's own Profile's window is shown; the others stay hidden and are marked handed off");
  fp::Record other_host = record;
  linked.erase("hub");
  other_host.mapped["hub"] = "Profile 7";
  const fp::Reveal mapped = fp::PlanReveal(other_host, linked);
  Check(mapped.primary == "Profile 7", "the Hub's own Profile is found by its mapping when it is not linked yet (the Keep choice made a Profile for it)");
  fp::Record no_join = record;
  no_join.joining_folder.clear();
  const fp::Reveal none = fp::PlanReveal(no_join, {});
  Check(none.primary == "Profile 1" && none.hidden.size() == 1, "with the Hub's own Profile nowhere, a window still opens");
}

// Quit during the pull, then the next start. The picker's Quit shortcut reports an abandoned flow BEFORE the window closes: while the pull holds the flow that must not mark first run finished (so the next
// start opens Welcome on the pull screen), and a pending record with no flow to finish it holds no window of any Profile.
void FirstPullQuitThenRelaunch() {
  fp::Record record = BegunRecord(true, 12, {"hub", "a"});
  Check(fp::HoldsClose(record.state, false) && !fp::AbandonedMarksFinished(record.state, false), "Quit while the pull is pending: the abandoned flow does not finish first run");
  Check(fp::HoldsClose(fp::State::kNone, true) && !fp::AbandonedMarksFinished(fp::State::kNone, true), "Quit after the join and before the pull began: not finished either");
  Check(fp::AbandonedMarksFinished(fp::State::kNone, false) && fp::AbandonedMarksFinished(fp::State::kDone, false) && fp::AbandonedMarksFinished(fp::State::kEscaped, false) && fp::AbandonedMarksFinished(fp::State::kBackground, false),
        "any other abandoned flow (the reveal after done, Open the browser now, a Mac that joined no Hub) finishes first run, as always");
  // The relaunch: the record and the first-run flag survive; Welcome opens again.
  const std::optional<fp::Record> restarted = fp::Parse(fp::Serialize(record));
  Check(restarted && fp::AtStart(restarted) == fp::Start::kShowPullScreen, "the next start shows the pull screen again");
  Check(fp::HoldsWindows(restarted->state, false, true) && !fp::OrphanedPending(restarted->state, true, true), "with the flow open the windows are held, and the pull is not orphaned");
  // The flow is not there (first run was finished anyway, or the picker was lost): no global block, and the pull goes on in the background.
  Check(!fp::HoldsWindows(restarted->state, false, false), "a pending record with no live first-run flow holds no window of any Profile");
  Check(fp::OrphanedPending(restarted->state, false, false), "and with Chromium's first-run flag clear it is orphaned: nobody can finish its screen");
  Check(!fp::OrphanedPending(restarted->state, false, true), "while the flag is set the picker is still to open (startup order): not orphaned yet");
  fp::Record orphan = *restarted;
  Check(fp::Escape(&orphan) && fp::Running(orphan.state) && fp::BrowserWindowsMayShow(orphan.state) && !fp::HoldsWindows(orphan.state, false, false), "an orphaned pull is treated as Open the browser now: it runs on, nothing is gated");
  Check(!fp::OrphanedPending(fp::State::kDone, false, false) && !fp::OrphanedPending(fp::State::kEscaped, false, false) && !fp::OrphanedPending(fp::State::kNone, false, false), "only a pending record is ever orphaned");
}

// The Keep choice: the destination is saved with the decision, and reconciled before the secondary Profiles.
void FirstPullKeepDestination() {
  fp::Record record = BegunRecord(true, 20, {"hub", "a"});
  Check(!fp::NoteReserved(&record, "hub", "Profile 5"), "the Hub's own Profile has no reservation unless Keep was chosen");
  Check(!fp::NoteKeepApart(&record, "hub", "", "Profile 5") && !fp::NoteKeepApart(&record, "hub", "Default", "") && !fp::NoteKeepApart(&record, "other", "Default", "Profile 5"), "Keep needs both folders and the Hub's own Profile");
  Check(fp::NoteKeepApart(&record, "hub", "Default", "Profile 5") && record.kept_apart == "Default" && record.reserved.at("hub") == "Profile 5", "Keep saves the Profile that stays apart and the Hub's own destination in one record");
  const std::optional<fp::Record> restarted = fp::Parse(fp::Serialize(record));
  Check(restarted && *restarted == record && restarted->kept_apart == "Default", "both survive a restart");
  // A crash after the decision, before the Profile was made: nothing links, nothing exists.
  fp::CreationFacts facts;
  facts.existing_folders = {"Default"};
  std::vector<fp::Reconcile> plan = PlanOwned(*restarted, facts);
  Check(plan.size() == 1 && plan[0] == fp::Reconcile{"hub", fp::Step::kCreate, "Profile 5"}, "the Hub's own Profile is made in its reserved folder, and nothing else is made before it (the others wait for it)");
  // The Profile was made and the crash came before anything noted it.
  facts.existing_folders = {"Default", "Profile 5"};
  plan = PlanOwned(*restarted, facts);
  Check(plan.size() == 1 && plan[0] == fp::Reconcile{"hub", fp::Step::kNote, "Profile 5"}, "a Profile that was made is adopted and noted, never made twice");
  // Noted in both stores: the Hub's own is ready, and the secondary Profiles follow.
  fp::Record noted = *restarted;
  fp::NoteMapped(&noted, "hub", "Profile 5");
  facts.pending = {{"hub", "Profile 5"}};
  plan = PlanOwned(noted, facts);
  Check(plan.size() == 1 && plan[0].remote == "a" && plan[0].step == fp::Step::kCreate, "once the Hub's own Profile is noted, the secondary Profiles are reconciled");
  // The Hub's own is linked: the decision lives in the replica's kept list, and the record lets go of it.
  Check(!fp::ClearKeepIfLinked(&noted, {"hub"}, false) && noted.kept_apart == "Default", "the decision is kept until the exclusion is in the replica's own list");
  Check(!fp::ClearKeepIfLinked(&noted, {}, true) && fp::ClearKeepIfLinked(&noted, {"hub"}, true) && noted.kept_apart.empty() && !noted.reserved.contains("hub"), "and it is let go of once the Hub's own Profile is linked");
  // A Profile that is being made right now, or is linked, is never made a second time.
  fp::CreationFacts busy = facts;
  busy.in_flight = {"hub"};
  Check(PlanOwned(*restarted, busy).empty(), "one that is being made now is not made again");
  // Deleted before it was linked: a new folder is reserved.
  fp::Record deleted = noted;
  deleted.kept_apart = "Default";
  deleted.reserved["hub"] = "Profile 5";
  facts.existing_folders = {"Default"};
  plan = PlanOwned(deleted, facts);
  Check(plan.size() == 1 && plan[0] == fp::Reconcile{"hub", fp::Step::kCreate, ""}, "a Keep Profile that was made and deleted before it was linked is made again in a new folder");
  // A record that was never begun (a rejoin) keeps the decision too.
  fp::Record bare;
  Check(fp::NoteKeepApart(&bare, "hub", "Default", "Profile 5") && bare.hub_profile == "hub" && fp::NoteReserved(&bare, "hub", "Profile 6") && bare.reserved.at("hub") == "Profile 6", "a record that was never begun still keeps the decision and its destination");
  const std::optional<fp::Record> bare_again = fp::Parse(fp::Serialize(bare));
  Check(bare_again && *bare_again == bare, "and it survives a restart");
  facts.existing_folders = {"Default", "Profile 6"};
  facts.pending.clear();
  plan = PlanOwned(bare, facts);
  Check(plan.size() == 1 && plan[0] == fp::Reconcile{"hub", fp::Step::kNote, "Profile 6"}, "without a running pull the Profile is noted in the replica's list only");
  facts.pending = {{"hub", "Profile 6"}};
  Check(PlanOwned(bare, facts).empty(), "and once it is there nothing is done again, round after round");
}

// A folder is reserved by claiming it on disk; a stale counter never makes an unregistered directory a Hub Profile's.
void FirstPullReservationClaim() {
  const std::string marker = fp::ReservationMarker("hub-a");
  Check(fp::ClaimOf(false, std::nullopt, "hub-a", true) == fp::Claim::kTake, "a free folder is taken: created with its marker");
  Check(fp::ClaimOf(true, std::nullopt, "hub-a", true) == fp::Claim::kForeign, "a folder that exists on disk is not reserved by a new reservation, whatever the Profile Attributes say");
  Check(fp::ClaimOf(true, marker, "hub-a", true) == fp::Claim::kForeign, "not even one with the same marker: a new reservation takes only a folder that is not there");
  Check(fp::ClaimOf(true, marker, "hub-a", false) == fp::Claim::kOwned, "a retry adopts a folder whose marker names the same Hub Profile");
  Check(fp::ClaimOf(true, fp::ReservationMarker("hub-b"), "hub-a", false) == fp::Claim::kForeign, "one whose marker names another Hub Profile is not ours");
  Check(fp::ClaimOf(true, std::nullopt, "hub-a", false) == fp::Claim::kForeign, "an existing folder with no marker (an unregistered Profile N) is not adopted");
  Check(fp::ClaimOf(true, std::string("something else\n"), "hub-a", false) == fp::Claim::kForeign, "nor one whose marker is not ours");
  Check(fp::ClaimOf(false, std::nullopt, "hub-a", false) == fp::Claim::kTake, "a reserved folder that was never created (an earlier build) is taken on the retry");
  Check(fp::ReservationMarker("a") != fp::ReservationMarker("b") && fp::kReserveAttempts > 8, "markers differ per Hub Profile, and enough candidates are tried");
}

// The first-join marker is written after the record that begins the pull is on disk, and only counted once its file was written.
void FirstPullMarkerOrder() {
  fp::Record record = BegunRecord(true, 3, {"hub", "a"});
  Check(!record.marker && !fp::MarkerReady(record), "the record that begins the pull has no marker, and with another Profile to make the marker waits for its mapping");
  fp::NoteMapped(&record, "a", "Profile 1");
  Check(fp::MarkerReady(record), "every mapping is saved: the marker may be written");
  Check(fp::NoteMarker(&record) && record.marker, "the file was written: the record notes it");
  fp::Record failed = BegunRecord(true, 3, {"hub"});
  Check(!failed.marker && fp::MarkerReady(failed), "a marker write that failed leaves the record without it (the next round tries again)");
  fp::Record done = failed;
  fp::Finish(&done);
  Check(!fp::MarkerReady(done) && !fp::NoteMarker(&done), "a pull that is done writes no marker");
}

// A folder is a Hub Profile's only when its reservation marker says so: a directory name alone (another install's, a restore, a leftover `Profile 3`) is never noted as pending (the replica would link it),
// mapped or adopted.
void FirstPullForeignFolder() {
  fp::Record record = BegunRecord(true, 10, {"hub", "a"});
  fp::NoteReserved(&record, "a", "Profile 3");
  fp::CreationFacts facts;
  facts.linked_remotes = {"hub"};
  facts.existing_folders = {"Default", "Profile 3"};
  facts.pending = {{"a", "Profile 3"}};
  fp::NoteMapped(&record, "a", "Profile 3");
  // The folder exists, is registered, and every store names it for "a", but nothing says it is ours.
  std::vector<fp::Reconcile> plan = fp::PlanReconcile(record, facts);
  Check(plan.size() == 1 && plan[0].step == fp::Step::kCreate && plan[0].folder.empty(), "a folder with no marker is not adopted, not noted pending and not mapped: a new one is reserved");
  facts.marker_of = {{"Profile 3", "someone-else"}};
  plan = fp::PlanReconcile(record, facts);
  Check(plan.size() == 1 && plan[0].step == fp::Step::kCreate && plan[0].folder.empty(), "nor one whose marker names another Hub Profile");
  facts.marker_of = {{"Profile 3", "a"}};
  plan = fp::PlanReconcile(record, facts);
  Check(plan.empty(), "one whose marker names this Hub Profile is ours: pending and mapped there already, nothing more to do");
  fp::Record pending_only = BegunRecord(true, 10, {"hub", "a"});
  fp::CreationFacts only;
  only.linked_remotes = {"hub"};
  only.existing_folders = {"Default", "Profile 3"};
  only.pending = {{"a", "Profile 3"}};
  plan = fp::PlanReconcile(pending_only, only);
  Check(plan.size() == 1 && plan[0].step == fp::Step::kCreate, "a pending entry for a folder with no marker never adopts it");
  only.marker_of = {{"Profile 3", "a"}};
  plan = fp::PlanReconcile(pending_only, only);
  Check(plan.size() == 1 && plan[0] == fp::Reconcile{"a", fp::Step::kNote, "Profile 3"}, "with the marker it is adopted into the record");
  // A reservation whose folder is registered but not ours is not used: a new folder is reserved.
  fp::Record reserved = BegunRecord(true, 10, {"hub", "a"});
  fp::NoteReserved(&reserved, "a", "Profile 4");
  fp::CreationFacts taken;
  taken.linked_remotes = {"hub"};
  taken.existing_folders = {"Default", "Profile 4"};
  plan = fp::PlanReconcile(reserved, taken);
  Check(plan.size() == 1 && plan[0] == fp::Reconcile{"a", fp::Step::kCreate, ""}, "a reserved folder that now exists as someone else's Profile is dropped, never made into ours");
  taken.existing_folders = {"Default"};
  plan = fp::PlanReconcile(reserved, taken);
  Check(plan.size() == 1 && plan[0] == fp::Reconcile{"a", fp::Step::kCreate, "Profile 4"}, "a reserved folder nothing stands in is still used");
  // Which folders have their markers read first.
  const std::set<std::string> verify = fp::FoldersToVerify(record, facts);
  Check(verify == std::set<std::string>{"Profile 3"}, "the markers of the existing folders the stores name are read before anything is decided");
  // The marker's text.
  Check(fp::ReservationOwner(fp::ReservationMarker("hub-a")) == std::optional<std::string>("hub-a") && !fp::ReservationOwner("") && !fp::ReservationOwner("crescent-first-pull-reservation 1\n\n") &&
            !fp::ReservationOwner("crescent-first-pull-reservation 2\nhub-a\n") && !fp::ReservationOwner("crescent-first-pull-reservation 1\nhub-a"),
        "a marker names the Hub Profile it was written for; anything else names none");
  // Two claims of the same name: only the first (an exclusive create) wins; the second finds it taken.
  std::set<std::string> on_disk;
  auto claim = [&](const std::string& folder, const std::string& remote) {
    switch (fp::ClaimOf(false, std::nullopt, remote, true)) {
      case fp::Claim::kTake: return on_disk.insert(folder).second;  // mkdir: fails when the directory is there
      default: return false;
    }
  };
  Check(claim("Profile 7", "a") && !claim("Profile 7", "b"), "of two claims for the same folder exactly one creates it");
}

// A marker task the replica refuses never runs its reply: the flag is cleared and the write is tried again, and a replica that recovers completes the pull.
void FirstPullMarkerRefused() {
  fp::Record record = BegunRecord(true, 5, {"hub"});
  Check(fp::MarkerReady(record), "the marker is ready");
  fp::MarkerPost post;
  bool replica_up = false;
  auto attempt = [&]() {
    if (!fp::MarkerBegin(&post, fp::MarkerReady(record))) return false;  // (nothing to start)
    const bool accepted = replica_up;
    if (!fp::MarkerSubmitted(&post, accepted)) return true;  // refused: the caller retries later
    fp::MarkerReplied(&post);                                // the reply ran
    return fp::NoteMarker(&record) || true;
  };
  Check(attempt() && !post.in_flight && !record.marker, "a refused submission clears the flag and writes nothing");
  Check(attempt() && !post.in_flight && !record.marker, "and the next attempt is not blocked by it");
  replica_up = true;
  Check(attempt() && !post.in_flight && record.marker, "once the replica is back the marker is written and the record says so");
  Check(!fp::MarkerBegin(&post, fp::MarkerReady(record)), "and it is never written twice");
  fp::MarkerPost busy;
  Check(fp::MarkerBegin(&busy, true) && !fp::MarkerBegin(&busy, true), "while one is on its way another is not started");
}

// Only the pull's own Profiles are held back: a regular window of an unrelated Profile shows and activates as always.
void FirstPullHoldTargets() {
  fp::Record record = BegunRecord(true, 5, {"hub", "a"});
  record.joining_folder = "Default";
  fp::NoteMapped(&record, "a", "Profile 1");
  fp::NoteReserved(&record, "a", "Profile 1");
  const std::map<std::string, std::string> linked = {{"hub", "Default"}};
  Check(fp::HoldsFolder(record, linked, "Default", "Default") && fp::HoldsFolder(record, linked, "Default", "Profile 1"), "the Profiles the pull links or makes are held");
  Check(!fp::HoldsFolder(record, linked, "Default", "Profile 7") && !fp::HoldsFolder(record, linked, "Default", ""), "a window of an unrelated Profile is not");
  fp::Record kept = record;
  kept.kept_apart = "Default";
  Check(fp::HoldsFolder(kept, {}, "", "Default") && !fp::HoldsFolder(kept, {}, "", "Work"), "the Profile kept apart is the pull's; an unrelated one still is not");
  fp::Record none;
  Check(fp::HoldsFolder(none, {}, "Default", "Default") && !fp::HoldsFolder(none, {}, "Default", "Profile 2"), "with no record the Profile Welcome runs in is the only one");
}

// Setup requests keep their order and their Profile: Chromium's startup request is first, an external link is a tab in the prepared window (never a Quick Window), and a named Profile keeps its destination.
void FirstPullOrderedLaunches() {
  fp::Queue queue;
  const fp::Request file_a{fp::Intent::kUrl, "file:///tmp/a.html", false, "Default"};
  const fp::Request link_b{fp::Intent::kUrl, "https://example.org/b", true, ""};
  const fp::Request link_c{fp::Intent::kUrl, "https://example.org/c", true, "Profile 1"};
  // Launched with file A; link B arrives during setup; the flow ends and the startup request is kept.
  Check(fp::Enqueue(&queue, true, link_b) && fp::Enqueue(&queue, true, link_c), "links opened during setup are queued as they come");
  Check(fp::PrependStartup(&queue, {file_a}), "the startup request is kept when the flow ends");
  const std::vector<fp::Request> out = fp::Drain(&queue);
  Check(out.size() == 3 && out[0] == file_a && out[1] == link_b && out[2] == link_c, "A was asked first: A, then B, then C, whenever each reached the queue");
  Check(out[2].profile == "Profile 1" && out[0].profile == "Default" && out[1].profile.empty(), "each request keeps the Profile it named");
  Check(!fp::PrependStartup(&queue, {file_a}) && queue.items.empty(), "a startup request kept after the queue was delivered is not queued");
  // The destination: the named Profile's prepared window; no name: the revealed one; a name with NO prepared window waits for that Profile, it never falls back to another Profile's window.
  const std::set<std::string> prepared = {"Default", "Profile 1"};
  const fp::Request other{fp::Intent::kUrl, "https://x.test/", false, "Profile 9"};
  Check(fp::PlaceRequest(link_c, prepared) == fp::Placement{fp::Where::kPrepared, "Profile 1"} && fp::PlaceRequest(link_b, prepared) == fp::Placement{fp::Where::kPrimary, ""} &&
            fp::PlaceRequest(file_a, prepared) == fp::Placement{fp::Where::kPrepared, "Default"},
        "a request goes to the Profile it named when that Profile has a prepared window, else (when it named none) into the revealed one");
  Check(fp::PlaceRequest(other, prepared) == fp::Placement{fp::Where::kNamed, "Profile 9"},
        "a request addressed to a Profile with no prepared window keeps its destination, never the revealed Profile's window");
  // After Keep, Default (the Profile kept apart) has no prepared window: the startup URL addressed to it waits for its own window.
  const std::set<std::string> after_keep = {"Profile 2"};
  Check(fp::PlaceRequest(file_a, after_keep) == fp::Placement{fp::Where::kNamed, "Default"} && fp::PlaceRequest(link_b, after_keep).where == fp::Where::kPrimary,
        "after Keep a URL addressed to Default waits for Default; one with no destination uses the primary window");
  std::vector<fp::Request> waiting;
  Check(fp::Defer(&waiting, file_a) && fp::Defer(&waiting, file_a) && waiting.size() == 1, "waiting requests are kept, the same one twice in a row is one");
  Check(fp::FateOfWaiting(true, false) == fp::Fate::kWait && fp::FateOfWaiting(true, true) == fp::Fate::kDeliver && fp::FateOfWaiting(false, false) == fp::Fate::kDrop &&
            fp::FateOfWaiting(false, true) == fp::Fate::kDrop,
        "a waiting request is delivered when its Profile's window is ready, kept until then, and dropped (never moved) when the Profile is gone");
  for (size_t i = 0; i < fp::kMaxQueued + 5; ++i) fp::Defer(&waiting, {fp::Intent::kUrl, "https://example.com/" + std::to_string(i), false, "Default"});
  Check(waiting.size() == fp::kMaxQueued, "the waiting list is bounded");
  // Bounded: the oldest are kept, the startup request first.
  fp::Queue full;
  for (size_t i = 0; i < fp::kMaxQueued; ++i) fp::Enqueue(&full, true, {fp::Intent::kUrl, "https://example.com/" + std::to_string(i), false, ""});
  fp::PrependStartup(&full, {file_a});
  Check(full.items.size() == fp::kMaxQueued && full.items.front() == file_a, "a full queue still takes the startup request, in front");
  fp::Queue twice;
  fp::PrependStartup(&twice, {file_a, file_a});
  Check(twice.items.size() == 1, "the same request twice in a row is one");
}

// A window that cannot be made is said on the screen, never a crash.
void FirstPullRestricted() {
  const fp::Screen screen = fp::DecideScreen(fp::Block::kRestricted, fp::Progress(), 0);
  Check(screen.block == fp::Block::kRestricted && screen.way == fp::Way::kTryAgain && screen.try_again && !screen.open_now, "a restricted window is said on the screen, with Try again");
}
// A stale pending link is never an approved merge of an unrelated Profile: the linker consumes a first-pull entry only when the marker that was read names it, and not at all before the reconcile settled.
void FirstPullStalePendingLink() {
  fp::Record record = BegunRecord(true, 10, {"hub", "a"});
  fp::NoteReserved(&record, "a", "Profile 3");
  fp::CreationFacts facts;
  facts.linked_remotes = {"hub"};
  facts.existing_folders = {"Default", "Profile 3", "Profile 7"};
  facts.pending = {{"a", "Profile 3"}};
  // The restart: the entry names a folder that exists, but no marker was read yet.
  Check(!fp::PendingLinkMayRun(record, facts, "a", "Profile 3"), "a first-pull entry whose marker is not read is not linked");
  Check(!fp::FoldersToVerify(record, facts).empty(), "...and the reconcile has that marker to read first (it is not settled)");
  facts.marker_of = {{"Profile 3", "someone-else"}};
  Check(!fp::PendingLinkMayRun(record, facts, "a", "Profile 3"), "a marker that names another Hub Profile does not make the folder ours");
  facts.marker_of = {{"Profile 7", "a"}};
  Check(!fp::PendingLinkMayRun(record, facts, "a", "Profile 3"), "nor does the marker of another folder");
  facts.marker_of = {{"Profile 3", "a"}};
  Check(fp::PendingLinkMayRun(record, facts, "a", "Profile 3"), "the folder whose marker names this Hub Profile is linked");
  Check(!fp::PendingLinkMayRun(record, facts, "a", "Profile 7"), "a stale entry for a readable folder that is not the reserved one is never linked as a merge");
  Check(fp::PendingLinkMayRun(record, facts, "stranger", "Profile 7"), "an entry the pull has no claim on (a rejoin's old pair) keeps its own rules");
  facts.marker_of.clear();
  facts.existing_folders = {"Default"};
  Check(!fp::PendingLinkMayRun(record, facts, "a", "Profile 3"), "a folder that is gone is not linked");
  fp::Record done = record;
  done.state = fp::State::kDone;
  Check(!fp::PendingLinkMayRun(done, facts, "a", "Profile 3"), "a finished pull still validates the entries it created: the folder is gone, so it is not linked");
  facts.existing_folders = {"Default", "Profile 3"};
  facts.marker_of = {{"Profile 3", "someone-else"}};
  Check(!fp::PendingLinkMayRun(done, facts, "a", "Profile 3"), "...and one whose folder was re-made as an unrelated Profile after the pull is not linked either");
  facts.marker_of = {{"Profile 3", "a"}};
  Check(fp::PendingLinkMayRun(done, facts, "a", "Profile 3"), "...but its own folder is");
  Check(fp::PendingLinkMayRun(done, facts, "a", "Profile 8"), "an entry the finished pull did not create (a Hub Profile the person added later) keeps its own rules");
  facts.marker_of.clear();
  facts.existing_folders = {"Default"};
  fp::Record none;
  Check(fp::PendingLinkMayRun(none, facts, "a", "Profile 7"), "with no record nothing changes");
  // The Hub's own Profile too: a Keep destination is claimed through its reservation.
  fp::Record keep = BegunRecord(true, 10, {"hub"});
  keep.kept_apart = "Default";
  fp::NoteReserved(&keep, "hub", "Profile 5");
  fp::CreationFacts keep_facts;
  keep_facts.existing_folders = {"Default", "Profile 5"};
  Check(!fp::PendingLinkMayRun(keep, keep_facts, "hub", "Profile 5"), "the Keep destination is linked only once its marker is read");
  keep_facts.marker_of = {{"Profile 5", "hub"}};
  Check(fp::PendingLinkMayRun(keep, keep_facts, "hub", "Profile 5"), "...and then it is");
}
// A rejected pending entry (a foreign folder for a Hub Profile the pull claims) is taken off the replica's list and out of the record, durably, and never becomes linkable after setup.
void FirstPullRejectedPending() {
  fp::Record record = BegunRecord(true, 10, {"hub", "a"});
  fp::NoteReserved(&record, "a", "Profile 4");
  fp::CreationFacts facts;
  facts.linked_remotes = {"hub"};
  facts.existing_folders = {"Default", "Profile 3", "Profile 4"};
  facts.pending_all = {{"Profile 3", "a"}, {"Profile 4", "a"}};  // a foreign entry beside the one that replaced it
  facts.pending = {{"a", "Profile 3"}};
  const std::set<std::string> none_read;
  Check(fp::RejectedPendingLinks(record, facts, none_read).empty(), "nothing is judged before its marker was read");
  Check(fp::FoldersToVerify(record, facts) == (std::set<std::string>{"Profile 3", "Profile 4"}), "every entry of the list for a claimed Hub Profile has its marker read first, the rejected one beside its replacement too");
  facts.marker_of = {{"Profile 4", "a"}};
  const std::set<std::string> read = {"Profile 3", "Profile 4"};
  const auto rejected = fp::RejectedPendingLinks(record, facts, read);
  Check(rejected.size() == 1 && rejected[0] == fp::PendingLink("Profile 3", "a"), "the foreign entry is rejected and the replacement's own entry is not");
  Check(!fp::PendingLinkMayRun(record, facts, "a", "Profile 3") && fp::PendingLinkMayRun(record, facts, "a", "Profile 4"), "...and only the replacement may run");
  // A folder that is gone is rejected without a marker; a Hub Profile the pull has no claim on is never touched.
  facts.existing_folders = {"Default", "Profile 4"};
  facts.pending_all = {{"Profile 3", "a"}, {"Profile 9", "stranger"}, {"Profile 4", "a"}};
  const auto gone = fp::RejectedPendingLinks(record, facts, {"Profile 4"});
  Check(gone.size() == 1 && gone[0] == fp::PendingLink("Profile 3", "a"), "an entry for a folder that no longer exists is rejected; an entry the pull has no claim on is left alone");
  // Once the replacement is linked, the entry for that Hub Profile can never link again, whatever the marker says.
  fp::CreationFacts linked = facts;
  linked.linked_remotes = {"hub", "a"};
  linked.marker_of = {{"Profile 4", "a"}, {"Profile 3", "a"}};
  Check(!fp::PendingLinkMayRun(record, linked, "a", "Profile 3") && !fp::PendingLinkMayRun(record, linked, "a", "Profile 4"), "a Hub Profile that already has its Profile is never linked a second time");
  // After the pull is done: its own entries stay judged and are still removed; an entry it did not create is left to its own rules.
  fp::Record done = record;
  done.state = fp::State::kDone;
  fp::CreationFacts after;
  after.linked_remotes = {"hub"};
  after.existing_folders = {"Default", "Profile 4", "Profile 7"};
  after.pending_all = {{"Profile 4", "a"}, {"Profile 7", "a"}};
  after.marker_of = {{"Profile 4", "someone-else"}};
  const auto late = fp::RejectedPendingLinks(done, after, {"Profile 4", "Profile 7"});
  Check(late.size() == 1 && late[0] == fp::PendingLink("Profile 4", "a"), "after setup the pull's own entry whose folder was re-made is rejected; a Profile added later (not in the record) is not");
  Check(fp::FoldersToVerify(done, after) == std::set<std::string>{"Profile 4"}, "after setup only the pull's own folders have their markers read");
  Check(!fp::PendingLinkMayRun(done, after, "a", "Profile 4") && fp::PendingLinkMayRun(done, after, "a", "Profile 7"), "after setup the same: the re-made folder is not linked, the added one is");
  // The record forgets a reservation or mapping that names the rejected folder, and only that.
  fp::Record named = BegunRecord(true, 10, {"hub", "a"});
  fp::NoteReserved(&named, "a", "Profile 3");
  named.mapped["a"] = "Profile 3";
  Check(!fp::ForgetRejected(&named, {"Profile 9", "a"}) && named.mapped.contains("a"), "another folder's rejection leaves the record alone");
  Check(fp::ForgetRejected(&named, {"Profile 3", "a"}) && !named.mapped.contains("a") && !named.reserved.contains("a") && !fp::ForgetRejected(&named, {"Profile 3", "a"}), "the rejected folder is forgotten by the record, once");
  fp::Record none;
  Check(fp::RejectedPendingLinks(none, facts, read).empty(), "with no pull nothing is rejected");
}
// "Open the browser now" (or a done pull) with no window that can be shown: setup does not end, nothing is drained, and the queued pages are kept with the Profile each named (or none).
void FirstPullNoWindow() {
  Check(fp::WindowPossible(true, false, false, false) && fp::WindowPossible(false, true, false, false) && fp::WindowPossible(false, false, true, false) && fp::WindowPossible(false, false, false, true) && !fp::WindowPossible(false, false, false, false),
        "a window can be shown when the planned Profile's or the Welcome Profile's is open or may be made; with neither, none");
  Check(fp::RevealBlocked(true, false) && !fp::RevealBlocked(true, true) && !fp::RevealBlocked(false, false), "setup stays open only when a reveal is owed and no window is possible");
  fp::Queue queue;
  const fp::Request startup{fp::Intent::kUrl, "https://example.com/first", false, "Default"};
  const fp::Request link{fp::Intent::kUrl, "https://example.org/link", true, ""};
  const fp::Request file{fp::Intent::kUrl, "file:///tmp/a.html", true, ""};
  fp::Enqueue(&queue, true, startup);
  fp::Enqueue(&queue, true, link);
  fp::Enqueue(&queue, true, {fp::Intent::kNewTab, "", false, ""});
  fp::Enqueue(&queue, true, file);
  fp::Enqueue(&queue, true, {fp::Intent::kNotificationSettings, "", false, ""});
  const std::vector<fp::Request> kept = fp::KeepWithoutWindow(&queue);
  Check(kept.size() == 2 && kept[0] == startup && kept[1] == link, "the pages are kept in order with the Profile each named, including one that named none; an untrusted file, New Tab and settings are not pages");
  Check(queue.items.empty() && queue.delivered, "the queue is spent once: nothing queues after it, and the held windows are released");
  std::vector<fp::Request> waiting;
  for (const fp::Request& request : kept) Check(fp::Defer(&waiting, request), "each kept page waits");
  Check(waiting.size() == 2 && waiting[1].profile.empty(), "the page that named no Profile waits with none, and opens in the Profile Welcome ran in");
}
// The planned primary window is unavailable at the reveal and the Profile Welcome ran in is revealed instead: windows are indexed by the Profile they ACTUALLY belong to, so a request that named the planned
// Profile has no window and waits, and one that named the revealed Profile goes into it.
void FirstPullRevealIndex() {
  const std::set<std::string> actual = {"Default"};  // (the fallback window's own folder; the planned "Profile 1" has none)
  const fp::Request planned{fp::Intent::kUrl, "https://planned.test/", false, "Profile 1"};
  const fp::Request revealed{fp::Intent::kUrl, "https://revealed.test/", false, "Default"};
  const fp::Request unnamed{fp::Intent::kUrl, "https://unnamed.test/", false, ""};
  Check(fp::PlaceRequest(planned, actual) == fp::Placement{fp::Where::kNamed, "Profile 1"}, "a request for the planned Profile is not given the fallback Profile's window: it waits, named");
  Check(fp::PlaceRequest(revealed, actual) == fp::Placement{fp::Where::kPrepared, "Default"}, "a request for the Profile that was revealed goes into its window");
  Check(fp::PlaceRequest(unnamed, actual) == fp::Placement{fp::Where::kPrimary, ""}, "a request that named no Profile goes into the revealed window");
  // If the old index had been used (the fallback window under the planned folder), the wrong Profile would have taken the page.
  const std::set<std::string> wrongly_indexed = {"Profile 1"};
  Check(fp::PlaceRequest(planned, wrongly_indexed).where == fp::Where::kPrepared && fp::PlaceRequest(revealed, wrongly_indexed).where == fp::Where::kNamed, "(the old index sent the planned Profile's page to the other Profile's window)");
  std::vector<fp::Request> waiting;
  Check(fp::Defer(&waiting, planned) && waiting.size() == 1 && fp::FateOfWaiting(true, false) == fp::Fate::kWait && fp::FateOfWaiting(true, true) == fp::Fate::kDeliver && fp::FateOfWaiting(false, false) == fp::Fate::kDrop,
        "the deferred request waits for its own Profile's window, is delivered there, and is dropped only when that Profile is gone");
}
// A Hub that was off while the first pull ran (the pull screen, then "Open the browser now") is asked again within 30 s of coming back, not within five minutes: the person has nothing on screen to retry with.
void FirstPullBackoff() {
  const int64_t ordinary = BackoffMs(8);
  Check(ordinary == kMaxBackoffMs, "an ordinary Mac that has been failing for a while waits five minutes between tries");
  for (fp::State state : {fp::State::kPending, fp::State::kEscaped, fp::State::kBackground}) {
    Check(fp::PullBackoffMs(state, /*unlinked=*/true, 8) == fp::kPullBackoffCapMs && fp::PullBackoffMs(state, /*unlinked=*/false, 8) == fp::kPullBackoffCapMs, "while the first pull runs, the wait is capped at 30 s, before and after Open the browser now");
    Check(fp::PullBackoffMs(state, false, 1) == BackoffMs(1) && fp::PullBackoffMs(state, false, 2) == BackoffMs(2) && fp::PullBackoffMs(state, false, 0) == 0, "and the first tries wait as always (10 s, 20 s), none for no failure");
  }
  Check(fp::PullBackoffMs(fp::State::kNone, /*unlinked=*/true, 8) == fp::kPullBackoffCapMs, "a Mac that has joined and has no link yet is waiting for its first pull as well");
  Check(fp::PullBackoffMs(fp::State::kNone, /*unlinked=*/false, 8) == ordinary && fp::PullBackoffMs(fp::State::kDone, true, 8) == ordinary && fp::PullBackoffMs(fp::State::kDone, false, 8) == ordinary, "a linked Mac and one whose pull is done back off as before");
  Check(fp::kPullBackoffCapMs < kMaxBackoffMs, "the cap is the shorter wait");
}
// After "Open the browser now" a Profile made for the Hub's library that is not linked yet still gets its never-shown window, so that it is read and filled without the person opening it (a second Hub Profile
// stayed empty until its window was opened).
void FirstPullFillsAfterEscape() {
  fp::Record record = BegunRecord(true, 3, {"hub", "a", "b", "c"});
  fp::NoteMapped(&record, "a", "Profile 1");
  fp::NoteMapped(&record, "b", "Profile 2");
  fp::NoteMapped(&record, "c", "Profile 3");
  const std::map<std::string, std::string> linked = {{"hub", "Default"}, {"a", "Profile 1"}};
  const std::map<std::string, bool> has_window = {{"Default", true}, {"Profile 1", true}, {"Profile 2", false}, {"Profile 3", false}};
  const std::vector<std::string> waiting = {"Profile 2", "Profile 3"};
  fp::Record escaped = record;
  fp::Escape(&escaped);
  Check((fp::AfterEscapeWindowsToPrepare(escaped, has_window, linked, waiting) == std::vector<std::string>{"Profile 2", "Profile 3"}), "after the escape, each pending unlinked Profile that has no window still gets one");
  Check(fp::AfterEscapeWindowsToPrepare(escaped, has_window, linked, {"Profile 3"}) == std::vector<std::string>{"Profile 3"}, "only the Profiles still waiting to be linked get one");
  Check(fp::AfterEscapeWindowsToPrepare(escaped, {{"Default", true}, {"Profile 1", true}, {"Profile 2", true}, {"Profile 3", true}}, linked, waiting).empty(), "a Profile that already has its window is not given another");
  std::map<std::string, std::string> all_linked = linked;
  all_linked["b"] = "Profile 2";
  all_linked["c"] = "Profile 3";
  Check(fp::AfterEscapeWindowsToPrepare(escaped, has_window, all_linked, waiting).empty() && fp::AfterEscapeFolders(escaped, all_linked, waiting).empty(), "a Profile that is linked is not given one (the list may still name it for one round)");
  Check(fp::AfterEscapeWindowsToPrepare(escaped, has_window, linked, {"Profile 1"}).empty() && fp::AfterEscapeWindowsToPrepare(escaped, has_window, linked, {}).empty(), "nothing is made for a Profile the link step does not wait for");
  Check(fp::AfterEscapeWindowsToPrepare(escaped, has_window, linked, {"Profile 9"}).empty(), "nor for a folder that is no target of this pull");
  // The Profile the person kept apart is never filled from the Hub, and never given a pull window.
  fp::Record kept = escaped;
  kept.kept_apart = "Profile 2";
  Check(fp::AfterEscapeWindowsToPrepare(kept, has_window, linked, waiting) == std::vector<std::string>{"Profile 3"} && fp::AfterEscapeFolders(kept, linked, {"Profile 2"}).empty(), "a Profile kept apart gets none");
  // Not loaded (a restart): loaded first, once.
  Check((fp::AfterEscapeFoldersToLoad(escaped, linked, {"Default", "Profile 1"}, {"Default", "Profile 1", "Profile 2", "Profile 3"}, waiting) == std::vector<std::string>{"Profile 2", "Profile 3"}), "a pending Profile that is not loaded is loaded");
  Check(fp::AfterEscapeFoldersToLoad(escaped, linked, {"Default", "Profile 1", "Profile 2"}, {"Default", "Profile 1", "Profile 2"}, waiting).empty(), "a loaded one, or one that is gone from disk, is not loaded");
  // Only the escaped pull does this: the pending one has its own rules, a finished or background one makes none.
  for (fp::State state : {fp::State::kNone, fp::State::kPending, fp::State::kBackground, fp::State::kDone}) {
    fp::Record other = record;
    other.state = state;
    Check(fp::AfterEscapeWindowsToPrepare(other, has_window, linked, waiting).empty() && fp::AfterEscapeFoldersToLoad(other, linked, {}, {"Profile 2"}, waiting).empty(), std::string("a pull that is ") + fp::StateName(state) + " makes no after-escape window");
  }
  Check((fp::WindowsToPrepare(record, has_window, linked) == std::vector<std::string>{"Profile 2", "Profile 3"}) && fp::WindowsToPrepare(escaped, has_window, linked).empty(), "the pending pull is unchanged");
}
// A rejoin (2026-12-12, found live): five local Profiles whose own id already IS a Hub Profile's id, a first pull's record that claims all five Hub Profiles, and the five pairs on the pending list. Each pair is
// the folder's own BY ID: none is rejected, none is made a second time, and the signed-in Profile is never offered a merge into the Hub Mac's own Profile.
void FirstPullRejoinById() {
  const std::vector<std::string> hub_ids = {"bb34f9b4", "55c1522d", "a2", "a3", "a4"};  // the Hub's own Profile first
  const std::vector<std::string> folders = {"Default", "Profile 1", "Profile 2", "Profile 3", "Profile 4"};
  const std::vector<std::string> own_ids = {"bb34f9b4", "a2", "a3", "55c1522d", "a4"};  // what each folder's own pref holds: Profile 3 (the signed-in one) belongs to 55c1522d, not to the Hub's own Profile
  fp::Record record;
  Check(fp::Begin(&record, false, 10, "bb34f9b4", hub_ids, "Profile 3"), "a pull was begun naming the signed-in Profile as the one linked to the Hub's own");
  record.state = fp::State::kEscaped;
  fp::CreationFacts facts;
  facts.existing_folders = {folders.begin(), folders.end()};
  for (size_t i = 0; i < folders.size(); ++i) {
    facts.folder_profile_id[folders[i]] = own_ids[i];
    facts.pending_all.push_back({folders[i], own_ids[i]});
    facts.pending[own_ids[i]] = folders[i];
  }
  const std::set<std::string> read(folders.begin(), folders.end());
  Check(fp::RejectedPendingLinks(record, facts, read).empty(), "a rejoin's pairs, owned by ID, are not rejected");
  for (const auto& [folder, remote] : facts.pending_all) Check(fp::PendingLinkMayRun(record, facts, remote, folder), "a rejoin's pair for " + folder + " may be linked");
  facts.linked_remotes = {"bb34f9b4"};  // the Hub's own Profile is ready: the others follow
  for (const fp::Reconcile& step : fp::PlanReconcile(record, facts)) Check(step.step != fp::Step::kCreate, "no second Profile is made for " + step.remote);
  // The same with a Profile that is not loaded (nothing in held_remote_ids) and no mapping saved: the folder is noted, never created.
  const auto plan = fp::PlanReconcile(record, facts);
  Check(!plan.empty() && std::all_of(plan.begin(), plan.end(), [](const fp::Reconcile& step) { return step.step == fp::Step::kNote && !step.folder.empty(); }), "a rejoin's folders are noted for their Hub Profile, never created");
  // ...and with the ids held by loaded Profiles too (held_remote_ids): still noted (mapped), never created.
  fp::CreationFacts held = facts;
  for (const auto& [folder, remote] : facts.folder_profile_id) held.held_remote_ids.insert(remote);
  const auto held_plan = fp::PlanReconcile(record, held);
  Check(held_plan == plan, "a Hub Profile that a Profile holds is noted like any pair, and never created");
  // A pair whose folder holds a DIFFERENT id is still foreign (as before): rejected once its folder was read, never made OURS.
  fp::CreationFacts other = facts;
  other.folder_profile_id["Profile 2"] = "something-else";
  const auto rejected = fp::RejectedPendingLinks(record, other, read);
  Check(rejected.size() == 1 && rejected[0] == fp::PendingLink("Profile 2", "a3"), "a pair whose folder holds another id is rejected");
  Check(!fp::PendingLinkMayRun(record, other, "a3", "Profile 2"), "...and does not run");
  other.folder_profile_id.erase("Profile 2");  // (an id that was not read, or none: not owned either)
  Check(fp::RejectedPendingLinks(record, other, read).size() == 1, "a folder with no id is judged as before: rejected without a marker");
  other.marker_of["Profile 2"] = "a3";
  Check(fp::RejectedPendingLinks(record, other, read).empty(), "...and kept with its marker");
  // A folder that is gone is not owned by its id.
  fp::CreationFacts gone = facts;
  gone.existing_folders.erase("Profile 2");
  Check(!fp::OwnedById(gone, "a3", "Profile 2") && fp::OwnedById(gone, "55c1522d", "Profile 3") && !fp::OwnedById(gone, "", "Profile 3"), "a folder that is gone is nobody's, and an empty id names nobody");
  // The record's stale name for the joining Profile is dropped when that Profile's own id is another live Hub Profile; otherwise it stays.
  const std::set<std::string> live(hub_ids.begin(), hub_ids.end());
  fp::Record stale = record;
  Check(fp::ForgetStaleJoin(&stale, facts.folder_profile_id, live) && stale.joining_folder.empty() && !fp::ForgetStaleJoin(&stale, facts.folder_profile_id, live), "the joining Profile that belongs to another live Hub Profile is no longer named for the Hub's own, once");
  fp::Record fresh = record;
  Check(!fp::ForgetStaleJoin(&fresh, {{"Profile 3", "random-made-up"}}, live) && fresh.joining_folder == "Profile 3", "a joining Profile with an id that is not a live Hub Profile stays named");
  Check(!fp::ForgetStaleJoin(&fresh, {{"Profile 3", "bb34f9b4"}}, live) && !fp::ForgetStaleJoin(&fresh, {}, live) && !fp::ForgetStaleJoin(&fresh, facts.folder_profile_id, {}), "...as does one with the Hub's own id, no id read, or a Hub tree that was not read");
  // The signed-in Profile: its own live Hub Profile (never the Hub Mac's own), nothing asked; waiting for its pair when it is on a list; the usual first link otherwise.
  using Kind = SignedInTarget::Kind;
  auto target = [&](const std::string& own, const std::set<std::string>& taken, bool pending_list, const std::set<std::string>& rejoin) { return SignedInTargetOf(own, "bb34f9b4", live, taken, pending_list, rejoin); };
  Check(target("55c1522d", {}, false, {}).kind == Kind::kItsOwnId && target("55c1522d", {}, false, {}).remote == "55c1522d", "the signed-in Profile whose id is a live Hub Profile links to it");
  Check(target("55c1522d", {}, true, {}).kind == Kind::kWait, "on the pending list it waits for its pair");
  Check(target("random", {}, false, {"a2"}).kind == Kind::kWait, "kept for the rejoin with a live Hub Profile, it waits for its pair");
  // (2) A rejoin pair whose Hub Profile is gone from the Hub never becomes due: the Profile does not wait for it, it goes the usual way at once.
  Check(target("random", {}, false, {"deleted-on-the-hub"}).kind == Kind::kHubsOwn && target("deleted-on-the-hub", {}, false, {"deleted-on-the-hub"}).kind == Kind::kHubsOwn, "a rejoin pair whose Hub Profile is not live does not hold the Profile back");
  Check(target("random", {}, false, {}).kind == Kind::kHubsOwn && target("random", {}, false, {}).remote == "bb34f9b4" && target("", {}, false, {}).kind == Kind::kHubsOwn, "a Profile with no Hub Profile of its own gets the usual first link");
  Check(target("bb34f9b4", {}, false, {}).kind == Kind::kHubsOwn, "one that already holds the Hub Mac's own id is linked to it as before");
  // (3) Two Profiles never take one Hub Profile: linked, or on another folder's pending pair or rejoin pair.
  Check(target("55c1522d", {"55c1522d"}, false, {}).kind == Kind::kHubsOwn, "when another Profile is linked to, or waits for, that Hub Profile the usual rules decide");

  // (1) The signed-in Profile took its own Hub Profile and nothing here is for the Hub's own: that one is made, so that the pull finishes. Nothing is made before the lists were read, while a Profile holds the
  // id, a rejoin pair names it, or a Profile is linked to it; never for a normal first join (the signed-in Profile is linked to the Hub's own then).
  fp::Record own;
  Check(fp::Begin(&own, false, 10, "bb34f9b4", hub_ids, ""), "a pull is begun for a signed-in Profile that links to its own Hub Profile (no joining folder)");
  own.state = fp::State::kEscaped;
  fp::CreationFacts lone;
  lone.existing_folders = {"Default", "Profile 1"};
  lone.folder_profile_id = {{"Default", "55c1522d"}, {"Profile 1", "unrelated"}};
  lone.linked_remotes = {"55c1522d"};
  lone.lists_known = true;
  lone.signed_in_linked_elsewhere = true;  // the signed-in Profile (Default) is linked to its own Hub Profile, 55c1522d
  const auto hub_plan = fp::PlanReconcile(own, lone);
  Check(hub_plan.size() == 1 && hub_plan[0].remote == "bb34f9b4" && hub_plan[0].step == fp::Step::kCreate, "the Hub's own Profile is made first, alone, when no Profile is for it");
  Check(fp::HubOwnToBeMade(own) && fp::NoteReserved(&own, "bb34f9b4", "Profile 5") && own.reserved["bb34f9b4"] == "Profile 5", "a folder is reserved for it like for the others");
  fp::CreationFacts unread = lone;
  unread.lists_known = false;
  fp::Record fresh_own = own;
  fresh_own.reserved.clear();
  Check(fp::PlanReconcile(fresh_own, unread).empty() && fp::PlanReconcile(own, unread).empty(), "before the lists were read nothing is made for it");
  fp::CreationFacts held_by = lone;
  held_by.folder_profile_id["Profile 1"] = "bb34f9b4";
  held_by.held_remote_ids = {"bb34f9b4"};
  const auto held_plan_own = fp::PlanReconcile(fresh_own, held_by);
  Check(held_plan_own.size() == 1 && held_plan_own[0].remote == "bb34f9b4" && held_plan_own[0].step == fp::Step::kNote && held_plan_own[0].folder == "Profile 1",
        "a folder that holds the Hub's own id (on no list) is noted for it (its pending link and mapping), never made again");
  held_by.pending = {{"bb34f9b4", "Profile 1"}};
  fp::Record noted_own = fresh_own;
  noted_own.mapped["bb34f9b4"] = "Profile 1";
  Check(fp::PlanReconcile(noted_own, held_by).empty() || fp::HubProfileReady(noted_own, {}), "once it is noted and mapped the Hub's own Profile is ready and the others follow");
  fp::CreationFacts named = lone;
  named.rejoin_pairs = {{"Profile 1", "bb34f9b4"}};
  Check(fp::PlanReconcile(fresh_own, named).empty(), "...nor one a rejoin pair names");
  // (2) A kept pair whose folder is gone is never linked and holds nothing up: the Hub's own Profile is made.
  fp::CreationFacts gone_pair = lone;
  gone_pair.rejoin_pairs = {{"Profile 9", "bb34f9b4"}};
  const auto gone_plan = fp::PlanReconcile(fresh_own, gone_pair);
  Check(!fp::RejoinNames(gone_pair, "bb34f9b4") && fp::RejoinNames(named, "bb34f9b4") && gone_plan.size() == 1 && gone_plan[0].remote == "bb34f9b4", "a kept pair whose folder is gone does not hold up making the Hub's own Profile");
  // (3) A reservation for the Hub's own Profile that was never used is retried even when the signed-in Profile is no longer linked elsewhere.
  fp::Record reserved_own = fresh_own;
  Check(fp::NoteReserved(&reserved_own, "bb34f9b4", "Profile 5"), "a folder is reserved for the Hub's own Profile");
  fp::CreationFacts retry = lone;
  retry.signed_in_linked_elsewhere = false;
  const auto retry_plan = fp::PlanReconcile(reserved_own, retry);
  Check(retry_plan.size() == 1 && retry_plan[0].remote == "bb34f9b4" && retry_plan[0].step == fp::Step::kCreate && retry_plan[0].folder == "Profile 5", "an unused reservation for the Hub's own Profile is made, in the folder reserved");
  Check(fp::PlanReconcile(fresh_own, retry).empty(), "...but with no reservation and the signed-in Profile not linked elsewhere, nothing is made");
  // (1) An empty joining folder alone proves nothing: until the signed-in Profile is linked to another Hub Profile the Hub's own is not made (it may still go to it).
  fp::CreationFacts not_yet = lone;
  not_yet.signed_in_linked_elsewhere = false;
  Check(fp::PlanReconcile(fresh_own, not_yet).empty(), "the Hub's own Profile is not made while the signed-in Profile is not yet linked to another Hub Profile");
  // The rejoin where the first link went to a plain pair (A to Y) and the signed-in Profile C is on no list: the pull's joining folder is empty, C is not linked, so nothing is made for the Hub's own and C is
  // never sent to it once a Profile is being made, reserved, mapped or linked for it.
  fp::Record first_pair;
  Check(fp::Begin(&first_pair, false, 10, "bb34f9b4", hub_ids, ""), "a pull begun by a plain rejoin pair has no joining folder");
  first_pair.state = fp::State::kEscaped;
  fp::CreationFacts plain = lone;
  plain.signed_in_linked_elsewhere = false;
  plain.linked_remotes = {"a2"};
  Check(fp::PlanReconcile(first_pair, plain).empty(), "...and nothing is made for the Hub's own Profile");
  auto c_target = [&](const std::set<std::string>& taken) { return SignedInTargetOf("random", "bb34f9b4", live, taken, false, {}); };
  Check(c_target({}).kind == SignedInTarget::Kind::kHubsOwn, "the signed-in Profile on no list goes to the Hub's own while nothing else has it");
  Check(c_target({"bb34f9b4"}).kind == SignedInTarget::Kind::kWait && SignedInTargetOf("bb34f9b4", "bb34f9b4", live, {"bb34f9b4"}, false, {}).kind == SignedInTarget::Kind::kWait,
        "...and waits once a Profile is linked, pending, reserved, mapped or being made for the Hub's own: never two on one Hub Profile");
  // A kept rejoin pair or pending pair of ANOTHER folder takes a Hub Profile only while its folder exists: with the folder gone, the signed-in Profile is not held back and goes the usual way.
  const std::vector<std::pair<std::string, std::string>> pairs = {{"A", "bb34f9b4"}};
  const std::set<std::string> taken_gone = RemotesTakenByPairs(pairs, "S", {"S"});
  const std::set<std::string> taken_here = RemotesTakenByPairs(pairs, "S", {"S", "A"});
  Check(taken_gone.empty() && SignedInTargetOf("random", "bb34f9b4", live, taken_gone, false, {}).kind == SignedInTarget::Kind::kHubsOwn, "a pair whose folder is gone does not hold the signed-in Profile back");
  Check(taken_here == std::set<std::string>{"bb34f9b4"} && SignedInTargetOf("random", "bb34f9b4", live, taken_here, false, {}).kind == SignedInTarget::Kind::kWait, "...while one whose folder exists takes its Hub Profile");
  Check(RemotesTakenByPairs(pairs, "A", {"A"}).empty(), "a Profile's own pair takes nothing from itself");
  // A stale join that names a Profile whose own Hub Profile X another folder already has: the name is forgotten, but nothing is made for the Hub's own while that Profile is not linked.
  fp::Record stale_x = first_pair;
  stale_x.joining_folder = "Default";
  fp::CreationFacts taken_x = lone;
  taken_x.signed_in_linked_elsewhere = false;
  taken_x.folder_profile_id["Default"] = "55c1522d";
  taken_x.linked_remotes = {"55c1522d"};  // another folder has X
  Check(fp::ForgetStaleJoin(&stale_x, taken_x.folder_profile_id, live) && fp::PlanReconcile(stale_x, taken_x).empty(), "a forgotten join with its Hub Profile taken by another folder makes nothing for the Hub's own");
  fp::CreationFacts ready = lone;
  ready.linked_remotes = {"55c1522d", "bb34f9b4"};
  const auto ready_plan = fp::PlanReconcile(fresh_own, ready);
  Check(std::none_of(ready_plan.begin(), ready_plan.end(), [](const fp::Reconcile& step) { return step.remote == "bb34f9b4"; }), "...nor one that is linked");
  fp::Record normal = fresh_own;
  normal.joining_folder = "Default";  // the signed-in Profile is linked to the Hub's own: it is that Profile
  Check(fp::PlanReconcile(normal, lone).empty() && !fp::HubOwnToBeMade(normal) && !fp::NoteReserved(&normal, "bb34f9b4", "Profile 6"), "a normal first join never makes the Hub's own Profile");
  fp::Record mapped_own = fresh_own;
  Check(fp::NoteMapped(&mapped_own, "bb34f9b4", "Profile 5") && fp::HubProfileReady(mapped_own, {}), "once it is made and mapped the others follow");
  // Every existing folder has its id read before anything is made, while the pull runs.
  Check(fp::FoldersToReadIds(own, lone) == lone.existing_folders, "every folder's id is read while the pull runs");
  fp::Record not_begun;
  Check(fp::FoldersToReadIds(not_begun, lone).empty(), "...and none when there is no pull");
}
// END first-pull-smoke

// What Settings says of each Profile and of a failed pull (mac_sync_policy.h): true, short, in plain words ("computer", never "Mac").
void ProfileLinesAndFailures() {
  using S = ProfileSyncState;
  const auto line = [](ProfileSyncFacts f) { return ProfileSyncLineOf(f, "Crescent Cloud"); };
  const ProfileSyncFacts open{.linked = true, .has_window = true, .sent = true};
  Check(line(open).state == S::kSynced && line(open).summary == "Synced", "a linked Profile with a window that a send has spoken for is synced");
  ProfileSyncFacts f = open;
  f.sent = false;
  Check(line(f).summary == "Syncing", "no send has spoken for it: not synced yet");
  f = open;
  f.change_pending = true;
  Check(line(f).summary == "Syncing", "something is not sent yet");
  f = open;
  f.held = true;
  Check(line(f).summary == "Syncing", "something waits to be settled");
  f = open;
  f.not_all_here = true;
  Check(line(f).detail == "Some pages do not fit here yet.", "and says when the library has pages it cannot show yet");
  const ProfileSyncFacts closed{.linked = true, .read_without_window = true, .sent = true};
  Check(line(closed).state == S::kSentOnly && line(closed).summary == "Updates when you open it" && line(closed).detail.find("are sent") != std::string::npos, "one with no window whose changes a send has taken says so");
  f = closed;
  f.sent = false;
  Check(line(f).state == S::kWaitingForWindow && line(f).detail == "Open it to finish syncing.", "not until a send has");
  f = closed;
  f.held = true;
  Check(line(f).detail == "Open it to finish syncing.", "and not while a change waits for a window");
  Check(line({.linked = true}).state == S::kWaitingForWindow && line({.linked = true}).detail == "Open it to bring in your library.", "one that cannot be read with no window waits for one");
  Check(line({}).state == S::kOnlyHere && line({.linked = true, .has_window = true, .kept_apart = true}).summary == "Only on this computer", "a Profile the library does not hold, or one kept apart, is only on this computer");
  Check(line({.linked = true, .has_window = true, .managed = true}).state == S::kNotSynced && line({.linked = true, .managed = true}).detail == "An organization manages it.", "a managed Profile says why it is not synced");
  Check(line({.linked = true, .other_account = true}).detail == "It is signed in to a different account." && line({.linked = true, .temporary = true}).state == S::kNotSynced, "so does one of another account, or a temporary one");
  Check(line({.linked = true, .has_window = true, .accounts_differ = true}).state == S::kNotSynced, "and every Profile when the accounts differ");
  Check(AccountsDifferText({{"Work", "a@example.com"}, {"Side", ""}}) == "Sync is stopped: Work (a@example.com) and Side are signed in to different accounts. Sign out in one of them to go on.", "which is said with the Profiles' names");
  Check(line({.has_window = true, .was_elsewhere = true}).state == S::kOnlyHere && line({.linked = true, .was_elsewhere = true}).detail == "It was signed in to a different account.", "one that was signed in to another account is only on this computer, and says why");
  Check(SendsWhatIsHere(RoundReason::kLocalChange) && SendsWhatIsHere(RoundReason::kRequested) && SendsWhatIsHere(RoundReason::kOwed) && SendsWhatIsHere(RoundReason::kCoverage) && !SendsWhatIsHere(RoundReason::kPull), "a round that failed owes a send when it was to send");
  Check(line({.linked = true, .has_window = true, .refused = true}).state == S::kNotSynced && line({.linked = true, .refused = true}).detail.find("Crescent Cloud refused") == 0, "a Profile whose last send was refused says so, with the library's name");
  Check(ProfileSyncLineOf({.linked = true, .refused = true}, "your Hub").detail.find("Your Hub refused") == 0, "and begins with a capital");
  f = closed;
  f.cannot_save = true;
  Check(line(f).state == S::kNotSynced && line(f).detail == "This computer cannot save its sync files. Is the disk full?", "a computer that cannot write its own files does not say that the changes are sent");
  {
    const Notice ended = SyncEndedByAnotherAccount("id1", "Work");
    Check(ended.id == "signed-in-elsewhere:id1" && ended.text.find("\xe2\x80\x9cWork\xe2\x80\x9d was signed in to a different account") == 0 && ended.text.find("choose Add in Settings > Account") != std::string::npos && ended.text.find("Mac") == std::string::npos,
          "a Profile whose sync ended with another sign-in is named, with the way back");
  }
  {
    RoundFacts owed{.now_ms = 100000, .last_pull_ms = 99000, .send_owed = true};
    Check(NextRound(owed) == RoundReason::kOwed && kOwedAgainMs >= 60000, "a send that is owed is a round; one that ended without a send is asked for again after a minute (MacSync::Tick)");
  }
  f = open;
  f.stopped = true;
  Check(line(f).summary == "Waiting for Crescent Cloud", "no Profile is called synced while nothing goes to or from the library");
  for (const ProfileSyncFacts& one : {open, closed, ProfileSyncFacts{.managed = true}, ProfileSyncFacts{.linked = true, .refused = true}, ProfileSyncFacts{}}) {
    Check(line(one).summary.find("Mac") == std::string::npos && line(one).detail.find("Mac") == std::string::npos, "the words never say Mac");
  }
  Check(PullFailureLine("", "Crescent Cloud") == "Crescent Cloud is unreachable. This computer keeps its changes and tries again.", "a request with no answer is unreachable");
  Check(PullFailureLine("NO_ANSWER", "Your Hub").find("unreachable") != std::string::npos && PullFailureLine("UNAVAILABLE", "Your Hub").find("unreachable") != std::string::npos, "so are the codes that stand for none");
  for (const char* local : {"NOT_READY", "INTERNAL", "STORE_UNREADABLE"}) {
    Check(PullFailureLine(local, "Crescent Cloud").find("unreachable") == std::string::npos && PullFailureLine(local, "Crescent Cloud").find("sync files") != std::string::npos, "a fault of this computer is not called unreachable");
  }
  Check(PullFailureLine("STORAGE_FULL", "Crescent Cloud") == "Crescent Cloud has no room left for your library." && PullFailureLine("HUB_TOO_OLD", "Your Hub").find("Update") == 0, "a refusal says what it was");
  Check(PullFailureLine("SOMETHING_NEW", "Your Hub").find("(SOMETHING_NEW)") != std::string::npos && PullFailureLine("SOMETHING_NEW", "Your Hub").find("unreachable") == std::string::npos, "a code it does not know is shown, and is not called unreachable");
  Check(PullFailureLine("DEVICE_REVOKED", "Your Hub").find("removed") != std::string::npos, "a computer the library removed says so");
}

int main() {
  ProfileLinesAndFailures();
  Sweeps();
  HeldProfiles();
  RelinkKeepsUntilLive();
  LinkCutShortRules();
  FirstPullDoneRule();
  FirstPullInterrupted();
  FirstPullNoExtraProfiles();
  FirstPullEscape();
  FirstPullFlagAcrossRestart();
  FirstPullWindowsAndReveal();
  FirstPullCrashIdempotent();
  FirstPullJoinBeforeLink();
  FirstPullApplyOutstanding();
  FirstPullWriteFailures();
  FirstPullQueue();
  FirstPullQuitThenRelaunch();
  FirstPullKeepDestination();
  FirstPullReservationClaim();
  FirstPullMarkerOrder();
  FirstPullForeignFolder();
  FirstPullMarkerRefused();
  FirstPullHoldTargets();
  FirstPullOrderedLaunches();
  FirstPullRestricted();
  FirstPullStalePendingLink();
  FirstPullRejectedPending();
  FirstPullNoWindow();
  FirstPullRevealIndex();
  FirstPullBackoff();
  FirstPullFillsAfterEscape();
  FirstPullRejoinById();
  SiteIcons();
  ProfileNames();
  LastSpaceDeletedElsewhere();
  AStarterLinkingToAnEmptiedProfile();
  LeavingTheHub();
  RelinkByID();
  RealMacRun();
  RemovedRejoinAndKeep();
  SyncedAccountsFromDisk();
  SyncedAccountsUnreadable();
  SyncedAccountsContested();
  SyncedAccountsOfARejoinCutShort();
  SyncedAccountsOfASetAsideCutShort();
  SyncedAccountsOfABindingHeld();
  SyncedAccountsHeldAreNotWritten();
  HubClaimLooksIntoTheVault();
  HubStartsFromAProfileItReads();
  HubRestsWhileItIsJudged();
  HubClaimCutShort();
  HubRecordWaitsOnTheProfiles();
  HubLeavesAnotherAccountsProfiles();
  AddedProfileRun();
  MassRemovals();
  HostedRounds();
  Phase_B_Rules();
  WelcomeWindow();
  Eligible();
  TestEdits();
  Starter();
  Linking();
  Rounds();
  Sending();
  Writes();
  HubMac();
  Origin();
  WholeLibrary();
  Limits();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
