// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hook_files.h"

#include <string>
#include <utility>
#include <vector>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "build/build_config.h"
#include "crescent/program_files.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#include <unistd.h>

#include "base/files/file.h"
#endif

namespace crescent {

bool HooksSupported() {
#if BUILDFLAG(IS_POSIX)
  return true;
#else
  return false;
#endif
}

#if BUILDFLAG(IS_POSIX)
namespace {

bool IsFolder(const base::FilePath& path) {
  base::stat_wrapper_t info;
  return base::File::Stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

bool Exists(const base::FilePath& path) {
  base::stat_wrapper_t info;
  return base::File::Lstat(path, &info) == 0;
}

}  // namespace
#endif  // BUILDFLAG(IS_POSIX)

config::HookEventStatus ScanHookEvent(const base::FilePath& config_folder, config::HookEvent event) {
  config::HookEventStatus result;
  result.event = event;
#if BUILDFLAG(IS_POSIX)
  if (config_folder.empty()) return result;
  const base::FilePath hooks = config_folder.Append(config::kHooksFolderName);
  if (!IsFolder(hooks)) return result;
  std::vector<config::HookFolderFacts> above;
  AddFolderChain(hooks, &above);
  const uint32_t user = geteuid();
  auto add = [&](std::string path, std::string_view name, const config::HookFileFacts& facts) {
    result.hooks.push_back({std::move(path), config::HookSkipReason(name, facts, user), std::nullopt});
  };

  const std::string single = config::HookEventName(event);
  if (Exists(hooks.Append(single))) add(single, single, GatherFileFacts(hooks.Append(single), above));

  const std::string folder_name = config::HookEventFolderName(event);
  const base::FilePath folder = hooks.Append(folder_name);
  if (!Exists(folder)) return result;
  if (!IsFolder(folder)) {
    result.hooks.push_back({folder_name, "it is not a folder", std::nullopt});
    return result;
  }
  std::vector<config::HookFolderFacts> inside;
  AddFolderChain(folder, &inside);
  std::vector<std::string> names;
  base::FileEnumerator entries(folder, /*recursive=*/false,
                               base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES | base::FileEnumerator::SHOW_SYM_LINKS);
  for (base::FilePath entry = entries.Next(); !entry.empty(); entry = entries.Next()) {
    const std::string name = entry.BaseName().value();
    if (!config::IsIgnoredHookName(name)) names.push_back(name);
  }
  config::SortHookNames(&names);
  if (names.size() > config::kMaxHooksPerEvent) {
    result.more = names.size() - config::kMaxHooksPerEvent;
    names.resize(config::kMaxHooksPerEvent);
  }
  for (const std::string& name : names) add(folder_name + "/" + name, name, GatherFileFacts(folder.Append(name), inside));
#endif
  return result;
}

config::HooksStatus ScanHooks(const base::FilePath& config_folder) {
  config::HooksStatus status;
  status.supported = HooksSupported();
  status.folder_exists = !config_folder.empty() && base::DirectoryExists(config_folder.AppendASCII(config::kHooksFolderName));
  if (!status.supported) return status;
  for (config::HookEvent event : config::kHookEvents) status.events.push_back(ScanHookEvent(config_folder, event));
  return status;
}

}  // namespace crescent
