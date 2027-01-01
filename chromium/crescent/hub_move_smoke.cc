// Copyright 2026 Crescent Authors. MIT License.
// The rules of moving the Hub (crescent/hub_move_policy.h; docs/design/hub-switch.md), pure and with synthetic values: what each computer does next from what it knows, in every state and
// fact combination; that the old Hub never unfreezes without a confirmed cancel; that two Hubs never take writes; that the swap and the demote can be repeated from any point and end the same;
// and every sentence the person reads.
#include <stdio.h>

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "crescent/held_folders.h"
#include "crescent/hub_link_policy.h"
#include "crescent/hub_move_policy.h"
#include "crescent/mac_sync_policy.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) { ++g_failures; fprintf(stderr, "FAIL %s\n", what.c_str()); }
}
using namespace crescent::hub_move;

const FromState kFromStates[] = {FromState::kPrepared, FromState::kFrozen, FromState::kOffered, FromState::kMoved, FromState::kCancelling};
const ToState kToStates[] = {ToState::kPreparing, ToState::kCopying, ToState::kWaiting, ToState::kStaging, ToState::kStaged, ToState::kAccepting, ToState::kAccepted, ToState::kSwapped, ToState::kAbandoned};

std::vector<Account> Accounts() {
  std::vector<Account> all;
  for (int bits = 0; bits < 64; ++bits) {
    Account a;
    a.answered = bits & 1; a.host = bits & 2; a.client = bits & 4; a.pending_mine = bits & 8; a.pending_other = bits & 16; a.same_move = bits & 32;
    if (a.host && a.client) continue;  // one row has one owner
    if (!a.answered && (a.host || a.client || a.pending_mine || a.pending_other)) continue;
    all.push_back(a);
  }
  return all;
}

void States() {
  Check(FromName(FromState::kOffered) == "offered" && ToName(ToState::kStaged) == "staged", "the states have their names");
  for (FromState s : kFromStates) { FromState back{}; Check(ParseFromState(FromName(s), &back) && back == s, "a from state reads back"); }
  for (ToState s : kToStates) { ToState back{}; Check(ParseToState(ToName(s), &back) && back == s, "a to state reads back"); }
  FromState x{}; ToState y{};
  Check(!ParseFromState("nonsense", &x) && !ParseToState("", &y), "an unknown state is refused");
}

// A never unfreezes on a guess: whatever it knows, it frees the Hub only where no offer can be in flight, or the cancel is confirmed.
void AOldHub() {
  for (FromState state : kFromStates) {
    for (const Account& account : Accounts()) {
      for (int bits = 0; bits < 16; ++bits) {
        FromFacts f;
        f.state = state; f.account = account; f.seq_recorded = bits & 1; f.deadline_passed = bits & 2; f.at_start = bits & 4; f.record_cached = bits & 8;
        const FromAction without_cancel = NextFrom(f, false);
        const std::string what = std::string(FromName(state)) + (account.answered ? " answered" : " silent") + (account.host ? " host" : "") + (account.client ? " client" : "") + (f.seq_recorded ? " seq" : "") + (f.record_cached ? " record" : "") + (f.deadline_passed ? " late" : "");
        if (without_cancel == FromAction::kUnfreeze) {
          Check(state == FromState::kFrozen && !f.seq_recorded && !f.record_cached, "A unfreezes without a confirmed cancel only when no offer was ever sent: " + what);
        }
        if (state == FromState::kOffered && !account.answered) Check(without_cancel == FromAction::kNeedsInternet, "an offered Hub with no answer waits and stays frozen: " + what);
        if (state == FromState::kOffered && account.client) Check(without_cancel == FromAction::kDemote, "B accepted: A demotes: " + what);
        if (state == FromState::kOffered && account.host && !f.deadline_passed) Check(without_cancel == FromAction::kWait, "before the deadline A waits: " + what);
        if (state == FromState::kOffered && account.host && f.deadline_passed) Check(without_cancel == FromAction::kCancel, "after the deadline A takes the offer back: " + what);
        if (state == FromState::kMoved) Check(without_cancel == FromAction::kDemote, "a moved Hub repeats its demote: " + what);
        if (state == FromState::kCancelling) {
          Check(NextFrom(f, true) == FromAction::kUnfreeze, "a confirmed cancel frees the Hub: " + what);
          Check(without_cancel != FromAction::kUnfreeze, "an unconfirmed cancel does not: " + what);
          if (account.answered && account.client) Check(without_cancel == FromAction::kDemote, "not_owner and the lookup says client: B accepted in time: " + what);
        }
        if (state == FromState::kPrepared) Check(without_cancel == (f.at_start ? FromAction::kClear : FromAction::kWait), "a prepared move is cleared at a start: " + what);
      }
    }
  }
  Check(AfterCancel(CancelAnswer::kOk) == FromAction::kUnfreeze, "a 200 cancel frees the Hub");
  Check(AfterCancel(CancelAnswer::kNotOwner) == FromAction::kAskAccount, "a 409 not_owner asks the account");
  Check(AfterCancel(CancelAnswer::kNone) == FromAction::kNeedsInternet && AfterCancel(CancelAnswer::kOther) == FromAction::kNeedsInternet, "no answer to a cancel is no guess");
}

// B serves only after the accept.
void BNewHub() {
  for (ToState state : kToStates) {
    for (const Account& account : Accounts()) {
      for (int bits = 0; bits < 4; ++bits) {
        ToFacts f;
        f.state = state; f.account = account; f.staged_complete = bits & 1; f.a_offered = bits & 2;
        const ToAction action = NextTo(f);
        const std::string what = std::string(ToName(state)) + (account.answered ? " answered" : " silent") + (account.host ? " host" : "") + (account.client ? " client" : "") + (account.pending_mine ? " mine" : "");
        if (action == ToAction::kSwap) {
          Check(state == ToState::kAccepted || state == ToState::kSwapped || (account.answered && account.host), "B swaps only when its accept won (or the account says it is the host): " + what);
        }
        if (state == ToState::kStaged && account.answered && account.host) Check(action == ToAction::kSwap, "the accept arrived before the crash: " + what);
        if (state == ToState::kStaged && account.answered && !account.host && !account.client) Check(action == ToAction::kResumeSync, "A cancelled: " + what);
        if (state == ToState::kStaged && account.answered && account.client && account.pending_mine && f.staged_complete) Check(action == ToAction::kAcceptAgain, "the offer is for B: accept again: " + what);
        if (state == ToState::kStaged && account.answered && account.client && !account.pending_mine) Check(action == ToAction::kResumeSync, "client with nothing pending: A cancelled: " + what);
        if (state == ToState::kPreparing || state == ToState::kCopying) Check(action == ToAction::kAbandon, "before the freeze B abandons: " + what);
        if (state == ToState::kWaiting && !account.answered) Check(action == ToAction::kWait, "no answer, no decision: " + what);
      }
    }
  }
  Check(AfterAcceptRefused(true) == ToAction::kResumeSync && AfterAcceptRefused(false) == ToAction::kWait, "a refused accept: cancelled means resume");
}

