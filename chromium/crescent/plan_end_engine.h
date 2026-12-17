// Copyright 2026 Crescent Authors. MIT License.
// Runs plan_end_policy.h: one Engine for the browser reports this computer, reads the status, keeps it, acts on it and makes the person's choices. Everything outside it (the account's session,
// HostedMove, the disk, Local State, the clock) is its Host, so that plan_end_smoke drives the same code with a played account service; plan_end.cc is the browser's Host.
//
// Threading: one sequence. Callbacks given to the Host may run at once, inside the call, or later; either way the engine goes on from a later Tick(). Nothing here throws.
#ifndef CRESCENT_PLAN_END_ENGINE_H_
#define CRESCENT_PLAN_END_ENGINE_H_

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#include "crescent/plan_end_policy.h"

// Chromium's checks ask for raw_ptr in a member, which this portable code cannot use: the mark base's RAW_PTR_EXCLUSION puts.
#if defined(__clang__)
#define CRESCENT_PLAN_END_PLAIN_PTR __attribute__((annotate("raw_ptr_exclusion")))
#else
#define CRESCENT_PLAN_END_PLAIN_PTR
#endif

namespace crescent::plan_end {

// A status as the service sends it; nullopt for one that cannot be read.
std::optional<Status> ParseStatus(const std::string& text);

// The one account signed in on this computer. `session` changes when the account signs in again or another Profile of it speaks for it: an answer to an earlier one is dropped.
struct Account {
  std::string id;  // "" when there is none
  std::string session;
};

class Host {
 public:
  virtual ~Host() = default;
  virtual Account account() = 0;
  // Some Profile of this computer, loaded or not, is still signed in to it: what is kept for an account nobody is signed in to is dropped.
  virtual bool StillSignedIn(const std::string& account) = 0;
  virtual Here here(const std::string& account) = 0;
  // One request to the account service as account().id, one at a time; `done` with status 0 when nothing answered. It may never run (the Profile closed).
  virtual void Send(const std::string& method, const std::string& path, const std::string& body, std::function<void(int status, std::string body)> done) = 0;
  // The library's size as a fresh signed status of the sync service says it (its GET /v2/status `bytes`), and the free space for it here; -1 for one that cannot be read.
  virtual void Measure(std::function<void(int64_t library_bytes, int64_t free_bytes)> done) = 0;
  // HostedMove (hosted_move.h). `done` runs once with "" when the move is booked and under way, else why not.
  virtual void StartHome(int64_t choice_version, std::function<void(std::string)> done) = 0;
  virtual void StartUpload(std::function<void(std::string)> done) = 0;
  virtual void CancelMove() = 0;
  virtual void RetryMove() = 0;
  virtual std::string Load() = 0;
  virtual void Save(const std::string& text) = 0;  // durable before it returns
  virtual int64_t Now() = 0;                       // milliseconds that only go forward, whatever the clock says
  virtual void Wake(int64_t delay_ms) = 0;         // Tick() after this long; replaces an earlier one
  virtual void ViewChanged() = 0;
  virtual void Trace(const std::string& line) = 0;  // QA: ids, codes and numbers only
};

class Engine {
 public:
  // Runs once with "" or a code the screens can explain (CodeFor, and "busy", "signedOut", "disk", "moving").
  using Done = std::function<void(std::string)>;

  explicit Engine(Host* host);  // `host` outlives it
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  void Start();    // at launch, once the moves kept here have been taken up
  void Tick();     // the time given to Wake has passed
  void Touched();  // something on this computer changed: the account, its pairing, a move, the name
  void Focused();  // a window was given focus
  void Read();     // read the status now

  // The person's choices. One at a time: a second while one is on its way is "busy".
  void Claim(Done done);
  void Retarget(std::string computer, Done done);
  void SpaceCheck(bool later, Done done);  // Try again (later false) and Later
  void CancelPlan(Done done);              // "moving": the library is coming here first, and view().wish says so until the plan is cancelled
  void ResumePlan(Done done);

