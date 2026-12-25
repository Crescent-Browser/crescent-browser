// Copyright 2026 Crescent Authors. MIT License.
// The browser's side of the control channel as plain rules (docs/plans/v0.2/cli-and-agents.md, sections 2.3 to 2.7): the limits, how bytes become lines, what
// the hello and a request get, which Profile a request is for, whether its verb may run, and what `commands list` and `config reload` answer. No sockets, no
// files and no Chromium here: chromium/crescent/control_*.cc calls these, and ctest (crescent_control) tests them. The control files are in server_files.h.
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/loader.h"  // FileStatus and StatusLine, for `config reload`
#include "native/core/config/modes_map.h"      // for `mode list`
#include "native/core/config/themed_status.h"  // for `theme render`
#include "native/core/control/protocol.h"
#include "native/core/control/verbs.h"

namespace crescent::control {

// ---- Limits ----

// Connections held at once; one more is closed as soon as it arrives.
inline constexpr size_t kMaxConnections = 8;
// This many wrong tokens from one process id close the listener for this long.
inline constexpr int kWrongTokenLimit = 5;
inline constexpr int64_t kWrongTokenClosedMs = 30000;
// A connection that has not sent its hello in this time is closed, and so is one that takes none of a reply for this long: neither holds one of the eight
// places for good.
inline constexpr int64_t kHelloTimeoutMs = 10000;
inline constexpr int64_t kReplyStallMs = 60000;

// ---- Lines ----

// The bytes of a connection, cut into lines. Only a line that ended with its newline is ever handed out: what a caller sent before it went away is never acted
// on. Once a line is longer than the limit the buffer answers kTooLong and nothing else.
class LineBuffer {
 public:
  explicit LineBuffer(size_t limit = kMaxRequestLine) : limit_(limit) {}

  void Append(std::string_view bytes);

  enum class Take { kLine, kNone, kTooLong };
  // The next whole line, without its newline.
  Take Next(std::string* line);

 private:
  size_t limit_;
  std::string held_;
  size_t searched_ = 0;  // held_ has no newline before this
  bool too_long_ = false;
};

// ---- Wrong tokens ----

class TokenThrottle {
 public:
  TokenThrottle();
  ~TokenThrottle();
  // A wrong token from the process `pid`. True when it is the fifth in a row from it: the listener is then closed until `now_ms` + 30 seconds.
  bool Wrong(int64_t pid, int64_t now_ms);
  // The right token from `pid` starts its count again.
  void Right(int64_t pid);
  // How long the listener stays closed from `now_ms`; 0 when it is open.
  int64_t ClosedFor(int64_t now_ms) const;

