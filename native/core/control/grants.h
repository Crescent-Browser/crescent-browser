// Copyright 2026 Crescent Authors. MIT License.
// The grants of the control channel as plain state (docs/plans/v0.2/cli-and-agents.md, section 2.6): what a script holds and for how long, who waits for the
// person, what the person refused, and the words and buttons of the prompt. No clock, no storage and no window here: the browser passes the time, keeps the
// stored table in its sealed file (chromium/crescent/control_grants.h) and draws the dialog (control_prompt.h). ctest (crescent_control) tests it.
//
// Three lifetimes. "Once" is one connection, which is one run of the tool, and ends when it closes. "Until quit" is this launch of the browser. "Always" is the
// stored table, which never holds a site's grant (capabilities.h). A later page session is a fourth holder of the in-memory kind, so it adds nothing to the table.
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

// ---- The prompt ----

enum class PromptChoice { kNotNow, kOnce, kUntilQuit, kAlways };
// The buttons for `capability`, left to right. The last is the default: "Not now", at the right end, where a click that was meant for the main button of a
// dialog lands. Before it come the allows, the broadest first. A capability that cannot be allowed "always" has no such button.
std::vector<PromptChoice> PromptChoices(const Capability& capability);
std::string_view ChoiceLabel(PromptChoice choice);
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
};
struct PromptText {
  std::string title;
  std::vector<std::string> lines;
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

  // Granted to everybody, or a grant covers it.
  bool Holds(const Ask& ask) const;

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
  // grants or a button the prompt does not have. It also settles the asks behind it that the answer decides. `at` is the time for the person to read.
  std::vector<Settled> Answer(const command::Actor& by, uint64_t ticket, PromptChoice choice, int64_t now_ms, std::string_view at);
  // An ask that goes without an answer: it timed out, or there is no window to ask in.
  void Withdraw(uint64_t ticket);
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
  // What is granted beyond the defaults: the stored grants, then those that last until quit. A "once" grant is not listed.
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
  };

  void Forget(std::string_view actor, std::string_view capability, std::string_view profile);
  // Takes out of the queue every ask that now holds its grant.
  void Release(std::vector<Settled>* settled);

  GrantTable stored_;
  std::vector<Held> until_quit_;
  std::vector<Once> once_;
  std::vector<Waiting> queue_;
  std::vector<Refusal> refused_;
};

}  // namespace crescent::control
