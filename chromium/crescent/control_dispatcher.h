// Copyright 2026 Crescent Authors. MIT License.
// What a request of the control channel does (docs/plans/v0.2/cli-and-agents.md, sections 2.4 to 2.7 and 3.3): the checks of native/core/control/server.h,
// the grant (control_grants.h) with the browser's own prompt where one is missing, the verb's handler, and one line of the script log, written before the reply
// goes. UI thread only.
//
// The verbs so far: status, config reload, mode list and set, theme check, render and look, commands list, commands run, the four lists (tabs, spaces, pins and folders:
// native/core/control/listing.h), log,
// and the actions on tabs, Spaces, pins and folders (tabs open, close, archive, mute and move, spaces new and switch, pins add and move, pin, folders new and
// move: native/core/control/actions.h), the page sessions (open, back, forward, reload, close and tab: native/core/control/page_verbs.h) and the reads of a page
// (snapshot, get, is and wait: native/core/control/page_read.h and page_reader.h). Another verb of
// the table is refused with `unsupported`, and nobody is asked to allow it.
//
// The page sessions live here, for as long as the channel is open. A page verb is planned (what it needs, from what its tab shows), allowed, planned again, run,
// and answered once its page has loaded. What the person is asked about is checked again before their answer is recorded.
#ifndef CRESCENT_CONTROL_DISPATCHER_H_
#define CRESCENT_CONTROL_DISPATCHER_H_

#include <stdint.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/synchronization/atomic_flag.h"
#include "base/time/tick_clock.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/control_connection.h"
#include "crescent/control_grants.h"
#include "native/core/config/themed_status.h"
#include "native/core/control/actions.h"
#include "native/core/control/grants.h"
#include "native/core/control/listing.h"
#include "native/core/control/page_reader.h"
#include "native/core/control/page_session.h"
#include "native/core/control/page_verbs.h"
#include "native/core/control/script_log.h"
#include "native/core/control/script_runs.h"
#include "native/core/control/record.h"
#include "native/core/control/server.h"

