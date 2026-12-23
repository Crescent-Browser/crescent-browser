// Copyright 2026 Crescent Authors. MIT License.
// What the page session verbs do (docs/plans/v0.2/cli-and-agents.md, sections 4.1 to 4.3): `open`, `back`, `forward`, `reload`, `close`, `tab`, `tab new`,
// `tab <tN|label>`, `tab close` and `tab adopt`. The rules are here: which tab a call is about, what it needs allowed, what it does and what the reply says.
// The browser does what it is told through ActionHost and PageHost. No Chromium: chromium/crescent/control_*.cc calls these, and ctest (crescent_control) tests them.
//
// A call is planned (PlanPageVerb: what it needs, or why it is refused), allowed (grants.h), planned again, and run (RunPageVerb). A verb that loads a page
// hands the loading back to the caller and finishes the reply when it is over (FinishNavigation).
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/control/actions.h"
#include "native/core/control/listing.h"
#include "native/core/control/page_read.h"
#include "native/core/control/page_session.h"
#include "native/core/control/protocol.h"

namespace crescent::control {

// What the browser says of a tab a page session holds or may be handed.
struct PageTabFacts {
  std::string url;
  std::string title;
  std::string site;         // the schemeful site: scheme and registrable domain (net::SchemefulSite), so sibling subdomains and other ports are one site; empty when it is not a web page
  bool attachable = false;  // MayAttachToPage (page_rules.h)
  bool loaded = true;       // it has its page: not unloaded, discarded or waiting to be opened
  std::string frame;        // the DevTools id of the primary main frame, as the browser has it; empty when it has none
  bool may_capture = true;  // no rule of an organization covers pictures of the page, and Crescent is not taking one of its own
  double device_scale = 1;  // device pixels to one of the view's
};

// A tab is named by TabFacts::live, and found in whichever window it is in now.
class PageHost {
 public:
  virtual ~PageHost() = default;
  // Nothing for a tab that is gone, is in no window now, or is not the Profile's in `profile_dir`.
  virtual std::optional<PageTabFacts> PageTab(const std::string& profile_dir, const std::string& live) = 0;
  // Whether the tab, of that Profile, exists and is in no window now, as while the person drags it. It is still its session's.
  virtual bool TabAway(const std::string& profile_dir, const std::string& live) = 0;
  // A new secret for a session: random, and never given twice.
  virtual std::string NewSessionKey() = 0;
  // Selects the tab in its window and brings the window forward (--focus).
  virtual void ShowTab(const std::string& live) = 0;
  // Closes exactly this tab, as ⌘W would, and says what became of it, all before it returns: a close never waits. A tab of a split view (kInSplit), a pin that a
  // session holds (kPinned) and a tab whose page asks before it is left (kWouldAsk) are looked at again as the close runs, and nothing is done to them.
  virtual CloseOutcome ClosePageTab(const std::string& live) = 0;
};

// A load the browser has to do, or wait for, before the reply goes.
struct PageNavigation {
  enum class Kind {
    kLoad,  // go to `url`
    kBack,
    kForward,
    kReload,
    kWait,  // a new tab, which already loads its address
  };
  Kind kind = Kind::kWait;
  std::string live;
  std::string url;  // of kLoad
  std::string profile_dir;
};
enum class NavigationOutcome {
  kLoaded,
  kStillLoading,  // the page is there and has not finished loading: the browser stopped waiting, or another page took its place first
  kFailed,        // the page did not load: `error` says why
  kReplaced,      // another navigation, or a stop, ended this one before its page had loaded
  kNoHistory,     // there is no page to go back or forward to
  kGone,          // the tab was closed
  kStopped,       // the person pressed Stop
  kAsked,         // the browser asks the person before it goes: a form would be sent again
  kReleased,      // the session no longer has the tab
};
struct NavigationResult {
  NavigationOutcome outcome = NavigationOutcome::kLoaded;
  std::string error;  // the browser's name for it
  // The page that was asked for, as the browser saw it when the call ended: not what the tab may show by the time the reply is made. Nothing when no page
  // was looked at.
  std::optional<PageTabFacts> page = std::nullopt;
};

// Follows the one main-frame navigation a page verb asked for, by the browser's id for it, so that the events of another load do not settle the call. The
// browser passes on what happens in the tab's main frame; each step says the outcome once there is one. Once the page asked for is there (its navigation
// committed), only that page decides: it loads, it fails, or another takes its place, which ends the call with it not loaded.
class LoadWatch {
 public:
  LoadWatch();
  LoadWatch(const LoadWatch&) = delete;
  LoadWatch& operator=(const LoadWatch&) = delete;
  ~LoadWatch();