 private:
  std::map<int64_t, int> wrong_;
  int64_t closed_until_ms_ = 0;
};

// ---- The hello ----

struct HelloVerdict {
  enum class Kind {
    kAccept,
    kWrongToken,  // closed without a word, and counted
    kRefuse,      // not a hello this browser reads: `error` is answered, then closed. Not counted
  };
  Kind kind = Kind::kRefuse;
  Hello hello;  // kAccept
  Error error;  // kRefuse
};
// What the first line of a connection gets. `token` is this launch's.
HelloVerdict ReadHello(std::string_view line, std::string_view token);

// ---- A request ----

struct RequestLine {
  std::optional<Request> request;
  std::string id;  // of a line that was refused, when it has one: the refusal carries it
  Error error;     // when there is no request
};
RequestLine ReadRequest(std::string_view line);
// The line of a reply. A reply that cannot be written (over 32 MiB, or not UTF-8) becomes a refusal with the same id, which can. *error_code gets the code of
// what was written when that was a refusal, and is emptied otherwise.
std::string ReplyLine(const Reply& reply, std::string* error_code);

// ---- The target Profile ----

struct ProfileFacts {
  std::string dir;
  std::string name;
  bool loaded = false;
  bool active = false;  // of the normal window used most recently
};
struct ProfileChoice {
  std::string dir;  // empty when the request named none and there is no window: a verb that needs one then answers no_window
  std::optional<Error> error;
};
// `wanted` is a Profile's directory or its name, as written. Without one it is the active Profile. A directory wins over a name; a name two Profiles have is
// ambiguous, and a Profile that is not loaded is profile_not_open: nothing loads one for a script.
ProfileChoice ChooseProfile(const std::optional<std::string>& wanted, std::span<const ProfileFacts> profiles);

struct WindowFacts {
  std::string profile_dir;
  bool normal = false;             // a browser window, not a popup, an app or DevTools
  bool private_or_guest = false;   // never a target
  std::string id;                  // the window's number in this launch, as a reply names it
  bool minimized = false;
  bool busy = false;  // it has a dialog or a sheet of its own open
  bool throwaway = false;  // of a throwaway session: private_or_guest too, but a script's own, so nobody's to be kept from
};
// The Profile of the first window of `by_activation` (the most recently used first) that a script may act in; empty when there is none.
std::string FrontProfile(std::span<const WindowFacts> by_activation);
// Whether any private or Guest window of any Profile, but for a throwaway session's, is open and not minimized, whichever is in front: a Guest window can be raised without being activated.
bool PrivateWindowOpen(std::span<const WindowFacts> windows);

struct WindowChoice {
  std::string id;
  std::string profile_dir;
  std::optional<Error> error;
};
// The window `commands run` acts in: the one numbered `wanted` or, without one, the most recently used normal window of `profile_dir`. A private or Guest window
// is never it, and with `profile_named` the numbered window has to be that Profile's.
WindowChoice ChooseWindow(const std::optional<std::string>& wanted, bool profile_named, const std::string& profile_dir,
                          std::span<const WindowFacts> by_activation);

// The window a prompt is asked in, never a private or Guest one: the one numbered `wanted` when the request acts in one (null when that window is gone), else the
// best of the others. One of `profile_dir` comes first, then one that is on screen, then one with no dialog of its own, and among equals the most recently used.
// Null when there is none. A window that is `busy` can still be the answer: the prompt then waits for its dialog to close.
const WindowFacts* ChoosePromptWindow(const std::string& wanted, const std::string& profile_dir, std::span<const WindowFacts> by_activation);

// What running a command in a window came to.
enum class RunOutcome {
  kRan,
  kNoWindow,     // the window went
  kNotRunnable,  // this Crescent has no way to run it from here
  kDisabled,     // it is not available in that window now
  kBusy,         // a blank split picker shows in a window: another command would discard its pane
};
// Nothing for kRan; else no_window, command_not_runnable, command_disabled or busy.
std::optional<Error> RunError(RunOutcome outcome, std::string_view id);
// What a request that changes anything answers while a window shows a split pane's picker: busy. `what` is the request in words ("tabs open", or a command's id).
Error SplitPickerBusy(std::string_view what);
// A `commands run` whose command cannot say which thing it is for on this page, or cannot do it (superboost.toggle_site): `ambiguous` with each choice as
// {"id","name"} in `candidates` and the ids in the message, or `command_disabled` with why.
struct RunChoice {
  std::string id;
  std::string name;
};
Error RunAmbiguous(std::string_view command, std::span<const RunChoice> choices);
Error RunBlocked(std::string_view command, std::string_view why);
// What `commands run` answers: {"id","window","profile"}.
Json CommandRunData(std::string_view id, std::string_view window, std::string_view profile_dir);

// ---- Grants ----

// Why a request that needs a grant does not get it (grants.h has the rules).
enum class GrantRefusal {
  kShown,     // the client would not wait: the prompt is open
  kQueued,    // the client would not wait: the prompt is not up yet (another question, or a dialog in the way)
  kTimedOut,  // nobody answered in time
  kNotRead,   // what is allowed was not read in time: the system has not given the key
  kDenied,    // "Not now", just now
  kStopped,   // the person pressed Stop while the request waited
  kChanged,   // what has to be allowed is no longer what was: the tab shows another site, or the grant went
  kResting,   // "Not now" less than ten minutes ago: not asked again
  kFull,      // a prompt is open and three more wait
  kNoWindow,  // there is no normal window to ask in
};
// grant_required, with the grant and `prompt`: "shown", "queued", "timed_out", "denied" or "blocked".
Error GrantError(const Verb& verb, std::string_view capability, GrantRefusal why);

// ---- Verbs ----

// The verbs the browser answers so far.
bool BrowserAnswers(std::string_view verb);
// The PR of the design's plan (section 6) that brings a verb which has no handler yet: "4.5". Nothing for one that is answered, for `instances` (the tool's own)
// and for a word that is no verb.
std::optional<std::string_view> ArrivesInPr(std::string_view verb);
// The `unsupported` refusal of a verb of the table that has no handler yet: it names that PR.
Error NotBuiltYet(const Verb& verb);
// The refusal of a `commands run` of a command that closes tabs or works on split views (command_classes.h NotForScriptsToRun): `not_for_scripts`.
Error NotForScripts(std::string_view id);

// The checks a request gets before its grant is looked at, in order: the verb is in the table (unknown_verb), its arguments (bad_args), the target Profile,
// whether there is a handler, and whether any grant could allow it (for `commands run`: unknown_command, never_allowed). Nothing when the grant may now be
// looked at; *profile_dir is then the target (may be empty) and *capability what the caller must hold.
std::optional<Error> CheckRequest(const Request& request, std::span<const ProfileFacts> profiles, std::string* profile_dir, std::string* capability);

// The log's verdict for a reply with this error code ("" for none): "ok", "denied" for a refusal of permission, else "error".
std::string_view VerdictFor(std::string_view error_code);

// ---- What the verbs answer ----

// ---- Mods ----

// What `mods add` and `mods update` answer with, and what the person is told to do. No verb does it for them.
inline constexpr std::string_view kModsReviewSentence = "Open Crescent › Settings › Mods and press Review. Nothing runs until you approve it there and turn it on.";
struct ModFacts {
  std::string id;
  std::string state;  // config::ModStateName
  bool on = false;
  bool running = false;
};
struct ModAdded {
  std::string id, name, hash, from;
  bool already_waiting = false;
};
// bad_args for a `source` or an `id` that cannot be used, before anyone is asked.
std::optional<Error> CheckModArgs(const Request& request);
Json ModsListData(const std::string& folder, std::span<const ModFacts> mods);
Json ModsAddData(const ModAdded& added);

// {"commands":[{"id","name","class":"safe"|"ask"|"never","forScripts"}]}, in the order of the command table. `forScripts` is false for what `commands run` always
// refuses: class never, and a command that closes tabs or works on split views, whatever its class.
Json CommandsListData();

// ---- Modes ----

// bad_args for a `mode` that is neither "off" nor what a mode's file can be called.
std::optional<Error> CheckModeArgs(const Request& request);
// What `mode list` and `mode set` answer: {"modes":[{"id","title","on"}],"active"?,"notRead"?,"safeMode"}. `active` is the mode that is on; `notRead` is one that was
// chosen and whose file has not read since the start, so nothing of it applies.
Json ModesData(std::span<const config::Mode> modes, const std::string& selected, bool safe_mode);
// What `config reload` answers: {"folder","folderExists","ok","summary","files":[{"name","state","symlink","problem"?,"warnings":[…]}]}. `folder_error` is why there is no
// folder, when none was chosen; `folder_exists` whether the chosen one is a folder that is there. `ok` is false without one, and when a file did not load or has a
// warning.
Json ReloadData(const std::string& folder, const std::string& folder_error, bool folder_exists, std::span<const config::FileStatus> files, const config::StatusLine& summary);
// What `theme check` and `theme render` answer: {"ok","checked","follow","filesWritten","templates":[{"name","output","source","ok","state","reason"?,"error"?,"line"?,"column"?,"path"?}],
// "targets":[{"name","template","path","resolved"?,"state","reason"?,"message"?}],"warnings":[…],"moreWarnings"?}. `ok` is false when any template or target is in error.
Json ThemedData(const config::ThemedStatus& status);
// ---- `theme look` ----

// What a picture of `theme look` may be, as a PNG. One that is larger is refused, never cut.
inline constexpr size_t kMaxThemeLookPictureBytes = 2 * 1024 * 1024;

// A theme drawn without being used: one drawing with sample words for each mode it has, and the contrast rules worked out for it.
struct ThemeLookPicture {
  std::string mode;  // "light" or "dark"
  int width = 0;
  int height = 0;
  size_t bytes = 0;  // of the PNG itself, before it is written in base64
  std::string png;   // the file in base64, as it goes over the channel; empty where it is not to go (none was made, or it is too large)
};
struct ThemeLookCheck {
  std::string mode;
  std::string name;  // "dim text on sidebar"
  double ratio = 0;
  double needed = 0;
};
struct ThemeLook {
  ThemeLook();
  ThemeLook(const ThemeLook&);
  ThemeLook(ThemeLook&&);
  ThemeLook& operator=(const ThemeLook&);
  ThemeLook& operator=(ThemeLook&&);
  ~ThemeLook();
  std::string id;
  std::string name;
  std::vector<ThemeLookPicture> pictures;  // light, then dark
  std::vector<ThemeLookCheck> checks;
  std::vector<std::string> warnings;  // what the loader left out of the theme
  size_t more_warnings = 0;
};
// bad_args for a `theme` that cannot be a theme's folder name. It is not repeated in the message.
std::optional<Error> CheckLookArgs(const Request& request);
// Why this look is not sent: there is no picture or no check, or a picture has no bytes, too many (kMaxThemeLookPictureBytes, of the PNG and not of its base64),
// or base64 of another length than its bytes have.
std::optional<Error> LookRefused(const ThemeLook& look);
// What `theme look` answers: {"id","name","passed","pictures":[{"mode","width","height","png"}],"checks":[{"mode","name","ratio","needed","passed"}],"warnings":[…],
// "moreWarnings"?}. The ratios are text (ContrastText), since a number of the protocol is whole.
Json ThemeLookData(const ThemeLook& look);
// A contrast ratio with one or two decimals, rounded down, so that one that fails never reads as if it passed: "2.6", "3.0", "1.08".
std::string ContrastText(double ratio);
// The ratio of such a text in hundredths; none when it is not written so. A check has passed when its ratio is at least what it needs, both as they are written: the browser says
// so by this, and the tool holds the reply to it.
std::optional<int64_t> ContrastHundredths(std::string_view text);

// What `status` answers: {"browser","protocol":{"min","max"},"profiles":[{"dir","name","active","loaded"}]}.
Json StatusData(const std::string& browser, std::span<const ProfileFacts> profiles);

// The parent's process id in the text of Linux's /proc/<pid>/stat: the second field after the command's name, which is in parentheses and may itself hold
// spaces and parentheses. Nothing when the text is not that.
std::optional<int64_t> ParentInProcessStat(std::string_view stat);

// The channel of an app by its bundle identifier: "release", "dev", "qa" or "".
std::string ChannelFor(std::string_view bundle_id);

}  // namespace crescent::control