namespace crescent {

class ConfigService;

// What became of asking for the prompt to be shown.
enum class PromptShown {
  kShown,
  kBusy,      // the window has a dialog or a sheet of its own: ask again a little later
  kNoWindow,  // there is no window to ask in
};

// What the dispatcher asks the browser around it, so that a test can answer in its place. What the actions change is control::ActionHost's, what the page
// verbs look at is control::PageHost's, and what the read verbs ask of a page (the protocol, the page's events and the time) is control::CdpPort's.
class ControlHost : public control::ActionHost, public control::PageHost, public control::CdpPort {
 public:
  ~ControlHost() override = default;
  // Every Profile of the data folder: whether it is loaded, and whether it is the one a script acts in when it names none.
  virtual std::vector<control::ProfileFacts> Profiles() = 0;
  // Every window, the most recently used first.
  virtual std::vector<control::WindowFacts> Windows() = 0;
  // Shows the prompt in a normal window that is neither private nor Guest: the one numbered `window` when the request acts in one, else the best of them
  // (control::ChoosePromptWindow). No window is opened for it, and it is not put behind another dialog. Unless the result is kShown, `answered` is dropped;
  // else it runs at most once and never during this call, with the button pressed, or "Not now" for a dialog that went without one. It does not run after
  // ClosePrompt(). `access` is what was picked in a site's prompt (PromptText::access), kAsAsked for any other.
  virtual PromptShown ShowPrompt(const std::string& profile_dir,
                                 const std::string& window,
                                 control::PromptText text,
                                 std::vector<control::PromptChoice> choices,
                                 base::OnceCallback<void(control::PromptChoice, control::SiteAccess)> answered) = 0;
  // Takes the prompt away unanswered.
  virtual void ClosePrompt() = 0;
  // Whether any window shows the picker of a new split pane, whose blank page is discarded when anything else takes the bar's place or the window's focus.
  virtual bool SplitPickerShowing() = 0;
  // Runs the command with this id in the window with this number. Not while SplitPickerShowing(): kBusy.
  virtual control::RunOutcome RunCommand(const std::string& window, const std::string& id) = 0;
  // Why the command cannot be run for what that window shows, asked before RunCommand: `commands run` then answers this. Nothing for every command whose own run
  // says enough. superboost.toggle_site says which boosts there are when it cannot tell which to switch, and why a switch cannot be moved.
  virtual std::optional<control::Error> RunRefusal(const std::string& window, const std::string& id);
  // What the read verbs list of the Profile in this directory: its Spaces, folders and pins, and the tabs of its normal windows, the most recently used window
  // first. Nothing for a Profile that is not loaded. With `settle_pins`, for a reply that lists pins or tabs, a change to a pin that is still to be carried to
  // the other windows is carried before anything is read.
  virtual control::BrowsingFacts Browsing(const std::string& profile_dir, bool settle_pins) = 0;
  // Loads, or waits for the load of, the tab a page verb names. `done` runs once, later, and never during this call.
  virtual void Navigate(control::PageNavigation navigation, base::OnceCallback<void(control::NavigationResult)> done) = 0;
  // Told whenever the page sessions may have changed: the tabs they hold, how many sessions there are, and the places of the throwaway ones among them. The
  // browser lets go of what is no longer held, marks what is, and ends every throwaway context whose place is not one of `places`. It may be told from inside a
  // window of one, so nothing of it is destroyed during the call.
  virtual void ShowSessions(const std::vector<control::HeldTab>& tabs, size_t sessions, const std::vector<std::string>& places) = 0;
  // `theme check` (`check`) or `theme render`: the theme templates' pass, for every template or for `only` (a template by file name or output name; empty: all). `done`
  // runs once, later, with what the pass did, or with none when this browser has no theme templates running yet. Nothing else is asked of the pass: a Replace or a Leave
  // is the person's, from Settings (crescent/themed_service.h, Answer), and no verb carries one.
  virtual void RenderThemes(bool check, const std::string& only, base::OnceCallback<void(std::optional<config::ThemedStatus>)> done) = 0;
  // Set, on the UI thread, once nobody wants a look any more: its caller went, its time is over, or the scripts were stopped. Any thread may ask.
  using LookStop = base::RefCountedData<base::AtomicFlag>;
  // `theme look`: draws the theme with this id (config::IsThemeId), which need not be in use, and works out its checks. `done` runs once, later or during the call,
  // with why not or with the look, also when `stop` was set meanwhile: the dispatcher counts the looks that have not answered. `stop` is asked before each step, and a
  // stopped look goes no further. A look does not hold up the browser's shutdown. Nothing the person sees or has set changes: no theme is installed, and no window,
  // event or hook hears of it. Nothing is written but the control channel's usual line in the script log, which is not the host's. A host that cannot says so.
  virtual void LookAtTheme(const std::string& id, scoped_refptr<LookStop> stop, base::OnceCallback<void(std::optional<control::Error>, control::ThemeLook)> done);
  // `mods add` (`source`) and `mods update` (`update_id`): puts a version where a person reviews it (crescent/mods_add.h), and never approves or turns on. `done` has why
  // not, or nothing and the version. A host that cannot says so.
  virtual void AddMod(const std::string& source, const std::string& update_id, base::OnceCallback<void(std::string, control::ModAdded)> done);
  // The mods of the Profile in `profile_dir` as its engine knows them, and the config folder they are in; nullopt when the Profile has no engine.
  virtual std::optional<std::vector<control::ModFacts>> ModStates(const std::string& profile_dir, std::string* folder);
  // A `record` verb. Who starts a film was allowed to. `done` runs once, later or during the call, with why not or with the reply's data (native/core/control/record.h). Only recordings that
  // scripts started are looked at or touched. A host that cannot record says so.
  virtual void Record(control::RecordAsk ask, base::OnceCallback<void(std::optional<control::Error>, control::Json)> done);
  // Ends a film that a script started, and keeps what was filmed. Whether there was one.
  virtual bool StopScriptFilm();
  virtual bool ScriptFilms();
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
  // How long a `theme look` may take (tests give a shorter one).
  void SetLookLimit(base::TimeDelta limit) { look_limit_ = limit; }

