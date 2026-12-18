// Copyright 2026 Crescent Authors. MIT License.
// Moving the whole Hub to Crescent Cloud and back, the Mac's side (native/core/sync/README.md, "Moving the whole Hub"). One object for the browser. The move itself, every call to the two
// services and every step on the vault, is the core's driver, run by hosted_move_worker.h; this object decides when to step it, holds this computer's sync still where an edit could be
// lost, and takes up the new role once the vault is at the other place. The rules are hosted_move_policy.h's, checked by hosted_move_smoke.
//
// Restartable: Local State crescent.hosted_move says that a move is kept here and how far this computer's own part got; the driver's record and the files on disk say the rest. Nothing
// in Local State is a key, a token or a Recovery Kit.
//
// Threading: everything here is on the UI sequence. The driver runs on the sequence DesktopSyncJoin keeps its replica on (DesktopSyncJoin::RunBeside), so that it and the joined
// computer's own sync never use the replica at once; the disk steps of a role change run on a blocking sequence of this object, with the driver closed and the Hub stopped.
#ifndef CRESCENT_HOSTED_MOVE_H_
#define CRESCENT_HOSTED_MOVE_H_

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "crescent/hosted_move_policy.h"
#include "crescent/hosted_move_text.h"

namespace os_crypt_async {
class Encryptor;
}

namespace crescent {
class HubLoan;
}

namespace crescent::hosted_move {

struct StepInput;
struct StepOutput;
struct ReplicaFacts;
class Worker;

// What a screen shows of the move.
struct View {
  std::string state = "idle";  // hosted_move_policy.h: Answer
  std::string direction;       // "upload" or "home"
  std::string problem;         // a code, "" when nothing is wrong
  int64_t files_done = 0, files_total = 0, bytes_done = 0, bytes_total = 0;
  int64_t need_bytes = 0, free_bytes = -1;  // with the problem "disk"
  bool can_cancel = false;
  bool can_dismiss = false;    // the move is over and nothing of it is left to do here: Dismiss() is accepted
  std::string qa_offer;        // QA only: which offer to start the screens draw (hosted_move_text.h: QaOfferFacts)
  std::string kit_code, kit_file;  // the new Recovery Kit the person must save, in the state "kit"; KitSaved() once they have
};

class HostedMove {
 public:
  static HostedMove* Get();

  const View& view() const { return view_; }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback) { return callbacks_.Add(std::move(callback)); }

  // `done` runs once: "" when the move is booked here and under way, else why not (hosted_move_policy.h: RefusalName, or the driver's code).
  using Done = base::OnceCallback<void(std::string)>;
  void StartUpload(Done done);                        // this computer's Hub to Crescent Cloud
  void StartHome(int64_t choice_version, Done done);  // the library on Crescent Cloud to this computer; `choice_version` for an automatic move home, else 0
  void Cancel();    // while view().can_cancel
  void Retry();     // after freeing space, say: the wait is forgotten
  void KitSaved();
  void Dismiss();   // forgets a move that is over ("done", "cancelled" or "failed") and of which nothing is left to do here

  // At launch, before phone sync starts: a move kept here holds what it must and goes on.
  void Resume();

  // A move is kept on this computer and its own part is not finished: a second Start is refused and the other ways this computer changes what it is stand aside.
  bool UnderWay() const;

 private:
  friend class base::NoDestructor<HostedMove>;
  struct Wish {
    int command = 0;  // StepInput::Command
    int64_t choice_version = 0;
  };

  HostedMove();
  ~HostedMove();

  // The record (Local State crescent.hosted_move).
  void EnsureLoaded();
  bool HasRecord() const { return !record_.empty(); }
  std::string Str(const char* key) const;
  bool Flag(const char* key) const;
  void Save();
  void Forget();
  bool Upload() const { return Str("direction") == "upload"; }
  bool RoleTaken() const { return Str("role") == "taken"; }
  base::FilePath UserData() const;

  void Start(bool upload, int64_t choice_version, Done done);
  void Ask(int command);
  // One thing at a time: a change of role, else what the person asked, else the next step.
  void Pump();
  void Schedule(base::TimeDelta delay);
  // What stands still while the move is where it is. False: something is still running that the next step must not overlap.
  bool ApplyHolds();
  void ReleaseHolds();
  void Call(Wish wish);
  void OnEncryptor(Wish wish, scoped_refptr<os_crypt_async::Encryptor> encryptor);
  void Post(std::unique_ptr<StepInput> input, scoped_refptr<HubLoan> loan);
  void OnStepped(int command, std::unique_ptr<StepOutput> out);
  void Settle();
  void Refresh();

  // ---- the new role ----
  void TakeRole();
  void Demote();
  void DoDemoteStep(int step);
  void AfterDemoteStep(bool ok);
  void Swap();
  void WriteRecords();
  void OnReplicaFacts(std::unique_ptr<ReplicaFacts> facts);
  void DoSwapStep(int step);
  void AfterSwapStep(bool ok);
  void FinishRole();
  void OpenCloudPairing();
  void AfterHubStart();
  void StepFailed();

  // ---- QA only (hosted_move.cc) ----
  void StartQa();
  void QaPoll();
  void OnQa(std::string text);
  void QaShow(View* view) const;
  void QaTrace(base::DictValue event);

  base::DictValue record_;
  bool loaded_ = false;
  Answer answer_;
  bool answered_ = false;  // the driver has answered in this run
  bool hub_fenced_ = false;
  View view_;
  std::string kit_code_, kit_file_;  // what the last step showed; in memory only
  std::optional<MoveFacts> qa_shown_;  // QA only: a move that does not exist, drawn instead of the real one
  std::string qa_offer_;               // QA only
  base::RepeatingClosureList callbacks_;
  std::deque<Wish> wishes_;
  Done start_done_;
  bool busy_ = false;          // one asynchronous chain at a time
  bool held_hub_ = false;      // PhoneSync::SetMoveHold is ours
  bool held_replica_ = false;  // MacSync::PauseForMove is ours
  bool hub_stopped_ = false;     // the demote: the Hub was stopped in this run
  bool replica_closed_ = false;  // the swap: the pairing was closed and set aside in this run
  int hub_start_ticks_ = 0;
  base::OneShotTimer timer_;
  base::RepeatingTimer hub_start_watch_;
  base::RepeatingTimer qa_timer_;
  scoped_refptr<base::SequencedTaskRunner> files_;  // the disk steps
  std::shared_ptr<std::atomic<bool>> cancelled_;    // the browser is quitting
  base::CallbackListSubscription on_terminating_;
  raw_ptr<Worker> worker_ = nullptr;  // made once and never destroyed: it lives on DesktopSyncJoin's sequence as long as the browser
  base::WeakPtrFactory<HostedMove> weak_{this};
};

}  // namespace crescent::hosted_move

#endif  // CRESCENT_HOSTED_MOVE_H_