// Whatever state either computer is in, two Hubs never both take writes: A is frozen from the freeze to the confirmed cancel; B opens only after its accept.
void NeverTwoHubs() {
  for (FromState a : kFromStates) {
    for (ToState b : kToStates) {
      for (int confirmed = 0; confirmed < 2; ++confirmed) {
        const bool a_is_hub = a != FromState::kMoved;
        const bool a_frozen = a != FromState::kPrepared && !(a == FromState::kCancelling && confirmed);
        const bool b_is_hub = b == ToState::kSwapped || b == ToState::kAccepted;
        const bool b_confirmed = b_is_hub;
        // After B accepts, A is told "client" and stays frozen (offered or moved): there is no state where both accept.
        const bool a_may = AAcceptsWrites(a_is_hub, a_frozen);
        const bool b_may = BAcceptsWrites(b_is_hub, b_confirmed);
        const bool pair_reachable = !(b_is_hub && a == FromState::kPrepared) && !(b_is_hub && a == FromState::kCancelling && confirmed);
        if (pair_reachable) Check(!(a_may && b_may), std::string("not two Hubs: ") + std::string(FromName(a)) + " and " + std::string(ToName(b)));
      }
    }
  }
  Check(!AAcceptsWrites(true, true) && AAcceptsWrites(true, false) && !AAcceptsWrites(false, false), "A takes writes only while it is the Hub and not frozen");
  Check(!BAcceptsWrites(true, false) && BAcceptsWrites(true, true) && !BAcceptsWrites(false, true), "B takes writes only once it is the Hub and its accept is confirmed");
}

// The swap and the demote end in the same place whatever step they are cut at, and each step skipped when done is not repeated.
void Swap() {
  SwapDisk start;
  start.client_folder = true; start.slot = true; start.staged_folder = true;
  // The straight run.
  SwapDisk straight = start;
  bool closed = false;
  std::vector<SwapStep> steps;
  for (int guard = 0; guard < 20; ++guard) {
    const SwapStep step = NextSwapStep(straight, closed);
    if (step == SwapStep::kDone) break;
    steps.push_back(step);
    ApplySwapStep(step, &straight, &closed);
  }
  Check(steps == std::vector<SwapStep>({SwapStep::kCloseReplica, SwapStep::kSetClientAside, SwapStep::kDropSlot, SwapStep::kPlaceHub, SwapStep::kWriteEnabled, SwapStep::kSetOwner, SwapStep::kClearVpn}),
        "the swap does its steps in order");
  Check(straight.hub_folder && !straight.staged_folder && !straight.client_folder && straight.retired_client && !straight.slot && straight.enabled_mark && straight.owner_set && straight.vpn_cleared, "the swap ends as a Hub");
  // Cut after every step, restart (the replica is closed no more), and finish.
  for (size_t cut = 0; cut <= steps.size(); ++cut) {
    SwapDisk disk = start;
    bool replica_closed = false;
    for (size_t i = 0; i < cut; ++i) ApplySwapStep(steps[i], &disk, &replica_closed);
    replica_closed = false;  // a restart: nothing is open
    size_t more = 0;
    for (int guard = 0; guard < 20; ++guard) {
      const SwapStep step = NextSwapStep(disk, replica_closed);
      if (step == SwapStep::kDone) break;
      ApplySwapStep(step, &disk, &replica_closed);
      ++more;
    }
    Check(disk.hub_folder && !disk.staged_folder && !disk.client_folder && disk.retired_client && !disk.slot && disk.enabled_mark && disk.owner_set && disk.vpn_cleared, "a swap cut after step " + std::to_string(cut) + " ends as a Hub");
    Check(more <= steps.size() + 1, "and does not do more than a whole swap again");
  }
  // Done is stable.
  Check(NextSwapStep(straight, true) == SwapStep::kDone, "a finished swap has nothing to do");
  // A `Crescent Sync/` with record files only (no Hub stores) is set aside before the staged Hub takes the name, also after a restart at any point.
  SwapDisk leftover = start;
  leftover.hub_folder = true;
  std::vector<SwapStep> with_leftover;
  bool closed2 = false;
  for (int guard = 0; guard < 20; ++guard) {
    const SwapStep step = NextSwapStep(leftover, closed2);
    if (step == SwapStep::kDone) break;
    with_leftover.push_back(step);
    ApplySwapStep(step, &leftover, &closed2);
  }
  Check(with_leftover == std::vector<SwapStep>({SwapStep::kCloseReplica, SwapStep::kSetClientAside, SwapStep::kDropSlot, SwapStep::kSetStaleAside, SwapStep::kPlaceHub, SwapStep::kWriteEnabled,
                                                SwapStep::kSetOwner, SwapStep::kClearVpn}),
        "a leftover Crescent Sync of record files is set aside, then the Hub placed");
  Check(leftover.hub_folder && leftover.hub_stores && leftover.stale_aside && !leftover.staged_folder, "and the swap ends as a Hub");
  SwapDisk real_hub = start;
  real_hub.hub_folder = true; real_hub.hub_stores = true;
  bool closed3 = true;
  real_hub.client_folder = false; real_hub.retired_client = true; real_hub.slot = false;
  Check(NextSwapStep(real_hub, closed3) != SwapStep::kSetStaleAside && NextSwapStep(real_hub, closed3) != SwapStep::kPlaceHub, "a Crescent Sync with Hub stores is never set aside or written over");
  Check(NextSwapStep(real_hub, closed3) == SwapStep::kBlocked, "and the move does not say it is done while its own Hub still waits beside it");
  SwapDisk twice = leftover;
  twice.staged_folder = true; twice.hub_stores = false;
  Check(NextSwapStep(twice, true) == SwapStep::kSetStaleAside, "record files that came back after one folder of them was set aside are set aside too");
}

