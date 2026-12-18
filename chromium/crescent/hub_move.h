// Copyright 2026 Crescent Authors. MIT License.
// Moving the Hub from one computer to another (issue #274; docs/design/hub-switch.md): the orchestration of both computers, which is all restartable from Local State `crescent.hub_move`
// and the files on disk. The rules it follows (what each side does next, the preconditions, the words, the swap and demote step lists) are in hub_move_policy.h and are checked by
// hub_move_smoke; the core's part (the signed record, the freeze, the stores of the new Hub and of the old one as a joined computer) is native/core/sync, checked by hub_move_test.
// Neither computer takes part for a vault that has ever been on Crescent Cloud, or while a move to or from Crescent Cloud is kept on it (hosted_move.h).
//
// Two computers: A hosts the Hub before the move, B after it. B starts it (Settings > Account > Make this computer the Hub…) and drives it; A answers through its Hub's calls and the account
// service. The account service's row decides the one Hub (offer, accept, cancel): A is frozen from the freeze until it knows the move ended either way, and B listens only after its accept
// succeeded, so two Hubs never accept writes. Nothing in Local State is a key, a scalar or a token: ids, names, routes and the public record only.
#ifndef CRESCENT_HUB_MOVE_H_
#define CRESCENT_HUB_MOVE_H_

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "crescent/cloud_account_policy.h"
#include "crescent/hub_move_policy.h"

namespace crescent::cloud {
class CloudAccount;
}

namespace crescent::hub_move {

struct LocalProfiles;  // hub_move.cc: what the confirmation needs of this computer's Profiles

// What the confirmation says, found before it is shown (the Hub has been asked to get ready, which freezes nothing).
struct Plan {
  bool ok = false;
  std::string error;                     // a code when !ok (BLOCKED, BUSY, HUB_OLD, NOT_READY, MOVE_IN_PROGRESS, HUB_STOPPED, NO_ROUTE)
  std::u16string message;                // what to tell the person when !ok
  std::string hub_name;                  // the Hub computer's name, "" when it has not said
  std::vector<std::string> to_add;       // Hub Profiles this computer has no Profile for: added first
  std::vector<std::string> kept_here;    // Profiles kept on this computer only: they sync to the other devices once this computer is the Hub (owner answer D4)
  std::vector<std::string> cannot_follow;  // devices that have not said they follow a Hub that moves (phase 1: every third device)
};

// What Settings shows.
struct View {
  bool active = false;       // a move is under way on this computer, either side
  bool from = false;         // this computer is the Hub being left
  bool may_cancel = false;   // B, before the freeze
  std::u16string text;       // the row while active: "Getting ready…", "Moving your Hub…", "Moving your Hub to <B>…", "Finishing the move needs the internet. …"
  std::u16string failure;    // B: why the last try did not move the Hub (until the next try or dismissed)
  std::u16string notice;     // stays until dismissed: "Your Hub moved to <B>. …", "Your Hub did not move. …"
};

class HubMove {
 public:
  static HubMove* Get();

  View view() const { return view_; }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback) { return callbacks_.Add(std::move(callback)); }

  // ---- The joined computer that would become the Hub (B) ----
  // The first thing that stops the button from working (cheap: from what this computer already knows), and the Hub computer's name for the words.
  Blocker BlockerNow(std::string* hub_name = nullptr) const;
  // Asks the Hub to get ready (it checks it is whole and remembers this computer; nothing freezes) and gathers what the confirmation must say. Runs `done` once. Nothing is left behind when it fails.
  void Check(base::OnceCallback<void(Plan)> done);
  // The person said Move Hub: the move goes on by itself from here (it survives a restart).
  void Confirm();
  // The person cancelled the confirmation, or Cancel while the Hub has not frozen yet.
  void Cancel();
  void DismissNotice();
  void DismissFailure();

  // ---- Both ----
  // At launch (from the first window, before phone sync starts): a move that was under way is picked up from Local State.
  void Resume();
  // ---- The Hub computer (A): PhoneSync tells it ----
  // The Hub's store says a device began, froze or ended a move ({"state","moveId","to","installation","name","routes",...} or "{}").
  void OnHubMoveEvent(const std::string& json);
  // The Hub has started: what its store says about a move is read back (a freeze made before a restart is still a freeze).
  void OnHubStarted();
  // QA only (a Mac build that is not released, with --use-mock-keychain): --crescent-hub-move-qa=<file> names a file the browser looks at every second; a line "check", "confirm" or "cancel" in it
  // is read and the file removed, and does what the buttons of Settings do (Settings is native views that no script can press). Each state of a move is appended to <file>.trace as a JSON line
  // (ids and states only). Never set in normal use.
  void StartQa();

 private:
  friend class base::NoDestructor<HubMove>;
  HubMove();
  ~HubMove();

  using Dict = base::DictValue;

  // The record (Local State crescent.hub_move) and the view derived from it.
  void EnsureLoaded();
  bool HasRecord() const { return !record_.empty(); }
  std::string Str(const char* key) const;
  int64_t Int(const char* key) const;
  bool Flag(const char* key) const;
  void Put(const char* key, base::Value value);
  void Save(base::OnceClosure then = base::OnceClosure());
  void ClearRecord();
  void Refresh();
  void Notify() { callbacks_.Notify(); }
  void SetNotice(const std::u16string& text);
  void EnsureTimer();
  void Tick();
  base::FilePath UserData() const;

