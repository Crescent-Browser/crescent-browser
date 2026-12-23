// Copyright 2026 Crescent Authors. MIT License.
// The wire format of the control channel between the `crescent` tool and the running browser (docs/plans/v0.2/cli-and-agents.md, sections 2.3 to 2.5): the
// hello, request, reply, progress-event and error shapes, their limits, the version rule, and the comparison of the token. No sockets and no files here: a
// message is one line of UTF-8 text in, or one out.
//
// One JSON object per line, no embedded newlines. The JSON is the sync core's (native/core/sync/json.h): it has integers and no fractions, so a later verb that
// needs a fraction has to send a string or a rounded integer. `v` is the major version of the protocol. Within a major version fields are only ever added, so a
// reader ignores a field it does not know; the one exception is `args`, where an unknown key is an error (verbs.h).
//
// C++20, standard library and native/core/sync only. Nothing here throws.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/json.h"

namespace crescent::control {

using Json = crescent::sync::Json;

// The line without its newline.
inline constexpr size_t kMaxRequestLine = size_t{1} << 20;   // 1 MiB: a hello or a request
inline constexpr size_t kMaxReplyLine = size_t{32} << 20;    // 32 MiB: a reply or a progress line

// ---- Versions ----

struct VersionRange {
  int min = 1;
  int max = 1;
};
inline constexpr VersionRange kClientVersions{1, 1};
// The version two sides speak together: the highest both have, or none (version_mismatch). A side whose `max` is lower than the other's is accepted as long as
// the two ranges overlap; the newer side then sends nothing that version lacks.
std::optional<int> NegotiateVersion(VersionRange client, VersionRange server);

// ---- Errors ----

// The codes of section 2.5. A code is its name on the wire; a newer browser may send one that is not here, which a client passes through (exit 1).
enum class ErrorCode {
  kNotRunning, kConnectFailed, kBadToken, kConnectionLost, kVersionMismatch,                                // channel
  kBadRequest, kUnknownVerb, kBadArgs, kTooLarge,                                                           // shape
  kGrantRequired, kNeverAllowed,                                                                            // permission
  kProfileNotOpen, kNoWindow, kPrivateWindow,                                                               // target
  kNotFound, kAmbiguous, kNotArchivable, kLastSpace, kInvalidName, kLimitReached,                           // Crescent's own things
  kUnknownCommand, kCommandNotRunnable, kCommandDisabled, kNotForScripts, kBusy,                                       // commands run
  kUnknownRef, kTabGone, kTabLocked, kTabInSplit, kTabPinned, kTabWouldAsk, kSiteNotAllowed, kNotEditable, kReadOnly, kDisabled, kNotCheckable,    // pages
  kOptionNotFound, kNotMultiple, kElementCovered, kElementHidden, kMalformedValue, kTimeout, kNavigationFailed, kSecretField, kEvalNotAllowed, kEvalFailed, kUnsupported,
  kBadSelector,  // a CSS selector a script may not use (it could tell what was typed into a field)
  kInternal,
};
std::string_view ErrorCodeName(ErrorCode code);
std::optional<ErrorCode> ParseErrorCode(std::string_view name);
std::span<const ErrorCode> AllErrorCodes();

// The exit codes of the tool: 0 done, 1 the verb failed, 2 wrong usage, 3 no browser reached, 4 refused (grant missing or denied, or a thing no script may
// do), 5 version mismatch, 6 an act's input was sent and it is not known that the act was done (a reply with `"confirmed": false`). 3 means the request never reached a browser, so a script may run it again; connection_lost (1) is a browser that got the request
// and may have acted.
inline constexpr int kExitDone = 0;
inline constexpr int kExitFailed = 1;
inline constexpr int kExitWrongUsage = 2;
inline constexpr int kExitNoBrowser = 3;
inline constexpr int kExitRefused = 4;
inline constexpr int kExitVersion = 5;
inline constexpr int kExitNotConfirmed = 6;
int ExitCodeFor(ErrorCode code);
int ExitCodeForName(std::string_view code);  // an unknown code is 1

// The `error` object of a reply. `grant` and `prompt` go with grant_required, `site` with site_not_allowed, `candidates` (an array) with ambiguous.
struct Error {
  std::string code;
  std::string message;
  std::string grant;
  std::string prompt;  // "shown", "queued", "timed_out", "denied" or "blocked"
  std::string site;
  Json candidates;     // null when there are none
  // The secret of a page session that this failed request started (a page that did not load): it is given once, in the reply that starts it.
  std::string session_key;
};
Error MakeError(ErrorCode code, std::string message);

// ---- The messages ----

// The first line a client sends.
struct Hello {
  int v = 1;
  std::string token;
  std::string client_name;
  std::string client_version;
  std::optional<std::string> chat;  // "<chat id>:<secret>" from a chat Crescent started; null otherwise
};

struct Request {
  int v = 1;
  std::string id;
  std::string verb;
  Json args = Json::MakeObject();
  std::optional<std::string> profile;  // target.profile: a Profile's name or directory
  std::string session = "default";
  std::string session_key;  // the page session's secret, when the caller has it: what its site grants are held by. Never logged
  std::string cause;  // one id for one run of a script, so the log groups its calls
  bool wait = true;   // hold the request while a prompt is open
};

struct Reply {
  int v = 1;
  std::string id;  // empty in the reply to a hello
  bool ok = false;
  Json data;       // when ok
  Error error;     // when not ok
};

// A progress line that may come before the reply.
struct Event {
  int v = 1;
  std::string id;
  std::string event;  // "prompt_shown"
  Json data;
};

// `data` of the reply to a hello.
struct Profile {
  std::string dir;
  std::string name;
  bool active = false;
};
struct HelloData {
  // An id the browser makes for this connection and keeps in its own record of the socket: what an "Allow this time" belongs to (capabilities.h). Random, never
  // logged, never printed by the tool, gone when the connection closes. No message of a client carries it: the browser takes it from the socket a request came on.
  // The browser always sends it. The tool does not use it and reads a reply without it (then this is empty).
  std::string connection;
  std::string browser;
  VersionRange protocol;
  std::vector<Profile> profiles;
};

// A line from the browser: a reply, or an event.
struct ServerLine {
  bool is_event = false;
  Reply reply;
  Event event;
};

// ---- Reading ----

// What reading a line gave: the value, or the code to refuse it with and why.
template <class T>
struct Parsed {
  std::optional<T> value;
  ErrorCode code = ErrorCode::kBadRequest;
  std::string why;
  explicit operator bool() const { return value.has_value(); }
};

// `versions` is what the reader speaks: a line of another major version is version_mismatch.
Parsed<Hello> ParseHello(std::string_view line, VersionRange versions = kClientVersions);
Parsed<Request> ParseRequest(std::string_view line, VersionRange versions = kClientVersions);
Parsed<ServerLine> ParseServerLine(std::string_view line, VersionRange versions = kClientVersions);
Parsed<HelloData> ParseHelloData(const Json& data);

// ---- Writing ----

// Each writes one line without its newline. False, with the code in *why (when given), when it cannot be written: a string that is not UTF-8 (bad_request), or
// a line over the limit (too_large).
bool Serialize(const Hello& hello, std::string* line, ErrorCode* why = nullptr);
bool Serialize(const Request& request, std::string* line, ErrorCode* why = nullptr);
bool Serialize(const Reply& reply, std::string* line, ErrorCode* why = nullptr);
bool Serialize(const Event& event, std::string* line, ErrorCode* why = nullptr);
Json HelloDataJson(const HelloData& data);  // for the wire: it holds the connection id, so nothing prints it whole
// The error as the wire and the tool's own output write it: {"code","message", and "grant", "prompt", "site", "candidates" where there are}.
Json ErrorJson(const Error& error);
// A value on one line, members in the order they are held (the wire has no canonical order) and any key allowed. False when a string is not UTF-8.
bool WriteJson(const Json& value, std::string* out);

// ---- The token ----

// Whether `given` is the token. The time taken does not depend on where the two differ; an empty expected token matches nothing.
bool TokenMatches(std::string_view expected, std::string_view given);

}  // namespace crescent::control