void Demote() {
  DemoteDisk start;
  start.hub_folder = start.hub_stores = true; start.slot = false;
  bool stopped = false;
  DemoteDisk straight = start;
  std::vector<DemoteStep> steps;
  for (int guard = 0; guard < 20; ++guard) {
    const DemoteStep step = NextDemoteStep(straight, stopped);
    if (step == DemoteStep::kDone) break;
    steps.push_back(step);
    ApplyDemoteStep(step, &straight, &stopped);
  }
  Check(steps == std::vector<DemoteStep>({DemoteStep::kStopHub, DemoteStep::kStageClient, DemoteStep::kCopyRecords, DemoteStep::kPlaceClient, DemoteStep::kWriteSlot, DemoteStep::kSetHubAside, DemoteStep::kClearOwner, DemoteStep::kClearVpn}),
        "the demote does its steps in order");
  Check(!straight.hub_folder && straight.retired_hub && straight.client_folder && straight.slot && straight.owner_cleared && straight.vpn_cleared && !straight.staging_folder, "the demote ends as a joined computer");
  for (size_t cut = 0; cut <= steps.size(); ++cut) {
    DemoteDisk disk = start;
    bool hub_stopped = false;
    for (size_t i = 0; i < cut; ++i) ApplyDemoteStep(steps[i], &disk, &hub_stopped);
    hub_stopped = false;
    for (int guard = 0; guard < 20; ++guard) {
      const DemoteStep step = NextDemoteStep(disk, hub_stopped);
      if (step == DemoteStep::kDone) break;
      ApplyDemoteStep(step, &disk, &hub_stopped);
    }
    Check(!disk.hub_folder && disk.retired_hub && disk.client_folder && disk.slot && disk.owner_cleared && disk.vpn_cleared && !disk.staging_folder, "a demote cut after step " + std::to_string(cut) + " ends as a joined computer");
  }
  DemoteDisk taken = straight;
  taken.hub_folder = taken.hub_stores = true;
  Check(NextDemoteStep(taken, true) == DemoteStep::kBlocked, "a Hub that is still in its place is not taken for one that was set aside");
  taken.hub_stores = false;
  Check(NextDemoteStep(taken, true) == DemoteStep::kDone, "record files under its name are nothing to wait for");
  // The Hub folder is set aside only after the client folder and its slot exist: a crash never leaves a computer with neither.
  for (size_t i = 0; i < steps.size(); ++i) {
    if (steps[i] == DemoteStep::kSetHubAside) {
      bool saw_place = false, saw_slot = false;
      for (size_t j = 0; j < i; ++j) { saw_place |= steps[j] == DemoteStep::kPlaceClient; saw_slot |= steps[j] == DemoteStep::kWriteSlot; }
      Check(saw_place && saw_slot, "the Hub is set aside only after the joined computer's folder and slot are whole");
    }
  }
  // A staging folder left by a crash is made again from the start (it was never a client folder).
  DemoteDisk interrupted;
  interrupted.hub_folder = true;
  interrupted.staging_folder = true;
  interrupted.records_copied = false;
  Check(NextDemoteStep(interrupted, true) == DemoteStep::kCopyRecords, "a staging folder with no records gets them");
}

void Blockers() {
  Facts f;
  f.signed_in = f.joined = f.steady = true;
  Check(FirstBlocker(f) == Blocker::kNone, "a joined computer that is up to date may move the Hub");
  Facts g = f; g.steady = false;
  Check(FirstBlocker(g) == Blocker::kNotJoined, "a computer that is not up to date may not");
  g = f; g.mass_removal_waiting = true;
  Check(FirstBlocker(g) == Blocker::kNotJoined, "nor with a removal waiting for the person");
  g = f; g.other_pairing_here = true;
  Check(FirstBlocker(g) == Blocker::kOtherAccount, "nor with another account's pairing here");
  g = f; g.hub_answers = false;
  Check(FirstBlocker(g) == Blocker::kHubNotAnswering, "nor when the Hub does not answer");
  g = f; g.hub_knows_move = false;
  Check(FirstBlocker(g) == Blocker::kHubNeedsUpdate, "nor when it does not know the call");
  g = f; g.hub_ready = false;
  Check(FirstBlocker(g) == Blocker::kHubNotReady, "nor when the Hub is not ready");
  g = f; g.online = false;
  Check(FirstBlocker(g) == Blocker::kNoInternet, "nor without the internet");
  g = f; g.joined = false; g.hub_answers = false;
  Check(FirstBlocker(g) == Blocker::kNotJoined, "the first reason is the one told");
  g.cloud_move = true;
  Check(FirstBlocker(g) == Blocker::kCloudMove, "a move to or from Crescent Cloud is told before what it may be the cause of");
  g = f; g.cloud_move = true;
  Check(FirstBlocker(g) == Blocker::kCloudMove, "and stops a move of the Hub by itself");
}

void Profiles() {
  std::vector<ProfileFact> list = {
    {"p1", "Work", true, true, false},
    {"p2", "Research", true, false, false},   // on the Hub, this computer has none: added first
    {"p3", "Side project", false, false, true},  // kept on this computer only: it syncs once this computer is the Hub (D4)
  };
  const ProfilePlan plan = PlanProfiles(list);
  Check(plan.to_add == std::vector<std::string>({"Research"}), "a Hub Profile this computer lacks is added");
  Check(plan.kept_here == std::vector<std::string>({"Side project"}), "a Profile kept on this computer only is named, not refused");
}