  const View& view() const { return view_; }

 private:
  struct Choice {
    enum class Kind { kClaim, kRetarget, kSpace, kLater, kCancelPlan, kResume };
    Kind kind = Kind::kClaim;
    std::string computer;
    Done done;
  };
  struct Backoff {
    int tries = 0;
    int64_t until = 0;
    bool Ready(int64_t now) const { return now >= until; }
    void Failed(int64_t now) { until = now + RetryDelayMs(++tries); }
    void For(int64_t now, int64_t ms) { until = now + ms; }
    void Reset() { tries = 0, until = 0; }
  };
  // The answer of a request: its status, the code in it, the status of the plan it carries (null when none) and the computer it names as the Hub.
  struct Answer {
    int http = 0;
    std::string code, error, hub;
    int64_t retry_after_ms = 0;
    bool carried = false;  // it had a status, and it was applied
  };

  void Again();  // Tick() soon
  void Pump();
  void Follow(const Account& account);
  void Observe(const Here& here);
  void NoteMove(const MoveHere& move);
  void Ended(const MoveHere& move);
  std::optional<Step> Act(const Here& here);
  void Schedule(const std::optional<Step>& step);
  void Publish();

  void Begin(int64_t limit_ms);
  void End();
  void Abandon(const std::string& code);
  void Finish(const std::string& code);  // of the person's choice under way
  void Request(const std::string& method, const std::string& path, const std::string& body, std::function<void(const Answer&)> then);
  void Apply(const Status& status, const std::string& raw);

  bool ReportDue(const Here& here, int64_t now, std::string* key) const;
  void Report(const Here& here, const std::string& key);
  void ReadStatus();
  void CheckAndStart();
  void StartHome(int64_t choice_version);
  void StartUpload();
  void Started(Backoff* wait, const std::string& code);
  void MoveForCancel();
  void SayShort();
  void PostSpace(int64_t need_bytes, int64_t free_bytes, bool later, std::function<void(const Answer&)> then);
  void SendCancel(bool moved_first);

  void Choose(Choice choice);
  void RunChoice(const Here& here);
  void SpaceChoice(bool later, const Here& here);
  void CancelChoice(const Here& here);
  void Release();  // the person asked: nothing is held or waited out

  void Load();
  void Save();
  bool Fresh() const { return status_ && !from_disk_; }
  bool TargetHere() const;
  int64_t StatusNeed() const { return status_ && status_->size ? status_->size->need_bytes : -1; }

  CRESCENT_PLAN_END_PLAIN_PTR Host* const host_;
  View view_;
  Account account_;
  uint64_t generation_ = 0;  // bumped when what is under way is no longer wanted
  Memory memory_;
  std::optional<Status> status_;
  bool from_disk_ = false;
  bool sign_in_again_ = false;
  bool started_ = false, pumping_ = false, pump_due_ = false;
  bool busy_ = false;  // one request, or one start of a move, at a time
  int64_t busy_until_ = 0;
  std::optional<Choice> choice_;  // waiting its turn
  Done done_;                     // of the one under way
  bool read_due_ = false;
  int64_t read_not_before_ = 0, next_poll_ = 0;
  std::optional<int64_t> last_read_;
  int read_failures_ = 0;
  std::string reported_;  // what this computer last told the service about itself, in this run
  int64_t reported_at_ = 0, report_not_before_ = 0;
  int report_failures_ = 0;
  Backoff home_, upload_, cancel_;
  std::string reported_short_;  // the move whose wait for disk space the service has heard of
  std::string cancel_asked_;    // the move asked to close in this run: asked again after a restart, for the request does not outlive one
  std::optional<std::pair<int64_t, int64_t>> short_due_;  // a shortfall still to tell: needed, free
  bool plan_inactive_ = false;
  std::string error_;
  int64_t need_bytes_ = 0, free_bytes_ = -1;
  Step traced_;
};

}  // namespace crescent::plan_end

#endif  // CRESCENT_PLAN_END_ENGINE_H_
