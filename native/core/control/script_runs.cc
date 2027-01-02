// Copyright 2026 Crescent Authors. MIT License.
// The connections and page sessions of one run of a script: see script_runs.h.
#include "native/core/control/script_runs.h"

#include <algorithm>
#include <utility>

namespace crescent::control {

ScriptRun RunOf(const Request& request, int64_t pid) {
  std::string cause = LoggedCause(request);
  const int64_t process = cause.empty() ? pid : 0;
  return {std::move(cause), process};
}

ScriptRun RunOf(const LogGroup& group) { return {group.cause, group.cause.empty() ? group.pid : 0}; }

ScriptRuns::ScriptRuns() = default;
ScriptRuns::~ScriptRuns() = default;

void ScriptRuns::Note(std::vector<ScriptRun>& runs, const ScriptRun& run) {
  if (!runs.empty() && runs.back() == run) return;
  std::erase(runs, run);
  if (runs.size() >= kMaxRunsKept) runs.erase(runs.begin());
  runs.push_back(run);
}

std::vector<std::string> ScriptRuns::Of(const Kept& kept, const ScriptRun& run) {
  std::vector<std::string> found;
  for (const auto& [name, runs] : kept) {
    if (std::find(runs.begin(), runs.end(), run) != runs.end()) found.push_back(name);
  }
  return found;
}

void ScriptRuns::ConnectionClosed(std::string_view connection) {
  if (const auto found = connections_.find(connection); found != connections_.end()) connections_.erase(found);
}

void ScriptRuns::SessionEnded(std::string_view holder) {
  if (const auto found = sessions_.find(holder); found != sessions_.end()) sessions_.erase(found);
}

void ScriptRuns::Clear() {
  connections_.clear();
  sessions_.clear();
}

std::string ScriptStoppedText(size_t connections, size_t sessions, bool film) {
  const auto count = [](size_t number, const char* one, const char* many) { return std::to_string(number) + " " + (number == 1 ? one : many); };
  if (connections == 0 && sessions == 0 && !film) return "This script was not connected any more. Nothing had to be stopped.";
  std::string done;
  if (connections > 0) done = "closed " + count(connections, "connection", "connections");
  if (sessions > 0) done += (done.empty() ? "ended " : " and ended ") + count(sessions, "script session", "script sessions");
  if (film) done += done.empty() ? "ended its recording" : " and ended its recording";
  return "Stopped: Crescent " + done +
         ", and took back what you allowed it once or for its session. What you allowed every script stays, under Allowed to scripts. A program that goes on "
         "running can connect again.";
}

}  // namespace crescent::control