  // The browser's version, as the hello and `status` give it.
  void SetVersion(std::string version) { version_ = std::move(version); }

  void Hello(base::OnceCallback<void(control::HelloData)> reply);
  // `reply` gets the reply's line.
  void Dispatch(ControlCall call, base::OnceCallback<void(std::string)> reply);
  // A connection closed: what waited on it is dropped, with its prompt and its "Allow once" grants.
  void ConnectionClosed(const std::string& connection);
  // The channel is closing: the same for every connection.
  void DropAll();

  // ---- The person's Stop (section 4.4) ----

  // Stop on a tab: the session that holds it lets it go, what it was allowed on `site`, the tab's, ends, and what of it waits for the person or for a page
  // is refused. A film that began in the session ends. `live` is the tab's TabFacts::live. Nothing for a tab no session holds.
  void StopTab(const std::string& live, const std::string& site);
  // Stop all scripts: everything that waits or loads is dropped and every session ends, before this returns. Closing the connections, and dropping what they
  // had already posted, is the listener's (ControlService).
  void StopSessions();
  // "Stop this script" (section 2.7), for one run of a script: its page sessions end, what it was allowed once or for a session ends, and what of it waits, loads or is
  // read is dropped, before this returns. The tabs stay open. Closing the connections is the listener's (ControlService), which needs their names.
  struct RunStopped {
    RunStopped();
    RunStopped(RunStopped&&);
    ~RunStopped();
    std::vector<std::string> connections;
    size_t sessions = 0;
    bool film = false;  // it was filming
  };
  RunStopped StopRun(const control::ScriptRun& run);
  // Whether StopRun would find anything.
  bool HasRun(const control::ScriptRun& run) const {
    return !runs_.ConnectionsOf(run).empty() || !runs_.SessionsOf(run).empty() || (film_run_ == run && host_->ScriptFilms());
  }
  // The tab's page has another document now (a navigation that committed in its main frame, a page restored from the cache, a page that took the place of
  // another): the refs of its last snapshot end (section 4.2). `live` is the tab's TabFacts::live. Nothing for a tab no session holds.
  void NewDocument(const std::string& live);
  // The tabs or the windows of the throwaway session in this place changed. A tab that came is the session's. With no window of it left (`open` false) the
  // session ends, as it does with its last tab. Nothing for a place no session is in.
  void ThrowawayChanged(const std::string& place, bool open);
  // A page that a script's act opened from the tab `from`, in the person's own Profile: whether the session that holds that tab may take it
  // (control::PageSessions::MayAddOpened), and, once it is a tab, that it does. The session's active tab stays. A tab gives no right to its site.
  bool MayTakeOpened(const std::string& from) const;
  bool TakeOpened(const std::string& from, const std::string& live, const std::string& identity);
  // A private or Guest browser was added, in any Profile: a question about handing over a tab, on screen or waiting, is taken away and answered
  // `private_window`. Nothing for a window that is restored from the Dock later.
  void PrivateWindowAdded();

