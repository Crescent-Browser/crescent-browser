// Copyright 2026 Crescent Authors. MIT License.
// The one entry point for changing tabs, Spaces, folders, pins and settings (issue #69): permission check, execute, record, notify, and undo per actor.
//
// The layer does not know how state is stored. The browser gives it an Executor (prefs for Spaces and folders, the pin stash for pins, the tab strip for
// splits and Today) that applies a command's ops and reports what happened and how to put it back; the layer owns everything around that. Calls must not
// overlap (the browser calls it from its UI thread).
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "native/core/command/command.h"
#include "native/core/command/policy.h"

namespace crescent::command {

// Applies the ops of one command to the real state.
class Executor {
 public:
  struct Outcome {
    std::vector<OpCode> codes;            // one per op, "" = applied (each op stands on its own, SPEC 6.4)
    std::vector<Json> inverse;            // ops that put back what the applied ops changed, in the order to apply them
    bool undoable = true;                 // false when an applied op cannot be taken back (node.purge)
    std::vector<std::string> touched;     // what the applied ops wrote: node ids, and "collection/key" for a collection record
  };
  virtual ~Executor() = default;
  virtual Outcome Execute(const Command& command) = 0;
};

struct Result {
  std::string command_id;
  bool ok = false;               // every op applied
  std::string error;             // "" or the whole command was refused: INVALID_COMMAND, DENIED, DUPLICATE. For an undo or redo: NOTHING_TO_UNDO / NOTHING_TO_REDO, NOT_UNDOABLE,
                                 // CONFLICT (someone wrote it since), UNDO_PARTIAL / REDO_PARTIAL (some ops applied: ops says which) and UNDO_FAILED / REDO_FAILED (none did; the record is spent)
  std::vector<OpCode> ops;       // per op ("" applied)
  bool remote = false;           // another device's command: observers must not send it on (no echo), and it cannot be undone here
};

struct JournalEntry {
  int64_t seq = 0;
  int64_t at_ms = 0;
  std::string command_id, cause;
  Actor actor;
  Origin origin = Origin::kLocal;
  std::string verdict;           // "applied", "partial" (some ops refused by the state), "denied", "invalid", "duplicate"
  std::vector<OpCode> ops;
};

// What was decided and done, newest last, bounded. A QA build can write it as JSON lines; it never leaves the device and holds ids and codes, never content.
class Journal {
 public:
  explicit Journal(size_t capacity = 500) : capacity_(capacity) {}
  void Push(JournalEntry entry);
  const std::deque<JournalEntry>& entries() const { return entries_; }
  std::string ToJsonLines() const;
 private:
  size_t capacity_;
  int64_t next_seq_ = 1;
  std::deque<JournalEntry> entries_;
};

class CommandLayer {
 public:
  using IdGenerator = std::function<std::string()>;  // a fresh command id (the host's random source)
  using Clock = std::function<int64_t()>;            // milliseconds
  CommandLayer(Executor* executor, IdGenerator ids, Clock clock) : executor_(executor), ids_(std::move(ids)), clock_(std::move(clock)) {}

  // Checks the command, asks the policy for every op, executes, records, notifies. A command refused whole changes nothing.
  Result Apply(Origin origin, Command command);

  // Takes back the newest thing this actor did (and puts it back with Redo). Undo is itself a recorded command whose cause is the id it undoes. It refuses
  // (CONFLICT) when anyone else has written what it would restore, and a remote command is never undoable here.
  Result Undo(const Actor& actor);
  Result Redo(const Actor& actor);
  // Takes back everything done for one cause, newest first, across actors (the whole of an AppleScript run, a Move to of twelve tabs). It stops at the first
  // record it cannot undo and returns the results so far, the last of which says why.
  std::vector<Result> UndoCause(const std::string& cause);
  size_t UndoDepth(const Actor& actor) const;

  struct Observer {
    virtual ~Observer() = default;
    virtual void OnCommandApplied(const Command& command, const Result& result) = 0;  // after the state changed; result.remote = do not send on
  };
  void AddObserver(Observer* observer) { observers_.push_back(observer); }

  Policy& policy() { return policy_; }
  const Policy& policy() const { return policy_; }
  const Journal& journal() const { return journal_; }

 private:
  struct Record {
    int64_t seq = 0;
    std::string command_id, cause;
    Actor actor;
    std::vector<Json> inverse;
    bool undoable = true;
    std::vector<std::string> touched;
    std::map<std::string, std::string> before_writers;  // who had written each touched thing before this command ("" = nobody)
  };
  struct RedoRecord {
    std::string original_id, cause;
    Actor actor;
    std::vector<Json> ops;
    std::vector<std::string> touched;
    std::map<std::string, std::string> expect;  // the writers right after the undo: redo only while they still hold
  };

  // `recording`: a new command by an actor (its undo record is pushed); undo and redo run with it off. `policed`: the policy is asked for every op; an undo or a
  // redo is the layer putting back what a permitted command changed, so it is not asked again (a script allowed to create may take its creation back).
  Result Run(Origin origin, Command command, bool recording, bool policed, Executor::Outcome* outcome, std::map<std::string, std::string>* before);
  Result UndoRecord(const std::string& actor_key, int64_t seq);
  std::string WriterOf(const std::string& what) const;
  void Notify(const Command& command, const Result& result);

  Executor* executor_;
  IdGenerator ids_;
  Clock clock_;
  Policy policy_;
  Journal journal_;
  std::vector<Observer*> observers_;
  int64_t next_record_ = 1;
  std::map<std::string, std::deque<Record>> undo_;          // by actor key
  std::map<std::string, std::deque<RedoRecord>> redo_;
  std::map<std::string, std::string> writers_;              // touched thing -> id of the command that last wrote it
  std::deque<std::string> recent_ids_;
  std::set<std::string> seen_ids_;
};

}  // namespace crescent::command