  // The navigation asked for is `id`; `started` when it has started already. 0: the browser gave none to follow, so the end of the load is the end.
  std::optional<NavigationOutcome> Expect(int64_t id, bool started);
  // The step is a frame's, or did not start: there is no navigation of the tab's to follow. The call ends when the tab stops loading or another document
  // takes its place, and in neither case is the page said to have loaded, or told of.
  void ExpectFrame() {
    id_ = 0;
    frame_ = true;
  }
  // The step is one in history. A step that is given up without committing may be the browser starting it again as another kind (a page from the back cache that
  // would not restore, a step in the same document that needs another), and nothing says that it will: the call then stops following it, and ends as a frame's
  // step does, not said to have loaded.
  void ExpectHistory() { history_ = true; }
  // Whether a navigation that ended was given up (the `stopped` of Finished). One that did not commit is, when the network did not refuse it (`aborted`); a
  // step in history is, whatever the network said of it, `net::OK` too: the browser may start it again as another kind.
  bool GivenUp(bool committed, bool aborted) const { return !committed && (aborted || history_); }
  // A reload's navigation has no id until it starts: the next reload the browser begins is it.
  void ExpectReload();
  // The browser asks the person before it sends a form again. What they then do is theirs: a reload that follows is not followed.
  std::optional<NavigationOutcome> AsksFirst();
  // The person stayed on the page when it asked before being left: a navigation that had not started never will.
  std::optional<NavigationOutcome> Stayed();
  // A navigation started. `by_page`: the page's own (a redirect in script, a link, a click in the page). `reload`: it is a reload.
  std::optional<NavigationOutcome> Started(int64_t id, bool by_page, bool reload);
  // It ended. `ok`: it committed and is not an error page. `at_once`: nothing more to wait for (the same document, or the back cache). `stopped`: it was
  // given up, not refused by the network. `new_document`: it committed, and another document is in the tab for it.
  std::optional<NavigationOutcome> Finished(int64_t id, bool ok, bool at_once, bool stopped, bool new_document);
  // The main frame's document has loaded.
  std::optional<NavigationOutcome> DocumentLoaded();
  // The tab stopped loading.
  std::optional<NavigationOutcome> Stopped();
  // Whether what the tab shows is the page asked for: it is there, and nothing has taken its place. Before that, the tab shows the page it is leaving.
  bool Shows() const { return !frame_ && !replaced_ && (committed_ || (id_ && *id_ == 0)); }
  // It was there before anything was followed: a new tab whose load is over.
  void Loaded() { committed_ = true; }

 private:
  struct Ended {
    bool ok = false;
    bool at_once = false;
    bool stopped = false;
  };
  std::optional<NavigationOutcome> Settle(const Ended& ended);