void Words() {
  Check(RowText("Mac mini") == "Your Hub is Mac mini. It keeps your computers and phones in sync.", "the row says whose Hub it is");
  Check(kMakeHubButton == "Make this computer the Hub…", "the button");
  Check(BlockerText(Blocker::kHubNotAnswering, "Mac mini") == "Mac mini isn’t answering.", "not answering");
  Check(BlockerText(Blocker::kHubNeedsUpdate, "Mac mini") == "Update Crescent Browser on Mac mini.", "needs an update");
  Check(BlockerText(Blocker::kOtherAccount, "") == "Another account uses sync on this computer.", "another account");
  Check(BlockerText(Blocker::kNoInternet, "") == "Moving your Hub needs the internet.", "the internet");
  Check(BlockerText(Blocker::kNone, "x").empty(), "no blocker, no line");
  const std::string body = ConfirmBody("Mac mini", {"Research"}, {"Side project"}, {"iPhone"});
  Check(body.find("Your Hub moves from Mac mini to this computer. Your other devices follow by themselves, and nothing is removed.") == 0, "the confirmation says what moves");
  Check(body.find("Keep both computers open until it finishes. After that, this computer needs to be on for your devices to sync.") != std::string::npos, "and what to do");
  Check(body.find("Research from your Hub will be added to this computer.") != std::string::npos, "it names a Profile to add");
  Check(body.find("‘Side project’ is kept on this computer only. It will sync to your other devices once this computer is your Hub.") != std::string::npos, "it names a Profile kept here (D4)");
  Check(body.find("iPhone needs the latest Crescent first. It stops syncing until it is updated.") != std::string::npos, "it names a device that cannot follow");
  const std::string plain = ConfirmBody("", {}, {}, {});
  Check(plain.find("\n", plain.find("Keep both")) == std::string::npos, "nothing else is said when nothing else is true");
  Check(kConfirmTitle == "Make this computer your Hub?" && kConfirmButton == "Move Hub", "the dialog's title and button");
  Check(ProgressText(ToState::kPreparing) == "Getting ready…", "getting ready");
  Check(ProgressText(ToState::kCopying, 12, 40) == "Copying saved pages · 12 of 40", "copying");
  Check(ProgressText(ToState::kCopying, 0, 0) == "Getting ready…", "no saved pages: nothing to count");
  for (ToState s : {ToState::kWaiting, ToState::kStaging, ToState::kStaged, ToState::kAccepting, ToState::kAccepted, ToState::kSwapped}) Check(ProgressText(s) == "Moving your Hub…", "moving");
  Check(MayCancel(ToState::kPreparing) && MayCancel(ToState::kCopying) && !MayCancel(ToState::kWaiting) && !MayCancel(ToState::kStaged), "Cancel stays until the freeze starts");
  Check(FailureText("HUB_STOPPED", "Mac mini") == "Mac mini stopped answering. Your Hub did not move.", "A stopped");
  Check(FailureText("MOVE_IN_PROGRESS", "") == "Another computer is becoming your Hub. Try again in a few minutes.", "another move");
  Check(FailureText("ACCOUNT_REFUSED", "") == "Moving your Hub isn’t available right now. Try again later.", "the service refused");
  Check(FailureText("PROFILES_WAITING", "").find("couldn’t all be opened") != std::string::npos, "Profiles that never opened are named as the cause, not a sync that was behind");
  Check(FailureText("target_hosts", "") == "This computer already hosts another account’s Hub.", "target hosts");
  Check(FailureText("NOT_LEVEL", "Mac mini") == "This computer wasn’t up to date with Mac mini. Your Hub did not move. Try again.", "not level");
  Check(FailureText("OFFLINE", "") == "Finishing the move needs the internet. It continues by itself.", "no internet after the freeze");
  Check(BlockerText(Blocker::kCloudMove, "Mac mini") == "Your library is moving to or from Crescent Cloud. Try again once that has finished.", "a Cloud move under way");
  Check(FailureText("HOSTED", "Mac mini") ==
            "Your library has been on Crescent Cloud, so your Hub can’t move straight here. On Mac mini, choose Move to Crescent Cloud. Then, on this computer, choose Move to this " CRESCENT_COMPUTER ".",
        "a library that has been on Crescent Cloud goes by way of it");
  Check(FailureText("HOSTED", "").find("On your Hub, choose Move to Crescent Cloud.") != std::string::npos, "with no name for the Hub");
  Check(FailureText("UNAVAILABLE", "Mac mini") == "This computer couldn’t check your library with Mac mini just now, so your Hub did not move. Try again in a moment.",
        "the library could not be checked");
  Check(kHubRowText == "This computer is your Hub.", "the Hub computer's row");
  Check(kHubNoteText == "To move your Hub, open Crescent Browser on the other computer and choose Settings › Account › Make this computer the Hub.", "its note");
  Check(HubMovingText("MacBook Pro") == "Moving your Hub to MacBook Pro…", "while it moves");
  Check(HubMovedNotice("MacBook Pro") == "Your Hub moved to MacBook Pro. This computer now syncs through it.", "after");
  Check(kHubDidNotMoveNotice == "Your Hub did not move. It is still this computer.", "cancelled");
  Check(crescent::mac_sync::kHubMacSignOutBlockedText == "This computer is your Hub, so it stays signed in: your other devices sync through it. To sign out, first make another computer your Hub in its Settings › Account.", "the sign-out line");
  Check(crescent::mac_sync::MaySignOut(false) && !crescent::mac_sync::MaySignOut(true), "a Hub computer stays signed in; once it is a joined computer it signs out");
  Check(kHubFinishingText == FailureText("OFFLINE", ""), "A and B say the same about finishing");
}

void Folders() {
  Check(StagedHubFolder("abc") == "Crescent Sync.staged-abc", "the staged Hub folder");
  Check(StagedClientFolder("abc").rfind("Crescent Sync Client", 0) != 0, "the staging folder of a client is not a client folder's name");
  Check(RetiredHubFolder("2026-12-07 101500") == "Crescent Retired Hub 2026-12-07 101500", "the retired Hub folder");
}


