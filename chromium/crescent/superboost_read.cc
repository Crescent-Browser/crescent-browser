// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_read.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/read_regular_file.h"
#include "crescent/theme_files.h"

namespace crescent {
namespace {

// Reads one file of a boost's folder. Absent is a clean answer (none); a file that is there and cannot be read sets `problem` (once) and says which.
void ReadBoostText(const base::FilePath& folder, const char* name, size_t max_bytes, std::optional<std::string>* out, std::string* problem, bool* too_large = nullptr) {
  std::string text;
  switch (ReadRegularFile(folder.AppendASCII(name), max_bytes, &text)) {
    case ReadOutcome::kOk:
      *out = std::move(text);
      return;
    case ReadOutcome::kAbsent:
      // A link that leads nowhere is not "no file": the file may be on a drive that is not there for now, and a boost with no style.css or boost.toml is another boost (its
      // defaults are the whole host). It is a read that failed, so the last good version stays.
      if (base::IsLink(folder.AppendASCII(name))) {
        if (problem->empty()) *problem = std::string(name) + " is a link that leads nowhere";
      }
      return;
    case ReadOutcome::kNotRegular:
      if (problem->empty()) *problem = std::string(name) + " is not a regular file";
      return;
    case ReadOutcome::kTooLarge:
      if (too_large) *too_large = true;
      if (problem->empty()) *problem = std::string(name) + " is larger than " + std::to_string(max_bytes / 1024) + " KiB";
      return;
    case ReadOutcome::kFailed:
      if (problem->empty()) *problem = std::string(name) + " cannot be read";
      return;
  }
}

}  // namespace

bool SuperBoostIsPublicSuffix(std::string_view host) { return IsBoostPublicSuffix(host); }

config::Os SuperBoostOs() {
#if BUILDFLAG(IS_MAC)
  return config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
  return config::Os::kWindows;
#else
  return config::Os::kLinux;
#endif
}

SuperBoostSnapshot ReadSuperBoosts(const base::FilePath& config_folder, config::Os os, const SuperBoostSnapshot& before, const base::FilePath& home) {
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
    // Its CSS stays. A script runs only from a file that can be read now.
    for (SuperBoostEntry& entry : kept.boosts) {
      if (!entry.has_script) continue;
      entry.script.clear();
      entry.script_hash.clear();
      entry.script_problem = "in a folder that cannot be listed";
    }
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
    ReadBoostText(folder, config::kBoostScriptFileName, config::kMaxBoostScriptBytes, &files.script, &files.script_problem, &files.script_too_large);
    SuperBoostEntry entry = MakeSuperBoostEntry(files, os, &SuperBoostIsPublicSuffix, before.Find(id));
    entry.status.write_block = CheckBoostWrite(config_folder, home, id).message;
    now.statuses.push_back(entry.status);
    now.boosts.push_back(std::move(entry));
  }
  // A boost's folder that is a link to nowhere is not listed (it is no folder), but it is not a boost that was taken away: what was read from it last stays.
  for (const SuperBoostEntry& earlier : before.boosts) {
    const std::string& id = earlier.file.id;
    if (std::ranges::find(chosen.read, id) != chosen.read.end()) continue;
    const base::FilePath folder = root.AppendASCII(id);
    if (!base::IsLink(folder) || base::PathExists(folder)) continue;
    SuperBoostFiles files;
    files.id = id;
    files.problem = "the folder is a link that leads nowhere";
    SuperBoostEntry entry = MakeSuperBoostEntry(files, os, &SuperBoostIsPublicSuffix, &earlier);
    entry.status.write_block = CheckBoostWrite(config_folder, home, id).message;
    now.statuses.push_back(entry.status);
    now.boosts.push_back(std::move(entry));
  }
  std::ranges::sort(now.boosts, [](const SuperBoostEntry& a, const SuperBoostEntry& b) { return a.file.id < b.file.id; });
  std::ranges::sort(now.statuses, [](const SuperBoostStatus& a, const SuperBoostStatus& b) { return a.id < b.id; });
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
