// Copyright 2026 Crescent Authors. MIT License.
// The Mac side's rules of the move of the whole Hub to Crescent Cloud and back (hosted_move_policy.h), including the demote and the swap with a crash after every step.
// The block between the markers also builds outside Chromium (tools/check-policy-smokes.sh).
#include <stdio.h>

#include <algorithm>
#include <string>
#include <vector>

#include "crescent/hosted_move_policy.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// BEGIN hosted-move-smoke
using crescent::hosted_move::Answer;
using crescent::hosted_move::HomeStep;
using crescent::hosted_move::Next;
using crescent::hosted_move::Refusal;
using crescent::hosted_move::StartFacts;
namespace hm = crescent::hosted_move;
namespace hub = crescent::hub_move;

Answer At(const std::string& direction, const std::string& state, bool applied = false, const std::string& problem = "") {
  Answer a;
  a.direction = direction;
  a.state = state;
  a.applied = applied;
  a.problem = problem;
  return a;
}

void HostedWhatNext() {
  Check(hm::NextFor(At("", "idle"), false) == Next::kNone, "no move");
  for (const char* state : {"starting", "preparing", "copying", "switching", "checking", "cancelling"}) {
    Check(hm::NextFor(At("upload", state), false) == Next::kStep, std::string("steps on: ") + state);
    Check(!hm::MoveSettled(At("upload", state), false), std::string("is kept: ") + state);
  }
  Check(hm::NextFor(At("upload", "finishing", true), false) == Next::kTakeRole, "takes the role as soon as the vault is there");
  Check(hm::NextFor(At("upload", "finishing", true), true) == Next::kStep, "steps on once the role is taken");
  Check(hm::NextFor(At("home", "done", true), false) == Next::kTakeRole, "a move that is done with the role not taken takes it");
  Check(hm::NextFor(At("home", "done", true), true) == Next::kRest, "done and taken: rests");
  Check(!hm::MoveSettled(At("home", "done", true), false), "done with the role not taken is not settled");
  Check(hm::MoveSettled(At("home", "done", true), true), "done with the role taken is settled");
  Check(hm::FreeBytes(9, 5) == 9 && hm::FreeBytes(0, 5) == 5 && hm::FreeBytes(-1, 5) == 5, "the figure for kept things, else the plain one");
  Check(hm::FreeBytes(0, 0) == 0 && hm::FreeBytes(-1, 0) == 0, "a full disk is full, not unknown");
  Check(hm::FreeBytes(-1, -1) == -1 && hm::FreeBytes(0, -1) == -1, "a volume that does not say is unknown");
  Check(hm::ShownState(At("home", "done", true), false) == "finishing" && hm::ShownState(At("home", "done", true), true) == "done", "not told as done before this computer has its new role");
  Check(hm::ShownState(At("upload", "copying"), false) == "copying" && hm::ShownState(At("upload", "cancelled"), false) == "cancelled", "otherwise the driver's state is told");
  Check(hm::MoveSettled(At("upload", "cancelled"), false) && hm::MoveSettled(At("upload", "failed"), false), "a move that did not happen is settled");
  Check(hm::StepDelayMs(0) == 20 && hm::StepDelayMs(1500) == 1500 && hm::StepDelayMs(int64_t{1} << 40) == 3600 * 1000, "never busy, never more than an hour");
}