 private:
  // Takes an ask away, on screen or waiting, and answers what waited on it with `error`.
  void RefuseAsk(uint64_t ticket, control::Error error);
  // Busy, for a request that changes anything while any window shows a split pane's picker: what it does could take a window's focus, and a picker that loses
  // it discards its pane. Nothing for a read, or when no picker shows.
  std::optional<control::Error> PickerBusy(const control::Request& request);
  // Busy, for a request that is about to ask the person, whatever it is: the question is a dialog of a window, and it takes the focus from a picker. Nothing
  // when no picker shows.
  std::optional<control::Error> AskBusy(const control::Request& request);
  // The request in words for a refusal: a command's id, else the verb's name as the CLI writes it.
  static std::string WordsOf(const control::Request& request);
  struct Pending {
    Pending();
    Pending(Pending&&);
    Pending& operator=(Pending&&);
    ~Pending();
    ControlCall call;
    std::string profile_dir;  // the Profile's, also for a throwaway session of it: what grants, limits and the log go by
    std::string place;        // of a page verb: where it acts (control::ChoosePlace), the same directory or a throwaway session's place
    std::string capability;
    std::string window;  // the one the request acts in, chosen before any grant (control::ChooseRequestWindow)
    std::string session;  // of a page verb: control::PageSession::holder(), when the caller showed the session's secret
    std::string about;    // of a page verb: the holder of the session it is about, shown or not
    std::string title;    // of the tab a page verb is about, for the prompt
    std::string of_session;  // the name of the page session the request is about; empty with none
    control::PageTarget asked_about;  // of a page verb: its session and tab as they were when it was planned
    std::vector<control::SessionWord> words;  // of an action: the tabs its "t2"s stood for then
    bool prompted = false;  // it waited for the person
    bool waited = false;    // for the stored grants, during which a session can end or move to another tab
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
    std::string of_session;  // Pending::of_session
    // What it was asked about, as Pending has it, to be looked at again when the person answers.
    control::Request request;
    control::PageTarget asked_about;
    std::vector<control::SessionWord> words;
    // How long the ask is held, the same for a client that waits and one that does not: the one prompt is nobody's to keep.
    std::unique_ptr<base::OneShotTimer> timer;
  };

  // A request whose page is loading: its reply is made, and finished when the page has loaded.
  struct Navigating {
    Navigating();
    Navigating(Navigating&&);
    ~Navigating();
    Pending pending;
    control::Reply reply;
    std::string live;  // the tab that loads
    uint64_t serial = 0;  // and the session that had it then
  };

  // A request whose page is being read: its reply is made, and finished (control::FinishRead) when the page has answered.
  struct Reading {
    Reading();
    Reading(Reading&&);
    ~Reading();
    Pending pending;
    control::Reply reply;
    control::ReadJob job;
    std::shared_ptr<control::PageReader> reader;
  };

