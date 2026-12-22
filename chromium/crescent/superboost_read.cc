// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_read.h"

#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "build/build_config.h"
#include "crescent/read_regular_file.h"
#include "crescent/theme_files.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"

namespace crescent {
namespace {

// Reads one file of a boost's folder. Absent is a clean answer (none); a file that is there and cannot be read sets `problem` (once) and says which.
void ReadBoostText(const base::FilePath& folder, const char* name, size_t max_bytes, std::optional<std::string>* out, std::string* problem) {
  std::string text;
  switch (ReadRegularFile(folder.AppendASCII(name), max_bytes, &text)) {
    case ReadOutcome::kOk:
      *out = std::move(text);
      return;
    case ReadOutcome::kAbsent:
      return;
    case ReadOutcome::kNotRegular:
      if (problem->empty()) *problem = std::string(name) + " is not a regular file";
      return;
    case ReadOutcome::kTooLarge:
      if (problem->empty()) *problem = std::string(name) + " is larger than " + std::to_string(max_bytes / 1024) + " KiB";
      return;
    case ReadOutcome::kFailed:
      if (problem->empty()) *problem = std::string(name) + " cannot be read";
      return;
  }
}

}  // namespace

bool SuperBoostIsPublicSuffix(std::string_view host) {
  return net::registry_controlled_domains::GetDomainAndRegistry(host, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES).empty();
}

config::Os SuperBoostOs() {
#if BUILDFLAG(IS_MAC)
  return config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
  return config::Os::kWindows;
#else
  return config::Os::kLinux;
#endif
}

SuperBoostSnapshot ReadSuperBoosts(const base::FilePath& config_folder, config::Os os, const SuperBoostSnapshot& before) {
  SuperBoostSnapshot now;
  if (config_folder.empty()) return now;
  const base::FilePath root = config_folder.AppendASCII(config::kSuperBoostsFolderName);
  bool cut_short = false;
  bool unreadable = false;
  std::vector<std::string> names = ListThemeFolders(root, &cut_short, &unreadable, nullptr, config::kMaxSuperBoostFolderEntries);
  // The config folder itself may be the link that leads nowhere.
  if (base::IsLink(config_folder) && !base::DirectoryExists(config_folder)) unreadable = true;
  if (unreadable) {
    SuperBoostSnapshot kept = before;
    kept.folder_error = "superboosts/ cannot be listed, so every boost stays as it was";
    return kept;
  }

  const config::BoostFolders chosen = config::SelectBoostFolders(std::move(names), cut_short);
  for (const std::string& id : chosen.read) {
    const base::FilePath folder = root.AppendASCII(id);
    SuperBoostFiles files;
    files.id = id;
    ReadBoostText(folder, config::kBoostFileName, config::kMaxBoostFileBytes, &files.toml, &files.problem);
    ReadBoostText(folder, config::kBoostStyleFileName, config::kMaxBoostCssBytes, &files.style, &files.problem);
    ReadBoostText(folder, config::kBoostZapFileName, config::kMaxBoostCssBytes, &files.zap, &files.problem);
    files.has_script = base::PathExists(folder.AppendASCII(config::kBoostScriptFileName));
    SuperBoostEntry entry = MakeSuperBoostEntry(files, os, &SuperBoostIsPublicSuffix, before.Find(id));
    now.statuses.push_back(entry.status);
    now.boosts.push_back(std::move(entry));
  }
  for (const config::BoostFolderSkip& skip : chosen.skipped) {
    SuperBoostStatus status;
    status.id = skip.name;
    status.name = skip.name;
    status.state = SuperBoostState::kNotLoaded;
    status.message = "Skipped: " + skip.reason + ".";
    now.statuses.push_back(std::move(status));
  }
  return now;
}

}  // namespace crescent