void HostedHolds() {
  // An upload: from before the freeze until the Hub serves again or has been left.
  Check(!hm::HoldHubRounds(At("upload", "starting"), false, false), "booking holds nothing");
  Check(hm::HoldHubRounds(At("upload", "preparing"), false, false), "the freeze is inside preparing: held before it");
  Check(!hm::HoldHubRounds(At("upload", "copying"), false, false), "a Hub that serves is not held");
  for (const char* state : {"copying", "switching", "checking", "cancelling", "finishing"}) {
    Check(hm::HoldHubRounds(At("upload", state), true, false), std::string("a fenced Hub is held: ") + state);
  }
  Check(!hm::HoldHubRounds(At("upload", "finishing", false, "offline"), false, false), "a Hub that serves again is not held while a service is told");
  Check(hm::HoldHubRounds(At("upload", "finishing", true), false, false), "moved and not yet demoted: held");
  Check(hm::HoldHubRounds(At("upload", "done", true), false, false), "done and not yet demoted: held");
  Check(!hm::HoldHubRounds(At("upload", "done", true), false, true), "demoted: nothing to hold");
  Check(!hm::HoldHubRounds(At("upload", "cancelled"), false, false) && !hm::HoldHubRounds(At("upload", "failed"), true, false), "a move that is over holds nothing");
  Check(!hm::HoldHubRounds(At("home", "switching"), true, false), "the Hub rule is for an upload");
  const Answer strangers = At("upload", "failed", false, "notFounder");
  Check(hm::MoveSettled(strangers, false) && !hm::HoldHubRounds(strangers, false, false) && hm::ShownState(strangers, false) == "failed",
        "an upload the service does not take for the account's is over, told as it is, and holds nothing");

  // A move home: from the switch until this computer is the Hub.
  for (const char* state : {"starting", "preparing", "copying", "kit", "cancelling"}) {
    Check(!hm::HoldReplicaRounds(At("home", state), false), std::string("sync goes on: ") + state);
  }
  Check(hm::HoldReplicaRounds(At("home", "switching"), false), "held from the pause on");
  Check(hm::HoldReplicaRounds(At("home", "checking"), false), "held while the answer to the switch is unknown");
  Check(hm::HoldReplicaRounds(At("home", "finishing"), false), "held while the copy is opened and staged");
  Check(hm::HoldReplicaRounds(At("home", "finishing", false, "store"), false), "held while a store of this computer fails");
  Check(!hm::HoldReplicaRounds(At("home", "finishing", false, "offline"), false), "a move that did not happen does not hold sync while it is offline");
  Check(!hm::HoldReplicaRounds(At("home", "finishing", false, "account"), false), "nor while signed out");
  Check(hm::HoldReplicaRounds(At("home", "finishing", true, "offline"), false), "a move that happened holds until the swap, offline or not");
  Check(hm::HoldReplicaRounds(At("home", "done", true), false), "done and not yet swapped: held");
  Check(!hm::HoldReplicaRounds(At("home", "done", true), true), "swapped: nothing to hold");
  Check(!hm::HoldReplicaRounds(At("upload", "switching"), false), "the replica rule is for a move home");
}

void HostedAccountPick() {
  Check(hm::PickAccount({}, "") == "" && hm::PickAccount({}, "a") == "", "nobody signed in");
  Check(hm::PickAccount({"a"}, "") == "a", "the one account");
  Check(hm::PickAccount({"a", "a"}, "") == "a", "two Profiles of one account");
  Check(hm::PickAccount({"a", "b"}, "") == "", "two accounts and no move: none");
  Check(hm::PickAccount({"b", "a"}, "a") == "a", "the move's account, though its Profile is not the first");
  Check(hm::PickAccount({"b"}, "a") == "b", "another account: the driver is made for it and asks the accounts service nothing");
  Check(hm::PickAccount({"", "a"}, "") == "" && hm::PickAccount({""}, "") == "", "a session with no account id is no account");
}

void HostedStartRules() {
  StartFacts up{.upload = true, .one_account = true, .hosts_hub = true, .hub_running = true};
  Check(hm::MayStart(up) == Refusal::kNone, "an upload from the Hub");
  StartFacts home{.one_account = true, .cloud_computer = true};
  Check(hm::MayStart(home) == Refusal::kNone, "a move home from a Cloud computer");
  StartFacts f = up;
  f.hub_move = true;
  Check(hm::MayStart(f) == Refusal::kHubMove, "not while the Hub moves between computers");
  f = home;
  f.hub_move = true;
  Check(hm::MayStart(f) == Refusal::kHubMove, "nor home");
  f = up;
  f.move_kept = true;
  Check(hm::MayStart(f) == Refusal::kMoveKept, "one move at a time");
  f = up;
  f.one_account = false;
  Check(hm::MayStart(f) == Refusal::kSignedOut, "a move is an account's");
  f = up;
  f.hosts_hub = false;
  Check(hm::MayStart(f) == Refusal::kNotHub, "only the Hub computer uploads");
  f = up;
  f.hub_running = false;
  Check(hm::MayStart(f) == Refusal::kHubNotRunning, "with its Hub running");
  f = home;
  f.cloud_computer = false;
  Check(hm::MayStart(f) == Refusal::kNotCloudComputer, "only a Cloud computer takes the library home");
  f = home;
  f.hosts_hub = true;
  Check(hm::MayStart(f) == Refusal::kNotCloudComputer, "a Hub computer has nothing to take home");
}

