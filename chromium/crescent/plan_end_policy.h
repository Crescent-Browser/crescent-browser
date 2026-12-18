// Copyright 2026 Crescent Authors. MIT License.
// When a Crescent Cloud plan ends, the library moves to one of the person's computers. The account service decides which computer, when, and what each computer should do, and says it in one
// status (GET /api/plan-end). These are the Mac's rules for its side of that conversation: what it reports of itself, what it does about an answer, what it makes of how a move ended, and what
// the screens are told. No Chromium types, so that plan_end_smoke checks them without a browser; plan_end_engine.h runs them.
//
// The rule that holds the others together: a computer acts on the status's `action` and `block`, never on its `phase`.
#ifndef CRESCENT_PLAN_END_POLICY_H_
#define CRESCENT_PLAN_END_POLICY_H_

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/hosting_disk.h"

namespace crescent::plan_end {

// ---- The status, as the account service says it ----
struct Computer {
  std::string id, name, platform;
  int64_t last_seen_at = 0;
  bool syncs_with_cloud = false;
  bool eligible = false;  // it may be chosen to take the library
  bool operator==(const Computer&) const = default;
};
struct Target {
  std::string id, name, platform, chosen_by;  // id "" when the chosen computer is no longer signed in
  int64_t chosen_at = 0;
  bool signed_in = false;
  bool operator==(const Target&) const = default;
};
struct Moving {
  std::string computer;   // an id, "" when the service does not know it
  std::string direction;  // "to-personal" or "to-cloud"
  bool automatic = false;
  bool pending = false;   // booked, nothing moving yet
  bool stopping = false;  // the service asked for it to be closed
  std::string conflict;
  bool operator==(const Moving&) const = default;
};
struct MovedTo {
  std::string id, name;
  int64_t at = 0;
  bool operator==(const MovedTo&) const = default;
};
struct HubComputer {
  std::string id, name;
  bool operator==(const HubComputer&) const = default;
};
struct Size {
  int64_t bytes = 0, need_bytes = 0, at = 0;
  bool operator==(const Size&) const = default;
};
struct Problem {
  std::string reason, computer_id, computer_name, platform;
  int64_t need_bytes = 0, free_bytes = 0, at = 0;
  bool later = false;
  bool operator==(const Problem&) const = default;
};
struct Status {
  std::string phase = "none";
  std::string reason;  // "cancel", "lapse" or ""
  bool hosted = false;
  int64_t ends_at = 0, delete_at = 0;  // milliseconds, 0 for none
  int64_t choice_version = 0;
  std::optional<Target> target;
  std::optional<Moving> moving;
  std::optional<MovedTo> moved_to;
  std::optional<HubComputer> hub;
  std::optional<Size> size;
  std::optional<Problem> problem;
  std::vector<Computer> computers;
  std::string suggested, retirement_conflict;
  std::string this_computer;  // "" when the service does not know this one
  std::string action = "none";
  bool block = false;
  bool can_claim = false;
  bool computer_session_required = false;  // the session is not a computer's: the answer is a phone's
  bool operator==(const Status&) const = default;
};

// ---- Facts about this computer ----

// The move to or from Crescent Cloud that HostedMove keeps (hosted_move.h).
struct MoveHere {
  bool kept = false;       // one is kept and not finished with: a second is refused
  std::string id;          // which move the record is of, "" when there is none for this account
  std::string direction;   // "upload" or "home", "" when there is none for this account
  std::string state = "idle";
  std::string problem;
  bool can_cancel = false;
  int64_t need_bytes = 0, free_bytes = -1;  // with the problem "disk"
};
inline bool Over(std::string_view state) { return state == "done" || state == "cancelled" || state == "failed"; }

struct Here {
  bool hub_move = false;        // a move of the Hub between two computers is under way here
  bool cloud_computer = false;  // joined to this account's library on Crescent Cloud
  std::string open_vault;       // that library's id, "" while its pairing is not open
  bool hosts_hub = false;       // this computer hosts this account's Hub
  bool hub_running = false;
  bool plan_inactive = false;   // the sync service says the plan is not active
  MoveHere move;
  std::string name;             // what this Mac is called, already clean; "" while it is not known yet
};

// ---- What is kept on disk, per account ----

// The move by itself waits for the person: what stopped it, in which direction, and which choice of computer was behind it.
struct Hold {
  std::string code, direction;  // direction "" when nothing is held
  int64_t chosen_at = 0;
};
struct Memory {
  std::string status;      // the last answer read, as it came
  std::string vault;       // the library's id on Crescent Cloud last seen here
  std::string wish;        // "cancel": the plan is to be cancelled once the library is on this computer
  Hold hold;
  std::string watching;    // the move seen under way, whose end is still to be acted on
  std::string our_cancel;  // why this object cancelled that move ("stopping", "later"): not the person's cancel
};

// ---- What this computer says about itself ----

struct VaultReport {
  bool send = false;  // false: it is not known yet, and nothing is better than a wrong answer (a report without the library stops a move home)
  std::string vault;  // "" for none
};
// The library on Crescent Cloud this computer syncs with. While a move home is kept here the library is still reported: the service stops a move whose computer no longer names it.
inline VaultReport ReportVault(const Here& here, std::string_view kept_vault) {
  const bool moving_home = here.move.kept && here.move.direction == "home";
  if (!moving_home && !here.cloud_computer) return {true, std::string()};
  const std::string vault = !here.open_vault.empty() ? here.open_vault : std::string(kept_vault);
  return {!vault.empty(), vault};
}

// ---- Disk space ----

// What the move home asks to have free, by the driver's own rule: from the library's size as the sync service just said it, else from the figure in the status, else unknown (-1).
inline int64_t SpaceNeed(int64_t vault_bytes, int64_t status_need) {
  if (vault_bytes >= 0) return crescent::sync::HostingDiskNeed(vault_bytes, vault_bytes);
  return status_need > 0 ? status_need : -1;
}
// What is not known does not stop a move: running out of space stops it safely.
inline bool Short(int64_t need, int64_t free_bytes) { return need >= 0 && free_bytes >= 0 && free_bytes < need; }

// ---- What to do ----

enum class Do {
  kNothing,
  kWait,         // asked for, and something stands in the way: `why`
  kCancelMove,   // the service asked for this computer's move to be closed
  kStartHome,    // the move home the status asks for: check the space, report it, start
  kStartUpload,  // the plan runs again: the library goes back to Crescent Cloud
  kReportShort,  // a move home kept here waits for disk space: tell the service
  kMoveForCancel,  // the person cancels the plan from this computer: the library comes here first
  kCancelPlan,     // ... and it is here
};
struct Step {
  Do what = Do::kNothing;
  std::string why;
  bool operator==(const Step&) const = default;
};
inline std::string_view DoName(Do what) {
  switch (what) {
    case Do::kNothing: return "nothing";
    case Do::kWait: return "wait";
    case Do::kCancelMove: return "cancelMove";
    case Do::kStartHome: return "startHome";
    case Do::kStartUpload: return "startUpload";
    case Do::kReportShort: return "reportShort";
    case Do::kMoveForCancel: return "moveForCancel";
    case Do::kCancelPlan: return "cancelPlan";
  }
  return "nothing";
}

inline bool MovingHere(const Status& s) { return s.moving && !s.this_computer.empty() && s.moving->computer == s.this_computer; }

// `status` is an answer read from the service in this run for this account, or null when there is none: nothing is started on the one kept on disk.
inline Step Next(const Status* status, const Here& here, const Memory& memory) {
  const MoveHere& move = here.move;
  if (status && MovingHere(*status) && status->moving->stopping) {
    if (move.kept && move.can_cancel) return {Do::kCancelMove, ""};
    return {Do::kWait, "stopping"};
  }
  const std::string action = status ? status->action : std::string("none");
  if (action == "move") {
    if (!status->block) return {Do::kWait, "later"};  // Later was chosen while the plan is still paid
    if (here.hub_move) return {Do::kWait, "hubMove"};
    if (move.kept) {
      if (move.direction == "home" && move.problem == "disk") return {Do::kReportShort, ""};
      return {Do::kWait, "kept"};
    }
    if (here.hosts_hub) return {Do::kWait, "resolved"};  // the library is here: the service has yet to hear of it
    if (!here.cloud_computer) return {Do::kWait, "notCloud"};
    if (here.open_vault.empty()) return {Do::kWait, "notReady"};
    if (memory.hold.direction == "home") return {Do::kWait, "held"};
    return {Do::kStartHome, ""};
  }
  if (action == "upload") {
    if (here.hub_move) return {Do::kWait, "hubMove"};
    if (move.kept) return {Do::kWait, "kept"};
    if (!here.hosts_hub) return {Do::kWait, "notHub"};
    if (!here.hub_running) return {Do::kWait, "notReady"};
    if (memory.hold.direction == "upload") return {Do::kWait, "held"};
    return {Do::kStartUpload, ""};
  }
  if (memory.wish == "cancel") {
    if (here.hub_move) return {Do::kWait, "hubMove"};
    if (move.kept) return {Do::kWait, "kept"};
    if (here.hosts_hub) {
      if (status && status->moving) return {Do::kWait, "finishing"};
      return {Do::kCancelPlan, ""};
    }
    if (!here.cloud_computer) return {Do::kWait, "notCloud"};
    if (here.open_vault.empty()) return {Do::kWait, "notReady"};
    return {Do::kMoveForCancel, ""};
  }
  return {};  // "none", "start-hub" and whatever a later service says: shown, not acted on
}

// ---- How a move ended ----

enum class After {
  kDone,    // the library is at the other place
  kFollow,  // read the status and do what it says
  kRetry,   // try again after a while, if the status still asks
  kHourly,  // try again in an hour
  kHold,    // only the person starts it again
  kDisk,    // ran out of space: report the shortfall, and try again only after a while
};
struct Outcome {
  After after = After::kRetry;
  std::string code;  // what the screens are told, "" when the move worked
};
// `our_cancel`: this object cancelled it, so a "cancelled" without a reason is not the person's doing.
inline Outcome Judge(std::string_view direction, std::string_view state, std::string_view problem, std::string_view our_cancel) {
  if (state == "done") return {After::kDone, ""};
  const std::string code(problem);
  if (problem == "disk") return {After::kDisk, code};
  if (problem == "notMember" || problem == "notFounder") return {After::kHold, code};
  if (state == "cancelled") {
    if (!our_cancel.empty()) return {After::kFollow, ""};
    if (problem.empty()) return {After::kHold, "cancelled"};
    return {After::kRetry, code};  // "refused": the service closed it, one it had given up waiting for included
  }
  if (problem == "notTarget") return {After::kFollow, code};
  if (problem == "unavailable") return {direction == "upload" ? After::kHourly : After::kHold, code};
  return {After::kRetry, code.empty() ? "failed" : code};
}

// Why HostedMove would not start one (hosted_move_policy.h: RefusalName): something about this computer that may change by itself, or a failure to try again after a while.
inline bool RefusalWaits(std::string_view code) {
  return code == "moveKept" || code == "hubMove" || code == "account" || code == "notHub" || code == "hubNotRunning" || code == "notCloud";
}

// ---- Waiting ----

inline constexpr int64_t kPollMs = 15 * 60 * 1000;       // the status is read this often
inline constexpr int64_t kBlockedPollMs = 60 * 1000;     // ... while this computer is blocked: another one may have taken the library, or the plan may be paid again
inline constexpr int64_t kFocusMs = 60 * 1000;           // ... and on focus, at most this often
inline constexpr int64_t kReadyMs = 30 * 1000;           // a store that is not open yet, a Hub move under way: looked at again
inline constexpr int64_t kDiskMs = 15 * 60 * 1000;       // after running out of space, or a check that did not pass
inline constexpr int64_t kHourlyMs = 60 * 60 * 1000;
inline constexpr int64_t kRequestMs = 90 * 1000;         // a request whose answer never came back is given up
inline constexpr int64_t kStartMs = 10 * 60 * 1000;      // ... and a start of a move
// 1 s doubling to 5 minutes; `tries` is 1 after the first failure.
inline int64_t RetryDelayMs(int tries) { return std::min<int64_t>(int64_t{1000} << std::clamp(tries - 1, 0, 9), 5 * 60 * 1000); }

// ---- What an answer to a write means ----

// The code the screens can explain; "" when it went through. `http` is 0 when nothing answered.
inline std::string CodeFor(int http, std::string_view error) {
  if (http == 200 || http == 204) return "";
  if (http == 0) return "offline";
  if (error == "claim_changed") return "changed";
  if (error == "nothing_to_move") return "nothingToMove";
  if (error == "not_syncing") return "notSyncing";
  if (error == "invalid_target") return "invalidTarget";
  if (error == "unknown_computer") return "unknownComputer";
  if (error == "not_target") return "notTarget";
  if (error == "later_unavailable") return "laterUnavailable";
  if (error == "move_first") return "moveFirst";
  if (error == "not_resumable") return "notResumable";
  if (error == "no_subscription") return "noSubscription";
  if (error == "subscription_ended") return "subscriptionEnded";
  if (error == "computer_session_required" || error == "installation_required" || http == 401) return "signInAgain";
  if (http == 404) return "unavailable";  // a service that does not know these routes
  if (http == 429) return "rateLimited";
  if (error == "billing_unavailable" || error == "plan_end_unavailable" || error == "change_in_progress") return "billing";
  return "failed";
}
// A service from before plan ends answers 404 to every route of them: there, no plan ends. (`no_subscription` is the billing routes' own 404.)
inline bool OldService(int http, std::string_view error) { return http == 404 && error == "not_found"; }

// What the answer to "cancel the plan" (POST /api/plan-end/cancel) leaves to do. `moved_first`: the library was brought here for it.
struct CancelVerdict {
  std::string code;           // "" when the plan is cancelled
  bool keep_wish = false;     // it is asked again, or the move is made again
  bool report_again = false;  // the service does not know this computer
};
inline CancelVerdict JudgeCancel(int http, std::string_view error, bool booking_open, std::string_view hub_id, std::string_view this_computer, bool cloud_computer, bool moved_first) {
  if (http == 200) return {};
  if (error == "move_first") {
    if (!hub_id.empty() && hub_id != this_computer) return {"moveFirst"};  // another computer holds the library: that is for the person
    if (booking_open || cloud_computer) return {"", /*keep_wish=*/true};   // a move is still open, or the library is on Crescent Cloud: bring it here first
    if (!hub_id.empty()) return {"", /*keep_wish=*/true};                  // it is this computer, which the service has not caught up with
    return {"moveFirst"};
  }
  if (error == "unknown_computer") return {"unknownComputer", moved_first, true};
  const std::string code = CodeFor(http, error);
  if (http == 0) return {code, moved_first};  // asked again: cancelling twice does no harm
  // The library has moved and the cancellation did not go through: said as that, and the person asks again.
  if (moved_first && (code == "billing" || code == "rateLimited" || code == "failed")) return {"movedNotCancelled"};
  return {code};
}

// ---- What the screens see ----

struct View {
  bool signed_in = false;
  bool known = false;          // there is a status to show
  bool from_disk = false;      // it is the one kept on disk, and nothing is started on it
  bool unreachable = false;    // ... and asking the service for a newer one has failed
  bool hosted = false;         // the account's library is on Crescent Cloud
  bool hosts_hub = false;      // this computer hosts the account's Hub
  bool cloud_computer = false; // this computer syncs the library through Crescent Cloud
  bool of_library = false;     // ... or is remembered to have, or is bringing it here: a computer that never did is not blocked
  std::string phase, reason;
  int64_t ends_at = 0, delete_at = 0;
  std::optional<Target> target;
  std::optional<Moving> moving;
  std::string moving_name;     // the computer moving the library, when the service knows it
  bool moving_here = false, target_here = false;
  std::optional<MovedTo> moved_to;
  std::optional<HubComputer> hub;
  std::optional<Size> size;
  std::optional<Problem> problem;
  std::vector<Computer> choices;  // the computers that may be chosen
  std::string suggested, this_computer, retirement_conflict;
  std::string action = "none";
  bool block = false;          // block the browser: the service's answer, to the computers it is for (ViewOf)
  bool resolved = false;       // ... and it is
  bool can_claim = false;
  bool sign_in_again = false;  // the session is not a computer's: sign out and in
  std::string wish;            // "cancel" while the library moves here so that the plan can be cancelled
  bool busy = false;           // a choice of the person is on its way
  std::string error;           // the code of the last choice that did not go through (CodeFor, "disk")
  std::string held;            // why the move by itself waits for the person (Judge)
  int64_t need_bytes = 0, free_bytes = -1;  // the last space check here
  bool operator==(const View&) const = default;
};

// A block is over on this computer once the library it waits for is here: an old answer, or a service that has not heard of it yet, must not hold the browser.
inline bool Resolved(const Status& status, const Here& here) { return status.block && here.hosts_hub && !(here.move.kept && here.move.direction == "home"); }

// The part of the view that is the status and this computer's facts; the rest is the engine's own. `kept_vault` is the library last seen here (Memory::vault).
//
// The service says `block` to every computer of the account. Two are left alone here: one that never synced the library, which has nothing waiting for it and could not take it; and any
// computer once the library was deleted (`start-hub`), for a new Hub cannot be started from the copy kept here yet, and a panel without a way past it would end the browser's use for good.
inline View ViewOf(const Status* status, const Here& here, bool from_disk, std::string_view kept_vault = {}) {
  View v;
  if (!status) return v;
  v.known = true;
  v.from_disk = from_disk;
  v.hosted = status->hosted;
  v.hosts_hub = here.hosts_hub;
  v.cloud_computer = here.cloud_computer;
  v.of_library = here.cloud_computer || !kept_vault.empty() || (here.move.kept && here.move.direction == "home");
  v.phase = status->phase;
  v.reason = status->reason;
  v.ends_at = status->ends_at;
  v.delete_at = status->delete_at;
  v.target = status->target;
  // A booking nothing has taken up yet is no move to tell of, unless the two services disagree about it and it waits for help.
  if (status->moving && (!status->moving->pending || !status->moving->conflict.empty())) v.moving = status->moving;
  v.moved_to = status->moved_to;
  v.hub = status->hub;
  v.size = status->size;
  v.problem = status->problem;
  for (const Computer& c : status->computers) {
    if (c.eligible) v.choices.push_back(c);
    if (v.moving && !v.moving->computer.empty() && c.id == v.moving->computer) v.moving_name = c.name;
  }
  v.moving_here = v.moving && MovingHere(*status);
  v.target_here = status->target && !status->this_computer.empty() && status->target->id == status->this_computer;
  v.suggested = status->suggested;
  v.this_computer = status->this_computer;
  v.retirement_conflict = status->retirement_conflict;
  v.action = status->action;
  v.resolved = Resolved(*status, here);
  v.block = status->block && !v.resolved && v.of_library && status->action != "start-hub";
  v.can_claim = status->can_claim;
  return v;
}

// ---- The QA file (plan_end.cc; never in a released build) ----
struct QaCommand {
  enum class Kind { kClaim, kRetarget, kLater, kRetry, kCancelPlan, kResume, kRead, kShow };
  Kind kind = Kind::kRead;
  std::string computer;  // of kRetarget
  std::string shown{};   // of kShow: the case to draw (plan_end_text.h: QaShown), or "off"
  bool operator==(const QaCommand&) const = default;
};
inline std::vector<QaCommand> ParseQa(std::string_view text) {
  std::vector<QaCommand> commands;
  while (!text.empty()) {
    const size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
    if (line == "claim") commands.push_back({QaCommand::Kind::kClaim, {}});
    else if (line.starts_with("retarget ")) commands.push_back({QaCommand::Kind::kRetarget, std::string(line.substr(9))});
    else if (line == "later") commands.push_back({QaCommand::Kind::kLater, {}});
    else if (line == "retry") commands.push_back({QaCommand::Kind::kRetry, {}});
    else if (line == "cancelplan") commands.push_back({QaCommand::Kind::kCancelPlan, {}});
    else if (line == "resume") commands.push_back({QaCommand::Kind::kResume, {}});
    else if (line == "read") commands.push_back({QaCommand::Kind::kRead, {}});
    else if (line.starts_with("show ")) commands.push_back({QaCommand::Kind::kShow, {}, std::string(line.substr(5))});
  }
  return commands;
}

}  // namespace crescent::plan_end

#endif  // CRESCENT_PLAN_END_POLICY_H_