// The folders a client made for Hub Profiles and had not linked (pending-links.json), the pairs a rejoin kept (relink-profiles.json) and the ones kept apart (kept-apart.json) go with the computer when it
// becomes the Hub, into `Crescent Sync/`, and the first two back into the new client folder when it is demoted. Held folders are lists on the way, never links (mac_sync_policy.h: the invariant). A kept-apart
// folder is not held (owner decision D4) except one that holds a held pair's id. Real files, in a temp dir.
bool Put(const base::FilePath& file, const std::string& text) {
  return base::CreateDirectory(file.DirName()) && base::WriteFile(file, text);
}
// A Profile folder with a Preferences file that holds `id` ("" for none).
bool Profile(const base::FilePath& root, const std::string& folder, const std::string& id) {
  return Put(root.AppendASCII(folder).AppendASCII("Preferences"), id.empty() ? "{}" : "{\"crescent\":{\"profile_id\":\"" + id + "\"}}");
}
void HeldFoldersTravel() {
  using namespace crescent::mac_sync;
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "a temp dir");
  const base::FilePath root = temp.GetPath();
  const std::string r2 = "0f8fad5b-d9cb-469f-a165-70867728950e", r3 = "7c9e6679-7425-40de-944b-e07fc1f90ae7", r4 = "16fd2706-8baf-433b-82eb-8c7fada847da", minted = "aaaaaaaa-1111-4111-8111-aaaaaaaaaaaa";
  Check(std::string(kRetiredClientPrefix) + "20261206-120000" == "Crescent Retired Client 20261206-120000", "the retired client folder's name is the one replica_slots.h makes");
  // B: a joined computer's client folder, set aside by the swap, and the staged Hub.
  const base::FilePath retired = root.AppendASCII("Crescent Retired Client 20261211-100000");
  const base::FilePath staged = root.AppendASCII(StagedHubFolder("m1"));
  const base::FilePath hub = root.AppendASCII("Crescent Sync");
  Check(Put(retired.AppendASCII(kPendingFile), SerializePairs({{"Profile 2", r2}, {"Profile 3", r3}})) &&
            Put(retired.AppendASCII(kRelinkFile), "{\"links\":[{\"folder\":\"Profile 4\",\"remote\":\"" + r4 + "\",\"reads\":3,\"first_seen\":5.0}]}") &&
            Put(retired.AppendASCII(kKeptFile), SerializeFolderList({"Profile 5", "Profile 6"})) && Put(staged.AppendASCII("staged.complete"), "1"),
        "the client folder and the staged Hub are made");
  // The swap's place-the-Hub step carries the lists into the staged folder, before it takes the name.
  Check(CarryToHub(retired, staged, /*linked_folders=*/{"Profile 3"}), "the swap carries the lists");
  const auto in_hub = ReadHeldFolders(staged);
  Check(in_hub && in_hub->pending == std::vector<LinkPair>({{"Profile 2", r2}}), "a pending pair is in the Hub's folder (one whose folder is linked is not held)");
  Check(in_hub && in_hub->relink == std::vector<LinkPair>({{"Profile 4", r4}}), "a pair a rejoin kept is its own list, not merged into the pending one");
  Check(in_hub && in_hub->kept == std::vector<std::string>({"Profile 5", "Profile 6"}), "and so is the kept-apart list");
  Check(in_hub && in_hub->Folders() == std::set<std::string>({"Profile 2", "Profile 4"}), "the Hub's exclusion is the pending and the rejoin folders: a kept-apart folder is collected (D4)");
  Check(in_hub && in_hub->Remotes() == std::set<std::string>({r2, r4}), "and the Hub Profile ids they own");
  Check(CarryToHub(retired, staged, {"Profile 3"}) && ReadHeldFolders(staged) == in_hub, "a repeat of the step (a crash after it) leaves the same");
  Check(base::PathExists(retired.AppendASCII(kPendingFile)) && base::PathExists(retired.AppendASCII(kKeptFile)), "nothing is deleted from the folder set aside");
  Check(MarkHeldCarried(staged) && base::PathExists(staged.AppendASCII(kHeldCarriedMarker)), "the marker says the lists travelled");
  Check(base::Move(staged, hub), "the Hub takes its name");
  // The other computer's client folder holds nothing: nothing is written (no empty file is made).
  const base::FilePath bare = root.AppendASCII("Crescent Retired Client bare");
  Check(base::CreateDirectory(bare) && CarryToHub(bare, root.AppendASCII("Crescent Sync.staged-m2"), {}) && !base::PathExists(root.AppendASCII("Crescent Sync.staged-m2")), "a client folder with no lists carries nothing");
  Check(CarryToHub(root.AppendASCII("Crescent Retired Client absent"), root.AppendASCII("Crescent Sync.staged-m3"), {}) && !base::PathExists(root.AppendASCII("Crescent Sync.staged-m3")), "and no client folder at all is not an error");

  // A damaged list is not guessed at (8): the reader says so (nullopt), whichever list it is, and the move does not go on over it.
  const base::FilePath damaged = root.AppendASCII("Crescent Retired Client damaged");
  Check(Put(damaged.AppendASCII(kPendingFile), "not json {") && Put(damaged.AppendASCII(kKeptFile), SerializeFolderList({"Profile 8"})), "a damaged list is made");
  Check(!ReadHeldFolders(damaged), "a pending list that cannot be parsed is nullopt: the Hub holds back what it does not know");
  const base::FilePath staged_d = root.AppendASCII("Crescent Sync.staged-m4");
  Check(!CarryToHub(damaged, staged_d, {}) && !base::PathExists(staged_d), "and the carry stops there, writing nothing");
  const base::FilePath bad_relink = root.AppendASCII("bad relink"), bad_kept = root.AppendASCII("bad kept"), empty_file = root.AppendASCII("empty file");
  Check(Put(bad_relink.AppendASCII(kRelinkFile), "[1,2]") && Put(bad_kept.AppendASCII(kKeptFile), "{") && Put(empty_file.AppendASCII(kPendingFile), ""), "more damaged lists");
  Check(!ReadHeldFolders(bad_relink) && !ReadHeldFolders(bad_kept) && !ReadHeldFolders(empty_file), "a rejoin list, a kept-apart list and an empty file are each nullopt");
  Check(ReadHeldFolders(root.AppendASCII("no such folder")) == std::optional<HeldFolders>(HeldFolders()), "a folder with no lists holds nothing (and that is known)");

  // A: the demote. The new client folder gets the pairs back as they were; a kept-apart folder the Hub collected is not written back; one that holds a held pair's id is.
  Check(Profile(root, "Profile 5", minted) && Profile(root, "Profile 6", r2), "Profile 5 (kept apart, an id of its own) and Profile 6 (kept apart, holding a held pair's id)");
  const base::FilePath partial = root.AppendASCII(StagedClientFolder("m5") + ".partial");
  Check(CarryToClient(hub, partial, root), "the demote carries the lists back");
  const auto back = ReadHeldFolders(partial);
  Check(back && back->pending == in_hub->pending && back->relink == in_hub->relink, "the new client folder holds the pending pairs as pending and a rejoin's as a rejoin's");
  Check(back && back->kept == std::vector<std::string>({"Profile 6"}), "a kept-apart folder the Hub collected is not written back; the guarded one is");
  const std::set<std::string> guarded = GuardedKeptOnDisk(root, *in_hub);
  Check(guarded == std::set<std::string>({"Profile 6"}), "(that is the folder whose own id is a held pair's)");
  std::set<std::string> held = in_hub->Folders();
  for (const std::string& folder : guarded) held.insert(folder);
  // The folders LinksOfHub looks at: a Profile profiles.json names, one with an id that is live on the Hub (the scan of every folder), and the held ones, which carry a Hub Profile's id in their own pref.
  std::vector<std::string> links;
  for (const std::string& folder : {"Default", "Profile 1", "Profile 2", "Profile 4", "Profile 5", "Profile 6"}) {
    if (MayLinkAtDemotion(folder, held)) links.push_back(folder);
  }
  Check(links == std::vector<std::string>({"Default", "Profile 1", "Profile 5"}), "a pending, a rejoin's or a guarded folder is never made a link; a kept-apart folder the Hub collected is linked like any other");
  Check(!MayLinkAtDemotion("Profile 2", held) && MayLinkAtDemotion("Profile 2", {}), "(and one that nothing holds is linked as before)");
  Check(CarryToClient(hub, partial, root) && ReadHeldFolders(partial) == back, "a repeat leaves the same");
  // A kept-apart folder whose Preferences cannot be told (a damaged file) is held back and goes back to the list; one that is gone is not guarded.
  Check(Put(root.AppendASCII("Profile 12").AppendASCII("Preferences"), "garbage") && GuardedKeptOnDisk(root, HeldFolders{{{"Profile 2", r2}}, {}, {"Profile 12", "Profile 13"}}) == std::set<std::string>({"Profile 12"}),
        "a kept-apart folder whose id cannot be read stays out; one that is gone is nothing to keep out");
  // The lists go on: a computer that becomes the Hub again carries them again.
  const base::FilePath second_hub = root.AppendASCII("Crescent Sync.staged-m6");
  Check(CarryToHub(partial, second_hub, {}) && ReadHeldFolders(second_hub) == back, "and again, a move later");
  Check(Put(second_hub.AppendASCII(kKeptFile), SerializeFolderList({"Profile 9"})) && CarryToHub(partial, second_hub, {}) && ReadHeldFolders(second_hub) &&
            ReadHeldFolders(second_hub)->kept == std::vector<std::string>({"Profile 9", "Profile 6"}),
        "lists already there are merged with, not written over");
}