// ---- The demote after an upload, with a crash after every step ----
struct Demoted {
  hub::DemoteDisk disk;
  bool partial = true;  // the replica the driver staged, not yet a whole client folder
  std::vector<int> done;
};
void DoDemote(hub::DemoteStep step, Demoted* d, bool* stopped) {
  d->done.push_back(static_cast<int>(step));
  if (step == hub::DemoteStep::kStageClient) {
    Check(d->partial, "the staged replica is there to be finished");
    d->partial = false;
  }
  hub::ApplyDemoteStep(step, &d->disk, stopped);
}
void HostedDemoteCrashes() {
  for (int crash_after = 0; crash_after <= 8; ++crash_after) {
    Demoted d;
    d.disk.hub_folder = true;
    bool stopped = false;
    for (int i = 0; i < 32; ++i) {
      const hub::DemoteStep step = hub::NextDemoteStep(d.disk, stopped);
      if (step == hub::DemoteStep::kDone) break;
      DoDemote(step, &d, &stopped);
      // Nothing is ever only half somewhere: the Hub's files and the replica's are both on disk after every step.
      Check(d.disk.hub_folder || d.disk.retired_hub, "the old Hub is kept");
      Check(d.partial || d.disk.staging_folder || d.disk.client_folder, "the replica is kept");
      if (d.disk.hub_folder == false) Check(d.disk.client_folder && d.disk.slot, "the Hub goes aside only once the replica is in place");
      if (static_cast<int>(d.done.size()) == crash_after) stopped = false;  // the browser starts again: nothing in memory
    }
    const std::string name = "demote, crash after step " + std::to_string(crash_after);
    Check(d.disk.client_folder && d.disk.retired_hub && d.disk.slot && d.disk.owner_cleared && d.disk.vpn_cleared && !d.disk.hub_folder && !d.disk.staging_folder, name);
    Check(std::count(d.done.begin(), d.done.end(), static_cast<int>(hub::DemoteStep::kStageClient)) == 1, name + ": the client folder is made once");
  }
}

// ---- The swap after a move home, with a crash after every step ----
struct Swapped {
  hub::SwapDisk disk;
  bool records = false;
  std::vector<int> done;
};
void HostedSwapCrashes() {
  for (bool stale : {false, true}) {
    for (int crash_after = 0; crash_after <= 10; ++crash_after) {
      Swapped s;
      s.disk.client_folder = true;
      s.disk.slot = true;
      s.disk.staged_folder = true;
      s.disk.hub_folder = stale;   // something is left under the Hub's name, with stores of its own
      s.disk.hub_stores = stale;
      bool closed = false;
      for (int i = 0; i < 32; ++i) {
        const hm::HomePlan plan = hm::NextHomeStep(s.disk, s.records, closed);
        if (plan.step == HomeStep::kDone) break;
        if (plan.step == HomeStep::kWriteRecords) {
          Check(s.disk.client_folder, "the records are written while the replica's folder is still there");
          s.records = true;
          s.done.push_back(-1);
        } else {
          if (plan.swap == hub::SwapStep::kPlaceHub) Check(s.records, "the staged Hub takes its place only with its records");
          if (plan.swap == hub::SwapStep::kSetStaleAside) Check(stale, "only a leftover is set aside");
          hub::ApplySwapStep(plan.swap, &s.disk, &closed);
          s.done.push_back(static_cast<int>(plan.swap));
        }
        Check(s.disk.client_folder || s.disk.retired_client, "the old replica is kept");
        Check(s.disk.staged_folder || s.disk.hub_folder, "the new Hub is kept");
        if (static_cast<int>(s.done.size()) == crash_after) closed = false;
      }
      const std::string name = std::string("swap, ") + (stale ? "with a leftover, " : "") + "crash after step " + std::to_string(crash_after);
      Check(s.disk.hub_folder && s.disk.hub_stores && !s.disk.staged_folder && s.disk.enabled_mark && s.disk.owner_set && s.disk.vpn_cleared && s.disk.retired_client && !s.disk.slot, name);
      Check(std::count(s.done.begin(), s.done.end(), static_cast<int>(hub::SwapStep::kPlaceHub)) == 1, name + ": placed once");
      Check(std::count(s.done.begin(), s.done.end(), static_cast<int>(hub::SwapStep::kSetStaleAside)) == (stale ? 1 : 0), name + ": set aside once when there was something");
    }
  }
}

void HostedQaLines() {
  using C = hm::QaCommand;
  Check(hm::ParseQa("upload\n") == std::vector<C>{C::kUpload}, "one line");
  Check(hm::ParseQa(" home \r\ncancel\nretry\nkitsaved\ndismiss") == std::vector<C>({C::kHome, C::kCancel, C::kRetry, C::kKitSaved, C::kDismiss}), "several, trimmed");
  Check(hm::ParseQa("uploads\nno\n\n").empty(), "only whole words");
}
// END hosted-move-smoke

}  // namespace

int main() {
  HostedWhatNext();
  HostedHolds();
  HostedAccountPick();
  HostedStartRules();
  HostedDemoteCrashes();
  HostedSwapCrashes();
  HostedQaLines();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