  std::optional<int64_t> id_;  // of the navigation followed, once known
  bool reload_ = false;
  bool started_ = false;
  bool committed_ = false;
  bool replaced_ = false;
  bool frame_ = false;  // ExpectFrame
  bool history_ = false;  // ExpectHistory
  std::map<int64_t, Ended> early_;  // ended before the id was known
  std::set<int64_t> early_started_;  // and started
};

// Which page verb this is, or not one: the verbs of 4.1 to 4.3, the reads of 4.8 (IsReadVerb) and the acts of 4.9 (IsActVerb).
bool IsPageVerb(std::string_view verb);
// What is wrong with a page verb's arguments beyond their types (bad_args): the session's name, a label, an address, a selector (CheckReadArgs). Nothing for any other verb.
std::optional<Error> CheckPageArgs(const Request& request);

// What a call is about: taken when the person is asked, and compared before anything is done, or their answer recorded.
struct PageTarget {
  uint64_t session = 0;  // PageSession::serial of the named session; 0 with none
  std::string live;      // the tab; empty for a call about no tab
  std::string site{};    // the tab's, whatever the capability asked for names
};
// Why what the person was asked about is not what would be acted on now (tab_gone), or nothing.
std::optional<Error> CheckSameTarget(const PageTarget& asked, const PageTarget& now);

// Where a page call acts: the Profile's directory, or the place of a throwaway session (page_session.h). `error` when it can act nowhere.
struct PagePlace {
  std::string dir;
  std::optional<Error> error;
};
// `--isolated` starts a throwaway session, or goes on in the one of that name; a later call finds that session by its name alone. A name is one session of the
// Profile's, of either kind. Refused here, before any window or tab is looked at: `eval` in anything but a throwaway session (eval_not_allowed), handing one a
// tab of the person's, `--isolated` for the name of an ordinary session, and a call by the name of a throwaway session that ended without `close`: it would
// go on in the person's own Profile, which is not what its script thinks.
PagePlace ChoosePlace(const Request& request, const std::string& profile_dir, const PageSessions& sessions);

struct PagePlan {
  std::optional<Error> error;
  std::string capability;  // "open", "tabs.close", "page.act:<site>" or "tabs.adopt:<live id>"
  std::string holder;      // PageSession::holder() of the named session, when the caller showed its secret
  std::string about;       // and of the named session, shown or not
  std::string window;      // of the tab, or where a new tab goes
  PageTarget target;
  std::string identity;    // the archive id of the tab; empty when none
  std::string tab;         // "t2", for the log
  std::string address;     // what that tab shows, for the log
  std::string title;       // and its title, for the prompt
  // A read about a ref: what the ref stands for in the tab's last snapshot, and the document it was taken from (SessionTab::document).
  std::optional<SnapshotRef> ref;
  uint64_t document = 0;
};
// What refuses a call the person was asked about, planned again as `now`, or nothing. That it would now act on something else than they were asked about comes
// before whatever else is wrong with it: a tab that left a web page is gone from them, and not a page that cannot be used.
std::optional<Error> CheckAsked(const PageTarget& asked, const PagePlan& now);
// The same for a call that waited only for what is stored to be read: one sent for a session's tab acts on that session and that tab, or on nothing.
std::optional<Error> CheckWaited(const PageTarget& asked, const PagePlan& now);
// What `tab adopt` says while a private or Guest window is open and not minimized (PrivateWindowOpen).
Error PrivateWindowError();
// `facts` are the Profile's, read as the call is looked at; its private windows and every other Profile's are never used. `profile_dir` is a PagePlace's: in a
// throwaway session's, `facts` are of that context alone, every verb needs `page.isolated`, and no site is asked about.
PagePlan PlanPageVerb(const Request& request,
                      const std::string& profile_dir,
                      const BrowsingFacts& facts,
                      const PageSessions& sessions,
                      PageHost& pages);

// What of a page a reply may say: its address and title only to a caller who holds tabs.read, or page.read of its site.
struct PageReads {
  bool tabs = false;
  std::function<bool(const std::string& site)> site;
  bool Allows(const std::string& of) const { return tabs || (!of.empty() && site && site(of)); }
};

struct PageResult {
  Reply reply;
  std::optional<PageNavigation> navigate;
  std::optional<ReadJob> read;  // a read verb: the caller asks the page (PageReader), and ends the call with FinishRead
  std::vector<std::string> ended;  // the holders of sessions that ended: their grants go
};
// Does what `plan`, which holds no error and is allowed, says.
PageResult RunPageVerb(const Request& request,
                       const PagePlan& plan,
                       const std::string& profile_dir,
                       const BrowsingFacts& facts,
                       PageSessions& sessions,
                       ActionHost& host,
                       PageHost& pages,
                       const PageReads& reads,
                       int64_t now_ms,
                       ActionLog* log);
// The reply once the load is over. `now` is what the tab shows then; nothing when it is gone.
Reply FinishNavigation(Reply reply, const NavigationResult& result, const PageReads& reads, ActionLog* log);

// Before a call, and from time to time: ends the sessions that ran out and drops the tabs the person closed. A tab that is in no window only for now stays.
// In a throwaway session's place every tab is the session's, whoever opened it: a pop-up, or one the person opened in that window.
// The holders of those that ended.
std::vector<std::string> SweepSessions(PageSessions& sessions, const std::string& profile_dir, const BrowsingFacts& facts, PageHost& pages, int64_t now_ms);

// ---- Closes ----

// What the closes of a call came to for the sessions: a tab that is closed is let go of, and one that was not closed (in a split view,
// pinned, or asking) stays, as does one `close --tabs` left open that the session lets go. The holders of sessions that ended with that.
std::vector<std::string> NoteCloses(PageSessions& sessions, ActionLog& log);
// The reply of `tabs close`, `tabs archive`, `tab close` or `close --tabs`, from what its closes came to. `left` are the tabs `close --tabs` did not close, each
// with its reason.
void FillCloses(const Request& request, const std::vector<CloseCall>& closes, const PageSessions& sessions, const std::string& profile_dir, Reply& reply,
                const std::vector<LeftOpen>& left = {});

// A session's tab that an action names, as it was when the call was looked at.
struct SessionWord {
  std::string word;      // "t2", as the request has it
  uint64_t session = 0;  // PageSession::serial
  std::string live;
  bool operator==(const SessionWord&) const = default;
};
// Says which live tabs the words of an action that are a session's ("t2") stand for, and gives `pin` without a tab the word of the session's active one.
// `opened` is set for `pin` when the session itself opened the tab (CapabilityToPinTab). The error of a word the session has no tab for, or of `pins move`, which
// takes a pin's id.
std::optional<Error> UseSessionTabs(Request& request, const std::string& profile_dir, const PageSessions& sessions, bool* opened, std::vector<SessionWord>* taken);
// Why the words no longer stand for those tabs (tab_gone), or nothing: the session ended, or let one go.
std::optional<Error> CheckSessionTabs(const std::vector<SessionWord>& taken, const std::string& profile_dir, const std::string& name, const PageSessions& sessions);
// The words and their tabs, as FindTabs takes them.
std::map<std::string, std::string> HeldWords(const std::vector<SessionWord>& taken);

}  // namespace crescent::control
