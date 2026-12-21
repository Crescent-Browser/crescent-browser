// Copyright 2026 Crescent Authors. MIT License.
// The grants of the control channel as plain state (docs/plans/v0.2/cli-and-agents.md, section 2.6): what a script holds and for how long, who waits for the
// person, what the person refused, and the words and buttons of the prompt. No clock, no storage and no window here: the browser passes the time, keeps the
// stored table in its sealed file (chromium/crescent/control_grants.h) and draws the dialog (control_prompt.h). ctest (crescent_control) tests it.
//
// Four holders. "Once" is one connection, which is one run of the tool, and ends when it closes. A page session holds a site's grant for a caller that shows the
// session's secret: it ends with the session, on Stop, after kSessionGrantIdleMs without use, or kSessionGrantMaxMs after it was given. "Until quit" is this
// launch of the browser. "Always" is the stored table, which never holds a site's grant (capabilities.h).
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/command/command.h"  // Actor: who edits
#include "native/core/control/capabilities.h"

namespace crescent::control {

// Asks that wait behind the one being shown; one more is refused.
inline constexpr size_t kMaxWaitingPrompts = 3;
// After "Not now", the same grant is not asked for again in this long.
inline constexpr int64_t kRefusalRestMs = int64_t{10} * 60 * 1000;
// How long a request is held while the person has not answered.
inline constexpr int64_t kPromptHoldMs = 60 * 1000;
// An allow button takes no input this long after the prompt appeared.
inline constexpr int64_t kPromptGuardMs = 500;
// A page session's grant of a site ends after this long without use, and after this long whatever the use.
inline constexpr int64_t kSessionGrantIdleMs = int64_t{15} * 60 * 1000;
inline constexpr int64_t kSessionGrantMaxMs = int64_t{4} * 60 * 60 * 1000;

// ---- The prompt ----

enum class PromptChoice { kNotNow, kOnce, kUntilQuit, kAlways };
// What the person picked in a site's prompt: "Read only" or "Read and control". kAsAsked for a prompt that has no such choice.
enum class SiteAccess { kAsAsked, kRead, kAct };
// The buttons for `capability`, left to right. The last is the default: "Not now", at the right end, where a click that was meant for the main button of a
// dialog lands. Before it come the allows, the broadest first. A capability that cannot be allowed "always" has no such button.
std::vector<PromptChoice> PromptChoices(const Capability& capability);
std::string_view ChoiceLabel(PromptChoice choice);
// The same for the prompt of this capability: a site's and a tab's have words of their own. `session` is whether the caller showed a page session's secret.
std::string_view ChoiceLabel(PromptChoice choice, const Capability& capability, bool session);
// Whether a button takes a click or a key `ms_since_shown` after the prompt appeared: "Not now" always, an allow only from kPromptGuardMs on.
bool ChoiceTakesInput(PromptChoice choice, int64_t ms_since_shown);

// When the half second starts. A dialog that was asked for may not be on screen yet (another sheet in front of it, a minimized window, another Space), so the
// time runs from the moment the person can see it and type into it, and runs again each time that comes back.
class PromptGuard {
 public:
  // Told whether the prompt is in view and has the keyboard, whenever that may have changed. True when this changed it.
  bool Look(bool in_view, int64_t now_ms);
  bool in_view() const { return since_ms_.has_value(); }
  // Whether a press of `choice` at `at_ms` counts.
  bool TakesInput(PromptChoice choice, int64_t at_ms) const;

 private:
  std::optional<int64_t> since_ms_;
};

// Who asked and for what, as the browser knows it: the facts of one connection (ControlCall) and of the request.
struct PromptFacts {
  std::string capability;
  std::string client;               // the hello's words: the program's own claim
  std::string exe;                  // the program's path; may be empty
  int64_t pid = 0;
  std::optional<std::string> chat;  // "<chat id>:<secret>": only the id is shown
  std::string command;              // of `commands run`: the command's id
  std::string starter;              // the file of the app or program that started the caller, or StarterByName; may be empty
  int64_t starter_pid = 0;
  std::string profile;              // the name of the Profile the request is for; may be empty
  std::string window;               // the number of the window a command will run in, set when there are several
  std::string tab_title;            // of a tab to hand over, and of the tab a site's prompt is about; may be empty
  bool session = false;             // the caller showed the secret of its page session
};
struct PromptText {
  PromptText();
  PromptText(const PromptText&);
  PromptText& operator=(const PromptText&);
  PromptText(PromptText&&);
  PromptText& operator=(PromptText&&);
  ~PromptText();

  std::string title;
  std::vector<std::string> lines;
  // A site's prompt: the two choices above the buttons, "Read only" first and chosen to begin with. Empty for any other.
  std::vector<std::string> access;
  // The buttons' words, in the order of PromptChoices.
  std::vector<std::string> buttons;
};
// What the prompt, the script log and Settings show of what started a caller, when the system gives no file for it. A file is named by its full path, which
// begins with "/"; a name alone is one the program chose, so it is marked as that.
std::string StarterByName(std::string_view name);
// A program's path, or StarterByName, made safe to show: nothing that reorders or hides the words around it, and no longer than a path can be. A longer one
// keeps its beginning and its end, with "..." for the middle.
std::string ShownProgram(std::string_view program);
// The words of the dialog. A request's `cause` is not among the facts: the client chooses it, so the prompt never shows it.
PromptText DescribePrompt(const PromptFacts& facts);
// What a grant lets a script do, for Settings: "Close and archive your tabs".
std::string CapabilityTitle(std::string_view capability);
// How long a grant lasts, for Settings' row. `saved` is false where nothing is written down, so that even "always" ends at quit.
std::string_view LastsLabel(GrantScope scope, bool saved);

// ---- The gate ----

// One thing a script asks to do that needs a grant.
struct Ask {
  std::string actor;       // "script:cli"
  std::string connection;  // ControlCall::connection
  std::string capability;  // as ParseCapability reads it
  std::string profile;     // the Profile's directory, for a site's capability; ignored for any other
  std::string session;     // PageSession::holder() of the session whose secret the caller showed; empty without it
  std::string about{};     // and of the session the request is about, shown or not
};

class GrantGate {
 public:
  GrantGate();
  GrantGate(const GrantGate&) = delete;
  GrantGate& operator=(const GrantGate&) = delete;
  ~GrantGate();