// A Hub promoted before the lists travelled (the carry at its start, once): its newest retired client folder's pairs that still describe a held folder.
void HeldFoldersBackfill() {
  using namespace crescent::mac_sync;
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "a temp dir for the carry");
  const base::FilePath root = temp.GetPath();
  const base::FilePath hub = root.AppendASCII("Crescent Sync");
  const std::string remote = "0f8fad5b-d9cb-469f-a165-70867728950e", other = "7c9e6679-7425-40de-944b-e07fc1f90ae7", minted = "aaaaaaaa-1111-4111-8111-aaaaaaaaaaaa";
  const base::FilePath newest = root.AppendASCII("Crescent Retired Client 20261211-100000"), older = root.AppendASCII("Crescent Retired Client 20261201-100000");
  Check(Put(newest.AppendASCII(kPendingFile), SerializePairs({{"Profile 2", remote}, {"Profile 3", other}, {"Profile 4", remote}, {"Profile 5", other}, {"Profile 6", other}, {"Profile 7", other}})) &&
            Put(newest.AppendASCII(kRelinkFile), SerializePairs({{"Profile 8", other}})) && Put(newest.AppendASCII(kKeptFile), SerializeFolderList({"Profile 9", "Profile 10"})) &&
            Put(older.AppendASCII(kPendingFile), SerializePairs({{"Profile 11", other}})) && Put(hub.AppendASCII("profiles.json"), "{\"profiles\":{\"" + other + "\":\"Profile 5\"},\"present\":[]}") && Put(hub.AppendASCII(kStagedCompleteFile), "1"),
        "a Hub promoted before this change (its staged folder's mark is there), whose profiles.json names Profile 5 as linked, with two retired client folders");
  Check(Profile(root, "Profile 2", "") && Profile(root, "Profile 3", other) && Profile(root, "Profile 4", minted) && Profile(root, "Profile 5", other) && Profile(root, "Profile 8", "") && Profile(root, "Profile 9", minted) &&
            Profile(root, "Profile 11", ""),
        "the folders: Profile 2 has no id, Profile 3 the pair's own, Profile 4 and 9 a minted one, Profile 5 is linked, Profile 6 and 10 are gone, Profile 7 has no Preferences file");
  Check(base::CreateDirectory(root.AppendASCII("Profile 7")) && !base::DirectoryExists(root.AppendASCII("Profile 6")), "(Profile 7 is a folder with no Preferences file: it claims nothing)");
  Check(CarryFromRetiredClient(root, hub), "the carry is made");
  const auto held = ReadHeldFolders(hub);
  Check(held && held->pending == std::vector<LinkPair>({{"Profile 2", remote}, {"Profile 3", other}, {"Profile 7", other}}),
        "a pair is carried when its folder exists, is not linked, and holds no id or the pair's own");
  Check(held && !held->Folders().contains("Profile 4"), "a folder that already holds ANOTHER (a minted) id is not held by this change: it is left for the repair that comes later");
  Check(held && !held->Folders().contains("Profile 5") && !held->Folders().contains("Profile 6"), "a linked folder and a folder that is gone are not held");
  Check(held && held->relink == std::vector<LinkPair>({{"Profile 8", other}}), "a rejoin's pair is carried as a rejoin's pair");
  Check(held && held->kept == std::vector<std::string>({"Profile 9"}), "a kept-apart folder that exists is carried (its id is not judged: it is collected unless it holds a held pair's)");
  Check(held && !held->Folders().contains("Profile 11"), "only the newest retired client folder is read");
  Check(base::PathExists(hub.AppendASCII(kHeldCarriedMarker)), "a marker is written");
  // Once: a later change of the retired folder is not carried, and the lists are not touched.
  Check(Put(newest.AppendASCII(kPendingFile), SerializePairs({{"Profile 2", remote}, {"Profile 12", other}})) && Profile(root, "Profile 12", "") && CarryFromRetiredClient(root, hub) && ReadHeldFolders(hub) == held,
        "the carry runs once");
  // A Hub that has pending-links.json (the lists travelled with the move) is not carried into, and no marker is made.
  const base::FilePath moved_hub = root.AppendASCII("Crescent Sync moved");
  Check(Put(moved_hub.AppendASCII(kPendingFile), SerializePairs({{"Profile 2", remote}})) && CarryFromRetiredClient(root, moved_hub) && !base::PathExists(moved_hub.AppendASCII(kHeldCarriedMarker)) &&
            ReadHeldFolders(moved_hub)->pending == std::vector<LinkPair>({{"Profile 2", remote}}),
        "a Hub whose lists travelled with the move is left as it is");
  // No Hub here: nothing is made. A Hub with no retired client folder gets the marker only.
  Check(CarryFromRetiredClient(root, root.AppendASCII("Crescent Sync absent")) && !base::PathExists(root.AppendASCII("Crescent Sync absent")), "no Hub folder: nothing is made");
  base::ScopedTempDir fresh;
  Check(fresh.CreateUniqueTempDir() && base::CreateDirectory(fresh.GetPath().AppendASCII("Crescent Sync")) && CarryFromRetiredClient(fresh.GetPath(), fresh.GetPath().AppendASCII("Crescent Sync")) &&
            base::PathExists(fresh.GetPath().AppendASCII("Crescent Sync").AppendASCII(kHeldCarriedMarker)) && !base::PathExists(fresh.GetPath().AppendASCII("Crescent Sync").AppendASCII(kPendingFile)),
        "a Hub that was never a client: the marker only");
  // A damaged set-aside list is skipped (it is old and not worth holding the Hub back), and a pair names no folder outside the user data folder.
  base::ScopedTempDir odd;
  Check(odd.CreateUniqueTempDir() && Put(odd.GetPath().AppendASCII("Crescent Retired Client 1").AppendASCII(kPendingFile), "garbage") &&
            Put(odd.GetPath().AppendASCII("Crescent Sync").AppendASCII(kStagedCompleteFile), "1") && Put(odd.GetPath().AppendASCII("Crescent Sync").AppendASCII("profiles.json"), "{\"profiles\":{}}") &&
            CarryFromRetiredClient(odd.GetPath(), odd.GetPath().AppendASCII("Crescent Sync")) &&
            ReadHeldFolders(odd.GetPath().AppendASCII("Crescent Sync")) && ReadHeldFolders(odd.GetPath().AppendASCII("Crescent Sync"))->empty(),
        "a damaged list in the retired folder holds nothing");
  Check(!IsPlainHeldFolderName("../x") && !IsPlainHeldFolderName("") && !IsPlainHeldFolderName("..") && !IsPlainHeldFolderName("a/b") && IsPlainHeldFolderName("Profile 3"), "a folder name that is not plain is never joined to the user data folder");
}

