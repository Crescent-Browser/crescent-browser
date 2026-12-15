// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/command/layer.h"

#include <algorithm>

#include "native/core/sync/json.h"
#include "native/core/sync/model.h"

namespace crescent::command {
namespace {

constexpr size_t kUndoDepth = 100;
constexpr size_t kRecentIds = 4096;
constexpr size_t kMaxOps = 256;  // ops in one command (SPEC 6.1): an undo is a command, so a command whose inverse is longer cannot be taken back

constexpr const char kNotRun[] = "NOT_RUN";

bool AllApplied(const std::vector<OpCode>& codes) {
  return std::all_of(codes.begin(), codes.end(), [](const OpCode& c) { return c.empty(); });
}
bool AnyApplied(const std::vector<OpCode>& codes) {
  return std::any_of(codes.begin(), codes.end(), [](const OpCode& c) { return c.empty(); });
}

}  // namespace

// ---- journal ----
void Journal::Push(JournalEntry entry) {
  entry.seq = next_seq_++;
  entries_.push_back(std::move(entry));
  while (entries_.size() > capacity_) entries_.pop_front();
}

std::string Journal::ToJsonLines() const {
  std::string out;
  for (const JournalEntry& e : entries_) {
    Json actor = Json::MakeObject();
    actor.Set("type", ActorTypeName(e.actor.type));
    if (!e.actor.name.empty()) actor.Set("name", e.actor.name);
    Json ops = Json::MakeArray();
    for (const OpCode& code : e.ops) ops.Push(code);
    Json line = Json::MakeObject();
    line.Set("seq", e.seq);
    line.Set("at", e.at_ms);
    line.Set("id", e.command_id);
    line.Set("cause", e.cause);
    line.Set("actor", std::move(actor));
    line.Set("origin", e.origin == Origin::kLocal ? "local" : "remote");
    line.Set("verdict", e.verdict);
    line.Set("ops", std::move(ops));
    out += crescent::sync::CanonicalJson(line) + "\n";
  }
  return out;
}

// ---- the layer ----
std::string CommandLayer::WriterOf(const std::string& what) const {
  auto it = writers_.find(what);
  return it == writers_.end() ? std::string() : it->second;
}

void CommandLayer::Notify(const Command& command, const Result& result) {
  for (Observer* observer : observers_) observer->OnCommandApplied(command, result);
}

Result CommandLayer::Run(Origin origin, Command command, bool recording, bool policed, Executor::Outcome* outcome_out, std::map<std::string, std::string>* before_out) {
  Result result;
  result.command_id = command.id;
  result.remote = origin == Origin::kRemote;
  if (command.at_ms == 0) command.at_ms = clock_();
  const size_t count = command.ops.size();
  auto record = [&](const std::string& verdict) {
    JournalEntry entry;
    entry.at_ms = command.at_ms; entry.command_id = command.id; entry.cause = command.cause; entry.actor = command.actor;
    entry.origin = origin; entry.verdict = verdict; entry.ops = result.ops;
    journal_.Push(std::move(entry));
  };

  // 1. the shape the sync core would accept (a remote command was checked by the core that received it, and may carry ops a newer version added)
  const Json json = ToJson(command);
  const bool shape = crescent::sync::ValidateCommand(json) && (origin == Origin::kRemote || crescent::sync::ValidateAuthoredOps(json));
  if (!shape) {
    result.error = "INVALID_COMMAND";
    result.ops.assign(count, kNotRun);
    record("invalid");
    return result;
  }
  // 2. a command id is used once
  if (seen_ids_.count(command.id)) {
    result.error = "DUPLICATE";
    result.ops.assign(count, kNotRun);
    record("duplicate");
    return result;
  }
  // 3. every op must be allowed, or none runs: a script that is allowed to move a pin but not to trash one does not get half of a command
  result.ops.assign(count, std::string());
  bool denied = false;
  for (size_t i = 0; i < count; ++i) {
    if (policed && !policy_.Allowed(origin, command.actor, command.ops[i])) { result.ops[i] = "DENIED"; denied = true; }
  }
  if (denied) {
    for (OpCode& code : result.ops) if (code.empty()) code = kNotRun;
    result.error = "DENIED";
    record("denied");
    return result;
  }
  // 4. execute
  Executor::Outcome outcome = executor_->Execute(command);
  if (outcome.codes.size() != count) outcome.codes.assign(count, "EXECUTOR_ERROR");
  result.ops = outcome.codes;
  result.ok = AllApplied(outcome.codes);
  seen_ids_.insert(command.id);
  recent_ids_.push_back(command.id);
  while (recent_ids_.size() > kRecentIds) { seen_ids_.erase(recent_ids_.front()); recent_ids_.pop_front(); }
  record(result.ok ? "applied" : AnyApplied(outcome.codes) ? "partial" : "rejected");
  if (AnyApplied(outcome.codes)) {
    std::map<std::string, std::string> before;
    std::vector<std::string> touched;  // each thing once, with whoever wrote it before this command
    for (const std::string& what : outcome.touched) {
      if (before.count(what)) continue;
      before[what] = WriterOf(what);
      writers_[what] = command.id;
      touched.push_back(what);
    }
    outcome.touched = touched;
    if (before_out) *before_out = before;
    // 5. what can be taken back: only what a person's own surfaces, an import or a script did on this device, never another device's command
    if (recording && origin == Origin::kLocal && command.actor.type != ActorType::kSync) {
      Record entry;
      entry.seq = next_record_++;
      entry.command_id = command.id; entry.cause = command.cause; entry.actor = command.actor;
      entry.inverse = outcome.inverse; entry.undoable = outcome.undoable && !outcome.inverse.empty() && outcome.inverse.size() <= kMaxOps;
      entry.touched = outcome.touched; entry.before_writers = std::move(before);
      std::deque<Record>& stack = undo_[command.actor.Key()];
      stack.push_back(std::move(entry));
      while (stack.size() > kUndoDepth) stack.pop_front();
      redo_[command.actor.Key()].clear();  // a new action ends the redo chain
    }
    if (outcome_out) *outcome_out = outcome;
    Notify(command, result);
  } else if (outcome_out) {
    *outcome_out = outcome;
  }
  return result;
}

Result CommandLayer::Apply(Origin origin, Command command) {
  return Run(origin, std::move(command), true, true, nullptr, nullptr);
}

Result CommandLayer::UndoRecord(const std::string& key, int64_t seq) {
  Result result;
  auto stack = undo_.find(key);
  if (stack == undo_.end()) { result.error = "NOTHING_TO_UNDO"; return result; }
  auto at = std::find_if(stack->second.begin(), stack->second.end(), [&](const Record& r) { return r.seq == seq; });
  if (at == stack->second.end()) { result.error = "NOTHING_TO_UNDO"; return result; }
  const Record record = *at;
  result.command_id = record.command_id;
  if (!record.undoable) {  // an op that cannot be taken back (a purge) stands between this and what came before: it is reported, and consumed
    stack->second.erase(at);
    result.error = "NOT_UNDOABLE";
    return result;
  }
  for (const std::string& what : record.touched) {
    if (WriterOf(what) != record.command_id) { result.error = "CONFLICT"; return result; }  // someone wrote it since: not ours to restore
  }
  Command undo;
  undo.id = ids_();
  undo.actor = record.actor;
  undo.cause = record.command_id;
  undo.ops = record.inverse;
  Executor::Outcome outcome;
  std::map<std::string, std::string> before;
  result = Run(Origin::kLocal, undo, false, false, &outcome, &before);
  // Whatever was restored is no longer written by the command, and whatever was not is reported: the record is spent either way, so a state that cannot be
  // put back (a folder purged since) does not strand everything older behind it.
  stack = undo_.find(key);
  stack->second.erase(std::find_if(stack->second.begin(), stack->second.end(), [&](const Record& r) { return r.seq == seq; }));
  for (const std::string& what : record.touched) {  // the record is out of the history: the writers are what they were before the command, so an older record can still be undone
    auto earlier = record.before_writers.find(what);
    if (earlier == record.before_writers.end()) continue;
    if (earlier->second.empty()) writers_.erase(what); else writers_[what] = earlier->second;
  }
  if (!AnyApplied(result.ops)) { result.error = "UNDO_FAILED"; return result; }  // nothing could be put back: the record is spent, and so is not in the way of older ones
  RedoRecord redo;
  redo.original_id = record.command_id; redo.cause = record.cause; redo.actor = record.actor;
  redo.ops = outcome.inverse; redo.touched = outcome.touched;
  for (const std::string& what : outcome.touched) redo.expect[what] = WriterOf(what);
  std::deque<RedoRecord>& redos = redo_[key];
  if (redo.ops.size() <= kMaxOps) redos.push_back(std::move(redo));  // a redo longer than a command is not offered
  while (redos.size() > kUndoDepth) redos.pop_front();
  if (!result.ok) result.error = "UNDO_PARTIAL";
  return result;
}

Result CommandLayer::Undo(const Actor& actor) {
  auto stack = undo_.find(actor.Key());
  if (stack == undo_.end() || stack->second.empty()) { Result r; r.error = "NOTHING_TO_UNDO"; return r; }
  return UndoRecord(actor.Key(), stack->second.back().seq);
}

Result CommandLayer::Redo(const Actor& actor) {
  Result result;
  const std::string key = actor.Key();
  auto chain = redo_.find(key);
  if (chain == redo_.end() || chain->second.empty()) { result.error = "NOTHING_TO_REDO"; return result; }
  const RedoRecord redo = chain->second.back();
  result.command_id = redo.original_id;
  for (const std::string& what : redo.touched) {
    if (WriterOf(what) != redo.expect.at(what)) { result.error = "CONFLICT"; return result; }
  }
  Command again;
  again.id = ids_();
  again.actor = redo.actor;
  again.cause = redo.original_id;
  again.ops = redo.ops;
  Executor::Outcome outcome;
  std::map<std::string, std::string> before;
  result = Run(Origin::kLocal, again, false, false, &outcome, &before);
  chain = redo_.find(key);
  chain->second.pop_back();  // spent, whether or not every op applied
  if (!AnyApplied(result.ops)) { result.error = "REDO_FAILED"; return result; }
  // The redone command is the original one again, under its own id as far as writers go, so a chain of redos (and an undo of them) keeps working.
  for (const std::string& what : outcome.touched) writers_[what] = redo.original_id;
  Record record;
  record.seq = next_record_++;
  record.command_id = redo.original_id; record.cause = redo.cause; record.actor = redo.actor;
  record.inverse = outcome.inverse; record.undoable = outcome.undoable && !outcome.inverse.empty() && outcome.inverse.size() <= kMaxOps;
  record.touched = outcome.touched; record.before_writers = std::move(before);
  std::deque<Record>& stack = undo_[key];
  stack.push_back(std::move(record));
  while (stack.size() > kUndoDepth) stack.pop_front();
  if (!result.ok) result.error = "REDO_PARTIAL";
  return result;
}

std::vector<Result> CommandLayer::UndoCause(const std::string& cause) {
  std::vector<std::pair<int64_t, std::string>> found;  // (record seq, actor key)
  for (const auto& stack : undo_)
    for (const Record& record : stack.second)
      if (record.cause == cause) found.emplace_back(record.seq, stack.first);
  std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  std::vector<Result> results;
  for (const auto& item : found) {
    results.push_back(UndoRecord(item.second, item.first));
    if (!results.back().error.empty() || !results.back().ok) break;
  }
  return results;
}

size_t CommandLayer::UndoDepth(const Actor& actor) const {
  auto it = undo_.find(actor.Key());
  return it == undo_.end() ? 0 : it->second.size();
}

}  // namespace crescent::command
