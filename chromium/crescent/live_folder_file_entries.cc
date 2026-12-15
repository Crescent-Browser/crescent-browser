// Copyright 2026 Crescent Authors. MIT License.
// live-folders.toml in the browser: see live_folder_file_entries.h.
#include "crescent/live_folder_file_entries.h"

#include <algorithm>
#include <utility>

#include "crescent/script_runner.h"
#include <native/core/config/program_rules.h>

namespace crescent {

// static
LiveFolderFileEntries& LiveFolderFileEntries::Get() {
  static base::NoDestructor<LiveFolderFileEntries> instance;
  return *instance;
}

LiveFolderFileEntries::LiveFolderFileEntries() = default;
LiveFolderFileEntries::~LiveFolderFileEntries() = default;

void LiveFolderFileEntries::Attach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_ == service) return;
  if (service_) service_->RemoveObserver(this);
  service_ = service;
  if (!service) return;
  service->AddObserver(this);
  if (const config::LiveFoldersResolved* resolved = service->live_folders_resolved()) {
    if (Apply(*resolved)) {
      DeclarePrograms();
      subscribers_.Notify();
    }
  }
}

void LiveFolderFileEntries::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service || service_ != service) return;
  service_->RemoveObserver(this);
  service_ = nullptr;
}

void LiveFolderFileEntries::ResetForTesting() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_) service_->RemoveObserver(this);
  service_ = nullptr;
  resolved_ = config::LiveFoldersResolved();
  profile_order_.clear();
  folders_.clear();
  program_paths_.clear();
  subscribers_.Notify();
}

void LiveFolderFileEntries::SetResolvedForTesting(config::LiveFoldersResolved resolved) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (Apply(resolved)) subscribers_.Notify();
}

base::FilePath LiveFolderFileEntries::DeclaringFile() const {
  if (!service_ || service_->config_folder().empty()) return base::FilePath();
  return service_->config_folder().AppendASCII(config::kLiveFoldersFileName);
}

base::CallbackListSubscription LiveFolderFileEntries::Subscribe(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return subscribers_.Add(std::move(callback));
}

void LiveFolderFileEntries::OnConfigFileChanged(const std::string& file, const config::Value&, const config::FileStatus&) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (file != config::kLiveFoldersFileName || !service_) return;
  // The service resolved the file once, on its own sequence, before it told anyone. A file that does not parse keeps its last good tables (the service's value is that);
  // an edit that changes nothing tells nobody.
  if (const config::LiveFoldersResolved* resolved = service_->live_folders_resolved()) {
    if (Apply(*resolved)) {
      DeclarePrograms();
      subscribers_.Notify();
    }
  }
}

bool LiveFolderFileEntries::Apply(const config::LiveFoldersResolved& resolved) {
  if (resolved == resolved_) return false;
  resolved_ = resolved;
  return true;
}

void LiveFolderFileEntries::ReportFolders(const std::string& profile_key, std::vector<config::LiveFolderStatus> folders) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (std::ranges::find(profile_order_, profile_key) == profile_order_.end()) profile_order_.push_back(profile_key);
  const auto found = folders_.find(profile_key);
  if (found != folders_.end() && found->second == folders) return;
  folders_[profile_key] = std::move(folders);
  TellStatuses();
}

void LiveFolderFileEntries::TellStatuses() {
  if (!service_) return;
  std::vector<config::LiveFolderStatus> all;
  for (const std::string& key : profile_order_) {
    const auto found = folders_.find(key);
    if (found == folders_.end()) continue;
    all.insert(all.end(), found->second.begin(), found->second.end());
  }
  service_->SetLiveFolderStatuses(std::move(all));
}

void LiveFolderFileEntries::NoteProgramPath(const std::string& id, const std::string& resolved) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (resolved.empty()) return;
  const auto found = program_paths_.find(id);
  if (found != program_paths_.end() && found->second == resolved) return;
  program_paths_[id] = resolved;
  DeclarePrograms();
}

void LiveFolderFileEntries::DeclarePrograms() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service_) return;
  std::vector<config::ProgramEntry> programs;
  const bool allowed = ScriptRunner::Get().allowed();
  for (const config::LiveFolderEntry& entry : resolved_.entries) {
    config::ProgramEntry program;
    program.kind = config::ScriptKindName(config::ScriptKind::kLiveFolder);
    program.id = entry.id;
    program.file = config::kLiveFoldersFileName;
    program.program = entry.argv.empty() ? std::string() : entry.argv.front();
    if (entry.inert) {
      program.skipped = entry.status;
    } else if (!allowed) {
      program.skipped = config::kProgramsSwitchMessage;
    }
    const auto path = program_paths_.find(entry.id);
    if (path != program_paths_.end()) program.resolved = path->second;
    programs.push_back(std::move(program));
  }
  service_->SetDeclaredProgramsOfKind(config::ScriptKindName(config::ScriptKind::kLiveFolder), std::move(programs));
}

}  // namespace crescent