// The carry's judgement: it runs only on a Hub that came from a promotion and whose profiles.json was read AND understood; nothing it cannot judge is guessed, and nothing set aside holds it back.
void HeldFoldersCarryJudged() {
  using namespace crescent::mac_sync;
  const std::string remote = "0f8fad5b-d9cb-469f-a165-70867728950e";
  const std::string whole_profiles = "{\"profiles\":{},\"present\":[]}";
  // One computer: a retired client folder with a pending pair for "Profile 2" (a folder with no id), and a Hub folder as `profiles` (nullptr: no profiles.json) and `promoted` say.
  const auto make = [&](base::ScopedTempDir* temp, const char* profiles, bool promoted) {
    const base::FilePath root = temp->GetPath();
    const base::FilePath hub = root.AppendASCII("Crescent Sync");
    bool ok = Put(root.AppendASCII("Crescent Retired Client 20261211-100000").AppendASCII(kPendingFile), SerializePairs({{"Profile 2", remote}})) && Profile(root, "Profile 2", "") && base::CreateDirectory(hub);
    if (profiles) ok = ok && Put(hub.AppendASCII("profiles.json"), profiles);
    if (promoted) ok = ok && Put(hub.AppendASCII(kStagedCompleteFile), "1");
    return ok;
  };
  const auto nothing_written = [](const base::FilePath& hub) { return !base::PathExists(hub.AppendASCII(kHeldCarriedMarker)) && !base::PathExists(hub.AppendASCII(kPendingFile)); };
  Check(std::string(kStagedCompleteFile) == "staged.complete" && std::string(kLinkedProfilesFile) == "profiles.json", "the file names are the ones staging and the Hub write (hub_move.cc, phone_sync.cc)");
  // A promoted Hub whose profiles.json is not there, or is damaged: no carry, no marker, tried again.
  for (const char* text : {static_cast<const char*>(nullptr), "garbage", "[]", "{}", "{\"profiles\":5}", ""}) {
    base::ScopedTempDir temp;
    Check(temp.CreateUniqueTempDir() && make(&temp, text, /*promoted=*/true), "a promoted Hub whose profiles.json is missing or damaged");
    const base::FilePath hub = temp.GetPath().AppendASCII("Crescent Sync");
    Check(!CarryFromRetiredClient(temp.GetPath(), hub) && nothing_written(hub), std::string("no carry and no marker when profiles.json is missing or damaged: ") + (text ? text : "(missing)"));
    // ...and once it can be read the carry is made, once.
    Check(Put(hub.AppendASCII("profiles.json"), whole_profiles) && CarryFromRetiredClient(temp.GetPath(), hub) && ReadHeldFolders(hub) && ReadHeldFolders(hub)->pending == std::vector<LinkPair>({{"Profile 2", remote}}) &&
              base::PathExists(hub.AppendASCII(kHeldCarriedMarker)),
          "and it is made, with the marker, when profiles.json can be read");
  }
  // A Hub that was not promoted never carries, even with a retired client folder and a profiles.json; it gets the marker so that it does not look again.
  {
    base::ScopedTempDir temp;
    Check(temp.CreateUniqueTempDir() && make(&temp, whole_profiles.c_str(), /*promoted=*/false), "a Hub that was set up here");
    const base::FilePath hub = temp.GetPath().AppendASCII("Crescent Sync");
    Check(CarryFromRetiredClient(temp.GetPath(), hub) && base::PathExists(hub.AppendASCII(kHeldCarriedMarker)) && !base::PathExists(hub.AppendASCII(kPendingFile)), "a Hub that did not come from a promotion carries nothing, and the marker says so");
    Check(Put(hub.AppendASCII(kStagedCompleteFile), "1") && CarryFromRetiredClient(temp.GetPath(), hub) && !base::PathExists(hub.AppendASCII(kPendingFile)), "and the marker keeps it from looking again");
  }
  // A candidate folder whose Preferences are there and cannot be read or parsed is HELD (it is not linked); a damaged or unreadable set-aside list is skipped and holds nothing back.
  {
    base::ScopedTempDir temp;
    Check(temp.CreateUniqueTempDir() && make(&temp, whole_profiles.c_str(), true) && Put(temp.GetPath().AppendASCII("Profile 2").AppendASCII("Preferences"), "garbage {"), "a candidate folder with damaged Preferences");
    const base::FilePath hub = temp.GetPath().AppendASCII("Crescent Sync");
    Check(CarryFromRetiredClient(temp.GetPath(), hub) && ReadHeldFolders(hub) && ReadHeldFolders(hub)->pending == std::vector<LinkPair>({{"Profile 2", remote}}) && base::PathExists(hub.AppendASCII(kHeldCarriedMarker)),
          "an id that cannot be parsed holds the pair, and the carry finishes");
    Check(!ProfileIdOnDisk(temp.GetPath(), "Profile 2"), "(that folder's id really is not readable)");
  }
  {
    base::ScopedTempDir temp;
    Check(temp.CreateUniqueTempDir() && make(&temp, whole_profiles.c_str(), true), "a promoted Hub");
    const base::FilePath hub = temp.GetPath().AppendASCII("Crescent Sync");
    const base::FilePath retired = temp.GetPath().AppendASCII("Crescent Retired Client 20261211-100000");
    // The relink list is a folder where a file should be: it cannot be read.
    Check(base::CreateDirectory(retired.AppendASCII(kRelinkFile)) && base::CreateDirectory(retired.AppendASCII(kKeptFile)), "set-aside lists that cannot be read");
    Check(CarryFromRetiredClient(temp.GetPath(), hub) && base::PathExists(hub.AppendASCII(kHeldCarriedMarker)), "an unreadable set-aside list is skipped and does not block the carry");
    const auto held = ReadHeldFolders(hub);
    Check(held && held->pending == std::vector<LinkPair>({{"Profile 2", remote}}) && held->relink.empty() && held->kept.empty(), "and what could be read is carried");
  }
  // The pending list in the Hub's own folder that cannot be read still stops the carry (those are the Hub's own files: nothing is merged on a guess).
  {
    base::ScopedTempDir temp;
    Check(temp.CreateUniqueTempDir() && make(&temp, whole_profiles.c_str(), true), "a promoted Hub");
    const base::FilePath hub = temp.GetPath().AppendASCII("Crescent Sync");
    Check(Put(hub.AppendASCII(kRelinkFile), "garbage") && !CarryFromRetiredClient(temp.GetPath(), hub) && !base::PathExists(hub.AppendASCII(kHeldCarriedMarker)), "a damaged list of the Hub's own is not written over, and no marker is made");
  }
}

