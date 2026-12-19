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
};
// The Profile of the first window of `by_activation` (the most recently used first) that a script may act in; empty when there is none.
std::string FrontProfile(std::span<const WindowFacts> by_activation);

// ---- Capabilities ----

// Nothing when everybody has the verb's capability without being asked. Else grant_required with `prompt` "blocked": no grants are kept and no prompt is shown
// yet (PR 4.3).
std::optional<Error> CheckCapability(const Verb& verb);

// ---- Verbs ----

// The verbs the browser answers so far.
bool BrowserAnswers(std::string_view verb);
// The PR of the design's plan (section 6) that brings a verb which has no handler yet: "4.5". Nothing for one that is answered, for `instances` (the tool's own)
// and for a word that is no verb.
std::optional<std::string_view> ArrivesInPr(std::string_view verb);
// The `unsupported` refusal of a verb of the table that has no handler yet: it names that PR.
Error NotBuiltYet(const Verb& verb);

// The checks a request gets, in order: the verb is in the table (unknown_verb), its arguments (bad_args), the target Profile, the capability, then whether
// there is a handler. Nothing when the handler may run; *profile_dir is then the target (may be empty).
std::optional<Error> CheckRequest(const Request& request, std::span<const ProfileFacts> profiles, std::string* profile_dir);

// The log's verdict for a reply with this error code ("" for none): "ok", "denied" for a refusal of permission, else "error".
std::string_view VerdictFor(std::string_view error_code);

// ---- What the verbs answer ----

// {"commands":[{"id","name","class":"safe"|"ask"|"never"}]}, in the order of the command table.
Json CommandsListData();
// What `config reload` answers: {"folder","ok","summary","files":[{"name","state","symlink","problem"?,"warnings":[…]}]}. `folder_error` is why there is no
// folder, when there is none. `ok` is false when a file did not load or has a warning.
Json ReloadData(const std::string& folder, const std::string& folder_error, std::span<const config::FileStatus> files, const config::StatusLine& summary);
// What `status` answers: {"browser","protocol":{"min","max"},"profiles":[{"dir","name","active","loaded"}]}.
Json StatusData(const std::string& browser, std::span<const ProfileFacts> profiles);

// The channel of an app by its bundle identifier: "release", "dev", "qa" or "".
std::string ChannelFor(std::string_view bundle_id);

}  // namespace crescent::control
