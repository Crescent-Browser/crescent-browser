// Copyright 2026 Crescent Authors. MIT License.
// Moving the Hub from one computer to another (issue #274; docs/design/hub-switch.md): the pure rules, so that hub_move_smoke can check them without a browser. What each side
// does next from what it knows (the two state machines of section 4.2 and the failure table of 4.4), the preconditions and the words they give, every sentence Settings shows, and the
// step lists of the swap (the computer that becomes the Hub) and of the demote (the one that stops being it), which are written so that each step is safe to repeat. No Chromium types.
//
// Two computers: A hosts the Hub before the move, B after it. B starts it; A is told by a device of the account and answers. The account service's row decides the one Hub:
//   A `offer`s (it freezes its Hub first), B `accept`s (the commit point), A may `cancel`. A serves writes only while it is not frozen; B serves only after its accept succeeded.
// A vault that has ever been on Crescent Cloud is never handed over this way: it moves between computers only through Crescent Cloud (hosted_move.h). Both computers check it at every
// step, and neither kind of move starts while the other is under way.
#ifndef CRESCENT_HUB_MOVE_POLICY_H_
#define CRESCENT_HUB_MOVE_POLICY_H_

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "crescent/computer_word.h"

namespace crescent::hub_move {

// ---- A Hub staged from this computer's own pairing ----
// The linked folders that are no Profile of this browser any more (deleted here, and not let go of yet because the joined computer's rounds are held during a move). The new Hub is
// staged without them (WriteStagedHubRecords): staged as present they would be Profiles the Hub has and no browser shows, and could end up deleted everywhere. `deleted(folder)`
// says whether one is.
template <typename Deleted>
std::set<std::string> GoneFolders(const std::vector<std::string>& linked, Deleted deleted) {
  std::set<std::string> gone;
  for (const std::string& folder : linked) {
    if (!folder.empty() && deleted(folder)) gone.insert(folder);
  }
  return gone;
}

// ---- The states that survive a restart (Local State crescent.hub_move) ----
enum class FromState { kPrepared, kFrozen, kOffered, kMoved, kCancelling };
// kAccepting: an `accept` may have been sent. It is on disk before the request leaves, and from then on only the account service ends the move.
enum class ToState { kPreparing, kCopying, kWaiting, kStaging, kStaged, kAccepting, kAccepted, kSwapped, kAbandoned };

inline constexpr std::string_view FromName(FromState s) {
  switch (s) {
    case FromState::kPrepared: return "prepared";
    case FromState::kFrozen: return "frozen";
    case FromState::kOffered: return "offered";
    case FromState::kMoved: return "moved";
    case FromState::kCancelling: return "cancelling";
  }
  return "";
}
inline constexpr std::string_view ToName(ToState s) {
  switch (s) {
    case ToState::kPreparing: return "preparing";
    case ToState::kCopying: return "copying";
    case ToState::kWaiting: return "waiting";
    case ToState::kStaging: return "staging";
    case ToState::kStaged: return "staged";
    case ToState::kAccepting: return "accepting";
    case ToState::kAccepted: return "accepted";
    case ToState::kSwapped: return "swapped";
    case ToState::kAbandoned: return "abandoned";
  }
  return "";
}
inline bool ParseFromState(std::string_view s, FromState* out) {
  for (FromState v : {FromState::kPrepared, FromState::kFrozen, FromState::kOffered, FromState::kMoved, FromState::kCancelling}) {
    if (FromName(v) == s) { *out = v; return true; }
  }
  return false;
}
inline bool ParseToState(std::string_view s, ToState* out) {
  for (ToState v : {ToState::kPreparing, ToState::kCopying, ToState::kWaiting, ToState::kStaging, ToState::kStaged, ToState::kAccepting, ToState::kAccepted, ToState::kSwapped, ToState::kAbandoned}) {
    if (ToName(v) == s) { *out = v; return true; }
  }
  return false;
}

inline constexpr int kPreparedKeepSeconds = 30 * 60;  // A's `prepared` expires after this without a freeze
inline constexpr int kOfferSeconds = 5 * 60;           // how long A waits for B's accept before it takes the offer back
inline constexpr int kLookupSeconds = 5;               // how often A asks the account while it is offered
inline constexpr int kStatusPollSeconds = 1;           // how often B asks A while it waits for the freeze

// ---- What the account service says (the answer of lookup, hub-setup `move` and `role`) ----
struct Account {
  bool answered = false;     // the service answered (a failed or missing answer decides nothing)
  bool host = false;         // role "host": this installation owns the Hub row
  bool client = false;       // role "client"
  bool pending_mine = false;   // `move`: {id == ours, to: "this"}: the offer names this computer
  bool pending_other = false;  // a move is pending for another computer
  bool same_move = false;      // the row's move id is the one this computer is working on
};

// ---- A: the computer that hosts the Hub (4.4) ----
enum class FromAction {
  kWait,            // nothing to decide: the Hub stays as it is
  kClear,           // forget the move: nothing was frozen (a prepared move at a start)
  kUnfreeze,        // the move did not happen: the Hub takes writes again
  kCancel,          // send `cancel`, and stay frozen until the account says
  kAskAccount,      // look the account up
  kDemote,          // the account says another computer is the Hub: become a joined computer
  kNeedsInternet,   // "Finishing the move needs the internet." (stays frozen)
};

struct FromFacts {
  FromState state = FromState::kPrepared;
  bool seq_recorded = false;     // an `offer` with this seq may have been sent (it was written before the call)
  bool record_cached = false;    // the signed record is kept: an `offer` may have been sent, whatever the number says
  bool deadline_passed = false;  // offered longer ago than kOfferSeconds
  Account account;
  bool at_start = false;         // the browser has just started: what the stores say is all there is
};

// What A does next. The Hub never unfreezes on a guess: from the moment it is frozen it is whole again only through kUnfreeze, which this function gives only when the account has
// confirmed a cancel (`cancel_confirmed`), when no offer can be in flight (frozen, no seq recorded and no signed record kept), or when the move never froze it.
inline FromAction NextFrom(const FromFacts& f, bool cancel_confirmed) {
  switch (f.state) {
    case FromState::kPrepared:
      return f.at_start ? FromAction::kClear : FromAction::kWait;  // expires by itself, or B's freeze moves it on
    case FromState::kFrozen:
      // Before the offer was confirmed. With no seq recorded and no record signed no offer was ever sent; otherwise a request may still be in flight and only a cancel kills it.
      return f.seq_recorded || f.record_cached ? FromAction::kCancel : FromAction::kUnfreeze;
    case FromState::kOffered:
      if (!f.account.answered) return FromAction::kNeedsInternet;
      if (f.account.client) return FromAction::kDemote;                       // B accepted in time (step 13)
      if (f.account.host && f.deadline_passed) return FromAction::kCancel;    // A-abort: B did not accept in time
      return FromAction::kWait;
    case FromState::kCancelling:
      if (cancel_confirmed) return FromAction::kUnfreeze;
      if (!f.account.answered) return FromAction::kNeedsInternet;
      return f.account.client ? FromAction::kDemote : FromAction::kCancel;    // `409 not_owner`: the accept won
    case FromState::kMoved:
      return FromAction::kDemote;  // repeat the demote from its first step
  }
  return FromAction::kWait;
}

// A frozen Hub that has no offer number: what its own store says decides. A signed record that is kept may already have been offered (the Hub keeps it before the number is written
// down), so from then on the Hub is let go only by a cancel the account service confirmed.
struct FrozenFacts {
  bool store_answered = false;            // the Hub's store told the two facts below (moveStatus)
  bool offer_may_have_been_sent = false;  // a signed record is kept
  bool own_record = false;                // this run made that record itself and is still trying to offer it
  bool hosted_history = false;            // the vault has been on Crescent Cloud: nothing is signed or offered
  bool hosted_move = false;               // a move to or from Crescent Cloud is kept on this computer
  bool waited_too_long = false;           // no offer could be made in time, or cannot be made at all
};
enum class FrozenAction {
  kWait,      // the store did not say: nothing is let go on a guess
  kOffer,     // go on: freeze, ask the account for the number, offer
  kUnfreeze,  // no offer can be in flight: the Hub takes writes again
  kCancel,    // only the account service ends it: send `cancel`, and stay frozen until it says
};
inline FrozenAction NextFrozen(const FrozenFacts& f) {
  if (!f.store_answered) return FrozenAction::kWait;
  const bool stop = f.hosted_history || f.hosted_move || f.waited_too_long || (f.offer_may_have_been_sent && !f.own_record);
  if (!stop) return FrozenAction::kOffer;
  return f.offer_may_have_been_sent ? FrozenAction::kCancel : FrozenAction::kUnfreeze;
}

// The offer number of a move read back from the Hub's store, which does not keep it: 0 when no offer can have been sent, -1 when one may have been (a lookup gives the number to cancel with).
inline int AdoptedSeq(std::string_view state, bool has_record) { return !has_record && (state == "prepared" || state == "frozen") ? 0 : -1; }

// Whether an `offer` was definitely refused, so that it never was offered. A timeout, a conflict, a server fault or no answer at all decides nothing.
inline bool OfferRefused(int status) { return status >= 400 && status < 500 && status != 408 && status != 409; }

// The answer to our `cancel`: 200 (cancelled, or already) frees the Hub; 409 not_owner says B's accept won and the lookup must say `client`.
enum class CancelAnswer { kNone, kOk, kNotOwner, kOther };
inline FromAction AfterCancel(CancelAnswer answer) {
  switch (answer) {
    case CancelAnswer::kOk: return FromAction::kUnfreeze;
    case CancelAnswer::kNotOwner: return FromAction::kAskAccount;
    case CancelAnswer::kNone:
    case CancelAnswer::kOther: return FromAction::kNeedsInternet;  // no answer: no guess
  }
  return FromAction::kNeedsInternet;
}

// ---- B: the computer that becomes the Hub (4.4) ----
enum class ToAction {
  kWait,
  kResumeSync,     // the move did not happen: reopen the replica and sync as before; delete the staged folder
  kRestartStaging, // A is still offered: start again from the status call
  kAcceptAgain,    // the account has the offer for this computer: send `accept` again
  kSwap,           // the account made this computer the Hub: repeat the swap from its first step
  kAbandon,        // forget the move and the staged folder
};
struct ToFacts {
  ToState state = ToState::kPreparing;
  Account account;
  bool staged_complete = false;  // the staged stores were finished (a mark written last)
  bool a_offered = false;        // A still says `offered` for this move
};
inline ToAction NextTo(const ToFacts& f) {
  switch (f.state) {
    case ToState::kPreparing:
    case ToState::kCopying:
      return ToAction::kAbandon;  // B quit before the freeze: A's prepared move expires, or `abort` ends it
    case ToState::kWaiting:
    case ToState::kStaging:
      if (!f.account.answered) return ToAction::kWait;
      if (f.account.host) return ToAction::kSwap;  // (cannot happen before accept; a lookup that says so is believed)
      return f.account.client && f.account.pending_mine && f.a_offered ? ToAction::kRestartStaging : ToAction::kAbandon;
    case ToState::kStaged:
      if (!f.account.answered) return ToAction::kWait;
      if (f.account.host) return ToAction::kSwap;                                         // the accept arrived
      if (f.account.client && f.account.pending_mine) return f.staged_complete ? ToAction::kAcceptAgain : ToAction::kRestartStaging;
      return ToAction::kResumeSync;                                                       // A cancelled
    case ToState::kAccepting:
      // The account is asked first. What was staged is kept, and never made again, until it has decided.
      if (!f.account.answered) return ToAction::kWait;
      if (f.account.host) return ToAction::kSwap;
      if (f.account.client && f.account.pending_mine) return ToAction::kAcceptAgain;
      return ToAction::kResumeSync;                                                       // cancelled
    case ToState::kAccepted:
    case ToState::kSwapped:
      return ToAction::kSwap;  // the account said so: repeat the swap, each step skipped when done
    case ToState::kAbandoned:
      return ToAction::kResumeSync;
  }
  return ToAction::kWait;
}

// What B does when `accept` was refused.
inline ToAction AfterAcceptRefused(bool move_cancelled) { return move_cancelled ? ToAction::kResumeSync : ToAction::kWait; }

// ---- A vault that has been on Crescent Cloud ----
// Whether what one store of this computer says (DesktopHub::HostedHistoryOf) stops the handover of `vault`: it holds the history of that vault, or a history whose vault can no longer
// be told apart.
inline bool StoreForbidsHandover(bool hosted_history, std::string_view store_vault, std::string_view vault) { return hosted_history && (store_vault.empty() || vault.empty() || store_vault == vault); }
// B gives the move up for it, unless an `accept` may have been sent: the account's answer then stands.
inline bool AbandonsForHistory(ToState s, bool hosted_history) { return hosted_history && s != ToState::kAccepting && s != ToState::kAccepted && s != ToState::kSwapped; }
// A `Crescent Sync/` that holds the traces of a move to or from Crescent Cloud and no vault would refuse every new Hub: it is set aside whole before one is founded.
inline bool SetAsideBeforeFounding(bool hub_holds_vault, bool hosting_state, bool hosted_history, bool device_holds_rows) { return !hub_holds_vault && (hosting_state || hosted_history) && !device_holds_rows; }
// Where it goes. Not the name of a retired Hub: what it says about a vault nobody can name must not count against the next one.
inline std::string SetAsideHubFolder(std::string_view stamp) { return "Crescent Set Aside Hub " + std::string(stamp); }

// ---- Never two Hubs ----
// A listens for writes only while it is not frozen; B only after its accept returned 200 (or a lookup after a crash says host). A pure check the smoke runs over every state pair.
inline bool AAcceptsWrites(bool a_is_hub, bool a_frozen) { return a_is_hub && !a_frozen; }
inline bool BAcceptsWrites(bool b_is_hub, bool b_accept_confirmed) { return b_is_hub && b_accept_confirmed; }

// ---- The preconditions (4.1), in the order the first one that fails is told ----
enum class Blocker {
  kNone,
  kNotJoined,         // not signed in, not joined, not up to date (first pull not done, sync not steady), a mass removal waits, or the replica is blocked
  kOtherAccount,      // another account's pairing or Hub is on this computer, or several Profiles are signed in
  kHubNotAnswering,
  kHubNeedsUpdate,    // the Hub does not know the move calls (404)
  kHubNotReady,       // the Hub's Recovery Kit is not saved, membership work waits, or it is not level with its journal
  kNoInternet,
  kCloudMove,         // this computer is moving the library to or from Crescent Cloud (hosted_move.h)
};
struct Facts {
  bool signed_in = false;
  bool joined = false;               // first pull done (CloudAccount::ReplicaJoined)
  bool steady = false;               // MacSync is up to date, no round under way
  bool mass_removal_waiting = false;
  bool replica_blocked = false;
  bool several_profiles_signed_in = false;
  bool other_pairing_here = false;
  bool hub_is_another_accounts = false;
  bool hub_answers = true;
  bool hub_knows_move = true;
  bool hub_ready = true;
  bool online = true;
  bool cloud_move = false;           // a move to or from Crescent Cloud is under way here
};
inline Blocker FirstBlocker(const Facts& f) {
  if (f.cloud_move) return Blocker::kCloudMove;  // first: while it lasts, the others may only be its doing
  if (!f.signed_in || !f.joined || !f.steady || f.mass_removal_waiting || f.replica_blocked) return Blocker::kNotJoined;
  if (f.several_profiles_signed_in || f.other_pairing_here || f.hub_is_another_accounts) return Blocker::kOtherAccount;
  if (!f.online) return Blocker::kNoInternet;
  if (!f.hub_answers) return Blocker::kHubNotAnswering;
  if (!f.hub_knows_move) return Blocker::kHubNeedsUpdate;
  if (!f.hub_ready) return Blocker::kHubNotReady;
  return Blocker::kNone;
}

// ---- The words (section 8): plain, and "computer" in what both sides read ----
inline std::string Name(const std::string& name, const char* fallback) { return name.empty() ? std::string(fallback) : name; }

inline std::string RowText(const std::string& hub_name) { return "Your Hub is " + Name(hub_name, "another computer") + ". It keeps your computers and phones in sync."; }
inline constexpr std::string_view kMakeHubButton = "Make this computer the Hub…";
inline std::string BlockerText(Blocker b, const std::string& hub_name) {
  const std::string hub = Name(hub_name, "Your Hub");
  switch (b) {
    case Blocker::kNone: return std::string();
    case Blocker::kNotJoined: return "This computer needs to be up to date with your Hub first.";
    case Blocker::kOtherAccount: return "Another account uses sync on this computer.";
    case Blocker::kHubNotAnswering: return hub + " isn’t answering.";
    case Blocker::kHubNeedsUpdate: return "Update Crescent Browser on " + Name(hub_name, "your Hub") + ".";
    case Blocker::kHubNotReady: return Name(hub_name, "Your Hub") + " isn’t ready to move yet. Save its Recovery Kit and try again.";
    case Blocker::kNoInternet: return "Moving your Hub needs the internet.";
    case Blocker::kCloudMove: return "Your library is moving to or from Crescent Cloud. Try again once that has finished.";
  }
  return std::string();
}
inline constexpr std::string_view kConfirmTitle = "Make this computer your Hub?";
inline std::string ConfirmBody(const std::string& hub_name, const std::vector<std::string>& to_add, const std::vector<std::string>& kept_here, const std::vector<std::string>& cannot_follow) {
  std::string text = "Your Hub moves from " + Name(hub_name, "your other computer") + " to this computer. Your other devices follow by themselves, and nothing is removed.\n" +
                     "Keep both computers open until it finishes. After that, this computer needs to be on for your devices to sync.";
  for (const std::string& profile : to_add) text += "\n" + profile + " from your Hub will be added to this computer.";
  for (const std::string& profile : kept_here) text += "\n‘" + profile + "’ is kept on this computer only. It will sync to your other devices once this computer is your Hub.";
  for (const std::string& device : cannot_follow) text += "\n" + device + " needs the latest Crescent first. It stops syncing until it is updated.";
  return text;
}
inline constexpr std::string_view kConfirmButton = "Move Hub";
inline std::string ProgressText(ToState s, int have = 0, int total = 0) {
  switch (s) {
    case ToState::kPreparing: return "Getting ready…";
    case ToState::kCopying: return total > 0 ? "Copying saved pages · " + std::to_string(have) + " of " + std::to_string(total) : "Getting ready…";
    default: return "Moving your Hub…";
  }
}
inline bool MayCancel(ToState s) { return s == ToState::kPreparing || s == ToState::kCopying; }  // until the freeze starts
inline std::string FailureText(const std::string& code, const std::string& hub_name) {
  const std::string hub = Name(hub_name, "Your Hub");
  if (code == "HUB_STOPPED") return hub + " stopped answering. Your Hub did not move.";
  if (code == "MOVE_IN_PROGRESS") return "Another computer is becoming your Hub. Try again in a few minutes.";
  if (code == "ACCOUNT_REFUSED") return "Moving your Hub isn’t available right now. Try again later.";
  if (code == "target_hosts") return "This computer already hosts another account’s Hub.";
  if (code == "NOT_LEVEL") return "This computer wasn’t up to date with " + Name(hub_name, "your Hub") + ". Your Hub did not move. Try again.";
  if (code == "OFFLINE") return "Finishing the move needs the internet. It continues by itself.";
  // A library that has been on Crescent Cloud is not handed straight from one computer to another: it goes there and comes home again.
  if (code == "HOSTED")
    return "Your library has been on Crescent Cloud, so your Hub can’t move straight here. On " + Name(hub_name, "your Hub") +
           ", choose Move to Crescent Cloud. Then, on this computer, choose Move to this " CRESCENT_COMPUTER ".";
  if (code == "UNAVAILABLE")
    return "This computer couldn’t check your library with " + Name(hub_name, "your Hub") + " just now, so your Hub did not move. Try again in a moment.";
  if (code == "PROFILES_WAITING") return "Your Hub’s Profiles couldn’t all be opened on this computer, so your Hub did not move. Open them from the Profiles menu, then try again.";
  return "Your Hub did not move. Try again later.";
}
// On the Hub computer (section 8.2).
inline constexpr std::string_view kHubRowText = "This computer is your Hub.";
inline constexpr std::string_view kHubNoteText =
    "To move your Hub, open Crescent Browser on the other computer and choose Settings › Account › Make this computer the Hub.";
inline std::string HubMovingText(const std::string& to_name) { return "Moving your Hub to " + Name(to_name, "another computer") + "…"; }
inline constexpr std::string_view kHubFinishingText = "Finishing the move needs the internet. It continues by itself.";
inline std::string HubMovedNotice(const std::string& to_name) { return "Your Hub moved to " + Name(to_name, "another computer") + ". This computer now syncs through it."; }
inline constexpr std::string_view kHubDidNotMoveNotice = "Your Hub did not move. It is still this computer.";
// ---- The swap (B) and the demote (A): file steps, each safe to repeat (4.3 steps 11 and 14) ----
// What is on disk and in Local State. The runner asks `NextSwapStep` / `NextDemoteStep` after every step (also after a restart) and does what it says until kDone, so a step that
// was done is skipped and one that was half done is made again from its start.
struct SwapDisk {
  bool client_folder = false;     // `Crescent Sync Client <key>/` (the slot's folder) exists
  bool retired_client = false;    // `Crescent Retired Client <stamp>/` exists
  bool slot = false;              // the account's slot record is in Local State
  bool staged_folder = false;     // `Crescent Sync.staged-<moveId>/` exists
  bool hub_folder = false;        // `Crescent Sync/` exists
  bool hub_stores = false;        // `Crescent Sync/` holds a Hub's stores (hub.sqlite or device.sqlite), not only record files an earlier build left on a joined computer
  bool stale_aside = false;       // `Crescent Retired Hub <stamp> records/` exists (such a folder, set aside; another one gets a name of its own)
  bool enabled_mark = false;      // `Crescent Sync/enabled`
  bool owner_set = false;         // crescent.hub_owner is the account
  bool vpn_cleared = false;       // crescent.hub_vpn is empty
};
enum class SwapStep { kCloseReplica, kSetClientAside, kDropSlot, kSetStaleAside, kPlaceHub, kWriteEnabled, kSetOwner, kClearVpn, kBlocked, kDone };
inline SwapStep NextSwapStep(const SwapDisk& d, bool replica_closed) {
  if (!replica_closed && (d.client_folder || d.slot)) return SwapStep::kCloseReplica;
  if (d.client_folder && !d.retired_client) return SwapStep::kSetClientAside;
  if (d.slot) return SwapStep::kDropSlot;
  // A `Crescent Sync/` with no Hub stores in it (record files a joined computer was left with) is not a Hub: it is set aside whole, never written over, so the staged Hub can take its name.
  if (d.staged_folder && d.hub_folder && !d.hub_stores) return SwapStep::kSetStaleAside;
  // A Hub's stores under the name while ours still waits beside it are not this move's: neither is touched, and the move never says it is done over them.
  if (d.staged_folder && d.hub_folder) return SwapStep::kBlocked;
  if (d.staged_folder && !d.hub_folder) return SwapStep::kPlaceHub;
  if (d.hub_folder && !d.enabled_mark) return SwapStep::kWriteEnabled;
  if (!d.owner_set) return SwapStep::kSetOwner;
  if (!d.vpn_cleared) return SwapStep::kClearVpn;
  return SwapStep::kDone;
}
inline void ApplySwapStep(SwapStep step, SwapDisk* d, bool* replica_closed) {
  switch (step) {
    case SwapStep::kCloseReplica: *replica_closed = true; break;
    case SwapStep::kSetClientAside: d->client_folder = false; d->retired_client = true; break;
    case SwapStep::kDropSlot: d->slot = false; break;
    case SwapStep::kSetStaleAside: d->hub_folder = false; d->stale_aside = true; break;
    case SwapStep::kPlaceHub: d->staged_folder = false; d->hub_folder = true; d->hub_stores = true; break;
    case SwapStep::kWriteEnabled: d->enabled_mark = true; break;
    case SwapStep::kSetOwner: d->owner_set = true; break;
    case SwapStep::kClearVpn: d->vpn_cleared = true; break;
    case SwapStep::kBlocked:
    case SwapStep::kDone: break;
  }
}

struct DemoteDisk {
  bool hub_folder = false;        // `Crescent Sync/`
  bool hub_stores = false;        // `Crescent Sync/` holds a Hub's stores (as in SwapDisk)
  bool retired_hub = false;       // `Crescent Retired Hub <stamp>/`
  bool staging_folder = false;    // the client folder being made (not a client folder's name until it is whole)
  bool client_folder = false;     // `Crescent Sync Client <key>/`, whole
  bool records_copied = false;    // published.json and ids.json beside the replica, in the staging folder
  bool slot = false;              // the slot record
  bool owner_cleared = false;
  bool vpn_cleared = false;
};
enum class DemoteStep { kStopHub, kStageClient, kCopyRecords, kPlaceClient, kWriteSlot, kSetHubAside, kClearOwner, kClearVpn, kBlocked, kDone };
inline DemoteStep NextDemoteStep(const DemoteDisk& d, bool hub_stopped) {
  if (!hub_stopped && d.hub_folder) return DemoteStep::kStopHub;
  if (!d.client_folder && !d.staging_folder) return DemoteStep::kStageClient;  // an interrupted staging folder is removed and made again by the step itself
  if (d.staging_folder && !d.records_copied) return DemoteStep::kCopyRecords;
  if (d.staging_folder) return DemoteStep::kPlaceClient;
  if (!d.slot) return DemoteStep::kWriteSlot;
  if (d.hub_folder && !d.retired_hub) return DemoteStep::kSetHubAside;
  if (d.hub_folder && d.hub_stores) return DemoteStep::kBlocked;  // the name is taken and the Hub is still in its place: it has not stopped being one
  if (!d.owner_cleared) return DemoteStep::kClearOwner;
  if (!d.vpn_cleared) return DemoteStep::kClearVpn;
  return DemoteStep::kDone;
}
inline void ApplyDemoteStep(DemoteStep step, DemoteDisk* d, bool* hub_stopped) {
  switch (step) {
    case DemoteStep::kStopHub: *hub_stopped = true; break;
    case DemoteStep::kStageClient: d->staging_folder = true; d->records_copied = false; break;
    case DemoteStep::kCopyRecords: d->records_copied = true; break;
    case DemoteStep::kPlaceClient: d->staging_folder = false; d->client_folder = true; break;
    case DemoteStep::kWriteSlot: d->slot = true; break;
    case DemoteStep::kSetHubAside: d->hub_folder = d->hub_stores = false; d->retired_hub = true; break;
    case DemoteStep::kClearOwner: d->owner_cleared = true; break;
    case DemoteStep::kClearVpn: d->vpn_cleared = true; break;
    case DemoteStep::kBlocked:
    case DemoteStep::kDone: break;
  }
}

// The names of the folders a move makes. `moveId` and `stamp` are kept in the move's record, so a repeated step names the same folder.
inline std::string StagedHubFolder(std::string_view move_id) { return "Crescent Sync.staged-" + std::string(move_id); }
inline std::string StagedClientFolder(std::string_view move_id) { return "Crescent Move Staging " + std::string(move_id); }  // not a client folder's name (replica_slots.h: IsClientFolderName)
inline std::string RetiredHubFolder(std::string_view stamp) { return "Crescent Retired Hub " + std::string(stamp); }
// Where B sets aside a `Crescent Sync/` that holds no Hub (only record files) before its staged Hub takes the name.
inline std::string StaleHubRecordsFolder(std::string_view stamp) { return RetiredHubFolder(stamp) + " records"; }

// ---- The folders a move carries and does not link (mac_sync_policy.h: the invariant) ----
// The Profiles this computer made for Hub Profiles and had not linked (pending-links.json) and the pairs a rejoin kept (relink-profiles.json) go with it when it becomes the Hub (into `Crescent Sync/`
// under the same names, at the swap's kPlaceHub step) and come back into the new client folder when it stops being the Hub (the demote's kStageClient step), the first as pending pairs and the second as
// a rejoin's pairs. They are carried as lists and are never made links: the Hub's `profiles.json` and the scan of every folder's own id (hub_move.cc: LinksOfHub) skip them. A kept-apart folder is NOT
// held (owner decision D4): the Hub collected it, and it may be linked like any Hub-collected folder; only one that holds a held pair's id stays out, and goes back to kept-apart.json.
// `held_folders` is those folders (pending, rejoin and the guarded kept-apart ones).
inline bool MayLinkAtDemotion(const std::string& folder, const std::set<std::string>& held_folders) { return !held_folders.contains(folder); }

// ---- Which Profiles are read for what (4.7, owner answer D4) ----
struct ProfileFact {
  std::string id;               // the Profile's node id on the Hub
  std::string name;
  bool on_hub = false;          // the Hub has this Profile live
  bool linked_here = false;     // a Profile of this computer is linked to it
  bool kept_apart_here = false; // a Profile of this computer kept "on this Mac only": not linked to any Hub Profile
};
struct ProfilePlan {
  std::vector<std::string> to_add;     // Hub Profiles this computer has no Profile for: added first (the existing Add path), named in the confirmation
  std::vector<std::string> kept_here;  // Profiles kept on this computer only: they sync once this computer is the Hub (its collector reads every Profile), named in the confirmation
};
inline ProfilePlan PlanProfiles(const std::vector<ProfileFact>& profiles) {
  ProfilePlan plan;
  for (const ProfileFact& p : profiles) {
    if (p.on_hub && !p.linked_here) plan.to_add.push_back(p.name);
    if (p.kept_apart_here) plan.kept_here.push_back(p.name);
  }
  return plan;
}

}  // namespace crescent::hub_move

#endif  // CRESCENT_HUB_MOVE_POLICY_H_