  // The "always" grants, as read from the file.
  void SetStored(GrantTable table);
  const GrantTable& stored() const { return stored_; }

  // Granted to everybody, or a grant covers it. A grant to control a site covers reading it.
  bool Holds(const Ask& ask) const;
  // Holds, for something that is about to use what it asks for: the page session grants that are too old or unused end first, and the one that carries this
  // is used now, so that its idle time starts again.
  bool Use(const Ask& ask, int64_t now_ms);

  enum class Entry {
    kAllowed,  // go ahead
    kHeld,     // waits for the person: Front() says whose turn it is
    kResting,  // the person said "Not now" to this less than ten minutes ago
    kFull,     // one prompt open and three waiting already
    kNever,    // no grant gives this
  };
  // `ticket` is the caller's own number for this request, never used before.
  Entry Enter(uint64_t ticket, const Ask& ask, int64_t now_ms);

  struct Waiting {
    uint64_t ticket = 0;
    Ask ask;
  };
  // The ask the prompt is for, the oldest one held; null when nothing waits.
  const Waiting* Front() const;

  struct Settled {
    uint64_t ticket = 0;
    bool allowed = false;
  };
  // The person's answer to the prompt of `ticket`, which must be Front()'s: a late or a second answer does nothing, and neither does one that may not edit the
  // grants or a button the prompt does not have. It also settles the asks behind it that the answer decides. `at` is the time for the person to read. `access`
  // is what was picked in a site's prompt: reading only, when control was asked for, grants reading and refuses control as "Not now" does.
  std::vector<Settled> Answer(const command::Actor& by,
                              uint64_t ticket,
                              PromptChoice choice,
                              int64_t now_ms,
                              std::string_view at,
                              SiteAccess access = SiteAccess::kAsAsked);
  // Ends the page session grants that are too old or unused. Enter does this itself; Holds does not.
  void Expire(int64_t now_ms);
  // A page session ended: its grants go, and every ask that waits about it (Ask::session or Ask::about), whose tickets these are.
  std::vector<uint64_t> EndSession(std::string_view holder);
  // Stop on a tab: the session's grants of that site go, and the "once" grants of it that were asked for that session.
  void EndSessionSite(std::string_view holder, std::string_view site);
  // The "once" grant of exactly this ask is used up: the next time is asked again.
  void Spend(const Ask& ask);
  // An ask that goes without an answer: it timed out, or there is no window to ask in.
  void Withdraw(uint64_t ticket);
  // Stop all: every ask that waits goes, unanswered, and every "once" and page session grant ends. What is until quit, or always, stays. The asks' tickets.
  std::vector<uint64_t> StopAll();
  // A connection closed: its "once" grants end and its asks go. The tickets of those asks.
  std::vector<uint64_t> CloseConnection(std::string_view connection);
  // The channel closed: every ask, every "once" grant and every grant that was to last until quit, as at quit. The stored grants stay, and so does the rest
  // after "Not now": the switch is a line in a file that any program of the person's can change.
  std::vector<uint64_t> CloseAll();

  // ---- For Settings ----

  struct Held {
    std::string actor;
    std::string capability;
    std::string profile;
    std::string since;
    GrantScope scope = GrantScope::kAlways;
  };
  // What is granted beyond the defaults: the stored grants, those that last until quit, then those of page sessions. A "once" grant is not listed.
  std::vector<Held> Granted() const;
  struct Refusal {
    std::string actor;
    std::string capability;
    std::string profile;
    std::string at;
    int64_t at_ms = 0;
  };
  // What the person said "Not now" to in this launch, the newest last.
  const std::vector<Refusal>& refused() const { return refused_; }
  // False when `by` may not edit, or nothing was granted.
  bool Remove(const command::Actor& by, std::string_view actor, std::string_view capability, std::string_view profile);
  // Settings' Allow of something refused: "always", or until quit for a site. The asks it covers are settled. Nothing when `by` may not edit or the capability
  // is none.
  std::optional<std::vector<Settled>> AllowRefused(const command::Actor& by, std::string_view actor, std::string_view capability, std::string_view profile,
                                                   std::string_view at);

 private:
  struct Once {
    std::string connection;
    std::string actor;
    std::string capability;
    std::string profile;
    std::string about;  // Ask::about
  };
  struct OfSession {
    std::string holder;
    std::string actor;
    std::string capability;
    std::string profile;
    std::string since;
    int64_t granted_ms = 0;
    int64_t used_ms = 0;
  };

  void Forget(std::string_view actor, std::string_view capability, std::string_view profile);
  // Takes out of the queue every ask that now holds its grant.
  void Release(std::vector<Settled>* settled);

  GrantTable stored_;
  std::vector<Held> until_quit_;
  std::vector<Once> once_;
  std::vector<OfSession> sessions_;
  std::vector<Waiting> queue_;
  std::vector<Refusal> refused_;
};

}  // namespace crescent::control
