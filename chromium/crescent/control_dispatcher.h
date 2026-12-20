// Copyright 2026 Crescent Authors. MIT License.
// What a request of the control channel does (docs/plans/v0.2/cli-and-agents.md, sections 2.4 to 2.7 and 3.3): the checks of native/core/control/server.h,
// the grant (control_grants.h) with the browser's own prompt where one is missing, the verb's handler, and one line of the script log, written before the reply
// goes. UI thread only.
//
// The verbs so far: status, config reload, commands list, commands run, the four lists (tabs, spaces, pins and folders: native/core/control/listing.h), log,
// and the actions on tabs, Spaces, pins and folders (tabs open, close, archive, mute and move, spaces new and switch, pins add and move, pin, folders new and
// move: native/core/control/actions.h). Another verb of the table is refused with `unsupported`, and nobody is asked to allow it.
#ifndef CRESCENT_CONTROL_DISPATCHER_H_
#define CRESCENT_CONTROL_DISPATCHER_H_

#include <stdint.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/time/tick_clock.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/control_connection.h"
#include "crescent/control_grants.h"
#include "native/core/control/actions.h"
#include "native/core/control/grants.h"
#include "native/core/control/listing.h"
#include "native/core/control/script_log.h"
#include "native/core/control/server.h"

namespace crescent {

class ConfigService;

// What became of asking for the prompt to be shown.
enum class PromptShown {
  kShown,
  kBusy,      // the window has a dialog or a sheet of its own: ask again a little later
  kNoWindow,  // there is no window to ask in
};

// What the dispatcher asks the browser around it, so that a test can answer in its place. What the actions change is control::ActionHost's.
class ControlHost : public control::ActionHost {
 public:
  ~ControlHost() override = default;
  // Every Profile of the data folder: whether it is loaded, and whether it is the one a script acts in when it names none.
  virtual std::vector<control::ProfileFacts> Profiles() = 0;
  // Every window, the most recently used first.
  virtual std::vector<control::WindowFacts> Windows() = 0;
  // Shows the prompt in a normal window that is neither private nor Guest: the one numbered `window` when the request acts in one, else the best of them
  // (control::ChoosePromptWindow). No window is opened for it, and it is not put behind another dialog. Unless the result is kShown, `answered` is dropped;
  // else it runs at most once and never during this call, with the button pressed, or "Not now" for a dialog that went without one. It does not run after
  // ClosePrompt().
  virtual PromptShown ShowPrompt(const std::string& profile_dir,
                                 const std::string& window,
                                 control::PromptText text,
                                 std::vector<control::PromptChoice> choices,
                                 base::OnceCallback<void(control::PromptChoice)> answered) = 0;
  // Takes the prompt away unanswered.
  virtual void ClosePrompt() = 0;
  // Runs the command with this id in the window with this number.
  virtual control::RunOutcome RunCommand(const std::string& window, const std::string& id) = 0;
  // What the read verbs list of the Profile in this directory: its Spaces, folders and pins, and the tabs of its normal windows, the most recently used window
  // first. Nothing for a Profile that is not loaded. With `settle_pins`, for a reply that lists pins or tabs, a change to a pin that is still to be carried to
  // the other windows is carried before anything is read.
  virtual control::BrowsingFacts Browsing(const std::string& profile_dir, bool settle_pins) = 0;
};

class ControlDispatcher {
 public:
  // Writes one line of the script log and runs `done` once it is written, or could not be.
  using Log = base::RepeatingCallback<void(control::LogContext, control::Request, base::OnceClosure done)>;
  // Gives the script log's recent lines, the oldest first.
  using ReadLog = base::RepeatingCallback<void(base::OnceCallback<void(std::vector<std::string>)>)>;

  // `host` and `grants` outlive the dispatcher. `config` may be gone, or null in a run without a config service. `clock` times the rest after "Not now"; `hold`
  // is how long a request waits for the person.
  ControlDispatcher(ControlHost* host,
                    ControlGrants* grants,
                    base::WeakPtr<ConfigService> config,
                    Log log,
                    const base::TickClock* clock,
                    base::TimeDelta hold);
  ControlDispatcher(const ControlDispatcher&) = delete;
  ControlDispatcher& operator=(const ControlDispatcher&) = delete;
  ~ControlDispatcher();

