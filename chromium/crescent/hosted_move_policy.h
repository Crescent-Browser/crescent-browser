// Copyright 2026 Crescent Authors. MIT License.
// Moving the whole Hub to Crescent Cloud and back, the Mac's side (native/core/sync/README.md; hosted_move.h). The move itself is the core's driver (hosting_move.h); these are the
// decisions the browser makes around it: what stands still so that no edit is lost, which account the driver is made for, when this computer takes up its new role, and the steps on
// disk that do it. No Chromium types, so that hosted_move_smoke checks them without a browser.
#ifndef CRESCENT_HOSTED_MOVE_POLICY_H_
#define CRESCENT_HOSTED_MOVE_POLICY_H_

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "crescent/hub_move_policy.h"

namespace crescent::hosted_move {

// ---- What the driver answered (HostingMove::Status and Step) ----
struct Answer {
  std::string state = "idle";  // idle, starting, preparing, copying, kit, switching, checking, finishing, cancelling, done, cancelled, failed
  std::string direction;       // "upload" or "home"; "" when there is no move
  std::string problem;         // "" when nothing is wrong
  std::string move_id;
  bool applied = false;        // the vault is at the other place and this computer's stores for it are complete
  bool can_cancel = false;
  int64_t next_delay_ms = 0;
  int64_t files_done = 0, files_total = 0, bytes_done = 0, bytes_total = 0;
  int64_t need_bytes = 0, free_bytes = -1;  // with the problem "disk"
};

inline bool Over(std::string_view state) { return state == "done" || state == "cancelled" || state == "failed"; }
inline bool UnderWay(std::string_view state) { return state != "idle" && !Over(state); }

// What the service does with an answer.
enum class Next {
  kNone,      // no move
  kStep,      // step again after the delay
  kTakeRole,  // the vault is at the other place: this computer takes up its new role, then steps on
  kRest,      // the move is over and is kept until the person dismisses it
};
inline Next NextFor(const Answer& a, bool role_taken) {
  if (a.state == "idle") return Next::kNone;
  if (a.applied && !role_taken) return Next::kTakeRole;
  if (Over(a.state)) return Next::kRest;
  return Next::kStep;
}

// Free space from the two figures macOS gives, -1 for one it does not give. The one for things a person wants kept reads 0 on volumes that do not report it, so the
// plain one is asked there. A plain 0 is a full disk, which is not the same as unknown: unknown does not stop a move.
inline int64_t FreeBytes(int64_t important, int64_t plain) { return important > 0 ? important : plain >= 0 ? plain : -1; }

// The state a screen is told. A move the driver calls over is still "finishing" here while this computer has its new role to take up.
inline std::string ShownState(const Answer& a, bool role_taken) { return a.applied && !role_taken && Over(a.state) ? "finishing" : a.state; }

// Nothing of the move is left for the browser to do: its own record goes, and with it what it holds back. The driver keeps the answer until it is dismissed.
inline bool MoveSettled(const Answer& a, bool role_taken) {
  if (a.state == "idle") return true;
  return Over(a.state) && (!a.applied || role_taken);
}

// The wait before the next step: the driver's, never a busy loop and never more than an hour.
inline int64_t StepDelayMs(int64_t next_delay_ms) { return std::clamp<int64_t>(next_delay_ms, 20, 3600 * 1000); }

// ---- What stands still, so that no edit of this computer is lost ----

// A step that only waits for a service or for the account: nothing on this computer is half way through.
inline bool WaitsForService(std::string_view problem) { return problem == "offline" || problem == "unconfirmed" || problem == "account"; }

// An upload: this computer's browser stops writing its Hub from before the Hub may freeze until the Hub serves again or has been left. What the person changes meanwhile stays in the
// browser, which has not been told otherwise, and is sent afterwards. `hub_fenced`: the Hub refuses writes (hostingStatus).
inline bool HoldHubRounds(const Answer& a, bool hub_fenced, bool role_taken) {
  if (role_taken || a.direction != "upload") return false;
  if (a.applied) return true;
  if (!UnderWay(a.state)) return false;
  return a.state == "preparing" || hub_fenced;
}

// A move home: what the replica has queued is copied into the new Hub once, so the replica takes nothing new from the switch on, until this computer is the Hub or the move is known not
// to have happened.
inline bool HoldReplicaRounds(const Answer& a, bool role_taken) {
  if (role_taken || a.direction != "home") return false;
  if (a.applied) return true;
  if (a.state == "switching" || a.state == "checking") return true;
  return a.state == "finishing" && !WaitsForService(a.problem);
}

// ---- Who the driver is made for ----

// The move's own account when some Profile is signed in to it, else the one account every signed-in Profile shares, else none. A driver made for no account asks the accounts service
// nothing and only applies what the sync service proves (hosting_move.h).
inline std::string PickAccount(const std::vector<std::string>& signed_in, std::string_view move_account) {
  if (!move_account.empty() && std::find(signed_in.begin(), signed_in.end(), move_account) != signed_in.end()) return std::string(move_account);
  if (signed_in.empty() || signed_in.front().empty()) return std::string();
  for (const std::string& id : signed_in) {
    if (id != signed_in.front()) return std::string();
  }
  return signed_in.front();
}

// ---- May a move start ----
enum class Refusal {
  kNone,
  kSignedOut,        // no one account is signed in on this computer
  kHubMove,          // a move of the Hub between two computers is under way here
  kMoveKept,         // a move to or from Crescent Cloud is kept already
  kNotHub,           // an upload, and this computer does not host this account's Hub
  kHubNotRunning,    // an upload, and the Hub is not running
  kNotCloudComputer, // a move home, and this computer is not joined to Crescent Cloud
};
struct StartFacts {
  bool upload = false;
  bool one_account = false;
  bool hub_move = false;
  bool move_kept = false;
  bool hosts_hub = false;       // this computer hosts the signed-in account's Hub
  bool hub_running = false;
  bool cloud_computer = false;  // this computer is joined to the account's library on Crescent Cloud
};
inline Refusal MayStart(const StartFacts& f) {
  if (f.move_kept) return Refusal::kMoveKept;
  if (f.hub_move) return Refusal::kHubMove;
  if (!f.one_account) return Refusal::kSignedOut;
  if (f.upload) {
    if (!f.hosts_hub) return Refusal::kNotHub;
    return f.hub_running ? Refusal::kNone : Refusal::kHubNotRunning;
  }
  return f.cloud_computer && !f.hosts_hub ? Refusal::kNone : Refusal::kNotCloudComputer;
}
inline std::string_view RefusalName(Refusal r) {
  switch (r) {
    case Refusal::kNone: return "";
    case Refusal::kSignedOut: return "account";
    case Refusal::kHubMove: return "hubMove";
    case Refusal::kMoveKept: return "moveKept";
    case Refusal::kNotHub: return "notHub";
    case Refusal::kHubNotRunning: return "hubNotRunning";
    case Refusal::kNotCloudComputer: return "notCloud";
  }
  return "";
}

// ---- The new role ----
// After an upload this computer is demoted with the steps of the move between computers (hub_move_policy.h: NextDemoteStep), after a move home it is swapped with its steps
// (NextSwapStep). Both are read from the disk after every step, so a crash repeats at most the step it cut.
//
// What differs from that move: before the swap the staged Hub folder gets the small records a Hub keeps (the Profile links, what each device called itself, the deleted Profiles, the port),
// and whatever `Crescent Sync/` holds by then is not the Hub this computer is becoming, so it is set aside whole.
enum class HomeStep { kWriteRecords, kSwap, kDone };
struct HomePlan {
  HomeStep step = HomeStep::kDone;
  hub_move::SwapStep swap = hub_move::SwapStep::kDone;  // with kSwap
};
inline HomePlan NextHomeStep(hub_move::SwapDisk disk, bool records_written, bool replica_closed) {
  HomePlan plan;
  if (disk.staged_folder && !records_written) {
    plan.step = HomeStep::kWriteRecords;
    return plan;
  }
  if (disk.staged_folder && disk.hub_folder) {
    disk.hub_stores = false;
    disk.stale_aside = false;  // (a taken aside name gets another: never written over)
  }
  plan.swap = hub_move::NextSwapStep(disk, replica_closed);
  plan.step = plan.swap == hub_move::SwapStep::kDone ? HomeStep::kDone : HomeStep::kSwap;
  return plan;
}

// ---- The QA file (hosted_move.cc; never in a released build) ----
enum class QaCommand { kUpload, kHome, kCancel, kRetry, kKitSaved, kDismiss };
inline std::vector<QaCommand> ParseQa(std::string_view text) {
  std::vector<QaCommand> commands;
  while (!text.empty()) {
    const size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
    if (line == "upload") commands.push_back(QaCommand::kUpload);
    else if (line == "home") commands.push_back(QaCommand::kHome);
    else if (line == "cancel") commands.push_back(QaCommand::kCancel);
    else if (line == "retry") commands.push_back(QaCommand::kRetry);
    else if (line == "kitsaved") commands.push_back(QaCommand::kKitSaved);
    else if (line == "dismiss") commands.push_back(QaCommand::kDismiss);
  }
  return commands;
}

}  // namespace crescent::hosted_move

#endif  // CRESCENT_HOSTED_MOVE_POLICY_H_
