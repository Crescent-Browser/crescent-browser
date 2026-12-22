// Copyright 2026 Crescent Authors. MIT License.
// The queue of programs: see program_queue.h.
#include "native/core/config/program_queue.h"

#include <algorithm>
#include <utility>

namespace crescent::config {

size_t ProgramQueue::running(ScriptKind kind) const {
  return static_cast<size_t>(std::ranges::count_if(running_, [kind](const auto& entry) { return entry.second.kind == kind; }));
}

size_t ProgramQueue::waiting(ScriptKind kind) const {
  return static_cast<size_t>(std::ranges::count_if(waiting_, [kind](const Item& item) { return item.kind == kind; }));
}

bool ProgramQueue::Waits(uint64_t run) const { return std::ranges::any_of(waiting_, [run](const Item& item) { return item.run == run; }); }

bool ProgramQueue::Runs(uint64_t run) const { return running_.contains(run); }

bool ProgramQueue::CanStart(ScriptKind kind, std::string_view key) const {
  const ProgramLimits limits = LimitsFor(kind);
  if (running(kind) >= limits.at_once_all) return false;
  if (kind != ScriptKind::kProvider) return true;
  const size_t of_this_provider = static_cast<size_t>(
      std::ranges::count_if(running_, [&](const auto& entry) { return entry.second.kind == ScriptKind::kProvider && !entry.second.released && entry.second.key == key; }));
  return of_this_provider < limits.at_once;
}

ProgramAdmitted ProgramQueue::Add(uint64_t run, ScriptKind kind, std::string_view key) {
  Item item{run, kind, kind == ScriptKind::kProvider ? std::string(key) : std::string()};
  ProgramAdmitted admitted;
  // The caller starts what is waiting each time something ends, so a run that finds room is not behind another: the ones that wait are all held by a limit.
  if (CanStart(kind, item.key)) {
    admitted.admission = ProgramAdmission::kStart;
    running_.emplace(run, std::move(item));
    return admitted;
  }
  switch (kind) {
    case ScriptKind::kCommand:
      if (waiting(kind) >= LimitsFor(kind).waiting) {
        admitted.message = kTooManyProgramsMessage;
        return admitted;  // kRefused
      }
      break;
    case ScriptKind::kProvider:
      // One query waits for each provider: the newest.
      for (auto it = waiting_.begin(); it != waiting_.end();) {
        if (it->kind == ScriptKind::kProvider && it->key == item.key) {
          admitted.replaced.push_back(it->run);
          it = waiting_.erase(it);
        } else {
          ++it;
        }
      }
      break;
    case ScriptKind::kLiveFolder:
      if (waiting(kind) >= kMaxWaitingLiveFolderRuns) {
        admitted.message = kTooManyRefreshesMessage;
        return admitted;  // kRefused
      }
      break;
    case ScriptKind::kPage:
      // Every section of a page asks when the page opens, so they wait their turn instead of being skipped.
      if (waiting(kind) >= kMaxWaitingPageRuns) {
        admitted.message = kTooManyPageRunsMessage;
        return admitted;  // kRefused
      }
      break;
    case ScriptKind::kWidget:
      admitted.admission = ProgramAdmission::kSkipped;
      admitted.message = kWidgetsBusyMessage;
      return admitted;
  }
  admitted.admission = ProgramAdmission::kWait;
  waiting_.push_back(std::move(item));
  return admitted;
}

std::optional<uint64_t> ProgramQueue::Next() {
  for (auto it = waiting_.begin(); it != waiting_.end(); ++it) {
    if (!CanStart(it->kind, it->key)) continue;
    const uint64_t run = it->run;
    running_.emplace(run, std::move(*it));
    waiting_.erase(it);
    return run;
  }
  return std::nullopt;
}

void ProgramQueue::Release(uint64_t run) {
  if (const auto found = running_.find(run); found != running_.end()) found->second.released = true;
}

void ProgramQueue::Done(uint64_t run) { running_.erase(run); }

bool ProgramQueue::Remove(uint64_t run) {
  if (running_.erase(run) > 0) return true;
  const auto found = std::ranges::find(waiting_, run, &Item::run);
  if (found == waiting_.end()) return false;
  waiting_.erase(found);
  return true;
}

std::vector<uint64_t> ProgramQueue::TakeWaiting() {
  std::vector<uint64_t> runs;
  for (const Item& item : waiting_) runs.push_back(item.run);
  waiting_.clear();
  return runs;
}

}  // namespace crescent::config
