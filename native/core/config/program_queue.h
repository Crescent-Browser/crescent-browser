// Copyright 2026 Crescent Authors. MIT License.
// How many programs run at once and what happens to the next one (docs/plans/v0.2/files-and-rules.md 0.5, "Limits"). The runner (chromium/crescent/script_runner.h)
// asks this for every request and for every run that ends; it starts nothing itself.
//
//   command      4 at once; 16 wait; the 17th waiting is refused
//   provider     1 at once for each provider, 2 in all; a provider's new query replaces the one of its own that waits. A run that was told to stop and whose first
//                process has ended is released: its provider may start the next one, and it is one of the 2 until it is Done
//   live folder  1 at once; the others queue (at most kMaxWaitingLiveFolderRuns, so that a script that is never done does not collect refreshes for ever)
//   widget       2 at once; the next tick is skipped
//   page         2 at once; the others queue (at most kMaxWaitingPageRuns)
//
// The kinds do not share their counts: four commands running leave a provider free to start.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/program_rules.h"

namespace crescent::config {

inline constexpr size_t kMaxWaitingLiveFolderRuns = 64;
inline constexpr char kTooManyProgramsMessage[] = "too many programs are waiting";
inline constexpr char kTooManyRefreshesMessage[] = "too many Live Folder refreshes are waiting";
inline constexpr char kWidgetsBusyMessage[] = "two widgets are running already, so this tick is skipped";
inline constexpr char kTooManyPageRunsMessage[] = "too many page sections are waiting";
inline constexpr char kReplacedMessage[] = "a newer query took its place";
inline constexpr char kCancelledMessage[] = "cancelled";

enum class ProgramAdmission {
  kStart,    // it runs now; the queue counts it as running until Done
  kWait,     // it waits; Next hands it out when there is room
  kRefused,  // too many wait: it never runs, and `message` says so
  kSkipped,  // a widget's tick that finds the widgets busy
};

struct ProgramAdmitted {
  ProgramAdmission admission = ProgramAdmission::kRefused;
  // A provider's query that waited and this one replaced. They never run.
  std::vector<uint64_t> replaced;
  std::string message;
};

class ProgramQueue {
 public:
  // `run` is the caller's number for this request (each is used once). `key` is the provider's id for kProvider and ignored for the others.
  ProgramAdmitted Add(uint64_t run, ScriptKind kind, std::string_view key);
  // The run that waits longest and may start now, which the queue then counts as running.
  std::optional<uint64_t> Next();
  // A provider's run that was told to stop, whose first process has ended while others of its group still run: it no longer counts as its provider's one run, so that
  // provider's next query may start; it still counts among the providers' total until Done. Nothing for a run that does not run.
  void Release(uint64_t run);
  // A run that was handed out or admitted to start has ended (or never started).
  void Done(uint64_t run);
  // Takes a run out, whether it waits or runs. True when it was known.
  bool Remove(uint64_t run);
  // Every run that waits, oldest first, forgotten. The browser is quitting.
  std::vector<uint64_t> TakeWaiting();

  size_t running() const { return running_.size(); }
  size_t waiting() const { return waiting_.size(); }
  size_t running(ScriptKind kind) const;
  size_t waiting(ScriptKind kind) const;
  bool Waits(uint64_t run) const;
  bool Runs(uint64_t run) const;

 private:
  struct Item {
    uint64_t run = 0;
    ScriptKind kind = ScriptKind::kCommand;
    std::string key;  // the provider's id; empty for the others
    bool released = false;  // Release: it counts for its kind, not for its provider
  };
  bool CanStart(ScriptKind kind, std::string_view key) const;

  std::deque<Item> waiting_;
  std::map<uint64_t, Item> running_;
};

}  // namespace crescent::config