  // Waits until the stored grants are read, then looks at the request's grant.
  void Await(Pending pending);
  // Looks at the grant of the request that waits under `ticket` for the grants to be read.
  void Authorize(uint64_t ticket);
  // ---- Page sessions ----
  // The Profile as it is now, after the sessions that ran out ended and the tabs that were closed left theirs.
  control::BrowsingFacts Look(const std::string& profile_dir);
  // Where a page call acts now, with what is there: Look, once the place is known. Why it can act nowhere, or nothing.
  std::optional<control::Error> Place(const control::Request& request, const std::string& profile_dir, std::string* place, control::BrowsingFacts* facts);
  control::PagePlan PlanPage(Pending& pending, const control::BrowsingFacts& facts);
  void RunPage(Pending pending);
  void Navigated(uint64_t ticket, control::NavigationResult result);
  // Asks the page for what a read verb wants; `Read` ends the call when it has answered.
  void StartRead(Pending pending, control::Reply reply, control::ReadJob job);
  void Read(uint64_t ticket, control::ReadOutcome outcome);
  // Whether this session still holds the tab with this document (control::PageSessions::Holds): what a read asks before each of its steps.
  bool HoldsDocument(const std::string& live, uint64_t session, uint64_t document) const;
  // What is read of the page of this session's tabs, or of any session, is dropped: the reader stops, and the call is answered with `error`. The log has
  // each one, as for any call that ends.
  void CancelReads(const std::function<bool(const Reading&)>& which, const control::Error& error);
  // Stop: what of this session waits for the person, or for its page, is over.
  void CancelSession(const std::string& profile_dir, const std::string& name);
  // Ends the throwaway session in this place, with all that waits for it.
  void EndThrowaway(const std::string& place);
  // A session's "t2" in the words of an action, and `pin` without a tab (control::UseSessionTabs).
  std::optional<control::Error> UseSessions(Pending& pending);
  // What these sessions were allowed ends, and what of theirs waited for the person is refused.
  void EndSessions(const std::vector<std::string>& holders);
  // Tells the browser what the sessions hold now.
  void ShowSessions();
  // From time to time, while there is a session: the ones that ran out end.
  void SweepIdle();
  control::Ask AskFor(const Pending& pending) const;
  // What a page verb's reply may show this request's caller.
  control::PageReads ReadsFor(const Pending& pending) const;
  // The grants were not read in time: the request is refused, whether it would wait or not.
  void NotRead(uint64_t ticket);
  void Run(Pending pending);
  void Refuse(Pending pending, control::GrantRefusal why);
  // A held request whose connection is gone: logged, never answered.
  void Abandon(Pending pending);
  void Reloaded(Pending pending);
  void ThemeRendered(Pending pending, std::optional<config::ThemedStatus> status);
  // `mode list` and `mode set`.
  control::Reply AnswerModes(const control::Request& request);
  void ModAddDone(Pending pending, std::string error, control::ModAdded added);
  // ---- `theme look` ----
  // One look at a time, whoever asks, and a rest after each, so that a program that asks again and again leaves the UI thread to the person: another caller gets
  // `busy`. A look that takes longer than look_limit_ is answered `timeout`, told to stop, and makes room for the next; what it still answers is thrown away. The host may
  // be stuck in it (a theme on a volume that does not answer), so at most kMostLooks are at the host at once: beyond that it is `busy` too.
  void StartLook(Pending pending);
  void BeginLook();
  void LookDone(uint64_t number, std::optional<control::Error> error, control::ThemeLook look);
  // The caller that waits for a look, if there is one, gets this instead, and the look is told to stop.
  void EndLook(control::Error error);
  // ---- `record` ----
  // What `record start` films first, and what it needs: in a throwaway session it is the session's own pages, and nobody is asked. Why it cannot, or nothing.
  std::optional<control::Error> PlaceFilm(Pending& pending, std::string* live);
  void RunRecord(Pending pending);
  void RecordDone(Pending pending, std::optional<control::Error> error, control::Json data);
  void LogRead(Pending pending, std::vector<std::string> lines);
  // What a list or `log` may show this request's caller.
  control::ListContext ListContextFor(const Pending& pending) const;
  void Finish(Pending pending, control::Reply answer);
  // Shows the prompt of the oldest ask, when it is not the one on screen.
  void ShowNext();
  // The name of the Profile in this directory, or the directory.
  std::string ProfileName(const std::string& dir);
  void Answered(uint64_t ticket, control::PromptChoice choice, control::SiteAccess access);
  // Why what the person is asked about is not what their answer would be about now, or nothing.
  std::optional<control::Error> Stale(uint64_t ticket);
  void TimedOut(uint64_t ticket);
  // Runs or refuses the held requests an answer decided.
  void Settle(control::PromptChoice choice, const std::vector<control::GrantGate::Settled>& settled);
  // Settings allowed what was refused.
  void Released(std::vector<control::GrantGate::Settled> settled);
  // A grant may have been taken back: an act that ran under it ends.
  void GrantsChanged();
  void CheckActs();
  int64_t NowMs() const;

  const raw_ptr<ControlHost> host_;
  const raw_ptr<ControlGrants> grants_;
  base::CallbackListSubscription grants_changed_;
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
  std::map<uint64_t, Navigating> navigating_;
  std::map<uint64_t, Reading> reading_;
  control::PageSessions pages_;
  control::ScriptRuns runs_;
  base::RepeatingTimer sweep_;
  std::optional<control::ScriptRun> film_run_;  // whose film was started last
  std::string film_session_;                    // and the holder of the page session it began in

  std::optional<Pending> look_;        // who waits for a look
  scoped_refptr<ControlHost::LookStop> look_stop_;  // of the look the host is at for them; null before it is asked
  uint64_t look_number_ = 0;           // of that look
  size_t looks_out_ = 0;               // the looks the host has not answered: that one, and those that were given up
  base::TimeTicks look_ended_;         // when the last one was answered or given up
  base::OneShotTimer look_rest_;       // until the next look may begin
  base::OneShotTimer look_timer_;      // until the caller is told that it takes too long
  base::TimeDelta look_limit_ = base::Seconds(10);

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlDispatcher> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_DISPATCHER_H_