  // What `log` reads, and how long a reply's line may be (tests give a shorter one).
  void SetLogReader(ReadLog read_log) { read_log_ = std::move(read_log); }
  void SetReplyLimit(size_t limit) { reply_limit_ = limit; }

  // The browser's version, as the hello and `status` give it.
  void SetVersion(std::string version) { version_ = std::move(version); }

  void Hello(base::OnceCallback<void(control::HelloData)> reply);
  // `reply` gets the reply's line.
  void Dispatch(ControlCall call, base::OnceCallback<void(std::string)> reply);
  // A connection closed: what waited on it is dropped, with its prompt and its "Allow once" grants.
  void ConnectionClosed(const std::string& connection);
  // The channel is closing: the same for every connection.
  void DropAll();

 private:
  struct Pending {
    Pending();
    Pending(Pending&&);
    ~Pending();
    ControlCall call;
    std::string profile_dir;
    std::string capability;
    std::string window;  // the one the request acts in, chosen before any grant (control::ChooseRequestWindow)
    control::ActionLog acted;  // what an action named or opened, for the log
    std::string asked;   // how the prompt ended, for the log; empty when the request waited on none
    bool not_loaded = false;  // refused because the stored grants were not read in time
    base::TimeTicks started;
    base::OnceCallback<void(std::string)> reply;
    // While it waits for the grants to be read, which the system may hold up: no longer than a waiting ask.
    std::unique_ptr<base::OneShotTimer> load_timer;
  };
  // What the prompt says of one ask, kept while the ask waits (a client that would not wait has no request left to take it from).
  struct Words {
    Words();
    Words(Words&&);
    ~Words();
    control::PromptFacts facts;
    std::string profile_dir;
    std::string window;  // of commands run: the prompt is asked there
    // How long the ask is held, the same for a client that waits and one that does not: the one prompt is nobody's to keep.
    std::unique_ptr<base::OneShotTimer> timer;
  };

  // Looks at the grant of the request that waits under `ticket` for the grants to be read.
  void Authorize(uint64_t ticket);
  // The grants were not read in time: the request is refused, whether it would wait or not.
  void NotRead(uint64_t ticket);
  void Run(Pending pending);
  void Refuse(Pending pending, control::GrantRefusal why);
  // A held request whose connection is gone: logged, never answered.
  void Abandon(Pending pending);
  void Reloaded(Pending pending);
  void LogRead(Pending pending, std::vector<std::string> lines);
  // What a list or `log` may show this request's caller.
  control::ListContext ListContextFor(const Pending& pending) const;
  void Finish(Pending pending, control::Reply answer);
  // Shows the prompt of the oldest ask, when it is not the one on screen.
  void ShowNext();
  // The name of the Profile in this directory, or the directory.
  std::string ProfileName(const std::string& dir);
  void Answered(uint64_t ticket, control::PromptChoice choice);
  void TimedOut(uint64_t ticket);
  // Runs or refuses the held requests an answer decided.
  void Settle(control::PromptChoice choice, const std::vector<control::GrantGate::Settled>& settled);
  // Settings allowed what was refused.
  void Released(std::vector<control::GrantGate::Settled> settled);
  int64_t NowMs() const;

  const raw_ptr<ControlHost> host_;
  const raw_ptr<ControlGrants> grants_;
  const base::WeakPtr<ConfigService> config_;
  const Log log_;
  const raw_ptr<const base::TickClock> clock_;
  const base::TimeDelta hold_;
  std::string version_;
  ReadLog read_log_;
  size_t reply_limit_ = control::kMaxReplyLine;

  uint64_t last_ticket_ = 0;
  uint64_t showing_ = 0;                // the ticket of the prompt on screen; 0 for none
  base::OneShotTimer retry_;            // while the prompt waits for another dialog to close
  std::map<uint64_t, Pending> loading_;  // until the grants have been read
  std::map<uint64_t, Pending> waiting_;  // held for the person
  std::map<uint64_t, Words> asks_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlDispatcher> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_DISPATCHER_H_