// The Hub's repair of an empty minted copy, run twice: the second run finds it finished, and a crash after the library is written resumes at the record.
void HubLinkRepeats() {
  using crescent::hub_link::Action;
  using crescent::hub_link::Advance;
  using crescent::hub_link::Begin;
  using crescent::hub_link::Job;
  using crescent::hub_link::Next;
  using crescent::hub_link::Phase;
  using crescent::hub_link::State;
  const char* x = "6890ddc9-1111-4111-8111-111111111111";
  const char* m = "553df126-2222-4222-8222-222222222222";
  crescent::hub_link::Facts facts;
  facts.folder_exists = facts.id_known = facts.pins_known = facts.remote_live = facts.minted_untouched = facts.collected = true;
  facts.current_id = m;
  const std::optional<Job> started = Begin({ "Profile 2", x, m }, facts, State());
  Check(started.has_value(), "a repair starts");
  if (!started) return;
  Job job = *started;
  State state;
  for (int i = 0; i < 10 && Next(job, true, true) != Action::kNone; ++i) {
    job = Advance(job, Next(job, true, true), true, true);
    state.jobs = {job};
  }
  Check(job.phase == Phase::kMintedForgotten && Next(job, true, true) == Action::kNone, "one run finishes, at the final phase: the record forgot the minted id");
  Check(Next(job, true, true) == Action::kNone, "a second run does nothing");
  Check(!Begin({ "Profile 2", x, m }, facts, state), "a finished repair is not started again");
  Job midway = *started;
  midway.phase = Phase::kWritten;
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir() && crescent::hub_link::WriteState(temp.GetPath(), State{{midway}}) && crescent::hub_link::ReadState(temp.GetPath())->jobs[0].phase == Phase::kWritten &&
            Next(crescent::hub_link::ReadState(temp.GetPath())->jobs[0], true, true) == Action::kSeed,
        "a crash after the library resumes at the record, and writing the state again is the same step");
  Check(crescent::hub_link::WriteState(temp.GetPath(), State{{midway}}) && crescent::hub_link::ReadState(temp.GetPath())->jobs[0] == midway, "a repeated write leaves the same state");
}

}  // namespace

int main() {
  States();
  AOldHub();
  BNewHub();
  NeverTwoHubs();
  Swap();
  Demote();
  Blockers();
  Profiles();
  Words();
  Folders();
  HeldFoldersTravel();
  HeldFoldersBackfill();
  HeldFoldersCarryJudged();
  HubLinkRepeats();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
