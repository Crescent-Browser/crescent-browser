// Copyright 2026 Crescent Authors. MIT License.
// commands.jsonc as command-bar entries: see command_file_entries.h.
#include "crescent/command_file_entries.h"

#include <algorithm>
#include <utility>

#include "base/logging.h"

namespace crescent {

std::optional<std::string> NormalizeCommandSite(std::string_view text) { return NormalizeRouteSite(base::UTF8ToUTF16(text)); }

config::SiteNormalizer CommandSiteNormalizer() { return &NormalizeCommandSite; }

// static
CommandFileEntries& CommandFileEntries::Get() {
  static base::NoDestructor<CommandFileEntries> instance;
  return *instance;
}

CommandFileEntries::CommandFileEntries() = default;
CommandFileEntries::~CommandFileEntries() = default;

void CommandFileEntries::Attach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_ == service) return;
  if (service_) service_->RemoveObserver(this);
  service_ = service;
  if (!service) return;
  service->AddObserver(this);
  if (const config::CommandsResolved* resolved = service->commands_resolved()) {
    if (Apply(*resolved)) subscribers_.Notify();
  }
}

void CommandFileEntries::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service || service_ != service) return;
  service_->RemoveObserver(this);
  service_ = nullptr;
}

void CommandFileEntries::ResetForTesting() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_) service_->RemoveObserver(this);
  service_ = nullptr;
  entries_.clear();
  warnings_.clear();
  more_warnings_ = 0;
  logged_.clear();
  subscribers_.Notify();
}

const config::CommandEntry* CommandFileEntries::Find(std::string_view id) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto it = std::ranges::find_if(entries_, [id](const config::CommandEntry& entry) { return entry.id == id; });
  return it == entries_.end() ? nullptr : &*it;
}

base::CallbackListSubscription CommandFileEntries::Subscribe(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return subscribers_.Add(std::move(callback));
}

void CommandFileEntries::LogRefusedOnce(const std::string& id, const std::string& problem) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string key = id + "\n" + problem;
  if (std::ranges::find(logged_, key) != logged_.end()) return;
  logged_.push_back(key);
  LOG(WARNING) << "Crescent config: commands.jsonc: the entry " << id << " did nothing: " << problem;
}

void CommandFileEntries::OnConfigFileChanged(const std::string& file, const config::Value&, const config::FileStatus&) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (file != config::kCommandsFileName || !service_) return;
  // The service resolved the file once, on its own sequence, before it told anyone. A file that does not parse keeps its last good entries (the service's value is
  // that); an edit that changes nothing tells nobody.
  if (const config::CommandsResolved* resolved = service_->commands_resolved()) {
    if (Apply(*resolved)) subscribers_.Notify();
  }
}

bool CommandFileEntries::Apply(const config::CommandsResolved& resolved) {
  const bool changed = resolved.entries != entries_ || resolved.warnings != warnings_ || resolved.more_warnings != more_warnings_;
  if (changed) logged_.clear();  // a changed file may make an entry that did nothing work, or fail differently: say so again
  entries_ = resolved.entries;
  warnings_ = resolved.warnings;
  more_warnings_ = resolved.more_warnings;
  return changed;
}

}  // namespace crescent
