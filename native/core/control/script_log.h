// Copyright 2026 Crescent Authors. MIT License.
// One line of the script log (docs/plans/v0.2/cli-and-agents.md, section 2.7) and what is left out of it. The line is made from the request here, so no caller
// decides what is redacted. The file and its rotation are the browser's.
//
// No content is ever logged: not typed text, not page text, not a full address, not a script's source or a result. `fill` and `type` record a length, `eval`
// a length and a SHA-256, and a verb that opens an address records its site only.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "native/core/control/protocol.h"

namespace crescent::control {

// What the browser knows about a request besides the request itself.
// The verdict of a request refused because what the person allowed had not been read: nobody was asked, and nothing was decided.
inline constexpr char kNotLoadedVerdict[] = "not_loaded";

struct LogContext {
  int64_t seq = 0;
  std::string at;      // "2026-12-13T09:20:14.118Z"
  std::string actor;   // "script:cli"
  std::string client;  // "crescent 0.2.0", from the hello
  int64_t pid = 0;
  std::string exe;                  // the caller's program: only its file name is kept
  std::string from;                 // the file of the app or program that started the caller, or StarterByName (grants.h)
  int64_t from_pid = 0;
  std::optional<std::string> chat;  // as the hello gave it, "<chat id>:<secret>": only the id is kept
  std::string profile;              // the Profile's directory
  std::string tab;                  // "t2" or a tab's id
  std::string session;              // the name of the page session the request is about; empty with none. Never its secret.
  // The whole ids of what was acted on, as the browser holds them. Empty: the id-shaped words of the request's "ids" are recorded instead.
  std::vector<std::string> ids;
  bool throwaway = false;           // of a throwaway session: the line says so, and no address, whatever the request has: nothing of that context is kept
  std::string page_address;         // the address of the page the verb acted on: only its site is kept
  std::string verdict;              // "ok", "error", "denied", "asked" or kNotLoadedVerdict
  std::string code;                 // the error code, or how a prompt ended
  int64_t ms = 0;
};

// A line holds at most this many ids, and says how many more there were in "moreIds".
inline constexpr size_t kMaxLoggedIds = 100;

// The line, without its newline. Text a caller chose (the verb, the cause, the client's name) is kept only when it is short and plain.
std::string LogLine(const LogContext& context, const Request& request);
// The request's cause as the line has it: empty for one that is long or not plain.
std::string LoggedCause(const Request& request);

// ---- Reading it back, for Settings ----

// Settings shows this many of the last lines.
inline constexpr size_t kRecentLogLines = 200;

struct LogRow {
  std::string at;
  std::string verb;
  std::string command;  // of `commands run`
  std::string verdict;
  std::string code;
  std::string client;
  std::string cause;
  std::string from;
  int64_t pid = 0;
  int64_t from_pid = 0;
};
// The lines of one run of a script: those with one cause or, without a cause, of one process. A cause is a word the caller chose, so a group may hold the lines
// of several programs: who asked is said line by line (LogRowCaller), never for the group.
struct LogGroup {
  std::string cause;
  int64_t pid = 0;  // of the newest line
  std::vector<LogRow> rows;  // the newest first
};
// Groups the lines of the log (the oldest first, as the files hold them): the group of the newest line first. A line that cannot be read is left out.
std::vector<LogGroup> GroupLog(std::span<const std::string> lines);
// The heading of a group: the cause, or the process when it gave none.
std::string LogGroupTitle(const LogGroup& group);
// How one line's request ended, for Settings: the verdict and its code, in words where the two would mislead.
std::string LogRowOutcome(const LogRow& row);
// Who sent one line: the client's name as its own claim, its process, and what started it.
std::string LogRowCaller(const LogRow& row);

}  // namespace crescent::control