  // The account service, through the signed-in Profile's session.
  cloud::CloudAccount* SignedInAccount() const;
  void Ask(const std::string& body, base::OnceCallback<void(cloud::HubMoveAnswer)> done);
  hub_move::Account FactsOf(const cloud::HubMoveAnswer& answer) const;

  // ---- A ----
  void TickFrom();
  void AdoptHubMove(const base::DictValue& move);
  // A frozen Hub with no offer number: its store is asked whether an offer may have been sent, and NextFrozen says what follows. `give_up`: no offer can be made.
  void CheckFrozen(bool give_up);
  void OnFrozenStatus(bool give_up, std::string answer);
  void FreezeAndOffer();
  void OnFrozen(std::string answer);
  void OnLookedUpForOffer(cloud::HubMoveAnswer answer);
  void Offer();
  void OnOffer(cloud::HubMoveAnswer answer);
  void Offered(base::DictValue host);
  void LookUp();
  void OnLookedUp(cloud::HubMoveAnswer answer);
  void SendCancel();
  void OnCancel(cloud::HubMoveAnswer answer);
  void UnfreezeNow(bool say_so);
  void MarkMoved();
  void Demote();
  void ReadDemoteDisk(base::OnceCallback<void(DemoteDisk, bool)> then);
  void DoDemoteStep(DemoteStep step);
  void AfterDemoteStep(bool ok);
  void FinishDemote();
  void AbortOnHub(base::OnceClosure then);

  // ---- B ----
  void OnBegun(base::OnceCallback<void(Plan)> done, std::string answer);
  void OnKeptRead(Plan plan, base::OnceCallback<void(Plan)> done, LocalProfiles local);
  void TickTo();
  void PrepareLocally();
  void Freeze();
  // Whether anything here shows the vault has been on Crescent Cloud; nullopt when it could not be read.
  void CheckHistory(base::OnceCallback<void(std::optional<bool>)> done);
  void OnHistoryOfState(std::optional<bool> hosted);
  void OnHistoryBeforeBegin(base::OnceCallback<void(Plan)> done, Dict first, std::optional<bool> hosted);
  void OnHistoryBeforeAccept(std::optional<bool> hosted);
  void PostAccept();
  void LookUpAccept();
  void OnAcceptLookedUp(cloud::HubMoveAnswer answer);
  void PollHub();
  void OnPolled(std::string answer);
  void StartStaging(const base::DictValue& status);
  void StagingNotStarted();
  void OnStaged(std::string error);
  void SendAccept();
  void OnAccept(cloud::HubMoveAnswer answer);
  void Swap();
  void ReadSwapDisk(base::OnceCallback<void(SwapDisk)> then);
  void DoSwapStep(SwapStep step);
  void AfterSwapStep(bool ok);
  void FinishSwap();
  void AfterHubStart();
  void Abandon(const std::string& failure_code, bool tell_hub);
  void CleanUpAfterAbandon(const std::string& failure_code);
  void OpenReplica();
  void TellHubToAbort(base::OnceClosure then);
  void QaPoll();
  void QaTrace(base::DictValue event);

  Dict record_;
  bool loaded_ = false;
  View view_;
  base::RepeatingClosureList callbacks_;
  base::RepeatingTimer timer_;
  base::RepeatingTimer qa_timer_;
  base::RepeatingTimer hub_start_watch_;  // B: after TurnOn, until the Hub has started or said why not
  scoped_refptr<base::SequencedTaskRunner> runner_;  // blocking file work of this class (never the replica's own sequence)
  bool busy_ = false;               // one asynchronous step at a time
  bool offline_ = false;            // A: the account service did not answer the last look or cancel ("Finishing the move needs the internet.")
  bool replica_closed_ = false;     // B's swap: the pairing was closed and set aside in this run
  bool finishing_ = false;          // B: the swap is done and the Hub is being started
  bool hub_stopped_ = false;        // A's demote: the Hub was stopped in this run
  bool made_record_ = false;        // A: this run made the signed record and is still trying to offer it
  bool history_checked_ = false;    // B: this run has looked for hosted history since the move's record was loaded
  bool ask_before_accept_ = false;  // B: an `accept` may have been sent before this run: the account is asked first
  int history_failures_ = 0;
  int polls_failed_ = 0;
  int staging_tries_ = 0;
  int hub_start_ticks_ = 0;
  bool flush_asked_ = false;
  base::Time flush_asked_at_;
  int64_t prepare_started_ms_ = 0;
  int64_t last_lookup_ms_ = 0;
  int64_t last_cancel_ms_ = 0;
  int64_t last_accept_ms_ = 0;
  std::set<std::string> added_;
  std::set<std::string> opened_;    // B: Profile folders a window was opened for while getting ready (once each)
  std::string hub_name_;            // the other computer's name, for the words (B: the Hub being left)
  base::WeakPtrFactory<HubMove> weak_{this};
};

}  // namespace crescent::hub_move

#endif  // CRESCENT_HUB_MOVE_H_
