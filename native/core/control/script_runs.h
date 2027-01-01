// Copyright 2026 Crescent Authors. MIT License.
// Which connections and page sessions belong to one run of a script, for "Stop this script" in Settings (docs/plans/v0.2/cli-and-agents.md, section 2.7). A run is
// what Settings shows as one group of the script log (GroupLog): the requests with one cause or, without a cause, of one process. The cause is a word the caller
// chose, so two programs that give the same one are one run here, as they are one group there.
//
// Kept in memory only, and only while a connection is open or a session goes on. Pure, C++20, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/control/protocol.h"
#include "native/core/control/script_log.h"

namespace crescent::control {

// The most runs kept for one connection or session, the newest: Settings shows no more lines than that.
inline constexpr size_t kMaxRunsKept = kRecentLogLines;

struct ScriptRun {
  std::string cause;  // as the log has it (LoggedCause)
  int64_t pid = 0;    // only without a cause
  bool operator==(const ScriptRun&) const = default;
};
ScriptRun RunOf(const Request& request, int64_t pid);
ScriptRun RunOf(const LogGroup& group);

class ScriptRuns {
 public:
  ScriptRuns();
  ScriptRuns(const ScriptRuns&) = delete;
  ScriptRuns& operator=(const ScriptRuns&) = delete;
  ~ScriptRuns();

  // A request of the run came on this connection (ControlCall::connection).
  void Called(const std::string& connection, const ScriptRun& run) { Note(connections_[connection], run); }
  // The run started or used this page session, with its secret (PageSession::holder()).
  void Used(const std::string& holder, const ScriptRun& run) { Note(sessions_[holder], run); }
  void ConnectionClosed(std::string_view connection);
  void SessionEnded(std::string_view holder);
  // The channel closed: no connection and no session is left.
  void Clear();

  std::vector<std::string> ConnectionsOf(const ScriptRun& run) const { return Of(connections_, run); }
  std::vector<std::string> SessionsOf(const ScriptRun& run) const { return Of(sessions_, run); }

 private:
  using Kept = std::map<std::string, std::vector<ScriptRun>, std::less<>>;  // the newest run last
  static void Note(std::vector<ScriptRun>& runs, const ScriptRun& run);
  static std::vector<std::string> Of(const Kept& kept, const ScriptRun& run);

  Kept connections_;
  Kept sessions_;
};

// What Settings says after "Stop this script".
std::string ScriptStoppedText(size_t connections, size_t sessions, bool film = false);

}  // namespace crescent::control
